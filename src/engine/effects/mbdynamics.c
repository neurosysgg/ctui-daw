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
#define BAND(index, number)                                                    \
  {5 + 13 * (index),                                                           \
   "band" #number " threshold",                                                \
   "dB",                                                                       \
   -60,                                                                        \
   0,                                                                          \
   0,                                                                          \
   LIN,                                                                        \
   NULL,                                                                       \
   A,                                                                          \
   G_B1 + (index),                                                             \
   "thresh"},                                                                  \
      {6 + 13 * (index),                                                       \
       "band" #number " ratio",                                                \
       "",                                                                     \
       1,                                                                      \
       100,                                                                    \
       2,                                                                      \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
       "ratio"},                                                               \
      {7 + 13 * (index),                                                       \
       "band" #number " knee",                                                 \
       "dB",                                                                   \
       0,                                                                      \
       30,                                                                     \
       0,                                                                      \
       LIN,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
       "knee"},                                                                \
      {8 + 13 * (index),                                                       \
       "band" #number " attack",                                               \
       "ms",                                                                   \
       0.1f,                                                                   \
       1000,                                                                   \
       20,                                                                     \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
       "attack"},                                                              \
      {9 + 13 * (index),                                                       \
       "band" #number " release",                                              \
       "ms",                                                                   \
       1,                                                                      \
       5000,                                                                   \
       100,                                                                    \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
       "release"},                                                             \
      {10 + 13 * (index),                                                      \
       "band" #number " lim on",                                               \
       "",                                                                     \
       0,                                                                      \
       1,                                                                      \
       0,                                                                      \
       TOGGLE,                                                                 \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
       "lim"},                                                                 \
      {11 + 13 * (index),                                                      \
       "band" #number " lim threshold",                                        \
       "dB",                                                                   \
       -60,                                                                    \
       0,                                                                      \
       0,                                                                      \
       LIN,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
       "lim thr"},                                                             \
      {12 + 13 * (index),                                                      \
       "band" #number " lim ratio",                                            \
       "",                                                                     \
       1,                                                                      \
       30,                                                                     \
       10,                                                                     \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
       "lim rat"},                                                             \
      {13 + 13 * (index),                                                      \
       "band" #number " lim knee",                                             \
       "dB",                                                                   \
       0,                                                                      \
       30,                                                                     \
       0,                                                                      \
       LIN,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
       "lim kn"},                                                              \
      {14 + 13 * (index),                                                      \
       "band" #number " lim attack",                                           \
       "ms",                                                                   \
       0.1f,                                                                   \
       1000,                                                                   \
       20,                                                                     \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
       "lim att"},                                                             \
      {15 + 13 * (index),                                                      \
       "band" #number " lim release",                                          \
       "ms",                                                                   \
       1,                                                                      \
       5000,                                                                   \
       100,                                                                    \
       LOG,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
       "lim rel"},                                                             \
      {16 + 13 * (index),                                                      \
       "band" #number " gain",                                                 \
       "dB",                                                                   \
       -24,                                                                    \
       24,                                                                     \
       0,                                                                      \
       LIN,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
       "gain"},                                                                \
      {17 + 13 * (index),                                                      \
       "band" #number " mix",                                                  \
       "%",                                                                    \
       0,                                                                      \
       100,                                                                    \
       100,                                                                    \
       LIN,                                                                    \
       NULL,                                                                   \
       A,                                                                      \
       G_B1 + (index),                                                         \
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

static uint32_t pow2(uint32_t count) {
  uint32_t p = 1;
  while (p < count) {
    p <<= 1;
  }

  return p;
}

static void geometry(uint32_t rate, uint32_t *cur, size_t *parts) {
  *cur = (uint32_t)(rate * MBD_CENTRE_MS / 1000.0 + 0.5);
  *cur = *cur < MB_BLOCK ? MB_BLOCK : *cur;
  *parts = udsp_conv_parts(2 * (size_t)*cur + 1 - MB_BLOCK, MB_BLOCK);
}

static size_t layout(MB *mb, uint32_t rate) {
  uint32_t c;
  size_t parts;
  geometry(rate, &c, &parts);

  const uint32_t hist = pow2(c + MB_BLOCK);
  const size_t spec = UDSP_CONV_SPECTRUM(MB_BLOCK);
  size_t used = 0;
#define TAKE(ptr, count)                                                       \
  do {                                                                         \
    if (mb) {                                                                  \
      (ptr) = mb->mem + used;                                                  \
    }                                                                          \
    used += (count);                                                           \
  } while (0)
  TAKE(mb->hist[0], hist);
  TAKE(mb->hist[1], hist);
  TAKE(mb->table, UDSP_FFT_TABLE_FLOATS(2 * MB_BLOCK));
  TAKE(mb->spectra, LOWS * parts * spec);
  TAKE(mb->lines, 2 * parts * spec);
  TAKE(mb->frames, 2 * 2 * MB_BLOCK);
  TAKE(mb->acc, spec);
  TAKE(mb->scratch, 2 * MB_BLOCK);

  for (int ch = 0; ch < 2; ch++) {
    for (int k = 0; k < LOWS; k++) {
      TAKE(mb->lo[ch][k], MB_BLOCK);
    }
  }

  TAKE(mb->gtable, UDSP_FFT_TABLE_FLOATS(MB_GRID));
  TAKE(mb->gscratch, 2 * MB_GRID + 2);
  TAKE(mb->lp, 2 * c + 1);
  TAKE(mb->kern, 2 * c + 1);
#undef TAKE
  if (mb) {
    mb->c = c;
    mb->parts = parts;
    mb->hmask = hist - 1;
  }

  return used;
}

static size_t mb_size(const DAW_SETUP *setup) {
  return sizeof(MB) + layout(NULL, setup->rate) * sizeof(float);
}

/* band b's compressor from its knobs */
static void tune(MB *mb, int b) {
  const float *params = mb->p + MBD_BAND(b);
  const int rms = mb->p[MBD_DETECTOR] >= 0.5f;
  const float up = rms ? RMS_UP : 0.0f;
  const float attack = params[MBD_ATTACK];
  UDSP_COMP *comp = &mb->comp[b];

  udsp_comp_set(comp, params[MBD_THRESHOLD] - up, params[MBD_RATIO],
                params[MBD_KNEE], ATTACK_TAU * attack,
                RELEASE_TAU * params[MBD_RELEASE], rms, mb->rate);
  if (params[MBD_LIM_ON] >= 0.5f) {
    udsp_comp_set_second(comp, params[MBD_LIM_THRESHOLD] - up,
                         params[MBD_LIM_RATIO], params[MBD_LIM_KNEE],
                         LIM_ATTACK_TAU * params[MBD_LIM_ATTACK],
                         LIM_RELEASE_TAU * params[MBD_LIM_RELEASE],
                         LIM_TAIL_TAU * params[MBD_RELEASE], mb->rate);
  }

  udsp_comp_set_smooth(comp, POST_TAU * attack, mb->rate);
  udsp_comp_set_hold(comp, HOLD_TAU * params[MBD_RELEASE], mb->rate);
  udsp_comp_set_window(comp, WINDOW_MS, mb->rate);
}

static void mb_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  MB *mb = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  mb->rate = setup->rate;
  mb->nb = setup->params ? (int)setup->params[MBD_N_BANDS] : MB_LP_BANDS;
  layout(mb, setup->rate);
  udsp_fft_table(mb->table, 2 * MB_BLOCK);

  for (int k = 0; k < 2; k++) {
    udsp_conv_in_init(&mb->in[k], MB_BLOCK, mb->parts,
                      mb->lines +
                          (size_t)k * mb->parts * UDSP_CONV_SPECTRUM(MB_BLOCK),
                      mb->frames + 2 * k * MB_BLOCK);
  }

  for (uint32_t i = 0; i < MBD_PARAMS; i++) {
    mb->p[i] = INFO[i].def;
  }

  for (int b = 0; b < MB_LP_BANDS; b++) {
    udsp_comp_reset(&mb->comp[b]);
    tune(mb, b);
    udsp_smooth_init(&mb->gain[b], 1.0f, frames);
    udsp_smooth_init(&mb->bmix[b], 1.0f, frames);
    mb->last[b] = 1.0f;
    daw_fx_publish(&mb->shown[MB_LP_BANDS + b], 1.0f);
  }

  udsp_smooth_init(&mb->mix, 1.0f, frames);
  udsp_smooth_init(&mb->out, 1.0f, frames);
}

