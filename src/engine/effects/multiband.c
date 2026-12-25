#include "multiband.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>

#include "fx/dyn.h"
#include "fx/xover.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST

/* (the lift's two appended, after the bands) */
enum { G_GLOBAL, G_LOW, G_MID, G_HIGH, G_LIFT };
static const char *const GROUPS[] = {"Global", "Low", "Mid", "High", "Lift"};
static const char *const DETECTORS[] = {"peak", "rms"};

/* a band's eight, its ids from 100 + 20 a band */
#define BAND(index, name)                                                      \
  {100 + 20 * (index), "in " #name, "dB", -24, 24, 0, LIN, NULL, A,            \
   G_LOW + (index),    "in"},                                                  \
      {101 + 20 * (index), "above " #name, "dB", -60, 0, 0, LIN, NULL, A,      \
       G_LOW + (index),    "above"},                                           \
      {102 + 20 * (index),                                                     \
       "above ratio " #name,                                                   \
       "",                                                                     \
       1,                                                                      \
       100,                                                                    \
       1,                                                                      \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_LOW + (index),                                                        \
       "down"},                                                                \
      {103 + 20 * (index), "below " #name, "dB", -80, 0, -80, LIN, NULL, A,    \
       G_LOW + (index),    "below"},                                           \
      {104 + 20 * (index),                                                     \
       "below ratio " #name,                                                   \
       "",                                                                     \
       1,                                                                      \
       100,                                                                    \
       1,                                                                      \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_LOW + (index),                                                        \
       "up"},                                                                  \
      {105 + 20 * (index), "attack " #name, "ms", 0.1f, 300, 10, LOG, NULL, A, \
       G_LOW + (index),    "attack"},                                          \
      {106 + 20 * (index), "release " #name, "ms", 1, 3000, 100, LOG, NULL, A, \
       G_LOW + (index),    "release"},                                         \
      {107 + 20 * (index), "out " #name, "dB", -24, 24, 0, LIN, NULL, A,       \
       G_LOW + (index),    "out"}

static const DAW_PARAM_INFO INFO[MB_PARAMS] = {
    {1, "amount", "%", 0, 100, 100, LIN, NULL, A, G_GLOBAL, NULL},
    {2, "time", "%", 10, 1000, 100, LOG, NULL, A, G_GLOBAL, NULL},
    {3, "low split", "Hz", 30, 1000, 120, LOG, NULL, A, G_GLOBAL, "low"},
    {4, "high split", "Hz", 500, 16000, 2500, LOG, NULL, A, G_GLOBAL, "high"},
    {5, "detector", "", 0, 1, 1, LIST, DETECTORS, A, G_GLOBAL, "detect"},
    {6, "output", "dB", -24, 24, 0, LIN, NULL, A, G_GLOBAL, NULL},
    BAND(0, low),
    BAND(1, mid),
    BAND(2, high),
    {7, "up max", "dB", 0, 60, 30, LIN, NULL, A, G_LIFT, "up max"},
    {8, "floor", "dB", MB_FLOOR_NONE, -40, -80, LIN, NULL, A, G_LIFT, NULL},
};

typedef struct {
  uint32_t rate, pos;
  int live;
  float p[MB_PARAMS];
  UDSP_XOVER x;
  UDSP_SMOOTH split[2]; /* octaves over 1 kHz: an even glide */
  UDSP_UDCOMP c[MB_BANDS];
  UDSP_SMOOTH in[MB_BANDS], out[MB_BANDS], output; /* gains */
  float band[MB_BANDS][2 * DAW_MAX_BLOCK], gain[MB_BANDS][DAW_MAX_BLOCK];
  /* the readings: the realtime side's over a block, then published */
  float peak[MB_BANDS], last[MB_BANDS];
  _Atomic uint32_t shown[2 * MB_BANDS], blocks;
} MB;

static size_t mb_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(MB);
}

static void mb_split(MB *mb) {
  /* (crossed: the high one held at the low one) */
  const float lo = 1000.0f * udsp_exp2f(mb->split[0].value);
  const float hi = 1000.0f * udsp_exp2f(mb->split[1].value);
  const float hz[2] = {lo, hi > lo ? hi : lo};

  udsp_xover_set(&mb->x, MB_BANDS, hz, mb->rate);
}

/* a ratio's effect scaled by the amount: above, its slope 1 / r - 1;
 * below, 1 - 1 / r -- each times the amount, back as a ratio */
