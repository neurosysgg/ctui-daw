#include "convolver.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "base/fft.h"
#include "fx/conv.h"
#include "fx/eq.h"
#include "fx/line.h"
#include "offline/irfb.h"
#include "offline/sinc.h"
#include "offline/stretch.h"
#include "synth/pitch.h"
#include "synth/smooth.h"

#include "engine/model.h"
#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))
#define A DAW_PARAM_AUTOMATE
#define R DAW_PARAM_REBUILD
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG

#define B CONV_BLOCK
#define HEAD CONV_HEAD
#define STAGES 3
#define STRETCH_MAX_PCT 400
#define PREDELAY_MAX_MS 250
#define MAX_CHANNELS 8
/* tone: a tilt of TONE_DB an octave at +-100 % round TONE_HZ, flat below
 * TONE_FLOOR_HZ, minimum phase (Kilohearts' Convolver's, measured
 * through the plugin: within -23..-40 dB of its responses;
 * notes/render-tests.md) -- and the frames it rings on past the response
 * (at -100 % its -60 dB is ~200 ms, the floor's corner) */
#define TONE_HZ 700.0
#define TONE_DB 4.0
#define TONE_FLOOR_HZ 25.0
#define TONE_TAIL_MS 200

/* the partitioned stages after the head: each one's partitions start at
 * its own block's offset (the frames ahead of them cover its latency) and
 * run to the next one's, the last to the response's end */
static const uint32_t BLOCK[STAGES] = {HEAD, CONV_MID, B};

enum { G_IMPULSE, G_OUT };
static const char *const GROUPS[] = {"Impulse", "Output"};

static const DAW_PARAM_INFO INFO[CONV_PARAMS] = {
    {1, "predelay", "ms", 0, PREDELAY_MAX_MS, 0, LIN, NULL, A, G_IMPULSE,
     "pre"},
    {2, "stretch", "%", 25, STRETCH_MAX_PCT, 100, LOG, NULL, R, G_IMPULSE,
     NULL},
    {13, "pitch", "st", -24, 24, 0, LIN, NULL, R, G_IMPULSE, NULL},
    {3, "start", "%", 0, 100, 0, LIN, NULL, R, G_IMPULSE, NULL},
    {4, "end", "%", 0, 100, 100, LIN, NULL, R, G_IMPULSE, NULL},
    {5, "attack", "ms", 0, 1000, 0, LIN, NULL, R, G_IMPULSE, NULL},
    {6, "decay", "%", 1, 100, 100, LIN, NULL, R, G_IMPULSE, NULL},
    {15, "fade out", "%", 0, 100, 0, LIN, NULL, R, G_IMPULSE, "fade"},
    {7, "reverse", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, R, G_IMPULSE, "rev"},
    {14, "feedback", "%", -100, 100, 0, LIN, NULL, R, G_IMPULSE, "fb"},
    {16, "tone", "%", -100, 100, 0, LIN, NULL, R, G_IMPULSE, NULL},
    {8, "width", "%", 0, 200, 100, LIN, NULL, A, G_OUT, NULL},
    {9, "low cut", "Hz", 20, 2000, 20, LOG, NULL, A, G_OUT, "lo cut"},
    {10, "high cut", "Hz", 1000, 20000, 20000, LOG, NULL, A, G_OUT, "hi cut"},
    {11, "gain", "dB", -36, 12, 0, LIN, NULL, A, G_OUT, NULL},
    {12, "dry/wet", "%", 0, 100, 30, LIN, NULL, A, G_OUT, "mix"},
};

/* which input reaches which output through which response: mono's one
 * both sides, stereo's each its own, true stereo's four (LL, LR, RL, RR
 * in the file's order) */
typedef struct {
  uint8_t in, out, ir;
} ROUTE;
static const ROUTE MONO[] = {{0, 0, 0}, {1, 1, 0}};
static const ROUTE STEREO[] = {{0, 0, 0}, {1, 1, 1}};
static const ROUTE TRUE_STEREO[] = {{0, 0, 0}, {1, 0, 2}, {0, 1, 1}, {1, 1, 3}};

