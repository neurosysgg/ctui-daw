#include "multifx.h"

#include <math.h>
#include <stdlib.h>

#include "base/fft.h"
#include "base/trig.h"
#include "fx.h"
#include "fx/eq.h"
#include "fx/line.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE
#define INT DAW_SCALE_INT

static const char *const GROUPS[] = {"Distortion", "EQ", "Filter", "Out"};
enum { G_DIST, G_EQ, G_FIL, G_OUT };
static const char *const TYPES[SFX_TYPES] = {"Flg +", "formants"};

/* the lowest comb frequency, Hz: Serum's knob at 0 */
#define COMB_LO 8.0f

#define FORMANT(formant)                                                       \
  {20 + 2 * (formant),                                                         \
   "formant" #formant " freq",                                                 \
   "Hz",                                                                       \
   20,                                                                         \
   20000,                                                                      \
   1000,                                                                       \
   LOG,                                                                        \
   NULL,                                                                       \
   A,                                                                          \
   G_FIL,                                                                      \
   "f" #formant},                                                              \
  {                                                                            \
    21 + 2 * (formant), "formant" #formant " q", "", 0.5f, 40, 10, LOG, NULL,  \
        A, G_FIL, "q" #formant                                                 \
  }

static const DAW_PARAM_INFO INFO[SFX_PARAMS] = {
    {1, "dist on", "", 0, 1, 0, TOGGLE, NULL, A, G_DIST, "on"},
    {2, "hold", "frames", 1, 128, 1, INT, NULL, A, G_DIST, NULL},
    {3, "dist mix", "%", 0, 100, 100, LIN, NULL, A, G_DIST, "mix"},
    {4, "eq on", "", 0, 1, 0, TOGGLE, NULL, A, G_EQ, "on"},
    {5, "low freq", "Hz", 20, 20000, 210, LOG, NULL, A, G_EQ, "lo f"},
    {6, "low gain", "dB", -24, 24, 0, LIN, NULL, A, G_EQ, "lo g"},
    {7, "low q", "", 0.1f, 10, 0.4f, LOG, NULL, A, G_EQ, "lo q"},
    {8, "high freq", "Hz", 20, 20000, 2041, LOG, NULL, A, G_EQ, "hi f"},
    {9, "high gain", "dB", -24, 24, 0, LIN, NULL, A, G_EQ, "hi g"},
    {10, "high q", "", 0.1f, 10, 0.4f, LOG, NULL, A, G_EQ, "hi q"},
    {11, "filter on", "", 0, 1, 0, TOGGLE, NULL, A, G_FIL, "on"},
    {12, "filter type", "", 0, SFX_TYPES - 1, 0, LIST, TYPES, A, G_FIL, "type"},
    {13, "filter mix", "%", 0, 100, 100, LIN, NULL, A, G_FIL, "mix"},
    {14, "comb freq", "Hz", COMB_LO, 13300, 330, LOG, NULL, A, G_FIL, "freq"},
    FORMANT(1),
    FORMANT(2),
    FORMANT(3),
    FORMANT(4),
    FORMANT(5),
    {40, "formant gain", "dB", -12, 12, 0, LIN, NULL, A, G_FIL, "gain"},
    {41, "output", "dB", -24, 12, 0, LIN, NULL, A, G_OUT, "out"},
};

typedef struct {
  uint32_t rate;
  int live;
  float p[SFX_PARAMS];
  /* the Distortion's hold: frames into it, the values held (the first
   * at the first frame, the next a frame early: Serum's start) */
  uint32_t n;
  int started;
  float held[2];
  UDSP_EQ_BAND lo, hi, bank[SFX_FORMANTS];
  UDSP_SMOOTH dist_mix, fil_mix, out, delay;
  UDSP_LINE line[2];
  float buf[]; /* the comb's two rings */
} SFX;

static uint32_t ring(uint32_t rate) {
  return udsp_line_size((uint32_t)((float)rate / COMB_LO) + 4);
}

static size_t sfx_size(const DAW_SETUP *setup) {
  return sizeof(SFX) + 2 * (size_t)ring(setup->rate) * sizeof(float);
}

static void eq_band(SFX *multifx, UDSP_EQ_BAND *eq_band, UDSP_EQ_SHAPE shape,
                    int at) {
  udsp_eq_set(eq_band, shape, multifx->p[at], multifx->p[at + 2],
              multifx->p[at + 1], multifx->rate);
}

static void bank_band(SFX *multifx, int idx) {
  udsp_eq_set(&multifx->bank[idx], UDSP_EQ_BAND_PASS,
              multifx->p[SFX_FORMANT + 2 * idx],
              multifx->p[SFX_FORMANT + 2 * idx + 1], 0.0f, multifx->rate);
}

static float comb_delay(const SFX *multifx) {
  return (float)multifx->rate / multifx->p[SFX_COMB_FREQ];
}

static void sfx_set(void *state, uint32_t i, float x) {
  SFX *multifx = state;
  multifx->p[i] = x;

  if (i == SFX_DIST_MIX) {
    daw_fx_glide(&multifx->dist_mix, x * 0.01f, multifx->live);
  }

  else if (i == SFX_FIL_MIX) {
    daw_fx_glide(&multifx->fil_mix, x * 0.01f, multifx->live);
  }

  else if (i == SFX_OUTPUT) {
    daw_fx_glide(&multifx->out, daw_fx_db(x), multifx->live);
  }

  else if (i == SFX_COMB_FREQ) {
    daw_fx_glide(&multifx->delay, comb_delay(multifx), multifx->live);
  }

  else if (i >= SFX_LO_FREQ && i <= SFX_LO_Q) {
    eq_band(multifx, &multifx->lo, UDSP_EQ_LOW_SHELF, SFX_LO_FREQ);
  }

  else if (i >= SFX_HI_FREQ && i <= SFX_HI_Q) {
    eq_band(multifx, &multifx->hi, UDSP_EQ_HIGH_SHELF, SFX_HI_FREQ);
  }

  else if (i >= SFX_FORMANT && i < SFX_FORMANT_GAIN) {
    bank_band(multifx, (int)(i - SFX_FORMANT) / 2);
  }
}

static void sfx_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  SFX *multifx = state;

  multifx->rate = setup->rate;
  multifx->n = 1;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);
  const uint32_t size = ring(setup->rate);

  udsp_smooth_init(&multifx->dist_mix, 1.0f, frames);
  udsp_smooth_init(&multifx->fil_mix, 1.0f, frames);
  udsp_smooth_init(&multifx->out, 1.0f, frames);
  udsp_smooth_init(&multifx->delay, 1.0f, frames);

  for (int c = 0; c < 2; c++) {
    udsp_line_init(&multifx->line[c], multifx->buf + (size_t)c * size, size);
  }

  udsp_eq_reset(&multifx->lo);
  udsp_eq_reset(&multifx->hi);

  for (int k = 0; k < SFX_FORMANTS; k++) {
    udsp_eq_reset(&multifx->bank[k]);
  }

  for (uint32_t i = 0; i < SFX_PARAMS; i++) {
    sfx_set(multifx, i, INFO[i].def);
  }
}

