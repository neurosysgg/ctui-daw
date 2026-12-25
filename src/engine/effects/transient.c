#include "transient.h"

#include <math.h>
#include <stdlib.h>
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

/* Kilohearts' Transient Shaper measured through tools/winhost
 * (notes/vst-replace.md "The Transient Shaper"): every time below in ms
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
  DAW_TS_TRACE_RING trace; /* the panel's, while watched */
} TS;

static size_t ts_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(TS);
}

/* 1 - e^(-1 / (ms frames)), without libm */
static float pole(double ms, uint32_t rate) {
  return 1.0f - (float)udsp_exp2(-1.4426950408889634 * 1000.0 / (ms * rate));
}

static void ts_times(TS *transient) {
  const double factor = 1.0 / transient->speed;
  transient->fast_up = pole(TS_FAST_MS, transient->rate);
  transient->mid_up = pole(TS_MID_MS, transient->rate);
  transient->fall = pole(TS_FALL_MS, transient->rate);
  transient->slow_up = pole(TS_SLOW_UP_MS, transient->rate);
  transient->slow_down = pole(TS_SLOW_DOWN_MS, transient->rate);
  transient->hold_up = pole(TS_HOLD_UP_MS, transient->rate);
  transient->hold_down = pole(TS_HOLD_DOWN_MS * factor, transient->rate);
  transient->sustain_down = pole(TS_SUSTAIN_MS * factor, transient->rate);
  transient->pump_down = pole(TS_PUMP_MS * factor, transient->rate);
}

static void ts_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  TS *transient = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  transient->rate = setup->rate;
  transient->speed = 1.0f;
  udsp_smooth_init(&transient->attack, 0.0f, frames);
  udsp_smooth_init(&transient->sustain_k, 0.0f, frames);
  udsp_smooth_init(&transient->pump_k, 0.0f, frames);
  udsp_smooth_init(&transient->out_k, 1.0f, frames);
  udsp_smooth_init(&transient->mix, 1.0f, frames);
  ts_times(transient);
}

static void ts_set(void *state, uint32_t i, float x) {
  TS *transient = state;
  switch (i) {
  case TS_ATTACK:
    daw_fx_glide(&transient->attack, x * 0.01f, transient->live);
    break;
  case TS_SUSTAIN:
    daw_fx_glide(&transient->sustain_k, x * 0.01f, transient->live);
    break;
  case TS_SPEED:
    transient->speed = x;
    ts_times(transient);
    break;
  case TS_PUMP:
    daw_fx_glide(&transient->pump_k, x * 0.01f, transient->live);
    break;
  case TS_CLIP:
    transient->clip = x >= 0.5f;
    break;
  case TS_OUTPUT:
    daw_fx_glide(&transient->out_k, daw_fx_db(x), transient->live);
    break;
  default:
    daw_fx_glide(&transient->mix, x * 0.01f, transient->live);
    break;
  }
}

static float follow(float env_now, float x, float up, float down) {
  return env_now + (x - env_now) * (x > env_now ? up : down);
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

static uint32_t bits_of(float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof bits);
  return bits;
}

static float float_of(uint32_t bits) {
  float value;
  memcpy(&value, &bits, sizeof value);
  return value;
}

/* a chunk's levels and gains (dB) into the trace: an entry each
 * DAW_TS_TRACE_FRAMES */
static void trace(DAW_TS_TRACE_RING *trace, const float *lev,
                  const float *gains, uint32_t frames) {
  for (uint32_t i = 0; i < frames; i++) {
    trace->peak = lev[i] > trace->peak ? lev[i] : trace->peak;
    const float a = gains[i] < 0.0f ? -gains[i] : gains[i];
    const float far = trace->far < 0.0f ? -trace->far : trace->far;

    trace->far = a > far ? gains[i] : trace->far;
    if (++trace->frames == DAW_TS_TRACE_FRAMES) {
      const uint32_t w =
          atomic_load_explicit(&trace->written, memory_order_relaxed);
      atomic_store_explicit(&trace->level[w % DAW_TS_TRACE],
                            bits_of(trace->peak), memory_order_relaxed);
      atomic_store_explicit(&trace->gain[w % DAW_TS_TRACE], bits_of(trace->far),
                            memory_order_relaxed);
      atomic_store_explicit(&trace->written, w + 1, memory_order_release);
      trace->peak = trace->far = 0.0f;
      trace->frames = 0;
    }
  }
}

/* A chunk in passes, each step the arithmetic it was a frame at a time
 * (the same bits): the followers and the level; log2 of the onset's
 * ratio; the held onset, the sustain and the pump's states, the gain in
 * dB; the pump's power, if any; the gain; the clip. Under the gate the
 * ratio is 1: log2 0, under the onset's curve, its share 0 as it was. */
