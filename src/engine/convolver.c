#include "convolver.h"

#include <math.h>
#include <string.h>

#include "conv.h"
#include "eq.h"
#include "fft.h"
#include "line.h"
#include "pitch.h"
#include "sinc.h"
#include "smooth.h"

#include "fx.h"
#include "model.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))
#define A DAW_PARAM_AUTOMATE
#define R DAW_PARAM_REBUILD
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG

#define B CONV_BLOCK
#define SPEC UDSP_CONV_SPECTRUM(B)
#define SIZE_MAX_PCT 200
#define PREDELAY_MAX_MS 250
#define MAX_CHANNELS 8

enum { G_IMPULSE, G_OUT };
static const char *const GROUPS[] = {"Impulse", "Output"};

static const DAW_PARAM_INFO INFO[CONV_PARAMS] = {
    {1, "predelay", "ms", 0, PREDELAY_MAX_MS, 0, LIN, NULL, A, G_IMPULSE,
     "pre"},
    {2, "size", "%", 50, SIZE_MAX_PCT, 100, LOG, NULL, R, G_IMPULSE, NULL},
    {3, "start", "%", 0, 100, 0, LIN, NULL, R, G_IMPULSE, NULL},
    {4, "end", "%", 0, 100, 100, LIN, NULL, R, G_IMPULSE, NULL},
    {5, "attack", "ms", 0, 1000, 0, LIN, NULL, R, G_IMPULSE, NULL},
    {6, "decay", "%", 1, 100, 100, LIN, NULL, R, G_IMPULSE, NULL},
    {7, "reverse", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, R, G_IMPULSE, "rev"},
    {8, "width", "%", 0, 200, 100, LIN, NULL, A, G_OUT, NULL},
    {9, "low cut", "Hz", 20, 2000, 20, LOG, NULL, A, G_OUT, "lo cut"},
    {10, "high cut", "Hz", 1000, 20000, 20000, LOG, NULL, A, G_OUT, "hi cut"},
    {11, "gain", "dB", -36, 12, 0, LIN, NULL, A, G_OUT, NULL},
    {12, "dry/wet", "%", 0, 100, 30, LIN, NULL, A, G_OUT, "mix"},
};

typedef struct {
  uint32_t rate, pos;
  int live;
  float p[CONV_PARAMS];
  const DAW_SAMPLE *ir;
  /* the file's channels read (0: no response), the responses kept (1,
   * 2 or 4) and their partitions: at most parts_max, as size() allowed */
  uint32_t channels, layout, frames;
  size_t parts, parts_max, frames_max;
  UDSP_SMOOTH predelay, width, gain, mix; /* frames, fractions, a gain */
  UDSP_EQ_BAND lo, hi;
  int lo_on, hi_on; /* off at the knobs' ends: the wet as it is */
  UDSP_LINE line[2];
  UDSP_CONV_IN in[2];
  UDSP_VSINC vsinc_k;
  /* this block's input (after the predelay) as it comes, the block
   * before's dry (heard a block late, with the wet), the wet the last
   * block made */
  float cin[2 * B], dry[2 * B], wet[2 * B];
  float tmp[2 * B], acc[SPEC], scratch[2 * B];
  /* the rest, carved from mem by layout_mem(): the FFT's table, the
   * sinc's, the predelay lines, the responses' spectra, the inputs'
   * lines and frames, the response in time (interleaved, the file's
   * channels) */
  float *table, *vsinc, *pre[2], *spectra, *lines, *frames2, *resp;
  float mem[];
} CONV;

/* the frames a response can be at most at rate: the file's, stretched
 * to the largest size, capped */
static size_t frames_max(const DAW_SAMPLE *s, uint32_t rate) {
  if (!s || !s->frame_count || !s->rate || !s->channels ||
      s->channels > MAX_CHANNELS) {
    return 0;
  }
  double n = (double)s->frame_count * rate / s->rate * SIZE_MAX_PCT / 100.0;
  const double cap = (double)rate * CONV_MAX_SECONDS;
  return (size_t)(n < cap ? n : cap) + 2;
}

static uint32_t line_floats(uint32_t rate) {
  return udsp_line_size(rate * PREDELAY_MAX_MS / 1000 + 4);
}