static void mb_set(void *state, uint32_t i, float x) {
  MB *mb = state;
  mb->p[i] = x;

  if (i == MBD_DETECTOR) {
    for (int b = 0; b < MB_LP_BANDS; b++) {
      tune(mb, b);
    }
  }

  else if (i == MBD_MIX) {
    daw_fx_glide(&mb->mix, x * 0.01f, mb->live);
  }

  else if (i == MBD_OUTPUT) {
    daw_fx_glide(&mb->out, daw_fx_db(x), mb->live);
  }

  else if (i >= MBD_BAND0 && i < MBD_DETECTOR) {
    const int b = (int)(i - MBD_BAND0) / MBD_PER_BAND;
    const int part = (int)(i - MBD_BAND0) % MBD_PER_BAND;

    if (part == MBD_GAIN) {
      daw_fx_glide(&mb->gain[b], daw_fx_db(x), mb->live);
    }

    else if (part == MBD_BAND_MIX) {
      daw_fx_glide(&mb->bmix[b], x * 0.01f, mb->live);
    }

    else {
      tune(mb, b);
    }
  }
}

/* the low passes from the splits, each centred on the latency */
static void mb_prepare(void *state) {
  MB *mb = state;
  const uint32_t c = mb->c;
  const uint32_t len = 2 * c + 1;
  const size_t spec = UDSP_CONV_SPECTRUM(MB_BLOCK);
  udsp_fft_table(mb->gtable, MB_GRID);
  float lo = 20.0f;

  for (int k = 0; k < mb->nb - 1; k++) {
    float hz = mb->p[MBD_SPLIT + k];
    hz = hz < lo ? lo : (hz > 20000.0f ? 20000.0f : hz);
    lo = hz;
    udsp_xover_fir(mb->lp, len, hz, mb->rate, MB_GRID, mb->gtable,
                   mb->gscratch);
    memcpy(mb->kern, mb->lp, len * sizeof(float));
    /* its first block dropped: its output comes a block early, the
     * convolution's block late */
    udsp_conv_ir(mb->kern + MB_BLOCK, len - MB_BLOCK, 1, MB_BLOCK,
                 mb->spectra + (size_t)k * mb->parts * spec, mb->table,
                 mb->scratch);
  }
}