static void ts_chunk(TS *transient, float *io, uint32_t frames) {
  const float to_unit = 1.0f / (TS_ONSET_TO - TS_ONSET_FROM);
  for (uint32_t i = 0; i < frames; i++) {
    const float l = io[2 * i];
    const float r = io[2 * i + 1];
    const float al = l < 0 ? -l : l;
    const float ar = r < 0 ? -r : r;
    const float x = al > ar ? al : ar;

    transient->fast =
        follow(transient->fast, x, transient->fast_up, transient->fall);
    transient->mid =
        follow(transient->mid, x, transient->mid_up, transient->fall);
    const float lev = TS_FAST_SHARE * transient->fast +
                      (1.0f - TS_FAST_SHARE) * transient->mid;

    transient->slow =
        follow(transient->slow, lev, transient->slow_up, transient->slow_down);
    if (transient->slow < 1e-30f) {
      transient->slow = 0.0f; /* no denormals in silence */
    }

    transient->lev[i] = lev;
    transient->u[i] = lev <= TS_GATE || transient->slow <= 0.0f
                          ? 1.0f
                          : lev / transient->slow;
  }

  udsp_log2f_n(transient->u, frames);
  int pump = 0;

  for (uint32_t i = 0; i < frames; i++) {
    const float onset =
        lookup(ONSET, (transient->u[i] - TS_ONSET_FROM) * to_unit);
    transient->onset = follow(transient->onset, onset, transient->hold_up,
                              transient->hold_down);
    transient->sustain =
        transient->onset > transient->sustain
            ? transient->onset
            : transient->sustain + (transient->onset - transient->sustain) *
                                       transient->sustain_down;
    transient->swell =
        transient->onset > transient->swell
            ? transient->onset
            : transient->swell +
                  (transient->onset - transient->swell) * transient->pump_down;
    const float a = udsp_smooth_next(&transient->attack);
    const float s = udsp_smooth_next(&transient->sustain_k);
    const float p = udsp_smooth_next(&transient->pump_k);
    float gain = 0.0f;
    float peak = 0.0f;
    float depth = 1.0f;

    if (transient->lev[i] > TS_FLOOR) {
      gain = a * (TS_ATTACK_DB + TS_ATTACK_SPAN * transient->onset) +
             s * TS_SUSTAIN_DB * (1.0f - lookup(SUSTAIN, transient->sustain));
      if (p != 0.0f && transient->swell - transient->onset > 0.0f) {
        depth = transient->swell - transient->onset;
        peak = p;
        pump = 1;
      }
    }

    transient->g[i] = gain;
    transient->pk[i] = peak;
    transient->u[i] = depth;
    transient->out[i] = udsp_smooth_next(&transient->out_k);
  }

  if (pump) {
    udsp_log2f_n(transient->u, frames);
    for (uint32_t i = 0; i < frames; i++) {
      transient->u[i] = TS_PUMP_POW * transient->u[i];
    }

    udsp_exp2f_n(transient->u, frames);
    for (uint32_t i = 0; i < frames; i++) {
      if (transient->pk[i] != 0.0f) {
        transient->g[i] -= transient->pk[i] * TS_PUMP_DB * transient->u[i];
      }
    }
  }

  /* udsp_gain_from_db's */
  for (uint32_t i = 0; i < frames; i++) {
    transient->u[i] = transient->g[i] * (1.0f / UDSP_DB_PER_LOG2);
  }

  udsp_exp2f_n(transient->u, frames);
  if (transient->trace.on) {
    trace(&transient->trace, transient->lev, transient->g, frames);
  }

  for (uint32_t i = 0; i < frames; i++) {
    const float factor =
        (transient->g[i] != 0.0f ? transient->u[i] : 1.0f) * transient->out[i];
    io[2 * i] = io[2 * i] * factor;
    io[2 * i + 1] = io[2 * i + 1] * factor;
  }

  if (transient->clip) {
    for (uint32_t i = 0; i < 2 * frames; i++) {
      io[i] = khs_clip(io[i]);
    }
  }
}

static void ts_render(void *state, float *io, uint32_t frames) {
  TS *transient = state;
  memcpy(transient->dry, io, 2 * frames * sizeof(float));

  for (uint32_t k = 0; k < frames; k += TS_CHUNK) {
    ts_chunk(transient, io + 2 * k,
             frames - k < TS_CHUNK ? frames - k : TS_CHUNK);
  }

  for (uint32_t i = 0; i < frames; i++) {
    const float mix = udsp_smooth_next(&transient->mix);
    io[2 * i] = transient->dry[2 * i] * (1.0f - mix) + io[2 * i] * mix;
    io[2 * i + 1] =
        transient->dry[2 * i + 1] * (1.0f - mix) + io[2 * i + 1] * mix;
  }
}

