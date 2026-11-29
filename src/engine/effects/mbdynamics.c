#include "mbdynamics.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>

#include "base/fft.h"
#include "fx/conv.h"
#include "fx/dyn.h"
#include "fx/gain.h"
#include "fx/xover.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* the partitions' block; the crossover's design grid */
#define MB_BLOCK 128
#define MB_GRID 8192
#define LOWS (MB_LP_BANDS - 1)

/* Ozone's knobs to the smoother's time constants (measured) */
#define ATTACK_TAU 0.5596f
#define RELEASE_TAU 0.8119f
#define POST_TAU 0.0681f
#define HOLD_TAU 0.0326f /* of the release: the peak held over troughs */
/* the limiter stage's own smoother, then a tail of the band's release */
#define LIM_ATTACK_TAU 0.59f
#define LIM_RELEASE_TAU 0.44f
#define LIM_TAIL_TAU 0.139f
/* the peak over the last 3.3 to 6.6 ms (Ozone's ~5 ms window) */
#define WINDOW_MS 3.3f
/* its RMS reads a sine as its peak: 3 dB over the mean square's level */
#define RMS_UP 3.0103f

#define A DAW_PARAM_AUTOMATE
#define R DAW_PARAM_REBUILD
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE

enum { G_BANDS, G_B1, G_B2, G_B3, G_B4, G_OUT };
static const char *const GROUPS[] = {"Bands", "1", "2", "3", "4", "Out"};
static const char *const COUNTS[] = {"1", "2", "3", "4"};
static const char *const DETECTORS[] = {"peak", "rms"};

/* band b's thirteen (shown as n = b + 1); ids 5 + 13 b + k */
#define BAND(b, n)                                                             \
  {5 + 13 * (b),                                                               \
   "band" #n " threshold",                                                     \
   "dB",                                                                       \
   -60,                                                                        \
   0,                                                                          \
   0,                                                                          \
   LIN,                                                                        \
   NULL,                                                                       \
   A,                                                                          \
   G_B1 + (b),                                                                 \
   "thresh"},                                                                  \
      {6 + 13 * (b),                                                           \
       "band" #n " ratio",                                                     \
       "",                                                                     \
       1,                                                                      \
       100,                                                                    \
       2,                                                                      \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "ratio"},                                                               \
      {7 + 13 * (b),                                                           \
       "band" #n " knee",                                                      \
       "dB",                                                                   \
       0,                                                                      \
       30,                                                                     \
       0,                                                                      \
       LIN,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "knee"},                                                                \
      {8 + 13 * (b),                                                           \
       "band" #n " attack",                                                    \
       "ms",                                                                   \
       0.1f,                                                                   \
       1000,                                                                   \
       20,                                                                     \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "attack"},                                                              \
      {9 + 13 * (b),                                                           \
       "band" #n " release",                                                   \
       "ms",                                                                   \
       1,                                                                      \
       5000,                                                                   \
       100,                                                                    \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "release"},                                                             \
      {10 + 13 * (b),                                                          \
       "band" #n " lim on",                                                    \
       "",                                                                     \
       0,                                                                      \
       1,                                                                      \
       0,                                                                      \
       TOGGLE,                                                                 \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "lim"},                                                                 \
      {11 + 13 * (b),                                                          \
       "band" #n " lim threshold",                                             \
       "dB",                                                                   \
       -60,                                                                    \
       0,                                                                      \
       0,                                                                      \
       LIN,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "lim thr"},                                                             \
      {12 + 13 * (b),                                                          \
       "band" #n " lim ratio",                                                 \
       "",                                                                     \
       1,                                                                      \
       30,                                                                     \
       10,                                                                     \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "lim rat"},                                                             \
      {13 + 13 * (b),                                                          \
       "band" #n " lim knee",                                                  \
       "dB",                                                                   \
       0,                                                                      \
       30,                                                                     \
       0,                                                                      \
       LIN,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "lim kn"},                                                              \
      {14 + 13 * (b),                                                          \
       "band" #n " lim attack",                                                \
       "ms",                                                                   \
       0.1f,                                                                   \
       1000,                                                                   \
       20,                                                                     \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "lim att"},                                                             \
      {15 + 13 * (b),                                                          \
       "band" #n " lim release",                                               \
       "ms",                                                                   \
       1,                                                                      \
       5000,                                                                   \
       100,                                                                    \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "lim rel"},                                                             \
      {16 + 13 * (b),                                                          \
       "band" #n " gain",                                                      \
       "dB",                                                                   \
       -24,                                                                    \
       24,                                                                     \
       0,                                                                      \
       LIN,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "gain"},                                                                \
      {17 + 13 * (b),                                                          \
       "band" #n " mix",                                                       \
       "%",                                                                    \
       0,                                                                      \
       100,                                                                    \
       100,                                                                    \
       LIN,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (b),                                                             \
       "mix"}

