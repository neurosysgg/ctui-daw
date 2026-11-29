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

#define FORMANT(i)                                                             \
  {20 + 2 * (i),                                                               \
   "formant" #i " freq",                                                       \
   "Hz",                                                                       \
   20,                                                                         \
   20000,                                                                      \
   1000,                                                                       \
   LOG,                                                                        \
   NULL,                                                                       \
   A,                                                                          \
   G_FIL,                                                                      \
   "f" #i},                                                                    \
  {                                                                            \
    21 + 2 * (i), "formant" #i " q", "", 0.5f, 40, 10, LOG, NULL, A, G_FIL,    \
        "q" #i                                                                 \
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

static size_t sfx_size(const DAW_SETUP *s) {
  return sizeof(SFX) + 2 * (size_t)ring(s->rate) * sizeof(float);
}

static void eq_band(SFX *f, UDSP_EQ_BAND *b, UDSP_EQ_SHAPE shape, int at) {
  udsp_eq_set(b, shape, f->p[at], f->p[at + 2], f->p[at + 1], f->rate);
}

static void bank_band(SFX *f, int k) {
  udsp_eq_set(&f->bank[k], UDSP_EQ_BAND_PASS, f->p[SFX_FORMANT + 2 * k],
              f->p[SFX_FORMANT + 2 * k + 1], 0.0f, f->rate);
}

static float comb_delay(const SFX *f) {
  return (float)f->rate / f->p[SFX_COMB_FREQ];
}

static void sfx_set(void *st, uint32_t i, float x) {
  SFX *f = st;
  f->p[i] = x;
  if (i == SFX_DIST_MIX) {
    daw_fx_glide(&f->dist_mix, x * 0.01f, f->live);
  } else if (i == SFX_FIL_MIX) {
    daw_fx_glide(&f->fil_mix, x * 0.01f, f->live);
  } else if (i == SFX_OUTPUT) {
    daw_fx_glide(&f->out, daw_fx_db(x), f->live);
  } else if (i == SFX_COMB_FREQ) {
    daw_fx_glide(&f->delay, comb_delay(f), f->live);
  } else if (i >= SFX_LO_FREQ && i <= SFX_LO_Q) {
    eq_band(f, &f->lo, UDSP_EQ_LOW_SHELF, SFX_LO_FREQ);
  } else if (i >= SFX_HI_FREQ && i <= SFX_HI_Q) {
    eq_band(f, &f->hi, UDSP_EQ_HIGH_SHELF, SFX_HI_FREQ);
  } else if (i >= SFX_FORMANT && i < SFX_FORMANT_GAIN) {
    bank_band(f, (int)(i - SFX_FORMANT) / 2);
  }
}

static void sfx_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  SFX *f = st;
  f->rate = s->rate;
  f->n = 1;
  const uint32_t frames = daw_fx_smooth_frames(s->rate), size = ring(s->rate);
  udsp_smooth_init(&f->dist_mix, 1.0f, frames);
  udsp_smooth_init(&f->fil_mix, 1.0f, frames);
  udsp_smooth_init(&f->out, 1.0f, frames);
  udsp_smooth_init(&f->delay, 1.0f, frames);
  for (int c = 0; c < 2; c++) {
    udsp_line_init(&f->line[c], f->buf + (size_t)c * size, size);
  }
  udsp_eq_reset(&f->lo);
  udsp_eq_reset(&f->hi);
  for (int k = 0; k < SFX_FORMANTS; k++) {
    udsp_eq_reset(&f->bank[k]);
  }
  for (uint32_t i = 0; i < SFX_PARAMS; i++) {
    sfx_set(f, i, INFO[i].def);
  }
}

/* Serum's mix: wet 1/2 - cos(pi m) / 2, dry 1 - wet^2 */
static float wet_of(float m) {
  return (float)(0.5 - 0.5 * udsp_sin_pi((double)m + 0.5));
}

/* each module's output held to +-4, as Serum's are */
static void clip4(float *io, uint32_t n) {
  for (uint32_t i = 0; i < 2 * n; i++) {
    io[i] = io[i] > 4.0f ? 4.0f : io[i] < -4.0f ? -4.0f : io[i];
  }
}

/* the frames a chunk holds at most: the bank's copies on the stack */
#define CHUNK 128

static void distortion(SFX *f, float *io, uint32_t n) {
  const uint32_t hold = (uint32_t)(f->p[SFX_HOLD] < 1 ? 1 : f->p[SFX_HOLD]);
  for (uint32_t i = 0; i < n; i++) {
    if (f->n == 0 || !f->started) {
      f->held[0] = io[2 * i];
      f->held[1] = io[2 * i + 1];
      f->started = 1;
    }
    f->n = f->n + 1 >= hold ? 0 : f->n + 1;
    const float w = wet_of(udsp_smooth_next(&f->dist_mix)), d = 1.0f - w * w;
    io[2 * i] = d * io[2 * i] + w * f->held[0];
    io[2 * i + 1] = d * io[2 * i + 1] + w * f->held[1];
  }
}

static void comb(SFX *f, float *io, uint32_t n) {
  for (uint32_t i = 0; i < n; i++) {
    const float t = udsp_smooth_next(&f->delay) + 1.0f;
    const float w = wet_of(udsp_smooth_next(&f->fil_mix)), d = 1.0f - w * w;
    for (int c = 0; c < 2; c++) {
      UDSP_LINE *l = &f->line[c];
      const float x = io[2 * i + c];
      const float y = 0.5f * (udsp_line_tap(l, 1) + udsp_line_read(l, t));
      udsp_line_push(l, x);
      io[2 * i + c] = d * x + w * y;
    }
  }
}

static void bank(SFX *f, float *io, uint32_t n) {
  float sum[2 * CHUNK], tmp[2 * CHUNK];
  for (uint32_t i = 0; i < 2 * n; i++) {
    sum[i] = 0.0f;
  }
  for (int k = 0; k < SFX_FORMANTS; k++) {
    for (uint32_t i = 0; i < 2 * n; i++) {
      tmp[i] = io[i];
    }
    udsp_eq_stereo(&f->bank[k], tmp, n);
    for (uint32_t i = 0; i < 2 * n; i++) {
      sum[i] += tmp[i];
    }
  }
  const float g = daw_fx_db(f->p[SFX_FORMANT_GAIN]);
  for (uint32_t i = 0; i < n; i++) {
    const float w = wet_of(udsp_smooth_next(&f->fil_mix)), d = 1.0f - w * w;
    io[2 * i] = d * io[2 * i] + w * g * sum[2 * i];
    io[2 * i + 1] = d * io[2 * i + 1] + w * g * sum[2 * i + 1];
  }
}

static void sfx_render(void *st, float *io, uint32_t frames) {
  SFX *f = st;
  for (uint32_t at = 0; at < frames; at += CHUNK) {
    const uint32_t n = frames - at < CHUNK ? frames - at : CHUNK;
    float *x = io + 2 * at;
    if (f->p[SFX_DIST_ON] >= 0.5f) {
      distortion(f, x, n);
      clip4(x, n);
    }
    if (f->p[SFX_EQ_ON] >= 0.5f) {
      udsp_eq_stereo(&f->lo, x, n);
      udsp_eq_stereo(&f->hi, x, n);
      clip4(x, n);
    }
    if (f->p[SFX_FIL_ON] >= 0.5f) {
      if ((int)f->p[SFX_FIL_TYPE] == SFX_BANK) {
        bank(f, x, n);
      } else {
        comb(f, x, n);
      }
      clip4(x, n);
    }
    for (uint32_t i = 0; i < n; i++) {
      const float g = udsp_smooth_next(&f->out);
      x[2 * i] *= g;
      x[2 * i + 1] *= g;
    }
  }
}

static const DAW_SPLIT SPLIT = {sfx_set, NULL, sfx_render, NULL};

static void sfx_process(void *st, const DAW_PROCESS *p) {
  SFX *f = st;
  f->live = 1;
  daw_process_split(st, p, &SPLIT);
}

/* the comb's period, and the band-passes' ringing */
static uint32_t sfx_tail(const void *st) {
  const SFX *f = st;
  return (uint32_t)comb_delay(f) + f->rate / 10;
}

int daw_multifx_response(const float *params, uint32_t rate, int n, float lo_hz,
                         float hi_hz, float *db) {
  const DAW_SETUP setup = {.rate = rate, .max_block = DAW_MAX_BLOCK};
  enum { L = DAW_MULTIFX_RESPONSE };
  SFX *f = calloc(1, sfx_size(&setup));
  float *x = calloc(2 * L, sizeof *x), *re = calloc(L, sizeof *re),
        *im = calloc(L, sizeof *im);
  if (!f || !x || !re || !im || n < 1 || !(lo_hz > 0.0f) || hi_hz <= lo_hz) {
    free(f);
    free(x);
    free(re);
    free(im);
    return 0;
  }
  sfx_init(f, &setup, NULL);
  for (uint32_t i = 0; i < SFX_PARAMS; i++) {
    sfx_set(f, i, params[i]);
  }
  f->p[SFX_DIST_ON] = 0.0f;
  x[0] = x[1] = 1.0f;
  sfx_render(f, x, L);
  for (uint32_t i = 0; i < L; i++) {
    re[i] = x[2 * i];
  }
  udsp_fft_forward(re, im, L);
  const double span = log((double)hi_hz / lo_hz), bin = (double)rate / L;
  for (int k = 0; k < n; k++) {
    const double f0 = lo_hz * exp(span * k / n),
                 f1 = lo_hz * exp(span * (k + 1.0) / n);
    int b0 = (int)floor(f0 / bin), b1 = (int)ceil(f1 / bin);
    b0 = b0 < 0 ? 0 : b0;
    b1 = b1 > L / 2 ? L / 2 : b1;
    double top = 0.0;
    if (b1 <= b0 + 1) {
      /* narrower than a bin: between the two around it */
      const double at = 0.5 * (f0 + f1) / bin;
      const int i0 = (int)at < L / 2 ? (int)at : L / 2 - 1;
      const double t = at - i0;
      const double m0 = sqrt((double)re[i0] * re[i0] + (double)im[i0] * im[i0]),
                   m1 = sqrt((double)re[i0 + 1] * re[i0 + 1] +
                             (double)im[i0 + 1] * im[i0 + 1]);
      top = m0 + (m1 - m0) * t;
    }
    for (int b = b0; b < b1 && b1 > b0 + 1; b++) {
      const double m = sqrt((double)re[b] * re[b] + (double)im[b] * im[b]);
      top = m > top ? m : top;
    }
    db[k] = top > 0.0 ? (float)(20.0 * log10(top)) : -INFINITY;
  }
  free(f);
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
