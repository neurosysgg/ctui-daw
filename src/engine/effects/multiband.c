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
#define BAND(b, g)                                                             \
  {                                                                            \
      100 + 20 * (b), "in " #g, "dB",        -24, 24, 0, LIN,                  \
      NULL,           A,        G_LOW + (b), "in"},                            \
      {101 + 20 * (b), "above " #g, "dB",        -60,    0, 0, LIN,            \
       NULL,           A,           G_LOW + (b), "above"},                     \
      {102 + 20 * (b),                                                         \
       "above ratio " #g,                                                      \
       "",                                                                     \
       1,                                                                      \
       100,                                                                    \
       1,                                                                      \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_LOW + (b),                                                            \
       "down"},                                                                \
      {103 + 20 * (b), "below " #g, "dB",        -80,    0, -80, LIN,          \
       NULL,           A,           G_LOW + (b), "below"},                     \
      {104 + 20 * (b),                                                         \
       "below ratio " #g,                                                      \
       "",                                                                     \
       1,                                                                      \
       100,                                                                    \
       1,                                                                      \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_LOW + (b),                                                            \
       "up"},                                                                  \
      {105 + 20 * (b), "attack " #g, "ms", 0.1f, 300, 10, LOG, NULL, A,        \
       G_LOW + (b),    "attack"},                                              \
      {106 + 20 * (b), "release " #g, "ms", 1, 3000, 100, LOG, NULL, A,        \
       G_LOW + (b),    "release"},                                             \
      {107 + 20 * (b), "out " #g, "dB",        -24,  24, 0, LIN,               \
       NULL,           A,         G_LOW + (b), "out"}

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

static uint32_t bits_of(float v) {
  uint32_t u;
  memcpy(&u, &v, sizeof u);
  return u;
}

static float float_of(uint32_t u) {
  float v;
  memcpy(&v, &u, sizeof v);
  return v;
}

static size_t mb_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(MB);
}

static void mb_split(MB *m) {
  /* (crossed: the high one held at the low one) */
  const float lo = 1000.0f * udsp_exp2f(m->split[0].value),
              hi = 1000.0f * udsp_exp2f(m->split[1].value);
  const float hz[2] = {lo, hi > lo ? hi : lo};
  udsp_xover_set(&m->x, MB_BANDS, hz, m->rate);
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

static void mb_band(MB *m, int b) {
  const float *q = &m->p[daw_mb_param(b, 0)];
  const float amount = m->p[MB_AMOUNT] * 0.01f, t = m->p[MB_TIME] * 0.01f;
  /* the top of a ratio's knob is infinity */
  const float ra = q[MB_ABOVE_RATIO] >= 100.0f ? 1e9f : q[MB_ABOVE_RATIO];
  const float rb = q[MB_BELOW_RATIO] >= 100.0f ? 1e9f : q[MB_BELOW_RATIO];
  const float floor =
      m->p[MB_FLOOR] <= MB_FLOOR_NONE ? -INFINITY : m->p[MB_FLOOR];
  udsp_udcomp_set_slopes(&m->c[b], q[MB_ABOVE], slope(above_ratio(ra, amount)),
                         q[MB_BELOW], slope(below_ratio(rb, amount)), 0.0f,
                         m->p[MB_UP_MAX], floor, q[MB_ATTACK] * t,
                         q[MB_RELEASE] * t, m->p[MB_DETECTOR] >= 0.5f, m->rate);
}

static void mb_set(void *st, uint32_t i, float v) {
  MB *m = st;
  m->p[i] = v;
  if (i == MB_LOW_SPLIT || i == MB_HIGH_SPLIT) {
    daw_fx_glide(&m->split[i - MB_LOW_SPLIT], udsp_log2f(v * 0.001f), m->live);
    if (!m->live) {
      mb_split(m);
    }
    return;
  }
  if (i == MB_OUTPUT) {
    daw_fx_glide(&m->output, daw_fx_db(v), m->live);
    return;
  }
  if (i < MB_BAND0 || i >= MB_UP_MAX) { /* every band's */
    for (int b = 0; b < MB_BANDS; b++) {
      mb_band(m, b);
    }
    return;
  }
  const int b = (int)(i - MB_BAND0) / MB_BAND_N;
  const int k = (int)(i - MB_BAND0) % MB_BAND_N;
  if (k == MB_IN) {
    daw_fx_glide(&m->in[b], daw_fx_db(v), m->live);
  } else if (k == MB_OUT) {
    daw_fx_glide(&m->out[b], daw_fx_db(v), m->live);
  } else {
    mb_band(m, b);
  }
}

static void mb_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  MB *m = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  m->rate = s->rate;
  udsp_xover_reset(&m->x);
  for (int k = 0; k < 2; k++) {
    udsp_smooth_init(&m->split[k], 0.0f, f);
  }
  for (int b = 0; b < MB_BANDS; b++) {
    udsp_udcomp_reset(&m->c[b]);
    udsp_smooth_init(&m->in[b], 1.0f, f);
    udsp_smooth_init(&m->out[b], 1.0f, f);
    m->last[b] = 1.0f;
    atomic_store_explicit(&m->shown[MB_BANDS + b], bits_of(1.0f),
                          memory_order_relaxed);
  }
  udsp_smooth_init(&m->output, 1.0f, f);
}