static const DAW_PARAM_INFO INFO[MBD_PARAMS] = {
    {1, "bands", "", 1, MB_LP_BANDS, MB_LP_BANDS, LIST, COUNTS, R, G_BANDS,
     NULL},
    {2, "split 1", "Hz", 20, 20000, 120, LOG, NULL, R, G_BANDS, "split1"},
    {3, "split 2", "Hz", 20, 20000, 1000, LOG, NULL, R, G_BANDS, "split2"},
    {4, "split 3", "Hz", 20, 20000, 8000, LOG, NULL, R, G_BANDS, "split3"},
    BAND(0, 1),
    BAND(1, 2),
    BAND(2, 3),
    BAND(3, 4),
    {57, "detector", "", 0, 1, 0, LIST, DETECTORS, A, G_OUT, "detect"},
    {58, "mix", "%", 0, 100, 100, LIN, NULL, A, G_OUT, NULL},
    {59, "output", "dB", -24, 24, 0, LIN, NULL, A, G_OUT, NULL},
};

typedef struct {
  uint32_t rate, pos; /* pos: frames into the block */
  int live, nb;
  uint32_t c;   /* a low pass's half: the latency */
  size_t parts; /* each kernel's partitions */
  float p[MBD_PARAMS];
  UDSP_COMP comp[MB_LP_BANDS];
  UDSP_SMOOTH gain[MB_LP_BANDS], bmix[MB_LP_BANDS], mix, out;
  UDSP_CONV_IN in[2]; /* left's and right's */
  uint32_t hmask, hpos;
  float x[2 * MB_BLOCK];    /* the block coming in */
  float out_[2 * MB_BLOCK]; /* the block heard next */
  float band[MB_LP_BANDS][2 * MB_BLOCK], g[MB_LP_BANDS][MB_BLOCK];
  /* the readings: over the blocks made since the last published, then
   * published (a process() making none publishes nothing) */
  float peak[MB_LP_BANDS], last[MB_LP_BANDS];
  int made;
  _Atomic uint32_t shown[2 * MB_LP_BANDS], blocks;
  /* carved from mem (layout): each channel's history, the transforms'
   * tables, the kernels' spectra, the inputs' lines and frames, an
   * accumulator, scratch, each channel's low passes' outputs, and the
   * design's scratch */
  float *hist[2], *table, *spectra, *lines, *frames, *acc, *scratch;
  float *lo[2][LOWS];
  float *gtable, *gscratch, *lp, *kern;
  float mem[];
} MB;

static uint32_t pow2(uint32_t n) {
  uint32_t p = 1;
  while (p < n) {
    p <<= 1;
  }
  return p;
}

static void geometry(uint32_t rate, uint32_t *c, size_t *parts) {
  *c = (uint32_t)(rate * MBD_CENTRE_MS / 1000.0 + 0.5);
  *c = *c < MB_BLOCK ? MB_BLOCK : *c;
  *parts = udsp_conv_parts(2 * (size_t)*c + 1 - MB_BLOCK, MB_BLOCK);
}

static size_t layout(MB *m, uint32_t rate) {
  uint32_t c;
  size_t parts;
  geometry(rate, &c, &parts);
  const uint32_t hist = pow2(c + MB_BLOCK);
  const size_t spec = UDSP_CONV_SPECTRUM(MB_BLOCK);
  size_t used = 0;
#define TAKE(ptr, n)                                                           \
  do {                                                                         \
    if (m) {                                                                   \
      (ptr) = m->mem + used;                                                   \
    }                                                                          \
    used += (n);                                                               \
  } while (0)
  TAKE(m->hist[0], hist);
  TAKE(m->hist[1], hist);
  TAKE(m->table, UDSP_FFT_TABLE_FLOATS(2 * MB_BLOCK));
  TAKE(m->spectra, LOWS * parts * spec);
  TAKE(m->lines, 2 * parts * spec);
  TAKE(m->frames, 2 * 2 * MB_BLOCK);
  TAKE(m->acc, spec);
  TAKE(m->scratch, 2 * MB_BLOCK);
  for (int ch = 0; ch < 2; ch++) {
    for (int k = 0; k < LOWS; k++) {
      TAKE(m->lo[ch][k], MB_BLOCK);
    }
  }
  TAKE(m->gtable, UDSP_FFT_TABLE_FLOATS(MB_GRID));
  TAKE(m->gscratch, 2 * MB_GRID + 2);
  TAKE(m->lp, 2 * c + 1);
  TAKE(m->kern, 2 * c + 1);
#undef TAKE
  if (m) {
    m->c = c;
    m->parts = parts;
    m->hmask = hist - 1;
  }
  return used;
}