static const DAW_SPLIT SPLIT = {ts_set, NULL, ts_render, NULL};

static void ts_process(void *state, const DAW_PROCESS *proc) {
  TS *transient = state;
  transient->live = 1;
  const uint32_t want =
      atomic_load_explicit(&transient->trace.watch, memory_order_relaxed);

  transient->trace.on = want > 0;
  if (want) {
    atomic_store_explicit(&transient->trace.watch,
                          want > proc->frames ? want - proc->frames : 0,
                          memory_order_relaxed);
  }

  daw_process_split(state, proc, &SPLIT);
}

DAW_TS_TRACE_RING *daw_transient_trace(const void *state) {
  return &((TS *)(uintptr_t)state)->trace; /* (the UI side writes its watch) */
}

void daw_transient_watch(DAW_TS_TRACE_RING *trace, uint32_t frames) {
  atomic_store_explicit(&trace->watch, frames, memory_order_relaxed);
}

uint32_t daw_transient_trace_read(const DAW_TS_TRACE_RING *trace, float *level,
                                  float *gain_db, uint32_t count) {
  count = count > DAW_TS_TRACE ? DAW_TS_TRACE : count;
  const uint32_t w = atomic_load_explicit((_Atomic uint32_t *)&trace->written,
                                          memory_order_acquire);

  for (uint32_t k = 0; k < count; k++) {
    if (w < count - k) {
      level[k] = 0.0f;
      gain_db[k] = 0.0f;
      continue;
    }

    const uint32_t at = (w - (count - k)) % DAW_TS_TRACE;
    level[k] = float_of(atomic_load_explicit(
        (_Atomic uint32_t *)&trace->level[at], memory_order_relaxed));
    gain_db[k] = float_of(atomic_load_explicit(
        (_Atomic uint32_t *)&trace->gain[at], memory_order_relaxed));
  }

  return w;
}

int daw_transient_response(const float *params, uint32_t rate, int count,
                           float span_ms, float *hit_db, float *shaped_db) {
  TS *transient = calloc(1, sizeof *transient);
  if (!transient || count < 1) {
    free(transient);
    return 0;
  }

  const DAW_SETUP setup = {.rate = rate, .max_block = DAW_MAX_BLOCK};
  ts_init(transient, &setup, NULL);

  for (uint32_t i = 0; i < TS_PARAMS; i++) {
    ts_set(transient, i, params[i]);
  }

  transient->clip = 0;
  const uint32_t pre = rate / 100;
  const uint32_t frames = pre + (uint32_t)((double)span_ms * rate / 1000.0) + 1;

  /* a point's frames: from its first, the gain farthest from 0 dB */
  for (int k = 0; k < count; k++) {
    shaped_db[k] = -INFINITY;
    hit_db[k] = -INFINITY;
  }

  float far[1024];
  int had[1024];
  const int part = count > 1024 ? 1024 : count;
  memset(had, 0, sizeof had);
  float io[2 * TS_CHUNK];
  const double period = (frames - pre) / (double)part;

  for (uint32_t f0 = 0; f0 < frames; f0 += TS_CHUNK) {
    const uint32_t chunk = frames - f0 < TS_CHUNK ? frames - f0 : TS_CHUNK;
    for (uint32_t i = 0; i < chunk; i++) {
      const uint32_t frame = f0 + i;
      const float x =
          frame < pre ? 0.0f
                      : 0.5f * (float)udsp_exp2(-(double)(frame - pre) / rate *
                                                60.0 / 6.020599913279624);

      io[2 * i] = io[2 * i + 1] = x;
    }

    ts_chunk(transient, io, chunk);
    for (uint32_t i = 0; i < chunk; i++) {
      const uint32_t frame = f0 + i;
      if (frame < pre) {
        continue;
      }

      int idx = (int)((frame - pre) / period);
      idx = idx >= part ? part - 1 : idx;
      const float a =
          transient->g[i] < 0.0f ? -transient->g[i] : transient->g[i];

      if (!had[idx] || a > (far[idx] < 0.0f ? -far[idx] : far[idx])) {
        far[idx] = transient->g[i];
      }

      if (!had[idx]) {
        hit_db[idx] = -6.0206f - 60.0f * (float)(frame - pre) / (float)rate;
        had[idx] = 1;
      }
    }
  }

  for (int k = 0; k < part; k++) {
    shaped_db[k] = had[k] ? hit_db[k] + far[k] : -INFINITY;
  }

  free(transient);
  return 1;
}

static const uint32_t HANDLES[] = {TS_ATTACK, TS_PUMP, TS_SUSTAIN};
static const DAW_PICTURE PICTURES[] = {
    {G_SHAPE, DAW_PICTURE_TRANSIENT, 0, 2, HANDLES, N(HANDLES), 0, 0}};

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
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};