static float above_ratio(float r, float amount) {
  const float s = amount * (1.0f / r - 1.0f);
  return s <= -0.999999f ? 1e9f : 1.0f / (1.0f + s);
}

static float below_ratio(float r, float amount) {
  const float s = amount * (1.0f - 1.0f / r);
  return s >= 0.999999f ? 1e9f : 1.0f / (1.0f - s);
}

/* a ratio's slope as c-µdsp's udsp_udcomp_set takes it (1e9: 0) */
static float slope(float r) { return r >= 1e9f ? 0.0f : 1.0f / r; }

static void mb_band(MB *mb, int b) {
  const float *q = &mb->p[daw_mb_param(b, 0)];
  const float amount = mb->p[MB_AMOUNT] * 0.01f;
  const float t = mb->p[MB_TIME] * 0.01f;
  /* the top of a ratio's knob is infinity */
  const float ra = q[MB_ABOVE_RATIO] >= 100.0f ? 1e9f : q[MB_ABOVE_RATIO];
  const float rb = q[MB_BELOW_RATIO] >= 100.0f ? 1e9f : q[MB_BELOW_RATIO];
  const float floor =
      mb->p[MB_FLOOR] <= MB_FLOOR_NONE ? -INFINITY : mb->p[MB_FLOOR];

  udsp_udcomp_set_slopes(&mb->c[b], q[MB_ABOVE], slope(above_ratio(ra, amount)),
                         q[MB_BELOW], slope(below_ratio(rb, amount)), 0.0f,
                         mb->p[MB_UP_MAX], floor, q[MB_ATTACK] * t,
                         q[MB_RELEASE] * t, mb->p[MB_DETECTOR] >= 0.5f,
                         mb->rate);
}

static void mb_set(void *state, uint32_t i, float value) {
  MB *mb = state;
  mb->p[i] = value;

  if (i == MB_LOW_SPLIT || i == MB_HIGH_SPLIT) {
    daw_fx_glide(&mb->split[i - MB_LOW_SPLIT], udsp_log2f(value * 0.001f),
                 mb->live);
    if (!mb->live) {
      mb_split(mb);
    }

    return;
  }

  if (i == MB_OUTPUT) {
    daw_fx_glide(&mb->output, daw_fx_db(value), mb->live);
    return;
  }

  if (i < MB_BAND0 || i >= MB_UP_MAX) {
    /* every band's */
    for (int band = 0; band < MB_BANDS; band++) {
      mb_band(mb, band);
    }

    return;
  }

  const int band = (int)(i - MB_BAND0) / MB_BAND_N;
  const int part = (int)(i - MB_BAND0) % MB_BAND_N;

  if (part == MB_IN) {
    daw_fx_glide(&mb->in[band], daw_fx_db(value), mb->live);
  }

  else if (part == MB_OUT) {
    daw_fx_glide(&mb->out[band], daw_fx_db(value), mb->live);
  }

  else {
    mb_band(mb, band);
  }
}

static void mb_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  MB *mb = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  mb->rate = setup->rate;
  udsp_xover_reset(&mb->x);

  for (int k = 0; k < 2; k++) {
    udsp_smooth_init(&mb->split[k], 0.0f, frames);
  }

  for (int b = 0; b < MB_BANDS; b++) {
    udsp_udcomp_reset(&mb->c[b]);
    udsp_smooth_init(&mb->in[b], 1.0f, frames);
    udsp_smooth_init(&mb->out[b], 1.0f, frames);
    mb->last[b] = 1.0f;
    daw_fx_publish(&mb->shown[MB_BANDS + b], 1.0f);
  }

  udsp_smooth_init(&mb->output, 1.0f, frames);
}

