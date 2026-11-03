#include "transient.h"

#include <string.h>

#include "fx/dyn.h"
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
    {3, "speed", "x", 0.2f, 5, 1, LOG, NULL, A, G_SHAPE, NULL},
    {4, "pump", "%", 0, 100, 0, LIN, NULL, A, G_SHAPE, NULL},
    {5, "clip", "", 0, 1, 0, TOGGLE, NULL, A, G_OUT, NULL},
    {6, "output", "dB", -24, 24, 0, LIN, NULL, A, G_OUT, "out"},
    {7, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, G_OUT, "mix"},
};

/* Kilohearts' Transient Shaper measured through tools/winhost (ctui-wm's
 * notes/vst-replace.md "The Transient Shaper"): every time below in ms
 * at speed 1, fitted to its renders of steps, ramps, dips and bursts.
 *
 * The level: the louder channel's |x| through two linear followers side
 * by side -- 35.5 % a near-instant one, the rest a 0.45 ms one; both fall
 * in 0.44 ms --, and a slow one following it (7.91 ms up, 16.9 ms down).
 * DC alone never showed the fall (session 89: refitted on DC steps,
 * bumps on tones and a snare at once -- on a tone a fall at once let
 * 3-5 dB bumps through as onsets the plugin doesn't hear).
 * Their ratio is the onset: nothing under 1.7 x (0.77 octave), all of it
 * from 8.7 x (3.12), the measured curve between (ONSET). Speed never
 * moves these. */
#define TS_FAST_SHARE 0.3545f
#define TS_FAST_MS 0.0179
#define TS_MID_MS 0.4459
#define TS_FALL_MS 0.4395
#define TS_SLOW_UP_MS 7.9112
#define TS_SLOW_DOWN_MS 16.9362
#define TS_GATE 0.0031623f  /* -50 dB: under it the level shows no onset */
#define TS_FLOOR 9.5367e-7f /* 2^-20: under it nothing at all */
/* the onset held: up in 0.125 ms, down in 41.3; the sustain's state
 * falls from it in 172 ms, the pump's in 133 -- the falls divided by
 * the speed */
#define TS_HOLD_UP_MS 0.1251
#define TS_HOLD_DOWN_MS 41.3152
#define TS_SUSTAIN_MS 171.9234
#define TS_PUMP_MS 132.5913
/* the gains at +100 %: attack 0.26 dB held, up to 18.06 (8 x) on an
 * onset; sustain 17.93 dB, down to 0 under one; pump down 31.4 dB times
 * the pump's state over the onset's to the power 1.222 */
#define TS_ATTACK_DB 0.2593f
#define TS_ATTACK_SPAN 17.8025f
#define TS_SUSTAIN_DB 17.9312f
#define TS_PUMP_DB 31.3884f
#define TS_PUMP_POW 1.2223f

#define TS_ONSET_FROM 0.77f
#define TS_ONSET_TO 3.12f
#define TS_KNOTS 33

/* the onset's share over log2 of the ratio, TS_ONSET_FROM .. TO */
static const float ONSET[TS_KNOTS] = {
    0.00000f, 0.02923f, 0.07096f, 0.12044f, 0.17596f, 0.23475f, 0.29508f,
    0.35514f, 0.41427f, 0.47033f, 0.52515f, 0.57589f, 0.62431f, 0.66977f,
    0.71172f, 0.74963f, 0.78443f, 0.81614f, 0.84482f, 0.87060f, 0.89356f,
    0.91359f, 0.93115f, 0.94649f, 0.95957f, 0.96956f, 0.97776f, 0.98639f,
    0.99200f, 0.99595f, 0.99849f, 0.99984f, 1.00000f};
/* the sustain's cut over its state, 0 .. 1: near T / (2 - T) */
static const float SUSTAIN[TS_KNOTS] = {
    0.00000f, 0.01601f, 0.03264f, 0.04974f, 0.06732f, 0.08568f, 0.10464f,
    0.12413f, 0.14439f, 0.16549f, 0.18724f, 0.20972f, 0.23319f, 0.25760f,
    0.28291f, 0.30962f, 0.33734f, 0.36507f, 0.39542f, 0.42603f, 0.45863f,
    0.49207f, 0.52777f, 0.56451f, 0.60334f, 0.64424f, 0.68711f, 0.73220f,
    0.77971f, 0.83011f, 0.88333f, 0.93996f, 1.00000f};

