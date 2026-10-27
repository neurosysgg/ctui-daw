#include "bands.h"

#include <string.h>

#include "base/fft.h"
#include "fx/conv.h"
#include "fx/dyn.h"
#include "fx/xover.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define SPLIT(k, hz)                                                           \
  {10 + (k),      "split " #k, "Hz", 20.0f, 20000.0f, hz,                      \
   DAW_SCALE_LOG, NULL,        0,    0,     NULL}
/* the same ids and ranges as the effect rack's (devices.c) */
static const DAW_PARAM_INFO INFO[] = {
    SPLIT(1, 120.0f),
    SPLIT(2, 2500.0f),
    SPLIT(3, 6000.0f),
    SPLIT(4, 12000.0f),
    {20, "bands", "", 1.0f, DAW_RACK_BANDS_MAX, 1.0f, DAW_SCALE_INT, NULL,
     DAW_PARAM_HIDDEN, 0, NULL},
    {21, "12 dB", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_TOGGLE, NULL,
     DAW_PARAM_HIDDEN, 0, NULL},
    {22, "linear", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_TOGGLE, NULL,
     DAW_PARAM_HIDDEN | DAW_PARAM_REBUILD, 0, NULL},
};

/* at linear phase (Kilohearts' containers): the partitions' block, the
 * design's grid (imager.c's), the low passes' half at 48 kHz -- the
 * latency Multipass reports, its bands Linkwitz-Riley's magnitudes at
 * zero phase (ctui-wm's notes/render-tests.md, measured) */
#define LIN_BLOCK 128
#define LIN_GRID 8192
#define LIN_HALF_48K 784

typedef struct {
  uint32_t rate, pos, at;
  int live, bands, lr2;
  const float *io; /* the block's start: where a render's piece is */
  UDSP_XOVER x;
  UDSP_SMOOTH split[DAW_BANDS_N]; /* octaves over 1 kHz: an even glide */
  float band[DAW_RACK_BANDS_MAX][2 * DAW_MAX_BLOCK];
  /* at linear phase: the low passes' half (the latency), each kernel's
   * partitions, where in its block, the splits as designed and as set
   * (designed again at a block's edge when they've moved), the inputs'
   * lines; carved from mem (layout) */
  int lin, dirty;
  uint32_t c, lpos, hmask, hpos;
  size_t parts;
  float hz[DAW_BANDS_N], want[DAW_BANDS_N];
  UDSP_CONV_IN in[2];
  float *table, *spectra, *lines, *frames, *acc, *scratch, *lo, *out, *blk,
      *hist, *gtable, *gscratch, *kern;
  float mem[];
} BANDS;

static uint32_t pow2(uint32_t n) {
  uint32_t p = 1;
  while (p < n) {
    p <<= 1;
  }
  return p;
}

/* the floats past the struct at linear phase, and (with b) where each
 * part goes: the transforms' tables, the kernels' spectra, the inputs'
 * lines and frames, an accumulator, scratch, the low passes' outputs
 * (interleaved), the bands heard next, the block coming in, the inputs'
 * history (interleaved), and the design's scratch */
static size_t layout(BANDS *b, uint32_t rate) {
  const uint32_t c = (uint32_t)((uint64_t)LIN_HALF_48K * rate / 48000);
  const size_t parts =
      udsp_conv_parts(2 * (size_t)c + 1 - LIN_BLOCK, LIN_BLOCK);
  const size_t spec = UDSP_CONV_SPECTRUM(LIN_BLOCK);
  const uint32_t hist = pow2(c + LIN_BLOCK);
  size_t used = 0;
#define TAKE(ptr, n)                                                           \
  do {                                                                         \
    if (b) {                                                                   \
      (ptr) = b->mem + used;                                                   \
    }                                                                          \
    used += (n);                                                               \
  } while (0)
  TAKE(b->table, UDSP_FFT_TABLE_FLOATS(2 * LIN_BLOCK));
  TAKE(b->spectra, DAW_BANDS_N * parts * spec);
  TAKE(b->lines, 2 * parts * spec);
  TAKE(b->frames, 2 * 2 * LIN_BLOCK);
  TAKE(b->acc, spec);
  TAKE(b->scratch, 2 * LIN_BLOCK);
  TAKE(b->lo, DAW_BANDS_N * 2 * LIN_BLOCK);
  TAKE(b->out, DAW_RACK_BANDS_MAX * 2 * LIN_BLOCK);
  TAKE(b->blk, 2 * LIN_BLOCK);
  TAKE(b->hist, 2 * (size_t)hist);
  TAKE(b->gtable, UDSP_FFT_TABLE_FLOATS(LIN_GRID));
  TAKE(b->gscratch, 2 * LIN_GRID + 2);
  TAKE(b->kern, 2 * (size_t)c + 1);
#undef TAKE
  if (b) {
    b->c = c;
    b->parts = parts;
    b->hmask = hist - 1;
  }
  return used;
}