/* the floats past the struct, and (with c) where each part goes */
static size_t layout_mem(CONV *c, const DAW_SAMPLE *s, uint32_t rate) {
  const size_t fmax = frames_max(s, rate);
  const size_t parts = fmax ? udsp_conv_parts(fmax, B) : 0;
  const uint32_t ch = fmax ? s->channels : 0;
  const size_t n_ir = ch == 1 ? 1 : ch >= 4 ? 4 : ch ? 2 : 0;
  const size_t sizes[] = {
      UDSP_FFT_TABLE_FLOATS(2 * B),
      udsp_vsinc_floats(UDSP_VSINC_ZEROS),
      line_floats(rate),
      line_floats(rate),
      n_ir * parts * SPEC,
      2 * parts * SPEC,
      2 * 2 * B,
      fmax * ch,
  };
  float **at[] = {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL};
  if (c) {
    float **want[] = {&c->table,   &c->vsinc, &c->pre[0],  &c->pre[1],
                      &c->spectra, &c->lines, &c->frames2, &c->resp};
    memcpy(at, want, sizeof at);
  }
  size_t n = 0;
  for (size_t i = 0; i < N(sizes); i++) {
    if (at[i]) {
      *at[i] = c->mem + n;
    }
    n += sizes[i];
  }
  if (c) {
    c->parts_max = parts;
    c->frames_max = fmax;
    c->channels = ch;
  }
  return n;
}

static size_t conv_size(const DAW_SETUP *s) {
  return sizeof(CONV) + layout_mem(NULL, s->data, s->rate) * sizeof(float);
}

static void conv_init(void *st, const DAW_SETUP *s, const void *data) {
  CONV *c = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  c->rate = s->rate;
  c->ir = data;
  layout_mem(c, data, s->rate);
  udsp_fft_table(c->table, 2 * B);
  udsp_vsinc_init(&c->vsinc_k, UDSP_VSINC_ZEROS, c->vsinc);
  for (int k = 0; k < 2; k++) {
    udsp_line_init(&c->line[k], c->pre[k], line_floats(s->rate));
  }
  udsp_smooth_init(&c->predelay, 0.0f, f);
  udsp_smooth_init(&c->width, 1.0f, f);
  udsp_smooth_init(&c->gain, 1.0f, f);
  udsp_smooth_init(&c->mix, 0.3f, f);
  udsp_eq_reset(&c->lo);
  udsp_eq_reset(&c->hi);
}

static void conv_set(void *st, uint32_t i, float x) {
  CONV *c = st;
  c->p[i] = x;
  switch (i) {
  case CONV_PREDELAY:
    daw_fx_glide(&c->predelay, x * 0.001f * (float)c->rate, c->live);
    break;
  case CONV_WIDTH:
    daw_fx_glide(&c->width, x * 0.01f, c->live);
    break;
  case CONV_LOW_CUT:
    if (!c->lo_on) {
      udsp_eq_reset(&c->lo);
    }
    c->lo_on = x > INFO[i].min;
    udsp_eq_set(&c->lo, UDSP_EQ_LOW_CUT_12, x, 0.7071f, 0.0f, c->rate);
    break;
  case CONV_HIGH_CUT:
    if (!c->hi_on) {
      udsp_eq_reset(&c->hi);
    }
    c->hi_on = x < INFO[i].max;
    udsp_eq_set(&c->hi, UDSP_EQ_HIGH_CUT_12, x, 0.7071f, 0.0f, c->rate);
    break;
  case CONV_GAIN:
    daw_fx_glide(&c->gain, daw_fx_db(x), c->live);
    break;
  case CONV_MIX:
    daw_fx_glide(&c->mix, x * 0.01f, c->live);
    break;
  default: /* the response's: prepare() reads them */
    break;
  }
}

/* --- the response ------------------------------------------------------ */

/* the file's [start, end) read at the project's rate, stretched by size,
 * into c->resp (the file's channels interleaved); its frames */
static uint32_t resample(CONV *c) {
  const DAW_SAMPLE *s = c->ir;
  const uint32_t ch = c->channels;
  uint64_t a = (uint64_t)((double)s->frame_count * c->p[CONV_START] * 0.01);
  uint64_t b = (uint64_t)((double)s->frame_count * c->p[CONV_END] * 0.01);
  if (b > s->frame_count) {
    b = s->frame_count;
  }
  if (a >= b) { /* an end before the start: its one frame */
    a = b ? b - 1 : 0;
    b = a + 1;
  }
  const double speed = (double)s->rate / c->rate / (c->p[CONV_SIZE] * 0.01);
  const uint64_t step = (uint64_t)(speed * (double)UDSP_VSINC_ONE + 0.5);
  double out = (double)(b - a) / speed;
  if (out > (double)c->frames_max) {
    out = (double)c->frames_max;
  }
  const uint32_t n = out < 1.0 ? 1u : (uint32_t)out;
  udsp_vsinc_run(&c->vsinc_k, s->frames + a * ch, ch, 0, (size_t)(b - a), 0, 0,
                 step, c->resp, ch, n);
  return n;
}