/* frames a pass at a time: the serial followers apart from log2 and exp2,
 * which go at the vectors' width */
#define TS_CHUNK 256

typedef struct {
  uint32_t rate;
  int live, clip;
  float speed, pump;
  float fast_up, mid_up, fall, slow_up, slow_down; /* the poles */
  float hold_up, hold_down, sustain_down, pump_down;
  float fast, mid, slow;       /* the followers */
  float onset, sustain, swell; /* the onset held; the sustain's, pump's */
  UDSP_SMOOTH attack, sustain_k, pump_k, out_k, mix;
  float dry[2 * DAW_MAX_BLOCK];
  /* a chunk's passes: the level, the onset's ratio (then the pump's
   * swell), the gain in dB, the pump's amount, the output's gain */
  float lev[TS_CHUNK], u[TS_CHUNK], g[TS_CHUNK], pk[TS_CHUNK], out[TS_CHUNK];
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
  t->fast_up = pole(TS_FAST_MS, t->rate);
  t->mid_up = pole(TS_MID_MS, t->rate);
  t->fall = pole(TS_FALL_MS, t->rate);
  t->slow_up = pole(TS_SLOW_UP_MS, t->rate);
  t->slow_down = pole(TS_SLOW_DOWN_MS, t->rate);
  t->hold_up = pole(TS_HOLD_UP_MS, t->rate);
  t->hold_down = pole(TS_HOLD_DOWN_MS * k, t->rate);
  t->sustain_down = pole(TS_SUSTAIN_MS * k, t->rate);
  t->pump_down = pole(TS_PUMP_MS * k, t->rate);
}

static void ts_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  TS *t = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  t->rate = s->rate;
  t->speed = 1.0f;
  udsp_smooth_init(&t->attack, 0.0f, f);
  udsp_smooth_init(&t->sustain_k, 0.0f, f);
  udsp_smooth_init(&t->pump_k, 0.0f, f);
  udsp_smooth_init(&t->out_k, 1.0f, f);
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
    daw_fx_glide(&t->sustain_k, x * 0.01f, t->live);
    break;
  case TS_SPEED:
    t->speed = x;
    ts_times(t);
    break;
  case TS_PUMP:
    daw_fx_glide(&t->pump_k, x * 0.01f, t->live);
    break;
  case TS_CLIP:
    t->clip = x >= 0.5f;
    break;
  case TS_OUTPUT:
    daw_fx_glide(&t->out_k, daw_fx_db(x), t->live);
    break;
  default:
    daw_fx_glide(&t->mix, x * 0.01f, t->live);
    break;
  }
}

static float follow(float e, float x, float up, float down) {
  return e + (x - e) * (x > e ? up : down);
}

/* a table over [0, 1] in TS_KNOTS - 1 steps */
static float lookup(const float *tab, float x) {
  if (x <= 0.0f) {
    return tab[0];
  }
  float f = x * (TS_KNOTS - 1);
  if (f >= TS_KNOTS - 1) {
    return tab[TS_KNOTS - 1];
  }
  const int i = (int)f;
  f -= (float)i;
  return tab[i] + (tab[i + 1] - tab[i]) * f;
}

/* Kilohearts' clip: unity to 0.9, then 1 - 0.1 / (1 + k + k^2) at k =
 * (|x| - 0.9) / 0.1 -- slope 1 at the knee, 1 at infinity */
static float khs_clip(float x) {
  const float a = x < 0 ? -x : x;
  if (a <= 0.9f) {
    return x;
  }
  const float k = (a - 0.9f) * 10.0f;
  const float y = 1.0f - 0.1f / (1.0f + k + k * k);
  return x < 0 ? -y : y;
}