static void filter(MB *mb, const UDSP_CONV_IN *in, int idx, float *out) {
  const size_t spec = UDSP_CONV_SPECTRUM(MB_BLOCK);
  memset(mb->acc, 0, spec * sizeof(float));
  udsp_conv_mac(in, mb->spectra + (size_t)idx * mb->parts * spec, mb->parts,
                mb->acc);
  udsp_conv_out(mb->acc, MB_BLOCK, out, 1, mb->table, mb->scratch);
}

/* every gain the block's mix reads at its value */
static int settled(const MB *mb) {
  for (int b = 0; b < mb->nb; b++) {
    if (!udsp_smooth_settled(&mb->gain[b]) ||
        !udsp_smooth_settled(&mb->bmix[b])) {
      return 0;
    }
  }

  return udsp_smooth_settled(&mb->mix) && udsp_smooth_settled(&mb->out);
}

/* the readings of the block's bands: their peaks, the gain at its end */
static void measure(MB *mb) {
  for (int b = 0; b < mb->nb; b++) {
    const float *x = mb->band[b];
    float peak = mb->peak[b];

    for (uint32_t i = 0; i < 2 * MB_BLOCK; i++) {
      const float a = fabsf(x[i]);
      peak = a > peak ? a : peak;
    }

    mb->peak[b] = peak;
    mb->last[b] = 1.0f + mb->bmix[b].value * (mb->g[b][MB_BLOCK - 1] - 1.0f);
  }

  mb->made = 1;
}