/* Serum's mix: wet 1/2 - cos(pi `mix`) / 2, dry 1 - wet^2 */
static float wet_of(float mix) {
  return (float)(0.5 - 0.5 * udsp_sin_pi((double)mix + 0.5));
}

/* each module's output held to +-4, as Serum's are */
static void clip4(float *io, uint32_t count) {
  for (uint32_t i = 0; i < 2 * count; i++) {
    io[i] = io[i] > 4.0f ? 4.0f : io[i] < -4.0f ? -4.0f : io[i];
  }
}

/* the frames a chunk holds at most: the bank's copies on the stack */
#define CHUNK 128

static void distortion(SFX *multifx, float *io, uint32_t count) {
  const uint32_t hold =
      (uint32_t)(multifx->p[SFX_HOLD] < 1 ? 1 : multifx->p[SFX_HOLD]);
  for (uint32_t i = 0; i < count; i++) {
    if (multifx->n == 0 || !multifx->started) {
      multifx->held[0] = io[2 * i];
      multifx->held[1] = io[2 * i + 1];
      multifx->started = 1;
    }

    multifx->n = multifx->n + 1 >= hold ? 0 : multifx->n + 1;
    const float w = wet_of(udsp_smooth_next(&multifx->dist_mix));
    const float dry = 1.0f - w * w;

    io[2 * i] = dry * io[2 * i] + w * multifx->held[0];
    io[2 * i + 1] = dry * io[2 * i + 1] + w * multifx->held[1];
  }
}