static int linear(const DAW_SETUP *s) {
  return s->params && s->params[DAW_BANDS_N + 2] >= 0.5f;
}

static size_t bands_size(const DAW_SETUP *s) {
  return sizeof(BANDS) +
         (linear(s) ? layout(NULL, s->rate) : 0) * sizeof(float);
}

/* the low passes' kernels from the splits wanted (each above the one
 * before), their first block dropped (the convolution's block late, their
 * outputs heard a block on) */
static void design(BANDS *b) {
  const size_t spec = UDSP_CONV_SPECTRUM(LIN_BLOCK);
  float lo = 20.0f;
  for (int k = 0; k < b->bands - 1; k++) {
    float hz = b->want[k];
    hz = hz < lo ? lo : (hz > 20000.0f ? 20000.0f : hz);
    lo = hz;
    b->hz[k] = b->want[k];
    udsp_xover_fir(b->kern, 2 * (size_t)b->c + 1, hz, b->rate, LIN_GRID,
                   b->gtable, b->gscratch);
    udsp_conv_ir(b->kern + LIN_BLOCK, 2 * (size_t)b->c + 1 - LIN_BLOCK, 1,
                 LIN_BLOCK, b->spectra + (size_t)k * b->parts * spec, b->table,
                 b->scratch);
  }
  b->dirty = 0;
}

static void bands_prepare(void *st) {
  BANDS *b = st;
  if (b->lin) {
    design(b);
  }
}

static void bands_xover(BANDS *b) {
  float hz[DAW_BANDS_N];
  for (int k = 0; k < DAW_BANDS_N; k++) {
    hz[k] = 1000.0f * udsp_exp2f(b->split[k].value);
    hz[k] = k && hz[k] < hz[k - 1] ? hz[k - 1] : hz[k]; /* crossed: held */
  }
  if (b->lr2) {
    udsp_xover_set_lr2(&b->x, b->bands, hz, b->rate);
  } else {
    udsp_xover_set(&b->x, b->bands, hz, b->rate);
  }
}

static void bands_set(void *st, uint32_t i, float v) {
  BANDS *b = st;
  if (i == DAW_BANDS_N) {
    b->bands = (int)v;
  } else if (i == DAW_BANDS_N + 1) {
    b->lr2 = v >= 0.5f;
  } else if (i < DAW_BANDS_N) {
    daw_fx_glide(&b->split[i], udsp_log2f(v * 0.001f), b->live);
    b->want[i] = v;
    b->dirty |= b->want[i] != b->hz[i];
  }
  if (b->lin) {
    return; /* designed by prepare(), or at a block's edge */
  }
  if (!b->live || i >= DAW_BANDS_N) {
    bands_xover(b);
  }
}

static void bands_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  BANDS *b = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  b->rate = s->rate;
  b->bands = 1;
  udsp_xover_reset(&b->x);
  for (int k = 0; k < DAW_BANDS_N; k++) {
    udsp_smooth_init(&b->split[k], 0.0f, f);
    b->want[k] = INFO[k].def;
  }
  b->lin = linear(s);
  if (b->lin) {
    layout(b, s->rate);
    udsp_fft_table(b->table, 2 * LIN_BLOCK);
    udsp_fft_table(b->gtable, LIN_GRID);
    for (int k = 0; k < 2; k++) {
      udsp_conv_in_init(&b->in[k], LIN_BLOCK, b->parts,
                        b->lines + (size_t)k * b->parts *
                                       UDSP_CONV_SPECTRUM(LIN_BLOCK),
                        b->frames + 2 * k * LIN_BLOCK);
    }
  }
}

/* at linear phase: the block in made into the bands heard over the next
 * -- the first low pass, each minus the one below, the input a latency
 * back minus the last */