static void mb_render(void *st, float *io, uint32_t frames) {
  MB *m = st;
  while (frames) {
    if (m->pos == 0 && !(udsp_smooth_settled(&m->split[0]) &&
                         udsp_smooth_settled(&m->split[1]))) {
      udsp_smooth_skip(&m->split[0], DAW_FX_STEP);
      udsp_smooth_skip(&m->split[1], DAW_FX_STEP);
      mb_split(m);
    }
    /* the splits settled, the rest at once: the same bits */
    const int settled =
        udsp_smooth_settled(&m->split[0]) && udsp_smooth_settled(&m->split[1]);
    const uint32_t k = settled ? frames : daw_fx_chunk(m->pos, frames);
    float *out[MB_BANDS] = {m->band[0], m->band[1], m->band[2]};
    udsp_xover_split(&m->x, io, out, k);
    memset(io, 0, 2 * k * sizeof(float));
    for (int b = 0; b < MB_BANDS; b++) {
      float *x = m->band[b], peak = m->peak[b];
      for (uint32_t i = 0; i < k; i++) {
        const float g = udsp_smooth_next(&m->in[b]);
        x[2 * i] *= g;
        x[2 * i + 1] *= g;
        const float l = fabsf(x[2 * i]), r = fabsf(x[2 * i + 1]);
        peak = l > peak ? l : peak;
        peak = r > peak ? r : peak;
      }
      m->peak[b] = peak;
    }
    /* the bands' compressors side by side: their chains overlap */
    UDSP_UDCOMP *c[MB_BANDS] = {&m->c[0], &m->c[1], &m->c[2]};
    const float *key[MB_BANDS] = {m->band[0], m->band[1], m->band[2]};
    float *gain[MB_BANDS] = {m->gain[0], m->gain[1], m->gain[2]};
    udsp_udcomp_gains(c, key, gain, MB_BANDS, k);
    for (int b = 0; b < MB_BANDS; b++) {
      m->last[b] = k ? m->gain[b][k - 1] : m->last[b];
    }
    for (int b = 0; b < MB_BANDS; b++) {
      const float *x = m->band[b];
      for (uint32_t i = 0; i < k; i++) {
        const float g = m->gain[b][i] * udsp_smooth_next(&m->out[b]);
        io[2 * i] += x[2 * i] * g;
        io[2 * i + 1] += x[2 * i + 1] * g;
      }
    }
    for (uint32_t i = 0; i < k; i++) {
      const float g = udsp_smooth_next(&m->output);
      io[2 * i] *= g;
      io[2 * i + 1] *= g;
    }
    io += 2 * k;
    frames -= k;
    m->pos = (m->pos + k) % DAW_FX_STEP;
  }
}

static const DAW_SPLIT SPLIT = {mb_set, NULL, mb_render};

static void mb_process(void *st, const DAW_PROCESS *p) {
  MB *m = st;
  m->live = 1;
  daw_process_split(st, p, &SPLIT);
  for (int b = 0; b < MB_BANDS; b++) {
    atomic_store_explicit(&m->shown[b], bits_of(m->peak[b]),
                          memory_order_relaxed);
    atomic_store_explicit(&m->shown[MB_BANDS + b], bits_of(m->last[b]),
                          memory_order_relaxed);
    m->peak[b] = 0.0f;
  }
  atomic_fetch_add_explicit(&m->blocks, 1, memory_order_relaxed);
}

void daw_multiband_read(const void *state, DAW_MB_READING *out) {
  const MB *m = state;
  for (int b = 0; b < MB_BANDS; b++) {
    out->level[b] =
        float_of(atomic_load_explicit(&m->shown[b], memory_order_relaxed));
    out->gain[b] = float_of(
        atomic_load_explicit(&m->shown[MB_BANDS + b], memory_order_relaxed));
  }
  out->blocks = atomic_load_explicit(&m->blocks, memory_order_relaxed);
}

static void mb_idle(void *st, uint32_t frames) {
  MB *m = st;
  m->pos = (uint32_t)((m->pos + frames) % DAW_FX_STEP);
}

/* the band display (src/ui/bands.h): the splits, then each band's above
 * and below thresholds, the high band's first (drawn on top) */
#define ABOVE_BELOW(b)                                                         \
  MB_BAND0 + (b) * MB_BAND_N + MB_ABOVE, MB_BAND0 + (b) * MB_BAND_N + MB_BELOW
static const uint32_t HANDLES[] = {MB_LOW_SPLIT, MB_HIGH_SPLIT, ABOVE_BELOW(2),
                                   ABOVE_BELOW(1), ABOVE_BELOW(0)};
static const DAW_PICTURE PICTURES[] = {
    {G_GLOBAL, DAW_PICTURE_BANDS, 0, 3, HANDLES, N(HANDLES)}};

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