static void mb_render(void *state, float *io, uint32_t frames) {
  MB *mb = state;
  while (frames) {
    if (mb->pos == 0 && !(udsp_smooth_settled(&mb->split[0]) &&
                          udsp_smooth_settled(&mb->split[1]))) {
      udsp_smooth_skip(&mb->split[0], DAW_FX_STEP);
      udsp_smooth_skip(&mb->split[1], DAW_FX_STEP);
      mb_split(mb);
    }

    /* the splits settled, the rest at once: the same bits */
    const int settled = udsp_smooth_settled(&mb->split[0]) &&
                        udsp_smooth_settled(&mb->split[1]);
    const uint32_t idx = settled ? frames : daw_fx_chunk(mb->pos, frames);
    float *out[MB_BANDS] = {mb->band[0], mb->band[1], mb->band[2]};

    udsp_xover_split(&mb->x, io, out, idx);
    memset(io, 0, 2 * idx * sizeof(float));

    for (int band = 0; band < MB_BANDS; band++) {
      float *x = mb->band[band];
      float peak = mb->peak[band];

      for (uint32_t i = 0; i < idx; i++) {
        const float gain = udsp_smooth_next(&mb->in[band]);
        x[2 * i] *= gain;
        x[2 * i + 1] *= gain;
        const float l = fabsf(x[2 * i]);
        const float r = fabsf(x[2 * i + 1]);

        peak = l > peak ? l : peak;
        peak = r > peak ? r : peak;
      }

      mb->peak[band] = peak;
    }

    /* the bands' compressors side by side: their chains overlap */
    UDSP_UDCOMP *udcomps[MB_BANDS] = {&mb->c[0], &mb->c[1], &mb->c[2]};
    const float *key[MB_BANDS] = {mb->band[0], mb->band[1], mb->band[2]};
    float *gain[MB_BANDS] = {mb->gain[0], mb->gain[1], mb->gain[2]};

    udsp_udcomp_gains(udcomps, key, gain, MB_BANDS, idx);
    for (int b = 0; b < MB_BANDS; b++) {
      mb->last[b] = idx ? mb->gain[b][idx - 1] : mb->last[b];
    }

    for (int band = 0; band < MB_BANDS; band++) {
      const float *x = mb->band[band];
      for (uint32_t i = 0; i < idx; i++) {
        const float level =
            mb->gain[band][i] * udsp_smooth_next(&mb->out[band]);
        io[2 * i] += x[2 * i] * level;
        io[2 * i + 1] += x[2 * i + 1] * level;
      }
    }

    for (uint32_t i = 0; i < idx; i++) {
      const float level = udsp_smooth_next(&mb->output);
      io[2 * i] *= level;
      io[2 * i + 1] *= level;
    }

    io += 2 * idx;
    frames -= idx;
    mb->pos = (mb->pos + idx) % DAW_FX_STEP;
  }
}

static const DAW_SPLIT SPLIT = {mb_set, NULL, mb_render, NULL};

static void mb_process(void *state, const DAW_PROCESS *proc) {
  MB *mb = state;
  mb->live = 1;
  daw_process_split(state, proc, &SPLIT);

  for (int b = 0; b < MB_BANDS; b++) {
    daw_fx_publish(&mb->shown[b], mb->peak[b]);
    daw_fx_publish(&mb->shown[MB_BANDS + b], mb->last[b]);
    mb->peak[b] = 0.0f;
  }

  atomic_fetch_add_explicit(&mb->blocks, 1, memory_order_relaxed);
}

void daw_multiband_read(const void *state, DAW_MB_READING *out) {
  const MB *mb = state;
  for (int b = 0; b < MB_BANDS; b++) {
    out->level[b] = daw_fx_reading(&mb->shown[b]);
    out->gain[b] = daw_fx_reading(&mb->shown[MB_BANDS + b]);
  }

  out->blocks = atomic_load_explicit(&mb->blocks, memory_order_relaxed);
}

static void mb_idle(void *state, uint32_t frames) {
  MB *mb = state;
  mb->pos = (uint32_t)((mb->pos + frames) % DAW_FX_STEP);
}

/* the band display (src/ui/bands.h): the splits, then each band's above
 * and below thresholds, the high band's first (drawn on top) */
#define ABOVE_BELOW(band)                                                      \
  MB_BAND0 + (band) * MB_BAND_N + MB_ABOVE,                                    \
      MB_BAND0 + (band) * MB_BAND_N + MB_BELOW
static const uint32_t HANDLES[] = {MB_LOW_SPLIT, MB_HIGH_SPLIT, ABOVE_BELOW(2),
                                   ABOVE_BELOW(1), ABOVE_BELOW(0)};
static const DAW_PICTURE PICTURES[] = {
    {G_GLOBAL, DAW_PICTURE_BANDS, 0, 3, HANDLES, N(HANDLES), G_LOW, MB_BANDS}};

const DAW_DEVICE_TYPE daw_multiband_type = {
    .id = "daw.multiband",
    .name = "Multiband Compressor",
    .role = DAW_ROLE_EFFECT,
    .n_params = MB_PARAMS,
    .params = INFO,
    .size = mb_size,
    .init = mb_init,
    .set_param = mb_set,
    .process = mb_process,
    .idle = mb_idle,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};
