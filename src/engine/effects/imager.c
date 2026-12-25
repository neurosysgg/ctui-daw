#include "imager.h"

#include <string.h>

#include "base/fft.h"
#include "fx/conv.h"
#include "fx/hilbert.h"
#include "fx/line.h"
#include "fx/velvet.h"
#include "fx/xover.h"

#include "fx.h"
#include "utility.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* the partitions' block; the crossover's design grid (holds a 20 Hz low
 * pass at 48 kHz to -100 dB); stereoize's longest time */
#define IM_BLOCK 128
#define IM_GRID 8192
#define STZ_MAX_MS 20

/* the kernels: the low passes (one a split), each low pass through the
 * Hilbert FIR, and the Hilbert FIR alone (recover's top band) */
#define K_LOW 0
#define K_HIL (IM_BANDS - 1)
#define K_HIL_TOP (2 * (IM_BANDS - 1))
#define KERNELS (K_HIL_TOP + 1)

#define A DAW_PARAM_AUTOMATE
#define R DAW_PARAM_REBUILD
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST

enum { G_BANDS, G_WIDTH, G_STEREO };
static const char *const GROUPS[] = {"Bands", "Width", "Stereo"};
static const char *const COUNTS[] = {"1", "2", "3", "4"};
static const char *const STEREOIZE[] = {"off", "delay", "diffuse"};

static const DAW_PARAM_INFO INFO[IM_PARAMS] = {
    {1, "bands", "", 1, IM_BANDS, IM_BANDS, LIST, COUNTS, R, G_BANDS, NULL},
    {2, "split 1", "Hz", 20, 20000, 140, LOG, NULL, R, G_BANDS, "split1"},
    {3, "split 2", "Hz", 20, 20000, 2000, LOG, NULL, R, G_BANDS, "split2"},
    {4, "split 3", "Hz", 20, 20000, 10000, LOG, NULL, R, G_BANDS, "split3"},
    {5, "width 1", "%", -100, 100, 0, LIN, NULL, A, G_WIDTH, NULL},
    {6, "width 2", "%", -100, 100, 0, LIN, NULL, A, G_WIDTH, NULL},
    {7, "width 3", "%", -100, 100, 0, LIN, NULL, A, G_WIDTH, NULL},
    {8, "width 4", "%", -100, 100, 0, LIN, NULL, A, G_WIDTH, NULL},
    {9, "stereoize", "", 0, 2, UT_STZ_OFF, LIST, STEREOIZE, A, G_STEREO, "stz"},
    {10, "stz time", "ms", 1, STZ_MAX_MS, 6, LIN, NULL, A, G_STEREO, "stz ms"},
    {11, "recover", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, R, G_STEREO, NULL},
    {12, "recover gain", "dB", -60, 12, 0, LIN, NULL, A, G_STEREO, "rec dB"},
};

typedef struct {
  uint32_t rate, pos; /* pos: frames into the block */
  int live;
  int nb, rec;      /* the bands and recover, as built */
  uint32_t c, e, d; /* a low pass's half, the Hilbert's, the latency */
  size_t parts;     /* each kernel's partitions */
  float p[IM_PARAMS];
  UDSP_SMOOTH g[IM_BANDS]; /* the bands' side gains, 1 + width / 100 */
  UDSP_SMOOTH sd, sv, rg;  /* stereoize's two shares, recover's gain */
  float stz_ms;
  UDSP_VELVET vd, vv;
  UDSP_LINE line;       /* the mid, for stereoize */
  int md_on;            /* the stereoized mid went through its filters */
  UDSP_CONV_IN in[2];   /* the side's and the stereoized mid's */
  uint32_t hmask, hpos; /* the histories: their mask, the block's place */
  float s[IM_BLOCK], m[IM_BLOCK], md[IM_BLOCK], wd[IM_BLOCK], wv[IM_BLOCK];
  float out[2 * IM_BLOCK]; /* the block heard next */
  /* carved from mem (layout): the histories (the side, the mid, the
   * stereoized mid), the line's, the transforms' tables, the kernels'
   * spectra, the inputs' lines and frames, an accumulator, scratch, the
   * outputs (the side's low passes, the mid's, the Hilbert's), and the
   * design's scratch (the grid's table and its own, a low pass, the
   * Hilbert, a kernel) */
  float *hs, *hm, *hmd, *lbuf, *table, *spectra, *lines, *frames, *acc,
      *scratch, *os[IM_BANDS - 1], *om[IM_BANDS - 1], *oh[IM_BANDS];
  float *gtable, *gscratch, *lp, *hil, *kern;
  float mem[];
} IM;

