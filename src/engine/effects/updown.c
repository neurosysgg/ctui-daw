#include "updown.h"

#include <string.h>

#include "fx/dyn.h"

#include "fx.h"

_Static_assert(UD_POWER == UDSP_UDCOMP_POWER, "the detectors' numbers");

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST

#define UD_UP_MAX 30.0f
#define UD_FLOOR (-80.0f)

enum { G_DYN, G_OUT };
static const char *const GROUPS[] = {"Dynamics", "Out"};
static const char *const DETECTORS[] = {"peak", "rms", "power"};

/* the power detector: Kilohearts' Dynamics', measured
 * (notes/vst-replace.md) -- its window, fitted to its renders (drums at
 * the corpus' setups and level steps); its level 0.16 dB over the mean
 * square's; held at -68.2 dB (a boost from below stays what it is there);
 * no cap on a boost of its own */
#define UD_POWER_MS 3.5f
#define UD_POWER_CAL 0.16f
#define UD_POWER_FLOOR (-68.2f)
#define UD_POWER_UP_MAX 120.0f

/* the longest lookahead: 10 ms at 192 kHz */
#define UD_AHEAD_MAX 1920

static const DAW_PARAM_INFO INFO[UD_PARAMS] = {
    {1, "in gain", "dB", -24, 24, 0, LIN, NULL, A, G_DYN, "in"},
    {2, "low threshold", "dB", -80, 0, -40, LIN, NULL, A, G_DYN, "low"},
    {3, "low ratio", "", 0.01f, DAW_UPDOWN_RATIO_MAX, 1, LOG, NULL, A, G_DYN,
     "ratio"},
    {4, "high threshold", "dB", -80, 0, -20, LIN, NULL, A, G_DYN, "high"},
    {5, "high ratio", "", 0.5f, DAW_UPDOWN_RATIO_MAX, 1, LOG, NULL, A, G_DYN,
     "ratio"},
    {6, "knee", "dB", 0, 25, 2.5f, LIN, NULL, A, G_DYN, NULL},
    {7, "attack", "ms", 0.1f, 1000, 1, LOG, NULL, A, G_DYN, NULL},
    {8, "release", "ms", 0.1f, 3000, 1, LOG, NULL, A, G_DYN, NULL},
    {9, "detector", "", 0, 2, 1, LIST, DETECTORS, A, G_DYN, "detect"},
    {10, "out gain", "dB", -24, 24, 0, LIN, NULL, A, G_OUT, "out"},
    {11, "mix", "%", 0, 100, 100, LIN, NULL, A, G_OUT, NULL},
    {12, "lookahead", "ms", 0, 10, 0, LIN, NULL, 0, G_DYN, "ahead"},
};

typedef struct {
  uint32_t rate;
  int live;
  float p[UD_PARAMS];
  UDSP_UDCOMP c;
  UDSP_SMOOTH in, out, mix; /* gains, a fraction */
  float key[2 * DAW_MAX_BLOCK], in_g[DAW_MAX_BLOCK], gain[DAW_MAX_BLOCK];
  uint32_t ahead, w; /* the lookahead (frames), its ring's write position */
  float ring[2 * UD_AHEAD_MAX];
  float last;     /* the gain at the block's end */
  DAW_FX_METER m; /* the input's peak, the gain: the panel's */
} UD;

static size_t ud_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(UD);
}

/* a ratio as its slope beyond the threshold: 1 / r, the top's 0 */
static float slope(float r) {
  return r >= DAW_UPDOWN_RATIO_MAX ? 0.0f : 1.0f / r;
}

/* the curve, its detector and times */
static void ud_slopes(UDSP_UDCOMP *c, const float *p, uint32_t rate) {
  const int det = (int)(p[UD_DETECTOR] + 0.5f), power = det == UD_POWER;
  /* power: Kilohearts' level, UD_POWER_CAL hotter than ours (the
   * thresholds that much lower), held at its floor, no cap on a boost */
  const float cal = power ? UD_POWER_CAL : 0.0f;
  udsp_udcomp_set_slopes(c, p[UD_HIGH] - cal, slope(p[UD_HIGH_RATIO]),
                         p[UD_LOW] - cal, slope(p[UD_LOW_RATIO]), p[UD_KNEE],
                         power ? UD_POWER_UP_MAX : UD_UP_MAX,
                         power ? UD_POWER_FLOOR - cal : UD_FLOOR, p[UD_ATTACK],
                         p[UD_RELEASE], det, rate);
  if (power) {
    udsp_udcomp_set_window(c, UD_POWER_MS, rate);
  }
}