static void lin_block(BANDS *b) {
  const size_t spec = UDSP_CONV_SPECTRUM(LIN_BLOCK);
  const int nb = b->bands;
  if (b->dirty) {
    design(b);
  }
  for (uint32_t i = 0; i < LIN_BLOCK; i++) {
    const uint32_t h = (b->hpos + i) & b->hmask;
    b->hist[2 * h] = b->blk[2 * i];
    b->hist[2 * h + 1] = b->blk[2 * i + 1];
  }
  for (int ch = 0; ch < 2; ch++) {
    udsp_conv_in_push(&b->in[ch], b->blk + ch, 2, b->table);
    for (int k = 0; k < nb - 1; k++) {
      memset(b->acc, 0, spec * sizeof(float));
      udsp_conv_mac(&b->in[ch], b->spectra + (size_t)k * b->parts * spec,
                    b->parts, b->acc);
      udsp_conv_out(b->acc, LIN_BLOCK, b->lo + (size_t)k * 2 * LIN_BLOCK + ch,
                    2, b->table, b->scratch);
    }
  }
  for (uint32_t i = 0; i < 2 * LIN_BLOCK; i++) {
    const uint32_t h = (b->hpos + i / 2 + LIN_BLOCK - b->c) & b->hmask;
    const float top = b->hist[2 * h + i % 2];
    for (int k = 0; k < nb; k++) {
      const float hi = k < nb - 1 ? b->lo[(size_t)k * 2 * LIN_BLOCK + i] : top;
      b->out[(size_t)k * 2 * LIN_BLOCK + i] =
          k ? hi - b->lo[(size_t)(k - 1) * 2 * LIN_BLOCK + i] : hi;
    }
  }
  b->hpos = (b->hpos + LIN_BLOCK) & b->hmask;
}

static void lin_render(BANDS *b, const float *io, uint32_t frames) {
  for (uint32_t i = 0; i < frames; i++, b->at++) {
    for (int k = 0; k < b->bands; k++) {
      b->band[k][2 * b->at] = b->out[(size_t)k * 2 * LIN_BLOCK + 2 * b->lpos];
      b->band[k][2 * b->at + 1] =
          b->out[(size_t)k * 2 * LIN_BLOCK + 2 * b->lpos + 1];
    }
    b->blk[2 * b->lpos] = io[2 * i];
    b->blk[2 * b->lpos + 1] = io[2 * i + 1];
    if (++b->lpos == LIN_BLOCK) {
      lin_block(b);
      b->lpos = 0;
    }
  }
}

static int settled(const BANDS *b) {
  for (int k = 0; k < b->bands - 1; k++) {
    if (!udsp_smooth_settled(&b->split[k])) {
      return 0;
    }
  }
  return 1;
}

static void bands_render(void *st, float *io, uint32_t frames) {
  BANDS *b = st;
  b->at = (uint32_t)((io - b->io) / 2);
  if (b->lin) {
    lin_render(b, io, frames);
    return;
  }
  while (frames) {
    if (b->pos == 0 && !settled(b)) {
      for (int k = 0; k < DAW_BANDS_N; k++) {
        udsp_smooth_skip(&b->split[k], DAW_FX_STEP);
      }
      bands_xover(b);
    }
    /* settled, the rest at once: the same bits as a period at a time */
    const uint32_t n = settled(b) ? frames : daw_fx_chunk(b->pos, frames);
    float *out[DAW_RACK_BANDS_MAX];
    for (int k = 0; k < DAW_RACK_BANDS_MAX; k++) {
      out[k] = b->band[k] + (size_t)b->at * 2;
    }
    udsp_xover_split(&b->x, io, out, n);
    io += 2 * n;
    b->at += n;
    frames -= n;
    b->pos = (b->pos + n) % DAW_FX_STEP;
  }
}

static const DAW_SPLIT SPLIT_AT = {bands_set, NULL, bands_render};

static void bands_process(void *st, const DAW_PROCESS *p) {
  BANDS *b = st;
  b->live = 1;
  b->io = p->io;
  daw_process_split(st, p, &SPLIT_AT);
}

const float *daw_bands_out(const void *st, uint32_t k) {
  const BANDS *b = st;
  return b->band[k < DAW_RACK_BANDS_MAX ? k : 0];
}

static uint32_t bands_latency(const void *st) {
  const BANDS *b = st;
  return b->lin ? b->c : 0;
}

static uint32_t bands_tail(const void *st) {
  const BANDS *b = st;
  return b->lin ? 2 * b->c + 2 * LIN_BLOCK : b->rate;
}

const DAW_DEVICE_TYPE daw_bands_type = {
    .id = "daw.bands",
    .name = "Bands",
    .role = DAW_ROLE_EFFECT,
    .n_params = N(INFO),
    .params = INFO,
    .size = bands_size,
    .init = bands_init,
    .set_param = bands_set,
    .process = bands_process,
    .latency = bands_latency,
    .tail = bands_tail,
    .prepare = bands_prepare,
};