static uint32_t pow2(uint32_t count) {
  uint32_t p = 1;
  while (p < count) {
    p <<= 1;
  }

  return p;
}

static uint32_t line_floats(uint32_t rate) {
  return udsp_line_size(STZ_MAX_MS * rate / 1000 + IM_BLOCK + 2);
}

/* the geometry from the rate and what's built: the halves, the latency,
 * the partitions (the kernels' first block dropped: their output comes a
 * block early, the convolution's block late) */
static void geometry(uint32_t rate, int rec, uint32_t *cur, uint32_t *end,
                     uint32_t *data, size_t *parts) {
  *cur = (uint32_t)(rate * IM_CENTRE_MS / 1000.0 + 0.5);
  *cur = *cur < IM_BLOCK ? IM_BLOCK : *cur;
  *end = (uint32_t)(rate * IM_RECOVER_MS / 1000.0 + 0.5);
  *data = *cur + (rec ? *end : 0);
  *parts = udsp_conv_parts(2 * (size_t)*data + 1 - IM_BLOCK, IM_BLOCK);
}

/* the floats past the struct, and (with im) where each part goes */
static size_t layout(IM *im, uint32_t rate, int rec) {
  uint32_t c;
  uint32_t edge;
  uint32_t d;
  size_t parts;
  geometry(rate, rec, &c, &edge, &d, &parts);

  const uint32_t hist = pow2(d + IM_BLOCK);
  const size_t spec = UDSP_CONV_SPECTRUM(IM_BLOCK);
  size_t used = 0;
#define TAKE(ptr, count)                                                       \
  do {                                                                         \
    if (im) {                                                                  \
      (ptr) = im->mem + used;                                                  \
    }                                                                          \
    used += (count);                                                           \
  } while (0)
  TAKE(im->hs, hist);
  TAKE(im->hm, hist);
  TAKE(im->hmd, hist);
  TAKE(im->lbuf, line_floats(rate));
  TAKE(im->table, UDSP_FFT_TABLE_FLOATS(2 * IM_BLOCK));
  TAKE(im->spectra, KERNELS * parts * spec);
  TAKE(im->lines, 2 * parts * spec);
  TAKE(im->frames, 2 * 2 * IM_BLOCK);
  TAKE(im->acc, spec);
  TAKE(im->scratch, 2 * IM_BLOCK);

  for (int k = 0; k < IM_BANDS - 1; k++) {
    TAKE(im->os[k], IM_BLOCK);
    TAKE(im->om[k], IM_BLOCK);
  }

  for (int k = 0; k < IM_BANDS; k++) {
    TAKE(im->oh[k], IM_BLOCK);
  }

  TAKE(im->gtable, UDSP_FFT_TABLE_FLOATS(IM_GRID));
  TAKE(im->gscratch, 2 * IM_GRID + 2);
  TAKE(im->lp, 2 * c + 1);
  TAKE(im->hil, 2 * edge + 1);
  TAKE(im->kern, 2 * d + 1);
#undef TAKE
  if (im) {
    im->c = c;
    im->e = edge;
    im->d = d;
    im->parts = parts;
    im->hmask = hist - 1;
  }

  return used;
}

/* recover as the instance is made with it (its parameters, or the most
 * memory without them) */