/* the block in (mb->x) made into the block heard next */
static void block(MB *mb) {
  const int bytes = mb->nb;
  float ch[MB_BLOCK];

  for (int c = 0; c < 2; c++) {
    for (uint32_t i = 0; i < MB_BLOCK; i++) {
      ch[i] = mb->x[2 * i + c];
      mb->hist[c][(mb->hpos + i) & mb->hmask] = ch[i];
    }

    udsp_conv_in_push(&mb->in[c], ch, 1, mb->table);
    for (int k = 0; k < bytes - 1; k++) {
      filter(mb, &mb->in[c], k, mb->lo[c][k]);
    }
  }

  /* the bands (a block early: against the inputs a latency back from
   * the next block): the first low pass, each minus the one below, the
   * input minus the last */
  for (uint32_t i = 0; i < MB_BLOCK; i++) {
    const uint32_t hist_at = (mb->hpos + i + MB_BLOCK - mb->c) & mb->hmask;
    for (int c = 0; c < 2; c++) {
      float below = 0.0f;
      for (int band = 0; band < bytes; band++) {
        const float hi =
            band < bytes - 1 ? mb->lo[c][band][i] : mb->hist[c][hist_at];
        mb->band[band][2 * i + c] = hi - below;
        below = hi;
      }
    }
  }

  for (int band = 0; band < bytes; band++) {
    udsp_comp_gain(&mb->comp[band], mb->band[band], mb->g[band], MB_BLOCK);
  }

  measure(mb);
  if (settled(mb)) {
    /* the held values: the same sums, band by band, a band's frames as
     * vectors */
    float wet[2 * MB_BLOCK] = {0};
    for (int band = 0; band < bytes; band++) {
      const float gb = mb->gain[band].value;
      const float mx = mb->bmix[band].value;
      const float *gains = mb->g[band];
      const float *x = mb->band[band];

      for (uint32_t i = 0; i < MB_BLOCK; i++) {
        const float factor = gb * (1.0f + mx * (gains[i] - 1.0f));
        wet[2 * i] += factor * x[2 * i];
        wet[2 * i + 1] += factor * x[2 * i + 1];
      }
    }

    const float mix = mb->mix.value;
    const float out = mb->out.value;

    for (uint32_t i = 0; i < MB_BLOCK; i++) {
      const uint32_t hist_at = (mb->hpos + i + MB_BLOCK - mb->c) & mb->hmask;
      for (int c = 0; c < 2; c++) {
        const float dry = mb->hist[c][hist_at];
        mb->out_[2 * i + c] = (dry + mix * (wet[2 * i + c] - dry)) * out;
      }
    }

    mb->hpos = (mb->hpos + MB_BLOCK) & mb->hmask;
    return;
  }

  for (uint32_t i = 0; i < MB_BLOCK; i++) {
    const uint32_t hist_at = (mb->hpos + i + MB_BLOCK - mb->c) & mb->hmask;
    float wet[2] = {0.0f, 0.0f};

    for (int band = 0; band < bytes; band++) {
      const float gb = udsp_smooth_next(&mb->gain[band]);
      const float mx = udsp_smooth_next(&mb->bmix[band]);
      const float factor = gb * (1.0f + mx * (mb->g[band][i] - 1.0f));

      wet[0] += factor * mb->band[band][2 * i];
      wet[1] += factor * mb->band[band][2 * i + 1];
    }

    const float mix = udsp_smooth_next(&mb->mix);
    const float out = udsp_smooth_next(&mb->out);

    for (int c = 0; c < 2; c++) {
      const float dry = mb->hist[c][hist_at];
      mb->out_[2 * i + c] = (dry + mix * (wet[c] - dry)) * out;
    }
  }

  mb->hpos = (mb->hpos + MB_BLOCK) & mb->hmask;
}