static void shape(CONV *c, uint32_t n) {
  const uint32_t ch = c->channels;
  if (c->p[CONV_REVERSE] >= 0.5f) {
    for (uint32_t i = 0, j = n - 1; i < j; i++, j--) {
      for (uint32_t k = 0; k < ch; k++) {
        float t = c->resp[i * ch + k];
        c->resp[i * ch + k] = c->resp[j * ch + k];
        c->resp[j * ch + k] = t;
      }
    }
  }
  /* decay: -60 dB at the end at 50 %, none at 100 %, an exponential */
  const double d = c->p[CONV_DECAY] * 0.01;
  const double per =
      d < 1.0 ? -(60.0 / 6.020599913279624) / n * (1.0 / d - 1.0) : 0.0;
  const double att = c->p[CONV_ATTACK] * 0.001 * c->rate;
  for (uint32_t i = 0; (per != 0.0 || att >= 1.0) && i < n; i++) {
    double g = per != 0.0 ? udsp_exp2(per * i) : 1.0;
    g *= i < att ? i / att : 1.0;
    for (uint32_t k = 0; k < ch; k++) {
      c->resp[i * ch + k] *= (float)g;
    }
  }
}

/* the responses' channels: which output each feeds (true stereo's
 * left to left, left to right, right to left, right to right) */
static void normalise(CONV *c, uint32_t n) {
  const uint32_t ch = c->channels;
  double e[2] = {0.0, 0.0};
  for (uint32_t i = 0; i < n; i++) {
    for (uint32_t k = 0; k < c->layout; k++) {
      const double x = c->resp[i * ch + k];
      /* mono feeds both; stereo k feeds k; true stereo k feeds k & 1 */
      e[c->layout == 4 ? k & 1 : c->layout == 2 ? k : 0] += x * x;
    }
  }
  const double top = e[0] > e[1] ? e[0] : e[1];
  if (top <= 0.0) {
    return;
  }
  const float g = (float)(1.0 / sqrt(top));
  for (uint32_t i = 0; i < n * ch; i++) {
    c->resp[i] *= g;
  }
}

static void conv_prepare(void *st) {
  CONV *c = st;
  c->parts = 0;
  c->layout = c->channels == 1 ? 1 : c->channels >= 4 ? 4 : c->channels ? 2 : 0;
  if (!c->layout) {
    return;
  }
  const uint32_t n = resample(c);
  shape(c, n);
  normalise(c, n);
  c->frames = n;
  c->parts = udsp_conv_parts(n, B);
  for (uint32_t k = 0; k < c->layout; k++) {
    udsp_conv_ir(c->resp + k, n, c->channels, B,
                 c->spectra + k * c->parts * SPEC, c->table, c->scratch);
  }
  for (int k = 0; k < 2; k++) {
    udsp_conv_in_init(&c->in[k], B, c->parts, c->lines + k * c->parts * SPEC,
                      c->frames2 + k * 2 * B);
  }
}

uint32_t daw_convolver_frames(const void *st, uint32_t *layout) {
  const CONV *c = st;
  if (layout) {
    *layout = c->parts ? c->layout : 0;
  }
  return c->parts ? c->frames : 0;
}

/* --- processing -------------------------------------------------------- */