static void comb(SFX *multifx, float *io, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    const float t = udsp_smooth_next(&multifx->delay) + 1.0f;
    const float w = wet_of(udsp_smooth_next(&multifx->fil_mix));
    const float dry = 1.0f - w * w;

    for (int c = 0; c < 2; c++) {
      UDSP_LINE *line = &multifx->line[c];
      const float x = io[2 * i + c];
      const float y = 0.5f * (udsp_line_tap(line, 1) + udsp_line_read(line, t));

      udsp_line_push(line, x);
      io[2 * i + c] = dry * x + w * y;
    }
  }
}

static void bank(SFX *multifx, float *io, uint32_t count) {
  float sum[2 * CHUNK];
  float tmp[2 * CHUNK];

  for (uint32_t i = 0; i < 2 * count; i++) {
    sum[i] = 0.0f;
  }

  for (int k = 0; k < SFX_FORMANTS; k++) {
    for (uint32_t i = 0; i < 2 * count; i++) {
      tmp[i] = io[i];
    }

    udsp_eq_stereo(&multifx->bank[k], tmp, count);
    for (uint32_t i = 0; i < 2 * count; i++) {
      sum[i] += tmp[i];
    }
  }

  const float gain = daw_fx_db(multifx->p[SFX_FORMANT_GAIN]);
  for (uint32_t i = 0; i < count; i++) {
    const float w = wet_of(udsp_smooth_next(&multifx->fil_mix));
    const float dry = 1.0f - w * w;

    io[2 * i] = dry * io[2 * i] + w * gain * sum[2 * i];
    io[2 * i + 1] = dry * io[2 * i + 1] + w * gain * sum[2 * i + 1];
  }
}

static void sfx_render(void *state, float *io, uint32_t frames) {
  SFX *multifx = state;
  for (uint32_t at = 0; at < frames; at += CHUNK) {
    const uint32_t part = frames - at < CHUNK ? frames - at : CHUNK;
    float *x = io + 2 * at;

    if (multifx->p[SFX_DIST_ON] >= 0.5f) {
      distortion(multifx, x, part);
      clip4(x, part);
    }

    if (multifx->p[SFX_EQ_ON] >= 0.5f) {
      udsp_eq_stereo(&multifx->lo, x, part);
      udsp_eq_stereo(&multifx->hi, x, part);
      clip4(x, part);
    }

    if (multifx->p[SFX_FIL_ON] >= 0.5f) {
      if ((int)multifx->p[SFX_FIL_TYPE] == SFX_BANK) {
        bank(multifx, x, part);
      }

      else {
        comb(multifx, x, part);
      }

      clip4(x, part);
    }

    for (uint32_t i = 0; i < part; i++) {
      const float gain = udsp_smooth_next(&multifx->out);
      x[2 * i] *= gain;
      x[2 * i + 1] *= gain;
    }
  }
}

static const DAW_SPLIT SPLIT = {sfx_set, NULL, sfx_render, NULL};

