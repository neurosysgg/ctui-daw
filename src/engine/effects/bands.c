#include "bands.h"

#include <string.h>

#include "base/fft.h"
#include "fx/conv.h"
#include "fx/dyn.h"
#include "fx/xover.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define SPLIT(split, hz)                                                       \
  {10 + (split), "split " #split, "Hz", 20.0f, 20000.0f,                       \
   hz,           DAW_SCALE_LOG,   NULL, 0,     0,                              \
   NULL}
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

/* at linear phase: the partitions' block, the design's grid (imager.c's),
 * the low passes' half at 48 kHz -- 16.3 ms, the latency (Multipass'
 * figure, though its own bands are the IIR ones: a pure delay before
 * them; notes/render-tests.md) */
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

static uint32_t pow2(uint32_t count) {
  uint32_t p = 1;
  while (p < count) {
    p <<= 1;
  }

  return p;
}

/* the floats past the struct at linear phase, and (with `bands`) where each
 * part goes: the transforms' tables, the kernels' spectra, the inputs'
 * lines and frames, an accumulator, scratch, the low passes' outputs
 * (interleaved), the bands heard next, the block coming in, the inputs'
 * history (interleaved), and the design's scratch */
static size_t layout(BANDS *bands, uint32_t rate) {
  const uint32_t c = (uint32_t)((uint64_t)LIN_HALF_48K * rate / 48000);
  const size_t parts =
      udsp_conv_parts(2 * (size_t)c + 1 - LIN_BLOCK, LIN_BLOCK);
  const size_t spec = UDSP_CONV_SPECTRUM(LIN_BLOCK);
  const uint32_t hist = pow2(c + LIN_BLOCK);
  size_t used = 0;
#define TAKE(ptr, count)                                                       \
  do {                                                                         \
    if (bands) {                                                               \
      (ptr) = bands->mem + used;                                               \
    }                                                                          \
    used += (count);                                                           \
  } while (0)
  TAKE(bands->table, UDSP_FFT_TABLE_FLOATS(2 * LIN_BLOCK));
  TAKE(bands->spectra, DAW_BANDS_N * parts * spec);
  TAKE(bands->lines, 2 * parts * spec);
  TAKE(bands->frames, 2 * 2 * LIN_BLOCK);
  TAKE(bands->acc, spec);
  TAKE(bands->scratch, 2 * LIN_BLOCK);
  TAKE(bands->lo, DAW_BANDS_N * 2 * LIN_BLOCK);
  TAKE(bands->out, DAW_RACK_BANDS_MAX * 2 * LIN_BLOCK);
  TAKE(bands->blk, 2 * LIN_BLOCK);
  TAKE(bands->hist, 2 * (size_t)hist);
  TAKE(bands->gtable, UDSP_FFT_TABLE_FLOATS(LIN_GRID));
  TAKE(bands->gscratch, 2 * LIN_GRID + 2);
  TAKE(bands->kern, 2 * (size_t)c + 1);
#undef TAKE
  if (bands) {
    bands->c = c;
    bands->parts = parts;
    bands->hmask = hist - 1;
  }

  return used;
}

static int linear(const DAW_SETUP *setup) {
  return setup->params && setup->params[DAW_BANDS_N + 2] >= 0.5f;
}

static size_t bands_size(const DAW_SETUP *setup) {
  return sizeof(BANDS) +
         (linear(setup) ? layout(NULL, setup->rate) : 0) * sizeof(float);
}

/* the low passes' kernels from the splits wanted (each above the one
 * before), their first block dropped (the convolution's block late, their
 * outputs heard a block on) */