/* the block in c->cin through the responses into c->wet */
static void convolve(CONV *c) {
  if (!c->parts) {
    memset(c->wet, 0, sizeof c->wet);
    return;
  }
  const size_t P = c->parts;
  const float *h = c->spectra;
  udsp_conv_in_push(&c->in[0], c->cin, 2, c->table);
  udsp_conv_in_push(&c->in[1], c->cin + 1, 2, c->table);
  /* the spectra each output sums: mono h0 / h0, stereo h0 / h1, true
   * stereo h0 + h2 / h1 + h3 */
  const float *to_l = h, *to_r = c->layout == 1 ? h : h + P * SPEC;
  const float *cross_l = c->layout == 4 ? h + 2 * P * SPEC : NULL;
  const float *self_r = c->layout == 4 ? h + 3 * P * SPEC : to_r;
  memset(c->acc, 0, sizeof c->acc);
  udsp_conv_mac(&c->in[0], to_l, P, c->acc);
  if (cross_l) {
    udsp_conv_mac(&c->in[1], cross_l, P, c->acc);
  }
  udsp_conv_out(c->acc, B, c->wet, 2, c->table, c->scratch);
  memset(c->acc, 0, sizeof c->acc);
  udsp_conv_mac(&c->in[1], self_r, P, c->acc);
  if (cross_l) {
    udsp_conv_mac(&c->in[0], to_r, P, c->acc);
  }
  udsp_conv_out(c->acc, B, c->wet + 1, 2, c->table, c->scratch);
}

/* the predelay's line at d frames (0: the frame just pushed) */
static float delayed(const UDSP_LINE *l, float d) {
  if (d < 1.0f) {
    return udsp_line_tap(l, 1) * (1.0f - d) + udsp_line_tap(l, 2) * d;
  }
  return udsp_line_read(l, d + 1.0f);
}

static void conv_render(void *st, float *io, uint32_t frames) {
  CONV *c = st;
  while (frames) {
    const uint32_t k = B - c->pos < frames ? B - c->pos : frames;
    float *cin = c->cin + 2 * c->pos, *dry = c->dry + 2 * c->pos;
    float *w = c->tmp;
    memcpy(w, c->wet + 2 * c->pos, 2 * k * sizeof(float));
    for (uint32_t i = 0; i < k; i++) {
      const float d = udsp_smooth_next(&c->predelay);
      udsp_line_push(&c->line[0], io[2 * i]);
      udsp_line_push(&c->line[1], io[2 * i + 1]);
      cin[2 * i] = delayed(&c->line[0], d);
      cin[2 * i + 1] = delayed(&c->line[1], d);
      /* the wet's width, mid / side */
      const float m = 0.5f * (w[2 * i] + w[2 * i + 1]);
      const float s =
          0.5f * (w[2 * i] - w[2 * i + 1]) * udsp_smooth_next(&c->width);
      w[2 * i] = m + s;
      w[2 * i + 1] = m - s;
    }
    if (c->lo_on) {
      udsp_eq_stereo(&c->lo, w, k);
    }
    if (c->hi_on) {
      udsp_eq_stereo(&c->hi, w, k);
    }
    for (uint32_t i = 0; i < k; i++) {
      const float g = udsp_smooth_next(&c->gain), m = udsp_smooth_next(&c->mix);
      for (int ch = 0; ch < 2; ch++) {
        const float x = io[2 * i + ch];
        io[2 * i + ch] = dry[2 * i + ch] * (1.0f - m) + w[2 * i + ch] * g * m;
        dry[2 * i + ch] = x;
      }
    }
    io += 2 * k;
    frames -= k;
    c->pos += k;
    if (c->pos == B) {
      convolve(c);
      c->pos = 0;
    }
  }
}

static const DAW_SPLIT SPLIT = {conv_set, NULL, conv_render};

static void conv_process(void *st, const DAW_PROCESS *p) {
  ((CONV *)st)->live = 1;
  daw_process_split(st, p, &SPLIT);
}

static uint32_t conv_latency(const void *st) {
  (void)st;
  return B;
}

/* the response and the predelay, after the block it waits */
static uint32_t conv_tail(const void *st) {
  const CONV *c = st;
  return (uint32_t)(c->parts * B) +
         (uint32_t)(c->p[CONV_PREDELAY] * 0.001f * (float)c->rate);
}

/* the response, drawn as heard, opening the Impulses when clicked */
static const DAW_PICTURE PICTURES[] = {{G_IMPULSE, DAW_PICTURE_SAMPLE, 0}};

const DAW_DEVICE_TYPE daw_convolver_type = {
    .id = "daw.convolver",
    .name = "Convolver",
    .role = DAW_ROLE_EFFECT,
    .n_params = CONV_PARAMS,
    .params = INFO,
    .size = conv_size,
    .init = conv_init,
    .set_param = conv_set,
    .process = conv_process,
    .latency = conv_latency,
    .tail = conv_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .prepare = conv_prepare,
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};