static size_t mb_size(const DAW_SETUP *s) {
  return sizeof(MB) + layout(NULL, s->rate) * sizeof(float);
}

/* band b's compressor from its knobs */
static void tune(MB *m, int b) {
  const float *p = m->p + MBD_BAND(b);
  const int rms = m->p[MBD_DETECTOR] >= 0.5f;
  const float up = rms ? RMS_UP : 0.0f, att = p[MBD_ATTACK];
  UDSP_COMP *c = &m->comp[b];
  udsp_comp_set(c, p[MBD_THRESHOLD] - up, p[MBD_RATIO], p[MBD_KNEE],
                ATTACK_TAU * att, RELEASE_TAU * p[MBD_RELEASE], rms, m->rate);
  if (p[MBD_LIM_ON] >= 0.5f) {
    udsp_comp_set_second(c, p[MBD_LIM_THRESHOLD] - up, p[MBD_LIM_RATIO],
                         p[MBD_LIM_KNEE], LIM_ATTACK_TAU * p[MBD_LIM_ATTACK],
                         LIM_RELEASE_TAU * p[MBD_LIM_RELEASE],
                         LIM_TAIL_TAU * p[MBD_RELEASE], m->rate);
  }
  udsp_comp_set_smooth(c, POST_TAU * att, m->rate);
  udsp_comp_set_hold(c, HOLD_TAU * p[MBD_RELEASE], m->rate);
  udsp_comp_set_window(c, WINDOW_MS, m->rate);
}

static void mb_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  MB *m = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  m->rate = s->rate;
  m->nb = s->params ? (int)s->params[MBD_N_BANDS] : MB_LP_BANDS;
  layout(m, s->rate);
  udsp_fft_table(m->table, 2 * MB_BLOCK);
  for (int k = 0; k < 2; k++) {
    udsp_conv_in_init(&m->in[k], MB_BLOCK, m->parts,
                      m->lines +
                          (size_t)k * m->parts * UDSP_CONV_SPECTRUM(MB_BLOCK),
                      m->frames + 2 * k * MB_BLOCK);
  }
  for (uint32_t i = 0; i < MBD_PARAMS; i++) {
    m->p[i] = INFO[i].def;
  }
  for (int b = 0; b < MB_LP_BANDS; b++) {
    udsp_comp_reset(&m->comp[b]);
    tune(m, b);
    udsp_smooth_init(&m->gain[b], 1.0f, f);
    udsp_smooth_init(&m->bmix[b], 1.0f, f);
    m->last[b] = 1.0f;
    daw_fx_publish(&m->shown[MB_LP_BANDS + b], 1.0f);
  }
  udsp_smooth_init(&m->mix, 1.0f, f);
  udsp_smooth_init(&m->out, 1.0f, f);
}

static void mb_set(void *st, uint32_t i, float x) {
  MB *m = st;
  m->p[i] = x;
  if (i == MBD_DETECTOR) {
    for (int b = 0; b < MB_LP_BANDS; b++) {
      tune(m, b);
    }
  } else if (i == MBD_MIX) {
    daw_fx_glide(&m->mix, x * 0.01f, m->live);
  } else if (i == MBD_OUTPUT) {
    daw_fx_glide(&m->out, daw_fx_db(x), m->live);
  } else if (i >= MBD_BAND0 && i < MBD_DETECTOR) {
    const int b = (int)(i - MBD_BAND0) / MBD_PER_BAND;
    const int k = (int)(i - MBD_BAND0) % MBD_PER_BAND;
    if (k == MBD_GAIN) {
      daw_fx_glide(&m->gain[b], daw_fx_db(x), m->live);
    } else if (k == MBD_BAND_MIX) {
      daw_fx_glide(&m->bmix[b], x * 0.01f, m->live);
    } else {
      tune(m, b);
    }
  }
}

