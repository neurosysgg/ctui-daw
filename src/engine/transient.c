#include "transient.h"

#include "fx/dyn.h"
#include "fx/shape.h"
#include "synth/pitch.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define TOGGLE DAW_SCALE_TOGGLE

enum { G_SHAPE, G_OUT };
static const char *const GROUPS[] = {"Shape", "Out"};

static const DAW_PARAM_INFO INFO[TS_PARAMS] = {
    {1, "attack", "%", -100, 100, 0, LIN, NULL, A, G_SHAPE, NULL},
    {2, "sustain", "%", -100, 100, 0, LIN, NULL, A, G_SHAPE, NULL},
    {3, "speed", "x", 0.25f, 4, 1, LOG, NULL, A, G_SHAPE, NULL},
    {4, "pump", "%", 0, 100, 0, LIN, NULL, A, G_SHAPE, NULL},
    {5, "clip", "", 0, 1, 0, TOGGLE, NULL, A, G_OUT, NULL},
    {6, "output", "dB", -24, 24, 0, LIN, NULL, A, G_OUT, "out"},
    {7, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, G_OUT, "mix"},
};

/* the followers' times at speed 1, ms: fast and slow rises, the
 * attack pair's fall; the sustain pair's fast and slow falls */
#define TS_FAST_MS 0.5
#define TS_SLOW_MS 20.0
#define TS_FALL_MS 150.0
#define TS_TAIL_FAST_MS 20.0
#define TS_TAIL_SLOW_MS 200.0
/* the level they follow: |x| averaged (a waveform's own ripple would
 * read as onsets and tails) */
#define TS_LEVEL_MS 10.0
#define TS_MAX_DB 24.0f
#define TS_FLOOR 1e-6f /* -120 dB: under it, no level to shape */

typedef struct {
  float up, down; /* the poles: the share of the way a frame */
} POLES;

typedef struct {
  uint32_t rate;
  int live, clip;
  float speed, pump;
  POLES fast, slow, tail_fast, tail_slow;
  float level_pole, level;
  float e[4]; /* fast, slow, tail fast, tail slow */
  UDSP_SMOOTH attack, sustain, out, mix;
  float dry[2 * DAW_MAX_BLOCK];
} TS;

static size_t ts_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(TS);
}

/* 1 - e^(-1 / (ms frames)), without libm */
static float pole(double ms, uint32_t rate) {
  return 1.0f - (float)udsp_exp2(-1.4426950408889634 * 1000.0 / (ms * rate));
}

static void ts_times(TS *t) {
  const double k = 1.0 / t->speed;
  t->level_pole = pole(TS_LEVEL_MS * k, t->rate);
  t->fast =
      (POLES){pole(TS_FAST_MS * k, t->rate), pole(TS_FALL_MS * k, t->rate)};
  t->slow =
      (POLES){pole(TS_SLOW_MS * k, t->rate), pole(TS_FALL_MS * k, t->rate)};
  t->tail_fast = (POLES){pole(TS_FAST_MS * k, t->rate),
                         pole(TS_TAIL_FAST_MS * k, t->rate)};
  t->tail_slow =
      (POLES){pole(TS_FAST_MS * k, t->rate),
              pole(TS_TAIL_SLOW_MS * k * (1.0 + 9.0 * t->pump), t->rate)};
}

static void ts_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  TS *t = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  t->rate = s->rate;
  t->speed = 1.0f;
  udsp_smooth_init(&t->attack, 0.0f, f);
  udsp_smooth_init(&t->sustain, 0.0f, f);
  udsp_smooth_init(&t->out, 1.0f, f);
  udsp_smooth_init(&t->mix, 1.0f, f);
  ts_times(t);
}

static void ts_set(void *st, uint32_t i, float x) {
  TS *t = st;
  switch (i) {
  case TS_ATTACK:
    daw_fx_glide(&t->attack, x * 0.01f, t->live);
    break;
  case TS_SUSTAIN:
    daw_fx_glide(&t->sustain, x * 0.01f, t->live);
    break;
  case TS_SPEED:
    t->speed = x;
    ts_times(t);
    break;
  case TS_PUMP:
    t->pump = x * 0.01f;
    ts_times(t);
    break;
  case TS_CLIP:
    t->clip = x >= 0.5f;
    break;
  case TS_OUTPUT:
    daw_fx_glide(&t->out, daw_fx_db(x), t->live);
    break;
  default:
    daw_fx_glide(&t->mix, x * 0.01f, t->live);
    break;
  }
}

static float follow(float e, float x, POLES p) {
  return e + (x - e) * (x > e ? p.up : p.down);
}

static float db_of(float g) {
  return UDSP_DB_PER_LOG2 * udsp_log2f(g < TS_FLOOR ? TS_FLOOR : g);
}

static void ts_render(void *st, float *io, uint32_t frames) {
  TS *t = st;
  for (uint32_t i = 0; i < frames; i++) {
    const float l = io[2 * i], r = io[2 * i + 1];
    t->dry[2 * i] = l;
    t->dry[2 * i + 1] = r;
    const float al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
    t->level += ((al > ar ? al : ar) - t->level) * t->level_pole;
    const float x = t->level;
    t->e[0] = follow(t->e[0], x, t->fast);
    t->e[1] = follow(t->e[1], x, t->slow);
    t->e[2] = follow(t->e[2], x, t->tail_fast);
    t->e[3] = follow(t->e[3], x, t->tail_slow);
    const float a = udsp_smooth_next(&t->attack),
                s = udsp_smooth_next(&t->sustain);
    float g = 0.0f;
    if (t->e[0] > TS_FLOOR && (a != 0.0f || s != 0.0f)) {
      const float onset = db_of(t->e[0]) - db_of(t->e[1]);
      const float tail = db_of(t->e[3]) - db_of(t->e[2]);
      g = a * (onset > 0 ? onset : 0) + s * (tail > 0 ? tail : 0);
      g = g > TS_MAX_DB ? TS_MAX_DB : g < -TS_MAX_DB ? -TS_MAX_DB : g;
    }
    const float k =
        (g != 0.0f ? udsp_gain_from_db(g) : 1.0f) * udsp_smooth_next(&t->out);
    io[2 * i] = l * k;
    io[2 * i + 1] = r * k;
  }
  if (t->clip) {
    udsp_waveshape(io, 2 * (size_t)frames, UDSP_SHAPE_SOFT, 1.0f);
  }
  for (uint32_t i = 0; i < frames; i++) {
    const float m = udsp_smooth_next(&t->mix);
    io[2 * i] = t->dry[2 * i] * (1.0f - m) + io[2 * i] * m;
    io[2 * i + 1] = t->dry[2 * i + 1] * (1.0f - m) + io[2 * i + 1] * m;
  }
}

static const DAW_SPLIT SPLIT = {ts_set, NULL, ts_render};

static void ts_process(void *st, const DAW_PROCESS *p) {
  ((TS *)st)->live = 1;
  daw_process_split(st, p, &SPLIT);
}

const DAW_DEVICE_TYPE daw_transient_type = {
    .id = "daw.transient",
    .name = "Transient Shaper",
    .role = DAW_ROLE_EFFECT,
    .n_params = TS_PARAMS,
    .params = INFO,
    .size = ts_size,
    .init = ts_init,
    .set_param = ts_set,
    .process = ts_process,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
};