static int built_rec(const DAW_SETUP *setup) {
  return !setup->params || setup->params[IM_RECOVER] >= 0.5f;
}

static size_t im_size(const DAW_SETUP *setup) {
  return sizeof(IM) +
         layout(NULL, setup->rate, built_rec(setup)) * sizeof(float);
}

static void im_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  IM *im = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  im->rate = setup->rate;
  im->rec = setup->params && setup->params[IM_RECOVER] >= 0.5f;
  im->nb = setup->params ? (int)setup->params[IM_N_BANDS] : IM_BANDS;
  layout(im, setup->rate, built_rec(setup));
  /* the geometry the instance runs: recover's only if it's on */
  geometry(setup->rate, im->rec, &im->c, &im->e, &im->d, &im->parts);
  udsp_fft_table(im->table, 2 * IM_BLOCK);
  udsp_line_init(&im->line, im->lbuf, line_floats(setup->rate));

  for (int k = 0; k < 2; k++) {
    udsp_conv_in_init(&im->in[k], IM_BLOCK, im->parts,
                      im->lines +
                          (size_t)k * im->parts * UDSP_CONV_SPECTRUM(IM_BLOCK),
                      im->frames + 2 * k * IM_BLOCK);
  }

  for (int k = 0; k < IM_BANDS; k++) {
    udsp_smooth_init(&im->g[k], 1.0f, frames);
  }

  udsp_smooth_init(&im->sd, 0.0f, frames);
  udsp_smooth_init(&im->sv, 0.0f, frames);
  udsp_smooth_init(&im->rg, 1.0f, frames);

  for (uint32_t i = 0; i < IM_PARAMS; i++) {
    im->p[i] = INFO[i].def;
  }

  im->stz_ms = INFO[IM_STZ_TIME].def;
  daw_utility_stz_taps(im->stz_ms, im->rate, &im->vd, &im->vv);
}

static void im_set(void *state, uint32_t i, float x) {
  IM *im = state;
  im->p[i] = x;
  const int live = im->live;

  if (i >= IM_WIDTH && i < IM_WIDTH + IM_BANDS) {
    daw_fx_glide(&im->g[i - IM_WIDTH], 1.0f + x * 0.01f, live);
  }

  else if (i == IM_STEREOIZE) {
    daw_fx_glide(&im->sd, (int)x == UT_STZ_DELAY ? 1.0f : 0.0f, live);
    daw_fx_glide(&im->sv, (int)x == UT_STZ_DIFFUSE ? 1.0f : 0.0f, live);
  }

  else if (i == IM_STZ_TIME && x != im->stz_ms) {
    im->stz_ms = x;
    daw_utility_stz_taps(x, im->rate, &im->vd, &im->vv);
  }

  else if (i == IM_RECOVER_GAIN) {
    daw_fx_glide(&im->rg, daw_fx_db(x), live);
  }
}

/* kernel `idx` from the time-domain im->kern (2 d + 1 frames), its first
 * block dropped */
static void spectra_of(IM *im, int idx) {
  const size_t spec = UDSP_CONV_SPECTRUM(IM_BLOCK);
  udsp_conv_ir(im->kern + IM_BLOCK, 2 * (size_t)im->d + 1 - IM_BLOCK, 1,
               IM_BLOCK, im->spectra + (size_t)idx * im->parts * spec,
               im->table, im->scratch);
}

/* the kernels from the splits: each low pass centred on the latency; with
 * recover, each through the Hilbert FIR and the Hilbert alone, centred
 * there too */