static void design(BANDS *bands) {
  const size_t spec = UDSP_CONV_SPECTRUM(LIN_BLOCK);
  float lo = 20.0f;

  for (int k = 0; k < bands->bands - 1; k++) {
    float hz = bands->want[k];
    hz = hz < lo ? lo : (hz > 20000.0f ? 20000.0f : hz);
    lo = hz;
    bands->hz[k] = bands->want[k];
    udsp_xover_fir(bands->kern, 2 * (size_t)bands->c + 1, hz, bands->rate,
                   LIN_GRID, bands->gtable, bands->gscratch);
    udsp_conv_ir(bands->kern + LIN_BLOCK, 2 * (size_t)bands->c + 1 - LIN_BLOCK,
                 1, LIN_BLOCK, bands->spectra + (size_t)k * bands->parts * spec,
                 bands->table, bands->scratch);
  }

  bands->dirty = 0;
}

static void bands_prepare(void *state) {
  BANDS *bands = state;
  if (bands->lin) {
    design(bands);
  }
}

static void bands_xover(BANDS *bands) {
  float hz[DAW_BANDS_N];
  for (int k = 0; k < DAW_BANDS_N; k++) {
    hz[k] = 1000.0f * udsp_exp2f(bands->split[k].value);
    hz[k] = k && hz[k] < hz[k - 1] ? hz[k - 1] : hz[k]; /* crossed: held */
  }

  if (bands->lr2) {
    udsp_xover_set_lr2(&bands->x, bands->bands, hz, bands->rate);
  }

  else {
    udsp_xover_set(&bands->x, bands->bands, hz, bands->rate);
  }
}

static void bands_set(void *state, uint32_t i, float value) {
  BANDS *bands = state;
  if (i == DAW_BANDS_N) {
    bands->bands = (int)value;
  }

  else if (i == DAW_BANDS_N + 1) {
    bands->lr2 = value >= 0.5f;
  }

  else if (i < DAW_BANDS_N) {
    daw_fx_glide(&bands->split[i], udsp_log2f(value * 0.001f), bands->live);
    bands->want[i] = value;
    bands->dirty |= bands->want[i] != bands->hz[i];
  }

  if (bands->lin) {
    return; /* designed by prepare(), or at a block's edge */
  }

  if (!bands->live || i >= DAW_BANDS_N) {
    bands_xover(bands);
  }
}

static void bands_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  BANDS *bands = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  bands->rate = setup->rate;
  bands->bands = 1;
  udsp_xover_reset(&bands->x);

  for (int k = 0; k < DAW_BANDS_N; k++) {
    udsp_smooth_init(&bands->split[k], 0.0f, frames);
    bands->want[k] = INFO[k].def;
  }

  bands->lin = linear(setup);
  if (bands->lin) {
    layout(bands, setup->rate);
    udsp_fft_table(bands->table, 2 * LIN_BLOCK);
    udsp_fft_table(bands->gtable, LIN_GRID);

    for (int k = 0; k < 2; k++) {
      udsp_conv_in_init(&bands->in[k], LIN_BLOCK, bands->parts,
                        bands->lines + (size_t)k * bands->parts *
                                           UDSP_CONV_SPECTRUM(LIN_BLOCK),
                        bands->frames + 2 * k * LIN_BLOCK);
    }
  }
}

/* at linear phase: the block in made into the bands heard over the next
 * -- the first low pass, each minus the one below, the input a latency
 * back minus the last */