/* a partitioned stage: its responses' partitions' spectra, the inputs'
 * lines, and the block of wet it made at its last boundary (left then
 * right), heard over its next */
typedef struct {
  uint32_t block;
  size_t parts, parts_max;
  float *table, *spectra, *lines, *frames, *acc, *scratch, *out;
  /* the long stage's next block's sum, built a slice per head block over
   * its period (each output's, partitions from 1 up: none needs a block
   * newer than the one before), up to partition done */
  float *next;
  size_t done;
  UDSP_CONV_IN in[2];
} STAGE;

typedef struct {
  uint32_t rate, pos; /* pos: frames into the big block */
  int live;
  float p[CONV_PARAMS];
  const DAW_SAMPLE *ir;
  /* the file's channels read (0: no response), the responses kept (1,
   * 2 or 4) and the frames made of them: at most frames_max, as size()
   * allowed */
  uint32_t channels, layout, frames;
  size_t frames_max;
  const ROUTE *routes;
  uint32_t n_routes;
  UDSP_SMOOTH predelay, width, gain, mix; /* frames, fractions, a gain */
  UDSP_EQ_BAND lo, hi;
  int lo_on, hi_on; /* off at the knobs' ends: the wet as it is */
  UDSP_LINE line[2];
  UDSP_VSINC vsinc_k;
  /* the big block's input so far (after the predelay), each side's HEAD
   * - 1 frames before it in front: what the head and the stages read */
  float cin[2][HEAD - 1 + B];
  float head[4][HEAD]; /* each response's first taps, reversed */
  float wet[2][HEAD], tmp[2 * HEAD];
  STAGE st[STAGES];
  /* the rest, carved from mem by layout_mem(): the sinc's table, the
   * predelay lines, the response in time (interleaved, the file's
   * channels), each stage's arrays */
  float *vsinc, *pre[2], *resp;
  float mem[];
} CONV;

/* the file's frames [*a, *b) start and end keep (one at least) */
static void span(const DAW_SAMPLE *s, const float *p, uint64_t *a,
                 uint64_t *b) {
  *a = (uint64_t)((double)s->frame_count * (p ? p[CONV_START] : 0) * 0.01);
  *b = (uint64_t)((double)s->frame_count * (p ? p[CONV_END] : 100) * 0.01);
  if (*b > s->frame_count) {
    *b = s->frame_count;
  }
  if (*a >= *b) { /* an end before the start: its one frame */
    *a = *b ? *b - 1 : 0;
    *b = *a + 1;
  }
}

/* the feedback's loop gain at the response's peak (p's; a hair under 1,
 * so it always rings out) and the frames round the loop besides the
 * response: the predelay and FB_BLOCK more (Kilohearts' Convolver's,
 * measured through the plugin: its response with feedback is
 * H / (1 - g H z^-(predelay + 65)), g the knob over |H|'s peak, to -97 dB;
 * at 48 kHz, taken as frames at any rate) */
#define FB_BLOCK 65
static float fb_gain(const float *p) {
  const float g = p[CONV_FEEDBACK] * 0.01f;
  return g > 0.999f ? 0.999f : g < -0.999f ? -0.999f : g;
}

static size_t fb_delay(const float *p, uint32_t rate) {
  return (size_t)(p[CONV_PREDELAY] * 0.001 * rate + 0.5) + FB_BLOCK;
}

/* the frames a response can be at most at rate: the file's span,
 * stretched (by p's stretch, without p the largest), fed back (by p's
 * feedback through p's predelay, without p to the cap), capped */
static size_t frames_max(const DAW_SAMPLE *s, uint32_t rate, const float *p) {
  if (!s || !s->frame_count || !s->rate || !s->channels ||
      s->channels > MAX_CHANNELS) {
    return 0;
  }
  uint64_t a, b;
  span(s, p, &a, &b);
  const double st = p ? p[CONV_STRETCH] : STRETCH_MAX_PCT;
  double n = (double)(b - a) * rate / s->rate * st / 100.0;
  const double cap = (double)rate * CONV_MAX_SECONDS;
  /* a pitch's stretch rounds its frames: a few more read */
  size_t len = (size_t)(n < cap ? n : cap) + 16;
  if (!p || p[CONV_TONE] != 0.0f) {
    len += (size_t)rate * TONE_TAIL_MS / 1000;
  }
  if (p && p[CONV_FEEDBACK] == 0.0f) {
    return len;
  }
  return p ? udsp_irfb_frames(len, fb_delay(p, rate), fb_gain(p),
                              (size_t)cap + 16)
           : (size_t)cap + 16;
}