static void im_prepare(void *state) {
  IM *im = state;
  const uint32_t c = im->c;
  const uint32_t edge = im->e;
  const uint32_t d = im->d;
  const uint32_t len = 2 * d + 1;

  udsp_fft_table(im->gtable, IM_GRID);
  if (im->rec) {
    udsp_hilbert_fir(im->hil, 2 * edge + 1);
  }

  float lo = 20.0f;
  for (int k = 0; k < im->nb - 1; k++) {
    /* each above the one before */
    float hz = im->p[IM_SPLIT + k];
    hz = hz < lo ? lo : (hz > 20000.0f ? 20000.0f : hz);
    lo = hz;
    udsp_xover_fir(im->lp, 2 * c + 1, hz, im->rate, IM_GRID, im->gtable,
                   im->gscratch);
    memset(im->kern, 0, len * sizeof(float));
    memcpy(im->kern + d - c, im->lp, (2 * c + 1) * sizeof(float));
    spectra_of(im, K_LOW + k);

    if (im->rec) {
      memset(im->kern, 0, len * sizeof(float));
      for (uint32_t a = 0; a <= 2 * c; a++) {
        for (uint32_t b = 0; b <= 2 * edge; b++) {
          im->kern[a + b] += im->lp[a] * im->hil[b];
        }
      }

      spectra_of(im, K_HIL + k);
    }
  }

  if (im->rec) {
    memset(im->kern, 0, len * sizeof(float));
    memcpy(im->kern + d - edge, im->hil, (2 * edge + 1) * sizeof(float));
    spectra_of(im, K_HIL_TOP);
  }
}

static int on(const UDSP_SMOOTH *smooth) {
  return !(udsp_smooth_settled(smooth) && smooth->value == 0.0f);
}

/* in's block through kernel `idx` into out */
static void filter(IM *im, const UDSP_CONV_IN *in, int idx, float *out) {
  const size_t spec = UDSP_CONV_SPECTRUM(IM_BLOCK);
  memset(im->acc, 0, spec * sizeof(float));
  udsp_conv_mac(in, im->spectra + (size_t)idx * im->parts * spec, im->parts,
                im->acc);
  udsp_conv_out(im->acc, IM_BLOCK, out, 1, im->table, im->scratch);
}

/* band b of a signal from its low passes' outputs lo (at frame i) and
 * itself delayed (top): the first low pass, each minus the one below,
 * the signal minus the last */
static float band(float *const *lo, int bytes, int b, uint32_t i, float top) {
  const float hi = b < bytes - 1 ? lo[b][i] : top;
  return b ? hi - lo[b - 1][i] : hi;
}

/* the block in (im->s, im->m) made into the block heard next */
static void block(IM *im) {
  const int bytes = im->nb;
  udsp_line_write(&im->line, im->m, IM_BLOCK);
  const int stereoize = on(&im->sd) || on(&im->sv);

  if (stereoize) {
    udsp_velvet_read(&im->vd, &im->line, im->wd, IM_BLOCK);
    udsp_velvet_read(&im->vv, &im->line, im->wv, IM_BLOCK);

    for (uint32_t i = 0; i < IM_BLOCK; i++) {
      im->md[i] = udsp_smooth_next(&im->sd) * im->wd[i] +
                  udsp_smooth_next(&im->sv) * im->wv[i];
    }
  }

  else {
    memset(im->md, 0, sizeof im->md);
  }

  /* back on from off: its line starts afresh */
  if (stereoize && !im->md_on) {
    memset(im->in[1].line, 0,
           im->parts * UDSP_CONV_SPECTRUM(IM_BLOCK) * sizeof(float));
    memset(im->in[1].frame, 0, 2 * IM_BLOCK * sizeof(float));
  }

  im->md_on = stereoize;
  for (uint32_t i = 0; i < IM_BLOCK; i++) {
    const uint32_t hist_at = (im->hpos + i) & im->hmask;
    im->hs[hist_at] = im->s[i];
    im->hm[hist_at] = im->m[i];
    im->hmd[hist_at] = im->md[i];
  }

  udsp_conv_in_push(&im->in[0], im->s, 1, im->table);
  if (stereoize) {
    udsp_conv_in_push(&im->in[1], im->md, 1, im->table);
  }

  for (int k = 0; k < bytes - 1; k++) {
    filter(im, &im->in[0], K_LOW + k, im->os[k]);
    if (stereoize) {
      filter(im, &im->in[1], K_LOW + k, im->om[k]);
    }

    if (im->rec) {
      filter(im, &im->in[0], K_HIL + k, im->oh[k]);
    }
  }

  if (im->rec) {
    filter(im, &im->in[0], K_HIL_TOP, im->oh[bytes - 1]);
  }

  /* the outputs are a block early: heard over the next one, against the
   * inputs a latency back from then */
  for (uint32_t i = 0; i < IM_BLOCK; i++) {
    const uint32_t hist_at = (im->hpos + i + IM_BLOCK - im->d) & im->hmask;
    float side = 0.0f;
    float mid = im->hm[hist_at];
    float rec = 0.0f;

    for (int b = 0; b < bytes; b++) {
      const float gain = udsp_smooth_next(&im->g[b]);
      side += gain * band(im->os, bytes, b, i, im->hs[hist_at]);

      if (stereoize && gain > 1.0f) {
        side += (gain - 1.0f) * band(im->om, bytes, b, i, im->hmd[hist_at]);
      }

      if (im->rec && gain < 1.0f) {
        /* the Hilbert's outputs end with the top's (the Hilbert alone) */
        rec += (1.0f - gain) * (im->oh[b][i] - (b ? im->oh[b - 1][i] : 0.0f));
      }
    }

    if (im->rec) {
      mid += udsp_smooth_next(&im->rg) * rec;
    }

    im->out[2 * i] = mid + side;
    im->out[2 * i + 1] = mid - side;
  }

  im->hpos = (im->hpos + IM_BLOCK) & im->hmask;
}