static void lin_block(BANDS *bands) {
  const size_t spec = UDSP_CONV_SPECTRUM(LIN_BLOCK);
  const int bytes = bands->bands;

  if (bands->dirty) {
    design(bands);
  }

  for (uint32_t i = 0; i < LIN_BLOCK; i++) {
    const uint32_t hist_at = (bands->hpos + i) & bands->hmask;
    bands->hist[2 * hist_at] = bands->blk[2 * i];
    bands->hist[2 * hist_at + 1] = bands->blk[2 * i + 1];
  }

  for (int ch = 0; ch < 2; ch++) {
    udsp_conv_in_push(&bands->in[ch], bands->blk + ch, 2, bands->table);
    for (int k = 0; k < bytes - 1; k++) {
      memset(bands->acc, 0, spec * sizeof(float));
      udsp_conv_mac(&bands->in[ch],
                    bands->spectra + (size_t)k * bands->parts * spec,
                    bands->parts, bands->acc);
      udsp_conv_out(bands->acc, LIN_BLOCK,
                    bands->lo + (size_t)k * 2 * LIN_BLOCK + ch, 2, bands->table,
                    bands->scratch);
    }
  }

  for (uint32_t i = 0; i < 2 * LIN_BLOCK; i++) {
    const uint32_t hist_at =
        (bands->hpos + i / 2 + LIN_BLOCK - bands->c) & bands->hmask;
    const float top = bands->hist[2 * hist_at + i % 2];

    for (int k = 0; k < bytes; k++) {
      const float hi =
          k < bytes - 1 ? bands->lo[(size_t)k * 2 * LIN_BLOCK + i] : top;
      bands->out[(size_t)k * 2 * LIN_BLOCK + i] =
          k ? hi - bands->lo[(size_t)(k - 1) * 2 * LIN_BLOCK + i] : hi;
    }
  }

  bands->hpos = (bands->hpos + LIN_BLOCK) & bands->hmask;
}

static void lin_render(BANDS *bands, const float *io, uint32_t frames) {
  for (uint32_t i = 0; i < frames; i++, bands->at++) {
    for (int k = 0; k < bands->bands; k++) {
      bands->band[k][2 * bands->at] =
          bands->out[(size_t)k * 2 * LIN_BLOCK + 2 * bands->lpos];
      bands->band[k][2 * bands->at + 1] =
          bands->out[(size_t)k * 2 * LIN_BLOCK + 2 * bands->lpos + 1];
    }

    bands->blk[2 * bands->lpos] = io[2 * i];
    bands->blk[2 * bands->lpos + 1] = io[2 * i + 1];

    if (++bands->lpos == LIN_BLOCK) {
      lin_block(bands);
      bands->lpos = 0;
    }
  }
}

static int settled(const BANDS *bands) {
  for (int k = 0; k < bands->bands - 1; k++) {
    if (!udsp_smooth_settled(&bands->split[k])) {
      return 0;
    }
  }

  return 1;
}

static void bands_render(void *state, float *io, uint32_t frames) {
  BANDS *bands = state;
  bands->at = (uint32_t)((io - bands->io) / 2);

  if (bands->lin) {
    lin_render(bands, io, frames);
    return;
  }

  while (frames) {
    if (bands->pos == 0 && !settled(bands)) {
      for (int k = 0; k < DAW_BANDS_N; k++) {
        udsp_smooth_skip(&bands->split[k], DAW_FX_STEP);
      }

      bands_xover(bands);
    }

    /* settled, the rest at once: the same bits as a period at a time */
    const uint32_t frame_count =
        settled(bands) ? frames : daw_fx_chunk(bands->pos, frames);
    float *out[DAW_RACK_BANDS_MAX];

    for (int k = 0; k < DAW_RACK_BANDS_MAX; k++) {
      out[k] = bands->band[k] + (size_t)bands->at * 2;
    }

    udsp_xover_split(&bands->x, io, out, frame_count);
    io += 2 * frame_count;
    bands->at += frame_count;
    frames -= frame_count;
    bands->pos = (bands->pos + frame_count) % DAW_FX_STEP;
  }
}

static const DAW_SPLIT SPLIT_AT = {bands_set, NULL, bands_render, NULL};

static void bands_process(void *state, const DAW_PROCESS *proc) {
  BANDS *bands = state;
  bands->live = 1;
  bands->io = proc->io;
  daw_process_split(state, proc, &SPLIT_AT);
}

const float *daw_bands_out(const void *state, uint32_t idx) {
  const BANDS *bands = state;
  return bands->band[idx < DAW_RACK_BANDS_MAX ? idx : 0];
}

static uint32_t bands_latency(const void *state) {
  const BANDS *bands = state;
  return bands->lin ? bands->c : 0;
}

static uint32_t bands_tail(const void *state) {
  const BANDS *bands = state;
  return bands->lin ? 2 * bands->c + 2 * LIN_BLOCK : bands->rate;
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