/* a stage's share of a response of frames frames: its partitions */
static size_t stage_parts(uint32_t s, size_t frames) {
  const size_t off = BLOCK[s];
  size_t end = s + 1 < STAGES ? BLOCK[s + 1] : frames;
  end = end < frames ? end : frames;
  return end > off ? udsp_conv_parts(end - off, BLOCK[s]) : 0;
}

static uint32_t line_floats(uint32_t rate) {
  return udsp_line_size(rate * PREDELAY_MAX_MS / 1000 + 4);
}

/* the floats past the struct, and (with c) where each part goes */
static size_t layout_mem(CONV *c, const DAW_SAMPLE *s, uint32_t rate,
                         const float *p) {
  const size_t fmax = frames_max(s, rate, p);
  const uint32_t ch = fmax ? s->channels : 0;
  const size_t n_ir = ch == 1 ? 1 : ch >= 4 ? 4 : ch ? 2 : 0;
  size_t used = 0;
#define TAKE(ptr, n)                                                           \
  do {                                                                         \
    if (c) {                                                                   \
      (ptr) = c->mem + used;                                                   \
    }                                                                          \
    used += (n);                                                               \
  } while (0)
  TAKE(c->vsinc, udsp_vsinc_floats(UDSP_VSINC_ZEROS));
  TAKE(c->pre[0], line_floats(rate));
  TAKE(c->pre[1], line_floats(rate));
  TAKE(c->resp, fmax * ch);
  for (uint32_t k = 0; k < STAGES; k++) {
    const uint32_t b = BLOCK[k];
    const size_t parts = fmax ? stage_parts(k, fmax) : 0;
    const size_t spec = UDSP_CONV_SPECTRUM(b);
    STAGE *g = c ? &c->st[k] : NULL;
    if (g) {
      g->block = b;
      g->parts_max = parts;
    }
    if (!parts) {
      continue;
    }
    TAKE(g->table, UDSP_FFT_TABLE_FLOATS(2 * b));
    TAKE(g->spectra, n_ir * parts * spec);
    TAKE(g->lines, 2 * parts * spec);
    TAKE(g->frames, 2 * 2 * b);
    TAKE(g->acc, spec);
    TAKE(g->scratch, 2 * b);
    TAKE(g->out, 2 * b);
    TAKE(g->next, 2 * spec);
  }
#undef TAKE
  if (c) {
    c->frames_max = fmax;
    c->channels = ch;
  }
  return used;
}

static size_t conv_size(const DAW_SETUP *s) {
  return sizeof(CONV) +
         layout_mem(NULL, s->data, s->rate, s->params) * sizeof(float);
}