/* the low passes from the splits, each centred on the latency */
static void mb_prepare(void *st) {
  MB *m = st;
  const uint32_t c = m->c, len = 2 * c + 1;
  const size_t spec = UDSP_CONV_SPECTRUM(MB_BLOCK);
  udsp_fft_table(m->gtable, MB_GRID);
  float lo = 20.0f;
  for (int k = 0; k < m->nb - 1; k++) {
    float hz = m->p[MBD_SPLIT + k];
    hz = hz < lo ? lo : (hz > 20000.0f ? 20000.0f : hz);
    lo = hz;
    udsp_xover_fir(m->lp, len, hz, m->rate, MB_GRID, m->gtable, m->gscratch);
    memcpy(m->kern, m->lp, len * sizeof(float));
    /* its first block dropped: its output comes a block early, the
     * convolution's block late */
    udsp_conv_ir(m->kern + MB_BLOCK, len - MB_BLOCK, 1, MB_BLOCK,
                 m->spectra + (size_t)k * m->parts * spec, m->table,
                 m->scratch);
  }
}

static void filter(MB *m, const UDSP_CONV_IN *in, int k, float *out) {
  const size_t spec = UDSP_CONV_SPECTRUM(MB_BLOCK);
  memset(m->acc, 0, spec * sizeof(float));
  udsp_conv_mac(in, m->spectra + (size_t)k * m->parts * spec, m->parts, m->acc);
  udsp_conv_out(m->acc, MB_BLOCK, out, 1, m->table, m->scratch);
}

/* every gain the block's mix reads at its value */
static int settled(const MB *m) {
  for (int b = 0; b < m->nb; b++) {
    if (!udsp_smooth_settled(&m->gain[b]) ||
        !udsp_smooth_settled(&m->bmix[b])) {
      return 0;
    }
  }
  return udsp_smooth_settled(&m->mix) && udsp_smooth_settled(&m->out);
}

/* the readings of the block's bands: their peaks, the gain at its end */
static void measure(MB *m) {
  for (int b = 0; b < m->nb; b++) {
    const float *x = m->band[b];
    float peak = m->peak[b];
    for (uint32_t i = 0; i < 2 * MB_BLOCK; i++) {
      const float a = fabsf(x[i]);
      peak = a > peak ? a : peak;
    }
    m->peak[b] = peak;
    m->last[b] = 1.0f + m->bmix[b].value * (m->g[b][MB_BLOCK - 1] - 1.0f);
  }
  m->made = 1;
}

/* the block in (m->x) made into the block heard next */
static void block(MB *m) {
  const int nb = m->nb;
  float ch[MB_BLOCK];
  for (int c = 0; c < 2; c++) {
    for (uint32_t i = 0; i < MB_BLOCK; i++) {
      ch[i] = m->x[2 * i + c];
      m->hist[c][(m->hpos + i) & m->hmask] = ch[i];
    }
    udsp_conv_in_push(&m->in[c], ch, 1, m->table);
    for (int k = 0; k < nb - 1; k++) {
      filter(m, &m->in[c], k, m->lo[c][k]);
    }
  }
  /* the bands (a block early: against the inputs a latency back from
   * the next block): the first low pass, each minus the one below, the
   * input minus the last */
  for (uint32_t i = 0; i < MB_BLOCK; i++) {
    const uint32_t h = (m->hpos + i + MB_BLOCK - m->c) & m->hmask;
    for (int c = 0; c < 2; c++) {
      float below = 0.0f;
      for (int b = 0; b < nb; b++) {
        const float hi = b < nb - 1 ? m->lo[c][b][i] : m->hist[c][h];
        m->band[b][2 * i + c] = hi - below;
        below = hi;
      }
    }
  }
  for (int b = 0; b < nb; b++) {
    udsp_comp_gain(&m->comp[b], m->band[b], m->g[b], MB_BLOCK);
  }
  measure(m);
  if (settled(m)) {
    /* the held values: the same sums, band by band, a band's frames as
     * vectors */
    float wet[2 * MB_BLOCK] = {0};
    for (int b = 0; b < nb; b++) {
      const float gb = m->gain[b].value, mx = m->bmix[b].value;
      const float *g = m->g[b], *x = m->band[b];
      for (uint32_t i = 0; i < MB_BLOCK; i++) {
        const float k = gb * (1.0f + mx * (g[i] - 1.0f));
        wet[2 * i] += k * x[2 * i];
        wet[2 * i + 1] += k * x[2 * i + 1];
      }
    }
    const float mix = m->mix.value, o = m->out.value;
    for (uint32_t i = 0; i < MB_BLOCK; i++) {
      const uint32_t h = (m->hpos + i + MB_BLOCK - m->c) & m->hmask;
      for (int c = 0; c < 2; c++) {
        const float dry = m->hist[c][h];
        m->out_[2 * i + c] = (dry + mix * (wet[2 * i + c] - dry)) * o;
      }
    }
    m->hpos = (m->hpos + MB_BLOCK) & m->hmask;
    return;
  }
  for (uint32_t i = 0; i < MB_BLOCK; i++) {
    const uint32_t h = (m->hpos + i + MB_BLOCK - m->c) & m->hmask;
    float wet[2] = {0.0f, 0.0f};
    for (int b = 0; b < nb; b++) {
      const float gb = udsp_smooth_next(&m->gain[b]),
                  mx = udsp_smooth_next(&m->bmix[b]);
      const float k = gb * (1.0f + mx * (m->g[b][i] - 1.0f));
      wet[0] += k * m->band[b][2 * i];
      wet[1] += k * m->band[b][2 * i + 1];
    }
    const float mix = udsp_smooth_next(&m->mix), o = udsp_smooth_next(&m->out);
    for (int c = 0; c < 2; c++) {
      const float dry = m->hist[c][h];
      m->out_[2 * i + c] = (dry + mix * (wet[c] - dry)) * o;
    }
  }
  m->hpos = (m->hpos + MB_BLOCK) & m->hmask;
}