/* A chunk in passes, each step the arithmetic it was a frame at a time
 * (the same bits): the followers and the level; log2 of the onset's
 * ratio; the held onset, the sustain and the pump's states, the gain in
 * dB; the pump's power, if any; the gain; the clip. Under the gate the
 * ratio is 1: log2 0, under the onset's curve, its share 0 as it was. */
static void ts_chunk(TS *t, float *io, uint32_t frames) {
  const float to_unit = 1.0f / (TS_ONSET_TO - TS_ONSET_FROM);
  for (uint32_t i = 0; i < frames; i++) {
    const float l = io[2 * i], r = io[2 * i + 1];
    const float al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
    const float x = al > ar ? al : ar;
    t->fast = follow(t->fast, x, t->fast_up, t->fall);
    t->mid = follow(t->mid, x, t->mid_up, t->fall);
    const float lev = TS_FAST_SHARE * t->fast + (1.0f - TS_FAST_SHARE) * t->mid;
    t->slow = follow(t->slow, lev, t->slow_up, t->slow_down);
    if (t->slow < 1e-30f) {
      t->slow = 0.0f; /* no denormals in silence */
    }
    t->lev[i] = lev;
    t->u[i] = lev <= TS_GATE || t->slow <= 0.0f ? 1.0f : lev / t->slow;
  }
  udsp_log2f_n(t->u, frames);
  int pump = 0;
  for (uint32_t i = 0; i < frames; i++) {
    const float o = lookup(ONSET, (t->u[i] - TS_ONSET_FROM) * to_unit);
    t->onset = follow(t->onset, o, t->hold_up, t->hold_down);
    t->sustain = t->onset > t->sustain
                     ? t->onset
                     : t->sustain + (t->onset - t->sustain) * t->sustain_down;
    t->swell = t->onset > t->swell
                   ? t->onset
                   : t->swell + (t->onset - t->swell) * t->pump_down;
    const float a = udsp_smooth_next(&t->attack),
                s = udsp_smooth_next(&t->sustain_k),
                p = udsp_smooth_next(&t->pump_k);
    float g = 0.0f, pk = 0.0f, d = 1.0f;
    if (t->lev[i] > TS_FLOOR) {
      g = a * (TS_ATTACK_DB + TS_ATTACK_SPAN * t->onset) +
          s * TS_SUSTAIN_DB * (1.0f - lookup(SUSTAIN, t->sustain));
      if (p != 0.0f && t->swell - t->onset > 0.0f) {
        d = t->swell - t->onset;
        pk = p;
        pump = 1;
      }
    }
    t->g[i] = g;
    t->pk[i] = pk;
    t->u[i] = d;
    t->out[i] = udsp_smooth_next(&t->out_k);
  }
  if (pump) {
    udsp_log2f_n(t->u, frames);
    for (uint32_t i = 0; i < frames; i++) {
      t->u[i] = TS_PUMP_POW * t->u[i];
    }
    udsp_exp2f_n(t->u, frames);
    for (uint32_t i = 0; i < frames; i++) {
      if (t->pk[i] != 0.0f) {
        t->g[i] -= t->pk[i] * TS_PUMP_DB * t->u[i];
      }
    }
  }
  /* udsp_gain_from_db's */
  for (uint32_t i = 0; i < frames; i++) {
    t->u[i] = t->g[i] * (1.0f / UDSP_DB_PER_LOG2);
  }
  udsp_exp2f_n(t->u, frames);
  for (uint32_t i = 0; i < frames; i++) {
    const float k = (t->g[i] != 0.0f ? t->u[i] : 1.0f) * t->out[i];
    io[2 * i] = io[2 * i] * k;
    io[2 * i + 1] = io[2 * i + 1] * k;
  }
  if (t->clip) {
    for (uint32_t i = 0; i < 2 * frames; i++) {
      io[i] = khs_clip(io[i]);
    }
  }
}

static void ts_render(void *st, float *io, uint32_t frames) {
  TS *t = st;
  memcpy(t->dry, io, 2 * frames * sizeof(float));
  for (uint32_t k = 0; k < frames; k += TS_CHUNK) {
    ts_chunk(t, io + 2 * k, frames - k < TS_CHUNK ? frames - k : TS_CHUNK);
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