static void conv_init(void *st, const DAW_SETUP *s, const void *data) {
  CONV *c = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  c->rate = s->rate;
  c->ir = data;
  layout_mem(c, data, s->rate, s->params);
  for (uint32_t k = 0; k < STAGES; k++) {
    if (c->st[k].parts_max) {
      udsp_fft_table(c->st[k].table, 2 * BLOCK[k]);
    }
  }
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

/* the file's [start, end) read at the project's rate, stretched, its
 * pitch moved, into c->resp (the file's channels interleaved); its
 * frames. A pitch is c-µdsp's phase vocoder stretching the span by the
 * pitch's ratio, then the one varispeed pass reading it that much faster
 * (stretch alone is that pass: longer and lower, a tape's) */
static uint32_t resample(CONV *c) {
  const DAW_SAMPLE *s = c->ir;
  const uint32_t ch = c->channels;
  uint64_t a, b;
  span(s, c->p, &a, &b);
  const float *src = s->frames + a * ch;
  size_t len = (size_t)(b - a);
  double ratio = 1.0;
  float *pv = NULL;
  if (c->p[CONV_PITCH] != 0.0f) {
    /* the UI side's (prepare): a buffer for the while */
    ratio = udsp_exp2(c->p[CONV_PITCH] / 12.0);
    const size_t win = udsp_stretch_window(s->rate);
    const size_t m = udsp_stretch_frames(len, ratio);
    float *scratch = malloc(udsp_stretch_scratch(win) * sizeof(float));
    pv = scratch ? malloc(m * ch * sizeof(float)) : NULL;
    if (pv) {
      for (uint32_t k = 0; k < ch; k++) {
        udsp_stretch(src + k, len, ch, ratio, win, pv + k, ch, scratch);
      }
      src = pv;
      len = m;
    } else {
      ratio = 1.0;
    }
    free(scratch);
  }
  const double speed =
      (double)s->rate / c->rate * ratio / (c->p[CONV_STRETCH] * 0.01);
  const uint64_t step = (uint64_t)(speed * (double)UDSP_VSINC_ONE + 0.5);
  /* the span's length stretched: the same whatever the pitch */
  double out = (double)(b - a) * c->rate / s->rate * c->p[CONV_STRETCH] * 0.01;
  if (out > (double)c->frames_max) {
    out = (double)c->frames_max;
  }
  const uint32_t n = out < 1.0 ? 1u : (uint32_t)out;
  udsp_vsinc_run(&c->vsinc_k, src, ch, 0, len, 0, 0, step, c->resp, ch, n);
  free(pv);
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
  /* the attack a quarter sine, the fade out the last share of it down to
   * 0 at its end as exp(-5.36 u^1.657) (1 - u)^0.069 (Kilohearts'
   * Convolver's fade in and fade out, measured through the plugin: within
   * 0.007 of its curve) */
  const double att = c->p[CONV_ATTACK] * 0.001 * c->rate;
  const double fo = c->p[CONV_FADE_OUT] * 0.01 * n, fo_at = n - fo;
  if (per == 0.0 && att < 1.0 && fo < 1.0) {
    return;
  }
  /* each made up for on its own, by the energy it took (the channels
   * summed): the plugin's -- two fades together lose more than either,
   * and it doesn't make that up (measured) */
  double e[4] = {0.0, 0.0, 0.0, 0.0}; /* as it came, decayed, attack, fade */
  for (int pass = 0; pass < 2; pass++) {
    const double up =
        pass && e[1] > 0.0 && e[2] > 0.0 && e[3] > 0.0
            ? sqrt(e[0] / e[1]) * sqrt(e[0] / e[2]) * sqrt(e[0] / e[3])
            : 1.0;
    for (uint32_t i = 0; i < n; i++) {
      const double wd = per != 0.0 ? udsp_exp2(per * i) : 1.0;
      const double wa = i < att ? sin(1.5707963267948966 * i / att) : 1.0;
      double wo = 1.0;
      if (fo >= 1.0 && i >= fo_at) {
        const double u = (i - fo_at) / fo;
        wo = exp(-5.36 * pow(u, 1.657)) * pow(1.0 - u, 0.069);
      }
      if (!pass) {
        double x2 = 0.0;
        for (uint32_t k = 0; k < c->layout; k++) {
          x2 += (double)c->resp[i * ch + k] * c->resp[i * ch + k];
        }
        e[0] += x2;
        e[1] += x2 * wd * wd;
        e[2] += x2 * wa * wa;
        e[3] += x2 * wo * wo;
        continue;
      }
      const float g = (float)(wd * wa * wo * up);
      for (uint32_t k = 0; k < ch; k++) {
        c->resp[i * ch + k] *= g;
      }
    }
  }
}

/* tone: the responses (n frames) tilted, each through one transform of
 * twice their length (the tilt's minimum phase from its cepstrum, folded),
 * with their ringing after; its frames now (n where there's no memory for
 * the transform) */
static uint32_t tilt(CONV *c, uint32_t n) {
  const double t = c->p[CONV_TONE] * 0.01;
  if (t == 0.0) {
    return n;
  }
  const uint32_t ch = c->channels;
  size_t to = n + (size_t)c->rate * TONE_TAIL_MS / 1000;
  to = to < c->frames_max ? to : c->frames_max;
  size_t m = 4096;
  while (m < 2 * to) {
    m *= 2;
  }
  const size_t bins = m / 2 + 1;
  /* the UI side's (prepare): the transform's buffers for the while */
  float *table = malloc(UDSP_FFT_TABLE_FLOATS(m) * sizeof(float));
  float *buf = malloc(m * sizeof(float));
  float *re = malloc(bins * sizeof(float)), *im = malloc(bins * sizeof(float));
  float *gr = malloc(bins * sizeof(float)), *gi = malloc(bins * sizeof(float));
  if (!table || !buf || !re || !im || !gr || !gi) {
    free(table);
    free(buf);
    free(re);
    free(im);
    free(gr);
    free(gi);
    return n;
  }
  udsp_fft_table(table, m);
  /* the tilt's log magnitude, its cepstrum folded onto the causal side,
   * back: the minimum phase's log spectrum (gr + i gi), then exp'd */
  const double per = t * TONE_DB / 20.0 * log(10.0);
  for (size_t k = 0; k < bins; k++) {
    const double f = (double)k * c->rate / (double)m;
    re[k] =
        (float)(per * log2((f > TONE_FLOOR_HZ ? f : TONE_FLOOR_HZ) / TONE_HZ));
    im[k] = 0.0f;
  }
  udsp_fft_real_inverse(re, im, buf, m, table);
  for (size_t i = 1; i < m / 2; i++) {
    buf[i] *= 2.0f;
  }
  memset(buf + m / 2 + 1, 0, (m / 2 - 1) * sizeof(float));
  udsp_fft_real(buf, gr, gi, m, table);
  for (size_t k = 0; k < bins; k++) {
    /* 1/m for the inverse before, 1/m for the response's after */
    const double mag = exp(gr[k] / (double)m) / (double)m,
                 ph = gi[k] / (double)m;
    gr[k] = (float)(mag * cos(ph));
    gi[k] = (float)(mag * sin(ph));
  }
  for (uint32_t k = 0; k < c->layout; k++) {
    for (size_t i = 0; i < m; i++) {
      buf[i] = i < n ? c->resp[i * ch + k] : 0.0f;
    }
    udsp_fft_real(buf, re, im, m, table);
    for (size_t b = 0; b < bins; b++) {
      const float x = re[b] * gr[b] - im[b] * gi[b];
      im[b] = re[b] * gi[b] + im[b] * gr[b];
      re[b] = x;
    }
    udsp_fft_real_inverse(re, im, buf, m, table);
    for (size_t i = 0; i < to; i++) {
      c->resp[i * ch + k] = buf[i];
    }
  }
  free(table);
  free(buf);
  free(re);
  free(im);
  free(gr);
  free(gi);
  return (uint32_t)to;
}

/* the response (n frames) fed back through itself and the predelay
 * (c-µdsp's irfb, each channel alone), its loop gain the knob over the
 * loudest |H| of them; its frames now (n where there's none, or no
 * memory for the transform) */
static uint32_t feed_back(CONV *c, uint32_t n) {
  const float r = fb_gain(c->p);
  if (r == 0.0f) {
    return n;
  }
  const size_t d = fb_delay(c->p, c->rate);
  size_t m = udsp_irfb_frames(n, d, r, c->frames_max);
  const size_t fft = udsp_irfb_size(m);
  /* the UI side's (prepare): the transform's buffers for the while */
  float *table = malloc(UDSP_FFT_TABLE_FLOATS(fft) * sizeof(float));
  float *scratch =
      table ? malloc(UDSP_IRFB_SCRATCH(fft) * sizeof(float)) : NULL;
  if (!scratch) {
    free(table);
    return n;
  }
  udsp_fft_table(table, fft);
  const uint32_t ch = c->channels;
  float peak = 0.0f;
  for (uint32_t k = 0; k < c->layout; k++) {
    const float pk = udsp_irfb_peak(c->resp + k, n, ch, fft, table, scratch);
    peak = pk > peak ? pk : peak;
  }
  if (peak > 0.0f) {
    for (uint32_t k = 0; k < c->layout; k++) {
      udsp_irfb(c->resp + k, n, ch, r / peak, d, c->resp + k, m, ch, fft, table,
                scratch);
    }
  } else {
    m = n;
  }
  free(table);
  free(scratch);
  return (uint32_t)m;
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
  c->frames = 0;
  c->layout = c->channels == 1 ? 1 : c->channels >= 4 ? 4 : c->channels ? 2 : 0;
  if (!c->layout) {
    return;
  }
  c->routes = c->layout == 1 ? MONO : c->layout == 2 ? STEREO : TRUE_STEREO;
  c->n_routes = c->layout == 4 ? 4 : 2;
  uint32_t n = resample(c);
  /* loud as it came before the fades, the feedback and the tone, the
   * tone outside the loop: the plugin's (measured: its fades made up for
   * one by one, its tone a tilt round 700 Hz, not one loudness, its
   * feedback's resonances untilted) */
  normalise(c, n);
  shape(c, n);
  n = feed_back(c, n);
  n = tilt(c, n);
  c->frames = n;
  for (uint32_t k = 0; k < c->layout; k++) {
    udsp_conv_head(c->resp + k, n, c->channels, HEAD, c->head[k]);
  }
  for (uint32_t s = 0; s < STAGES; s++) {
    STAGE *g = &c->st[s];
    const size_t spec = UDSP_CONV_SPECTRUM(g->block);
    g->parts = stage_parts(s, n);
    if (!g->parts) {
      continue;
    }
    const size_t off = g->block;
    const size_t seg =
        (s + 1 < STAGES && BLOCK[s + 1] < n ? BLOCK[s + 1] : n) - off;
    for (uint32_t k = 0; k < c->layout; k++) {
      udsp_conv_ir(c->resp + off * c->channels + k, seg, c->channels, g->block,
                   g->spectra + k * g->parts * spec, g->table, g->scratch);
    }
    for (int k = 0; k < 2; k++) {
      udsp_conv_in_init(&g->in[k], g->block, g->parts,
                        g->lines + k * g->parts * spec,
                        g->frames + k * 2 * g->block);
    }
    memset(g->out, 0, 2 * g->block * sizeof(float));
    memset(g->next, 0, 2 * spec * sizeof(float));
    g->done = 1;
  }
}

uint32_t daw_convolver_frames(const void *st, uint32_t *layout) {
  const CONV *c = st;
  if (layout) {
    *layout = c->frames ? c->layout : 0;
  }
  return c->frames;
}

/* --- processing -------------------------------------------------------- */

/* the long stage's sum for its next boundary, up to where pos says: the
 * same work every head block, so its boundary has only the newest
 * partition and the transforms left (by pos: the same bits at any block
 * size) */
static void stage_slice(CONV *c) {
  STAGE *g = &c->st[STAGES - 1];
  if (g->parts < 2) {
    return;
  }
  const size_t spec = UDSP_CONV_SPECTRUM(g->block);
  const size_t to = 1 + (g->parts - 1) * c->pos / g->block;
  if (to <= g->done) {
    return;
  }
  for (uint32_t r = 0; r < c->n_routes; r++) {
    const ROUTE *rt = &c->routes[r];
    udsp_conv_mac_range(&g->in[rt->in], g->spectra + rt->ir * g->parts * spec,
                        g->done, to, 1, g->next + rt->out * spec);
  }
  g->done = to;
}

/* stage s at its boundary: its last block in, the next block's wet out */
static void stage_run(CONV *c, uint32_t s) {
  STAGE *g = &c->st[s];
  if (!g->parts) {
    return;
  }
  const uint32_t b = g->block;
  const size_t spec = UDSP_CONV_SPECTRUM(b);
  const int sliced = s == STAGES - 1;
  for (int k = 0; k < 2; k++) {
    udsp_conv_in_push(&g->in[k], c->cin[k] + HEAD - 1 + c->pos - b, 1,
                      g->table);
  }
  for (uint32_t o = 0; o < 2; o++) {
    float *acc = sliced ? g->next + o * spec : g->acc;
    if (!sliced) {
      memset(acc, 0, spec * sizeof(float));
    }
    for (uint32_t r = 0; r < c->n_routes; r++) {
      const ROUTE *rt = &c->routes[r];
      if (rt->out == o) {
        udsp_conv_mac_range(&g->in[rt->in],
                            g->spectra + rt->ir * g->parts * spec, 0,
                            sliced ? 1 : g->parts, 0, acc);
      }
    }
    udsp_conv_out(acc, b, g->out + o * b, 1, g->table, g->scratch);
    if (sliced) {
      memset(acc, 0, spec * sizeof(float));
    }
  }
  if (sliced) {
    g->done = 1;
  }
}

/* the wet of the k frames just in (at pos): the head direct, the stages'
 * blocks made before */
static void wet(CONV *c, uint32_t k) {
  memset(c->wet, 0, sizeof c->wet);
  if (!c->frames) {
    return;
  }
  for (uint32_t r = 0; r < c->n_routes; r++) {
    const ROUTE *rt = &c->routes[r];
    udsp_conv_direct(c->head[rt->ir], HEAD, c->cin[rt->in] + HEAD - 1 + c->pos,
                     c->wet[rt->out], k);
  }
  for (uint32_t s = 0; s < STAGES; s++) {
    const STAGE *g = &c->st[s];
    if (!g->parts) {
      continue;
    }
    const uint32_t at = c->pos % g->block;
    for (uint32_t o = 0; o < 2; o++) {
      const float *from = g->out + o * g->block + at;
      for (uint32_t i = 0; i < k; i++) {
        c->wet[o][i] += from[i];
      }
    }
  }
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
    const uint32_t left = HEAD - c->pos % HEAD;
    const uint32_t k = left < frames ? left : frames;
    float *xl = c->cin[0] + HEAD - 1 + c->pos;
    float *xr = c->cin[1] + HEAD - 1 + c->pos;
    for (uint32_t i = 0; i < k; i++) {
      const float d = udsp_smooth_next(&c->predelay);
      udsp_line_push(&c->line[0], io[2 * i]);
      udsp_line_push(&c->line[1], io[2 * i + 1]);
      xl[i] = delayed(&c->line[0], d);
      xr[i] = delayed(&c->line[1], d);
    }
    wet(c, k);
    float *w = c->tmp;
    for (uint32_t i = 0; i < k; i++) {
      /* the wet's width, mid / side */
      const float m = 0.5f * (c->wet[0][i] + c->wet[1][i]);
      const float s =
          0.5f * (c->wet[0][i] - c->wet[1][i]) * udsp_smooth_next(&c->width);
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
        io[2 * i + ch] = io[2 * i + ch] * (1.0f - m) + w[2 * i + ch] * g * m;
      }
    }
    io += 2 * k;
    frames -= k;
    c->pos += k;
    if (c->pos % HEAD == 0) {
      stage_slice(c); /* at B: what's left of it, before the boundary's */
    }
    for (uint32_t s = 0; s < STAGES; s++) {
      if (c->pos % BLOCK[s] == 0) {
        stage_run(c, s);
      }
    }
    if (c->pos == B) {
      for (int ch = 0; ch < 2; ch++) {
        memmove(c->cin[ch], c->cin[ch] + B, (HEAD - 1) * sizeof(float));
      }
      c->pos = 0;
    }
  }
}

static const DAW_SPLIT SPLIT = {conv_set, NULL, conv_render, NULL};

static void conv_process(void *st, const DAW_PROCESS *p) {
  ((CONV *)st)->live = 1;
  daw_process_split(st, p, &SPLIT);
}

/* the response and the predelay */
static uint32_t conv_tail(const void *st) {
  const CONV *c = st;
  return c->frames + (uint32_t)(c->p[CONV_PREDELAY] * 0.001f * (float)c->rate);
}

/* the response, drawn as heard, opening the Impulses when clicked */
static const DAW_PICTURE PICTURES[] = {
    {G_IMPULSE, DAW_PICTURE_SAMPLE, 0, 0, NULL, 0, 0, 0}};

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
    .tail = conv_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .prepare = conv_prepare,
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};