static void mb_render(void *st, float *io, uint32_t frames) {
  MB *m = st;
  for (uint32_t i = 0; i < frames; i++) {
    m->x[2 * m->pos] = io[2 * i];
    m->x[2 * m->pos + 1] = io[2 * i + 1];
    io[2 * i] = m->out_[2 * m->pos];
    io[2 * i + 1] = m->out_[2 * m->pos + 1];
    if (++m->pos == MB_BLOCK) {
      block(m);
      m->pos = 0;
    }
  }
}

static const DAW_SPLIT SPLIT = {mb_set, NULL, mb_render, NULL};

static void mb_process(void *st, const DAW_PROCESS *p) {
  MB *m = st;
  m->live = 1;
  daw_process_split(st, p, &SPLIT);
  if (!m->made) {
    return;
  }
  for (int b = 0; b < MB_LP_BANDS; b++) {
    daw_fx_publish(&m->shown[b], m->peak[b]);
    daw_fx_publish(&m->shown[MB_LP_BANDS + b], m->last[b]);
    m->peak[b] = 0.0f;
  }
  m->made = 0;
  atomic_fetch_add_explicit(&m->blocks, 1, memory_order_relaxed);
}

void daw_mbdynamics_read(const void *state, DAW_MBD_READING *out) {
  const MB *m = state;
  for (int b = 0; b < MB_LP_BANDS; b++) {
    out->level[b] = daw_fx_reading(&m->shown[b]);
    out->gain[b] = daw_fx_reading(&m->shown[MB_LP_BANDS + b]);
  }
  out->blocks = atomic_load_explicit((_Atomic uint32_t *)&m->blocks,
                                     memory_order_relaxed);
}

static void mb_idle(void *st, uint32_t frames) {
  MB *m = st;
  m->pos = (uint32_t)((m->pos + frames) % MB_BLOCK);
}

static uint32_t mb_latency(const void *st) { return ((const MB *)st)->c; }

/* the kernels' length, a block's wait, the slowest release's settling */
static uint32_t mb_tail(const void *st) {
  const MB *m = st;
  return 2 * m->c + 2 * MB_BLOCK + m->rate * 5;
}

/* the band display (src/ui/bands.h): the splits, then each band's
 * threshold and its limiter's, the high band's first (drawn on top) */
#define THRESHOLDS(b)                                                          \
  MBD_BAND(b) + MBD_THRESHOLD, MBD_BAND(b) + MBD_LIM_THRESHOLD
static const uint32_t HANDLES[] = {MBD_SPLIT,     MBD_SPLIT + 1, MBD_SPLIT + 2,
                                   THRESHOLDS(3), THRESHOLDS(2), THRESHOLDS(1),
                                   THRESHOLDS(0)};
static const DAW_PICTURE PICTURES[] = {
    {G_BANDS, DAW_PICTURE_BANDS, 0, 3, HANDLES, N(HANDLES), G_B1, MB_LP_BANDS}};

/* its bands past its count: not on its panel */
static uint32_t mb_unused(const float *p) {
  uint32_t f = 0;
  for (int b = (int)p[MBD_N_BANDS]; b < MB_LP_BANDS; b++) {
    f |= 1u << (G_B1 + b);
  }
  return f;
}

const DAW_DEVICE_TYPE daw_mbdynamics_type = {
    .id = "daw.mbdynamics",
    .name = "Multiband Compressor LP",
    .role = DAW_ROLE_EFFECT,
    .n_params = MBD_PARAMS,
    .params = INFO,
    .size = mb_size,
    .init = mb_init,
    .set_param = mb_set,
    .process = mb_process,
    .latency = mb_latency,
    .tail = mb_tail,
    .idle = mb_idle,
    .prepare = mb_prepare,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
    .unused = mb_unused,
};