static void sfx_process(void *state, const DAW_PROCESS *proc) {
  SFX *multifx = state;
  multifx->live = 1;
  daw_process_split(state, proc, &SPLIT);
}

/* the comb's period, and the band-passes' ringing */
static uint32_t sfx_tail(const void *state) {
  const SFX *multifx = state;
  return (uint32_t)comb_delay(multifx) + multifx->rate / 10;
}

int daw_multifx_response(const float *params, uint32_t rate, int count,
                         float lo_hz, float hi_hz, float *db) {
  const DAW_SETUP setup = {.rate = rate, .max_block = DAW_MAX_BLOCK};
  enum { L = DAW_MULTIFX_RESPONSE };
  SFX *multifx = calloc(1, sfx_size(&setup));
  float *x = calloc(2 * L, sizeof *x);
  float *re = calloc(L, sizeof *re);
  float *im = calloc(L, sizeof *im);

  if (!multifx || !x || !re || !im || count < 1 || !(lo_hz > 0.0f) ||
      hi_hz <= lo_hz) {
    free(multifx);
    free(x);
    free(re);
    free(im);

    return 0;
  }

  sfx_init(multifx, &setup, NULL);
  for (uint32_t i = 0; i < SFX_PARAMS; i++) {
    sfx_set(multifx, i, params[i]);
  }

  multifx->p[SFX_DIST_ON] = 0.0f;
  x[0] = x[1] = 1.0f;
  sfx_render(multifx, x, L);

  for (uint32_t i = 0; i < L; i++) {
    re[i] = x[2 * i];
  }

  udsp_fft_forward(re, im, L);
  const double span = log((double)hi_hz / lo_hz);
  const double bin = (double)rate / L;

  for (int k = 0; k < count; k++) {
    const double f0 = lo_hz * exp(span * k / count);
    const double f1 = lo_hz * exp(span * (k + 1.0) / count);
    int b0 = (int)floor(f0 / bin);
    int b1 = (int)ceil(f1 / bin);

    b0 = b0 < 0 ? 0 : b0;
    b1 = b1 > L / 2 ? L / 2 : b1;
    double top = 0.0;

    if (b1 <= b0 + 1) {
      /* narrower than a bin: between the two around it */
      const double at = 0.5 * (f0 + f1) / bin;
      const int i0 = (int)at < L / 2 ? (int)at : L / 2 - 1;
      const double t = at - i0;
      const double m0 = sqrt((double)re[i0] * re[i0] + (double)im[i0] * im[i0]);
      const double m1 = sqrt((double)re[i0 + 1] * re[i0 + 1] +
                             (double)im[i0 + 1] * im[i0 + 1]);

      top = m0 + (m1 - m0) * t;
    }

    for (int b = b0; b < b1 && b1 > b0 + 1; b++) {
      const double m = sqrt((double)re[b] * re[b] + (double)im[b] * im[b]);
      top = m > top ? m : top;
    }

    db[k] = top > 0.0 ? (float)(20.0 * log10(top)) : -INFINITY;
  }

  free(multifx);
  free(x);
  free(re);
  free(im);

  return 1;
}

static const uint32_t HANDLES[] = {
    SFX_LO_FREQ,     SFX_LO_GAIN,    SFX_HI_FREQ,     SFX_HI_GAIN,
    SFX_COMB_FREQ,   SFX_FORMANT,    SFX_FORMANT + 2, SFX_FORMANT + 4,
    SFX_FORMANT + 6, SFX_FORMANT + 8};
static const DAW_PICTURE PICTURES[] = {
    {G_EQ, DAW_PICTURE_RESPONSE, 0, 2, HANDLES, N(HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_multifx_type = {
    .id = "daw.multifx",
    .name = "Multi FX",
    .role = DAW_ROLE_EFFECT,
    .n_params = SFX_PARAMS,
    .params = INFO,
    .size = sfx_size,
    .init = sfx_init,
    .set_param = sfx_set,
    .process = sfx_process,
    .tail = sfx_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};