static void ud_tune(UD *u) {
  const float *p = u->p;
  ud_slopes(&u->c, p, u->rate);
  float n = p[UD_LOOKAHEAD] * (float)u->rate / 1000.0f + 0.5f;
  n = n > UD_AHEAD_MAX ? UD_AHEAD_MAX : n < 0.0f ? 0.0f : n;
  if ((uint32_t)n != u->ahead) {
    /* a latency change: the delayed audio starts over */
    u->ahead = (uint32_t)n;
    u->w = 0;
    memset(u->ring, 0, sizeof(u->ring));
  }
}

/* io the lookahead late, in place */
static void ud_delay(UD *u, float *io, uint32_t frames) {
  for (uint32_t i = 0; u->ahead && i < frames; i++) {
    const uint32_t r = (u->w + UD_AHEAD_MAX - u->ahead) % UD_AHEAD_MAX;
    const float l = io[2 * i], rr = io[2 * i + 1];
    io[2 * i] = u->ring[2 * r];
    io[2 * i + 1] = u->ring[2 * r + 1];
    u->ring[2 * u->w] = l;
    u->ring[2 * u->w + 1] = rr;
    u->w = (u->w + 1) % UD_AHEAD_MAX;
  }
}

static void ud_set(void *st, uint32_t i, float v) {
  UD *u = st;
  u->p[i] = v;
  if (i == UD_IN) {
    daw_fx_glide(&u->in, daw_fx_db(v), u->live);
  } else if (i == UD_OUT) {
    daw_fx_glide(&u->out, daw_fx_db(v), u->live);
  } else if (i == UD_MIX) {
    daw_fx_glide(&u->mix, v * 0.01f, u->live);
  } else {
    ud_tune(u);
  }
}

static void ud_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  UD *u = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  u->rate = s->rate;
  udsp_udcomp_reset(&u->c);
  udsp_smooth_init(&u->in, 1.0f, f);
  udsp_smooth_init(&u->out, 1.0f, f);
  udsp_smooth_init(&u->mix, 1.0f, f);
  u->last = 1.0f;
  daw_fx_meter_init(&u->m);
}

/* the detector hears the input at its gain; the dry is the input as it
 * came (both the lookahead late) */
static void ud_render(void *st, float *io, uint32_t frames) {
  UD *u = st;
  daw_fx_meter_peak(&u->m, io, frames);
  for (uint32_t i = 0; i < frames; i++) {
    const float g = udsp_smooth_next(&u->in);
    u->in_g[i] = g;
    u->key[2 * i] = io[2 * i] * g;
    u->key[2 * i + 1] = io[2 * i + 1] * g;
  }
  udsp_udcomp_gain(&u->c, u->key, u->gain, frames);
  u->last = frames ? u->gain[frames - 1] : u->last;
  ud_delay(u, io, frames);
  for (uint32_t i = 0; i < frames; i++) {
    const float m = udsp_smooth_next(&u->mix);
    const float g = u->in_g[i] * u->gain[i] * udsp_smooth_next(&u->out);
    const float y = (1.0f - m) + m * g;
    io[2 * i] *= y;
    io[2 * i + 1] *= y;
  }
}

static uint32_t ud_latency(const void *st) { return ((const UD *)st)->ahead; }

static const DAW_SPLIT SPLIT = {ud_set, NULL, ud_render, NULL};

static void ud_process(void *st, const DAW_PROCESS *p) {
  UD *u = st;
  u->live = 1;
  daw_process_split(st, p, &SPLIT);
  daw_fx_meter_publish(&u->m, u->last);
}

static const uint32_t HANDLES[] = {UD_LOW, UD_HIGH};
static const DAW_PICTURE PICTURES[] = {
    {G_DYN, DAW_PICTURE_TRANSFER, 0, 1, HANDLES, N(HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_updown_type = {
    .id = "daw.dynamics",
    .name = "Dynamics",
    .role = DAW_ROLE_EFFECT,
    .n_params = UD_PARAMS,
    .params = INFO,
    .size = ud_size,
    .init = ud_init,
    .set_param = ud_set,
    .process = ud_process,
    .latency = ud_latency,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};

void daw_updown_read(const void *st, DAW_DYN_READING *out) {
  daw_fx_meter_read(&((const UD *)st)->m, &out->level, &out->gain,
                    &out->blocks);
}

float daw_updown_curve(const float *p, float in_db) {
  UDSP_UDCOMP c;
  udsp_udcomp_reset(&c);
  ud_slopes(&c, p, 48000);
  const float x = in_db + p[UD_IN];
  const float g = udsp_gain_from_db(udsp_udcomp_curve(&c, x) - x);
  const float m = p[UD_MIX] * 0.01f;
  const float y =
      (1.0f - m) + m * daw_fx_db(p[UD_IN]) * g * daw_fx_db(p[UD_OUT]);
  return in_db + udsp_db_from_gain(y);
}