static void im_render(void *state, float *io, uint32_t frames) {
  IM *im = state;
  for (uint32_t i = 0; i < frames; i++) {
    const float l = io[2 * i];
    const float r = io[2 * i + 1];

    im->m[im->pos] = (l + r) * 0.5f;
    im->s[im->pos] = (l - r) * 0.5f;
    io[2 * i] = im->out[2 * im->pos];
    io[2 * i + 1] = im->out[2 * im->pos + 1];

    if (++im->pos == IM_BLOCK) {
      block(im);
      im->pos = 0;
    }
  }
}

static const DAW_SPLIT SPLIT = {im_set, NULL, im_render, NULL};

static void im_process(void *state, const DAW_PROCESS *proc) {
  ((IM *)state)->live = 1;
  daw_process_split(state, proc, &SPLIT);
}

/* asleep its input was silent past its tail: what it holds is silence,
 * the block's place moves on */
static void im_idle(void *state, uint32_t frames) {
  IM *im = state;
  im->pos = (uint32_t)((im->pos + frames) % IM_BLOCK);
}

static uint32_t im_latency(const void *state) { return ((const IM *)state)->d; }

/* the kernels' length, a block's wait and stereoize's longest time */
static uint32_t im_tail(const void *state) {
  const IM *im = state;
  return 2 * im->d + 2 * IM_BLOCK + STZ_MAX_MS * im->rate / 1000;
}

static const uint32_t HANDLES[] = {IM_SPLIT,    IM_SPLIT + 1, IM_SPLIT + 2,
                                   IM_WIDTH,    IM_WIDTH + 1, IM_WIDTH + 2,
                                   IM_WIDTH + 3};
static const DAW_PICTURE PICTURES[] = {
    {G_BANDS, DAW_PICTURE_WIDTHS, 0, 2, HANDLES, N(HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_imager_type = {
    .id = "daw.imager",
    .name = "Stereo Width",
    .role = DAW_ROLE_EFFECT,
    .n_params = IM_PARAMS,
    .params = INFO,
    .size = im_size,
    .init = im_init,
    .set_param = im_set,
    .process = im_process,
    .latency = im_latency,
    .tail = im_tail,
    .idle = im_idle,
    .prepare = im_prepare,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};