static void mb_render(void *state, float *io, uint32_t frames) {
  MB *mb = state;
  for (uint32_t i = 0; i < frames; i++) {
    mb->x[2 * mb->pos] = io[2 * i];
    mb->x[2 * mb->pos + 1] = io[2 * i + 1];
    io[2 * i] = mb->out_[2 * mb->pos];
    io[2 * i + 1] = mb->out_[2 * mb->pos + 1];

    if (++mb->pos == MB_BLOCK) {
      block(mb);
      mb->pos = 0;
    }
  }
}

static const DAW_SPLIT SPLIT = {mb_set, NULL, mb_render, NULL};

static void mb_process(void *state, const DAW_PROCESS *proc) {
  MB *mb = state;
  mb->live = 1;
  daw_process_split(state, proc, &SPLIT);

  if (!mb->made) {
    return;
  }

  for (int b = 0; b < MB_LP_BANDS; b++) {
    daw_fx_publish(&mb->shown[b], mb->peak[b]);
    daw_fx_publish(&mb->shown[MB_LP_BANDS + b], mb->last[b]);
    mb->peak[b] = 0.0f;
  }

  mb->made = 0;
  atomic_fetch_add_explicit(&mb->blocks, 1, memory_order_relaxed);
}

void daw_mbdynamics_read(const void *state, DAW_MBD_READING *out) {
  const MB *mb = state;
  for (int b = 0; b < MB_LP_BANDS; b++) {
    out->level[b] = daw_fx_reading(&mb->shown[b]);
    out->gain[b] = daw_fx_reading(&mb->shown[MB_LP_BANDS + b]);
  }

  out->blocks = atomic_load_explicit((_Atomic uint32_t *)&mb->blocks,
                                     memory_order_relaxed);
}

static void mb_idle(void *state, uint32_t frames) {
  MB *mb = state;
  mb->pos = (uint32_t)((mb->pos + frames) % MB_BLOCK);
}

static uint32_t mb_latency(const void *state) { return ((const MB *)state)->c; }

/* the kernels' length, a block's wait, the slowest release's settling */
static uint32_t mb_tail(const void *state) {
  const MB *mb = state;
  return 2 * mb->c + 2 * MB_BLOCK + mb->rate * 5;
}

/* the band display (src/ui/bands.h): the splits, then each band's
 * threshold and its limiter's, the high band's first (drawn on top) */
#define THRESHOLDS(band)                                                       \
  MBD_BAND(band) + MBD_THRESHOLD, MBD_BAND(band) + MBD_LIM_THRESHOLD
static const uint32_t HANDLES[] = {MBD_SPLIT,     MBD_SPLIT + 1, MBD_SPLIT + 2,
                                   THRESHOLDS(3), THRESHOLDS(2), THRESHOLDS(1),
                                   THRESHOLDS(0)};
static const DAW_PICTURE PICTURES[] = {
    {G_BANDS, DAW_PICTURE_BANDS, 0, 3, HANDLES, N(HANDLES), G_B1, MB_LP_BANDS}};

/* its bands past its count: not on its panel */
static uint32_t mb_unused(const float *params) {
  uint32_t groups = 0;
  for (int band = (int)params[MBD_N_BANDS]; band < MB_LP_BANDS; band++) {
    groups |= 1u << (G_B1 + band);
  }

  return groups;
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
