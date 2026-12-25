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
static void span(const DAW_SAMPLE *sample, const float *params, uint64_t *a,
                 uint64_t *bits) {
  *a = (uint64_t)((double)sample->frame_count *
                  (params ? params[CONV_START] : 0) * 0.01);
  *bits = (uint64_t)((double)sample->frame_count *
                     (params ? params[CONV_END] : 100) * 0.01);

  if (*bits > sample->frame_count) {
    *bits = sample->frame_count;
  }

  if (*a >= *bits) {
    /* an end before the start: its one frame */
    *a = *bits ? *bits - 1 : 0;
    *bits = *a + 1;
  }
}

/* the feedback's loop gain at the response's peak (p's; a hair under 1,
 * so it always rings out) and the frames round the loop besides the
 * response: the predelay and FB_BLOCK more (Kilohearts' Convolver's,
 * measured through the plugin: its response with feedback is
 * H / (1 - g H z^-(predelay + 65)), g the knob over |H|'s peak, to -97 dB;
 * at 48 kHz, taken as frames at any rate) */
#define FB_BLOCK 65
static float fb_gain(const float *params) {
  const float gain = params[CONV_FEEDBACK] * 0.01f;
  return gain > 0.999f ? 0.999f : gain < -0.999f ? -0.999f : gain;
}

static size_t fb_delay(const float *params, uint32_t rate) {
  return (size_t)(params[CONV_PREDELAY] * 0.001 * rate + 0.5) + FB_BLOCK;
}

/* the frames a response can be at most at rate: the file's span, stretched
 * (by `params`'s stretch, without `params` the largest), fed back (by
 * `params`'s feedback through `params`'s predelay, without `params` to the
 * cap), capped */
static size_t frames_max(const DAW_SAMPLE *sample, uint32_t rate,
                         const float *params) {
  if (!sample || !sample->frame_count || !sample->rate || !sample->channels ||
      sample->channels > MAX_CHANNELS) {
    return 0;
  }

  uint64_t a;
  uint64_t b;
  span(sample, params, &a, &b);

  const double st = params ? params[CONV_STRETCH] : STRETCH_MAX_PCT;
  double n = (double)(b - a) * rate / sample->rate * st / 100.0;
  const double cap = (double)rate * CONV_MAX_SECONDS;
  /* a pitch's stretch rounds its frames: a few more read */
  size_t len = (size_t)(n < cap ? n : cap) + 16;

  if (!params || params[CONV_TONE] != 0.0f) {
    len += (size_t)rate * TONE_TAIL_MS / 1000;
  }

  if (params && params[CONV_FEEDBACK] == 0.0f) {
    return len;
  }

  return params ? udsp_irfb_frames(len, fb_delay(params, rate), fb_gain(params),
                                   (size_t)cap + 16)
                : (size_t)cap + 16;
}

/* a stage's share of a response of frames frames: its partitions */
static size_t stage_parts(uint32_t stage_at, size_t frames) {
  const size_t off = BLOCK[stage_at];
  size_t end = stage_at + 1 < STAGES ? BLOCK[stage_at + 1] : frames;

  end = end < frames ? end : frames;
  return end > off ? udsp_conv_parts(end - off, BLOCK[stage_at]) : 0;
}

static uint32_t line_floats(uint32_t rate) {
  return udsp_line_size(rate * PREDELAY_MAX_MS / 1000 + 4);
}

/* the floats past the struct, and (with `conv`) where each part goes */
static size_t layout_mem(CONV *conv, const DAW_SAMPLE *sample, uint32_t rate,
                         const float *params) {
  const size_t fmax = frames_max(sample, rate, params);
  const uint32_t ch = fmax ? sample->channels : 0;
  const size_t n_ir = ch == 1 ? 1 : ch >= 4 ? 4 : ch ? 2 : 0;
  size_t used = 0;
#define TAKE(ptr, count)                                                       \
  do {                                                                         \
    if (conv) {                                                                \
      (ptr) = conv->mem + used;                                                \
    }                                                                          \
    used += (count);                                                           \
  } while (0)
  TAKE(conv->vsinc, udsp_vsinc_floats(UDSP_VSINC_ZEROS));
  TAKE(conv->pre[0], line_floats(rate));
  TAKE(conv->pre[1], line_floats(rate));
  TAKE(conv->resp, fmax * ch);

  for (uint32_t k = 0; k < STAGES; k++) {
    const uint32_t b = BLOCK[k];
    const size_t parts = fmax ? stage_parts(k, fmax) : 0;
    const size_t spec = UDSP_CONV_SPECTRUM(b);
    STAGE *stage = conv ? &conv->st[k] : NULL;

    if (stage) {
      stage->block = b;
      stage->parts_max = parts;
    }

    if (!parts) {
      continue;
    }

    TAKE(stage->table, UDSP_FFT_TABLE_FLOATS(2 * b));
    TAKE(stage->spectra, n_ir * parts * spec);
    TAKE(stage->lines, 2 * parts * spec);
    TAKE(stage->frames, 2 * 2 * b);
    TAKE(stage->acc, spec);
    TAKE(stage->scratch, 2 * b);
    TAKE(stage->out, 2 * b);
    TAKE(stage->next, 2 * spec);
  }
#undef TAKE
  if (conv) {
    conv->frames_max = fmax;
    conv->channels = ch;
  }

  return used;
}

static size_t conv_size(const DAW_SETUP *setup) {
  return sizeof(CONV) +
         layout_mem(NULL, setup->data, setup->rate, setup->params) *
             sizeof(float);
}

static void conv_init(void *state, const DAW_SETUP *setup, const void *data) {
  CONV *conv = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  conv->rate = setup->rate;
  conv->ir = data;
  layout_mem(conv, data, setup->rate, setup->params);

  for (uint32_t k = 0; k < STAGES; k++) {
    if (conv->st[k].parts_max) {
      udsp_fft_table(conv->st[k].table, 2 * BLOCK[k]);
    }
  }

  udsp_vsinc_init(&conv->vsinc_k, UDSP_VSINC_ZEROS, conv->vsinc);
  for (int k = 0; k < 2; k++) {
    udsp_line_init(&conv->line[k], conv->pre[k], line_floats(setup->rate));
  }

  udsp_smooth_init(&conv->predelay, 0.0f, frames);
  udsp_smooth_init(&conv->width, 1.0f, frames);
  udsp_smooth_init(&conv->gain, 1.0f, frames);
  udsp_smooth_init(&conv->mix, 0.3f, frames);
  udsp_eq_reset(&conv->lo);
  udsp_eq_reset(&conv->hi);
}

static void conv_set(void *state, uint32_t i, float x) {
  CONV *conv = state;
  conv->p[i] = x;

  switch (i) {
  case CONV_PREDELAY:
    daw_fx_glide(&conv->predelay, x * 0.001f * (float)conv->rate, conv->live);
    break;
  case CONV_WIDTH:
    daw_fx_glide(&conv->width, x * 0.01f, conv->live);
    break;
  case CONV_LOW_CUT:
    if (!conv->lo_on) {
      udsp_eq_reset(&conv->lo);
    }

    conv->lo_on = x > INFO[i].min;
    udsp_eq_set(&conv->lo, UDSP_EQ_LOW_CUT_12, x, 0.7071f, 0.0f, conv->rate);
    break;
  case CONV_HIGH_CUT:
    if (!conv->hi_on) {
      udsp_eq_reset(&conv->hi);
    }

    conv->hi_on = x < INFO[i].max;
    udsp_eq_set(&conv->hi, UDSP_EQ_HIGH_CUT_12, x, 0.7071f, 0.0f, conv->rate);
    break;
  case CONV_GAIN:
    daw_fx_glide(&conv->gain, daw_fx_db(x), conv->live);
    break;
  case CONV_MIX:
    daw_fx_glide(&conv->mix, x * 0.01f, conv->live);
    break;
  default: /* the response's: prepare() reads them */
    break;
  }
}

/* --- the response ------------------------------------------------------ */

/* the file's [start, end) read at the project's rate, stretched, its
 * pitch moved, into conv->resp (the file's channels interleaved); its
 * frames. A pitch is c-µdsp's phase vocoder stretching the span by the
 * pitch's ratio, then the one varispeed pass reading it that much faster
 * (stretch alone is that pass: longer and lower, a tape's) */
static uint32_t resample(CONV *conv) {
  const DAW_SAMPLE *sample = conv->ir;
  const uint32_t ch = conv->channels;
  uint64_t a;
  uint64_t b;
  span(sample, conv->p, &a, &b);

  const float *src = sample->frames + a * ch;
  size_t len = (size_t)(b - a);
  double ratio = 1.0;
  float *pv = NULL;

  if (conv->p[CONV_PITCH] != 0.0f) {
    /* the UI side's (prepare): a buffer for the while */
    ratio = udsp_exp2(conv->p[CONV_PITCH] / 12.0);
    const size_t win = udsp_stretch_window(sample->rate);
    const size_t frames = udsp_stretch_frames(len, ratio);
    float *scratch = malloc(udsp_stretch_scratch(win) * sizeof(float));

    pv = scratch ? malloc(frames * ch * sizeof(float)) : NULL;
    if (pv) {
      for (uint32_t k = 0; k < ch; k++) {
        udsp_stretch(src + k, len, ch, ratio, win, pv + k, ch, scratch);
      }

      src = pv;
      len = frames;
    }

    else {
      ratio = 1.0;
    }

    free(scratch);
  }

  const double speed = (double)sample->rate / conv->rate * ratio /
                       (conv->p[CONV_STRETCH] * 0.01);
  const uint64_t step = (uint64_t)(speed * (double)UDSP_VSINC_ONE + 0.5);
  /* the span's length stretched: the same whatever the pitch */
  double out = (double)(b - a) * conv->rate / sample->rate *
               conv->p[CONV_STRETCH] * 0.01;

  if (out > (double)conv->frames_max) {
    out = (double)conv->frames_max;
  }

  const uint32_t count = out < 1.0 ? 1u : (uint32_t)out;
  udsp_vsinc_run(&conv->vsinc_k, src, ch, 0, len, 0, 0, step, conv->resp, ch,
                 count);
  free(pv);

  return count;
}

static void shape(CONV *conv, uint32_t count) {
  const uint32_t ch = conv->channels;
  if (conv->p[CONV_REVERSE] >= 0.5f) {
    for (uint32_t i = 0, j = count - 1; i < j; i++, j--) {
      for (uint32_t k = 0; k < ch; k++) {
        float t = conv->resp[i * ch + k];
        conv->resp[i * ch + k] = conv->resp[j * ch + k];
        conv->resp[j * ch + k] = t;
      }
    }
  }

  /* decay: -60 dB at the end at 50 %, none at 100 %, an exponential */
  const double d = conv->p[CONV_DECAY] * 0.01;
  const double period =
      d < 1.0 ? -(60.0 / 6.020599913279624) / count * (1.0 / d - 1.0) : 0.0;
  /* the attack a quarter sine, the fade out the last share of it down to
   * 0 at its end as exp(-5.36 u^1.657) (1 - u)^0.069 (Kilohearts'
   * Convolver's fade in and fade out, measured through the plugin: within
   * 0.007 of its curve) */
  const double attack = conv->p[CONV_ATTACK] * 0.001 * conv->rate;
  const double fo = conv->p[CONV_FADE_OUT] * 0.01 * count;
  const double fo_at = count - fo;

  if (period == 0.0 && attack < 1.0 && fo < 1.0) {
    return;
  }

  /* each made up for on its own, by the energy it took (the channels
   * summed): the plugin's -- two fades together lose more than either,
   * and it doesn't make that up (measured) */
  double env[4] = {0.0, 0.0, 0.0, 0.0}; /* as it came, decayed, attack, fade */
  for (int pass = 0; pass < 2; pass++) {
    const double up = pass && env[1] > 0.0 && env[2] > 0.0 && env[3] > 0.0
                          ? sqrt(env[0] / env[1]) * sqrt(env[0] / env[2]) *
                                sqrt(env[0] / env[3])
                          : 1.0;
    for (uint32_t i = 0; i < count; i++) {
      const double wd = period != 0.0 ? udsp_exp2(period * i) : 1.0;
      const double wa = i < attack ? sin(1.5707963267948966 * i / attack) : 1.0;
      double wo = 1.0;

      if (fo >= 1.0 && i >= fo_at) {
        const double u = (i - fo_at) / fo;
        wo = exp(-5.36 * pow(u, 1.657)) * pow(1.0 - u, 0.069);
      }

      if (!pass) {
        double x2 = 0.0;
        for (uint32_t k = 0; k < conv->layout; k++) {
          x2 += (double)conv->resp[i * ch + k] * conv->resp[i * ch + k];
        }

        env[0] += x2;
        env[1] += x2 * wd * wd;
        env[2] += x2 * wa * wa;
        env[3] += x2 * wo * wo;
        continue;
      }

      const float gain = (float)(wd * wa * wo * up);
      for (uint32_t k = 0; k < ch; k++) {
        conv->resp[i * ch + k] *= gain;
      }
    }
  }
}

/* tone: the responses (`count` frames) tilted, each through one transform of
 * twice their length (the tilt's minimum phase from its cepstrum, folded),
 * with their ringing after; its frames now (`count` where there's no memory for
 * the transform) */
static uint32_t tilt(CONV *conv, uint32_t count) {
  const double t = conv->p[CONV_TONE] * 0.01;
  if (t == 0.0) {
    return count;
  }

  const uint32_t ch = conv->channels;
  size_t to = count + (size_t)conv->rate * TONE_TAIL_MS / 1000;
  to = to < conv->frames_max ? to : conv->frames_max;
  size_t total = 4096;

  while (total < 2 * to) {
    total *= 2;
  }

  const size_t bins = total / 2 + 1;
  /* the UI side's (prepare): the transform's buffers for the while */
  float *table = malloc(UDSP_FFT_TABLE_FLOATS(total) * sizeof(float));
  float *buf = malloc(total * sizeof(float));
  float *re = malloc(bins * sizeof(float));
  float *im = malloc(bins * sizeof(float));
  float *gr = malloc(bins * sizeof(float));
  float *gi = malloc(bins * sizeof(float));

  if (!table || !buf || !re || !im || !gr || !gi) {
    free(table);
    free(buf);
    free(re);
    free(im);
    free(gr);
    free(gi);

    return count;
  }

  udsp_fft_table(table, total);
  /* the tilt's log magnitude, its cepstrum folded onto the causal side,
   * back: the minimum phase's log spectrum (gr + i gi), then exp'd */
  const double period = t * TONE_DB / 20.0 * log(10.0);

  for (size_t k = 0; k < bins; k++) {
    const double f = (double)k * conv->rate / (double)total;
    re[k] = (float)(period *
                    log2((f > TONE_FLOOR_HZ ? f : TONE_FLOOR_HZ) / TONE_HZ));
    im[k] = 0.0f;
  }

  udsp_fft_real_inverse(re, im, buf, total, table);
  for (size_t i = 1; i < total / 2; i++) {
    buf[i] *= 2.0f;
  }

  memset(buf + total / 2 + 1, 0, (total / 2 - 1) * sizeof(float));
  udsp_fft_real(buf, gr, gi, total, table);

  for (size_t k = 0; k < bins; k++) {
    /* 1/m for the inverse before, 1/m for the response's after */
    const double mag = exp(gr[k] / (double)total) / (double)total;
    const double phase = gi[k] / (double)total;

    gr[k] = (float)(mag * cos(phase));
    gi[k] = (float)(mag * sin(phase));
  }

  for (uint32_t k = 0; k < conv->layout; k++) {
    for (size_t i = 0; i < total; i++) {
      buf[i] = i < count ? conv->resp[i * ch + k] : 0.0f;
    }

    udsp_fft_real(buf, re, im, total, table);
    for (size_t b = 0; b < bins; b++) {
      const float x = re[b] * gr[b] - im[b] * gi[b];
      im[b] = re[b] * gi[b] + im[b] * gr[b];
      re[b] = x;
    }

    udsp_fft_real_inverse(re, im, buf, total, table);
    for (size_t i = 0; i < to; i++) {
      conv->resp[i * ch + k] = buf[i];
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

/* the response (`count` frames) fed back through itself and the predelay
 * (c-µdsp's irfb, each channel alone), its loop gain the knob over the
 * loudest |H| of them; its frames now (`count` where there's none, or no
 * memory for the transform) */
static uint32_t feed_back(CONV *conv, uint32_t count) {
  const float r = fb_gain(conv->p);
  if (r == 0.0f) {
    return count;
  }

  const size_t d = fb_delay(conv->p, conv->rate);
  size_t frames = udsp_irfb_frames(count, d, r, conv->frames_max);
  const size_t fft = udsp_irfb_size(frames);
  /* the UI side's (prepare): the transform's buffers for the while */
  float *table = malloc(UDSP_FFT_TABLE_FLOATS(fft) * sizeof(float));
  float *scratch =
      table ? malloc(UDSP_IRFB_SCRATCH(fft) * sizeof(float)) : NULL;

  if (!scratch) {
    free(table);
    return count;
  }

  udsp_fft_table(table, fft);
  const uint32_t ch = conv->channels;
  float peak = 0.0f;

  for (uint32_t k = 0; k < conv->layout; k++) {
    const float pk =
        udsp_irfb_peak(conv->resp + k, count, ch, fft, table, scratch);
    peak = pk > peak ? pk : peak;
  }

  if (peak > 0.0f) {
    for (uint32_t k = 0; k < conv->layout; k++) {
      udsp_irfb(conv->resp + k, count, ch, r / peak, d, conv->resp + k, frames,
                ch, fft, table, scratch);
    }
  }

  else {
    frames = count;
  }

  free(table);
  free(scratch);
  return (uint32_t)frames;
}

/* the responses' channels: which output each feeds (true stereo's
 * left to left, left to right, right to left, right to right) */
static void normalise(CONV *conv, uint32_t count) {
  const uint32_t ch = conv->channels;
  double env[2] = {0.0, 0.0};

  for (uint32_t i = 0; i < count; i++) {
    for (uint32_t k = 0; k < conv->layout; k++) {
      const double x = conv->resp[i * ch + k];
      /* mono feeds both; stereo k feeds k; true stereo k feeds k & 1 */
      env[conv->layout == 4 ? k & 1 : conv->layout == 2 ? k : 0] += x * x;
    }
  }

  const double top = env[0] > env[1] ? env[0] : env[1];
  if (top <= 0.0) {
    return;
  }

  const float gain = (float)(1.0 / sqrt(top));
  for (uint32_t i = 0; i < count * ch; i++) {
    conv->resp[i] *= gain;
  }
}

static void conv_prepare(void *state) {
  CONV *conv = state;
  conv->frames = 0;
  conv->layout = conv->channels == 1   ? 1
                 : conv->channels >= 4 ? 4
                 : conv->channels      ? 2
                                       : 0;

  if (!conv->layout) {
    return;
  }

  conv->routes = conv->layout == 1   ? MONO
                 : conv->layout == 2 ? STEREO
                                     : TRUE_STEREO;
  conv->n_routes = conv->layout == 4 ? 4 : 2;
  uint32_t count = resample(conv);

  /* loud as it came before the fades, the feedback and the tone, the
   * tone outside the loop: the plugin's (measured: its fades made up for
   * one by one, its tone a tilt round 700 Hz, not one loudness, its
   * feedback's resonances untilted) */
  normalise(conv, count);
  shape(conv, count);
  count = feed_back(conv, count);
  count = tilt(conv, count);
  conv->frames = count;

  for (uint32_t k = 0; k < conv->layout; k++) {
    udsp_conv_head(conv->resp + k, count, conv->channels, HEAD, conv->head[k]);
  }

  for (uint32_t stage_at = 0; stage_at < STAGES; stage_at++) {
    STAGE *stage = &conv->st[stage_at];
    const size_t spec = UDSP_CONV_SPECTRUM(stage->block);

    stage->parts = stage_parts(stage_at, count);
    if (!stage->parts) {
      continue;
    }

    const size_t off = stage->block;
    const size_t seg = (stage_at + 1 < STAGES && BLOCK[stage_at + 1] < count
                            ? BLOCK[stage_at + 1]
                            : count) -
                       off;

    for (uint32_t k = 0; k < conv->layout; k++) {
      udsp_conv_ir(conv->resp + off * conv->channels + k, seg, conv->channels,
                   stage->block, stage->spectra + k * stage->parts * spec,
                   stage->table, stage->scratch);
    }

    for (int k = 0; k < 2; k++) {
      udsp_conv_in_init(&stage->in[k], stage->block, stage->parts,
                        stage->lines + k * stage->parts * spec,
                        stage->frames + k * 2 * stage->block);
    }

    memset(stage->out, 0, 2 * stage->block * sizeof(float));
    memset(stage->next, 0, 2 * spec * sizeof(float));
    stage->done = 1;
  }
}

uint32_t daw_convolver_frames(const void *state, uint32_t *layout) {
  const CONV *conv = state;
  if (layout) {
    *layout = conv->frames ? conv->layout : 0;
  }

  return conv->frames;
}

/* --- processing -------------------------------------------------------- */

/* the long stage's sum for its next boundary, up to where pos says: the
 * same work every head block, so its boundary has only the newest
 * partition and the transforms left (by pos: the same bits at any block
 * size) */
static void stage_slice(CONV *conv) {
  STAGE *stage = &conv->st[STAGES - 1];
  if (stage->parts < 2) {
    return;
  }

  const size_t spec = UDSP_CONV_SPECTRUM(stage->block);
  const size_t to = 1 + (stage->parts - 1) * conv->pos / stage->block;

  if (to <= stage->done) {
    return;
  }

  for (uint32_t r = 0; r < conv->n_routes; r++) {
    const ROUTE *route = &conv->routes[r];
    udsp_conv_mac_range(&stage->in[route->in],
                        stage->spectra + route->ir * stage->parts * spec,
                        stage->done, to, 1, stage->next + route->out * spec);
  }

  stage->done = to;
}

/* stage `stage_at` at its boundary: its last block in, the next block's wet
 * out */
static void stage_run(CONV *conv, uint32_t stage_at) {
  STAGE *stage = &conv->st[stage_at];
  if (!stage->parts) {
    return;
  }

  const uint32_t block = stage->block;
  const size_t spec = UDSP_CONV_SPECTRUM(block);
  const int sliced = stage_at == STAGES - 1;

  for (int k = 0; k < 2; k++) {
    udsp_conv_in_push(&stage->in[k],
                      conv->cin[k] + HEAD - 1 + conv->pos - block, 1,
                      stage->table);
  }

  for (uint32_t off = 0; off < 2; off++) {
    float *acc = sliced ? stage->next + off * spec : stage->acc;
    if (!sliced) {
      memset(acc, 0, spec * sizeof(float));
    }

    for (uint32_t r = 0; r < conv->n_routes; r++) {
      const ROUTE *route = &conv->routes[r];
      if (route->out == off) {
        udsp_conv_mac_range(&stage->in[route->in],
                            stage->spectra + route->ir * stage->parts * spec, 0,
                            sliced ? 1 : stage->parts, 0, acc);
      }
    }

    udsp_conv_out(acc, block, stage->out + off * block, 1, stage->table,
                  stage->scratch);
    if (sliced) {
      memset(acc, 0, spec * sizeof(float));
    }
  }

  if (sliced) {
    stage->done = 1;
  }
}

/* the wet of the `count` frames just in (at pos): the head direct, the stages'
 * blocks made before */
static void wet(CONV *conv, uint32_t count) {
  memset(conv->wet, 0, sizeof conv->wet);
  if (!conv->frames) {
    return;
  }

  for (uint32_t r = 0; r < conv->n_routes; r++) {
    const ROUTE *route = &conv->routes[r];
    udsp_conv_direct(conv->head[route->ir], HEAD,
                     conv->cin[route->in] + HEAD - 1 + conv->pos,
                     conv->wet[route->out], count);
  }

  for (uint32_t stage_at = 0; stage_at < STAGES; stage_at++) {
    const STAGE *stage = &conv->st[stage_at];
    if (!stage->parts) {
      continue;
    }

    const uint32_t at = conv->pos % stage->block;
    for (uint32_t off = 0; off < 2; off++) {
      const float *from = stage->out + off * stage->block + at;
      for (uint32_t i = 0; i < count; i++) {
        conv->wet[off][i] += from[i];
      }
    }
  }
}

/* the predelay's line at `depth` frames (0: the frame just pushed) */
static float delayed(const UDSP_LINE *line, float depth) {
  if (depth < 1.0f) {
    return udsp_line_tap(line, 1) * (1.0f - depth) +
           udsp_line_tap(line, 2) * depth;
  }

  return udsp_line_read(line, depth + 1.0f);
}

static void conv_render(void *state, float *io, uint32_t frames) {
  CONV *conv = state;
  while (frames) {
    const uint32_t left = HEAD - conv->pos % HEAD;
    const uint32_t part = left < frames ? left : frames;
    float *xl = conv->cin[0] + HEAD - 1 + conv->pos;
    float *xr = conv->cin[1] + HEAD - 1 + conv->pos;

    for (uint32_t i = 0; i < part; i++) {
      const float depth = udsp_smooth_next(&conv->predelay);
      udsp_line_push(&conv->line[0], io[2 * i]);
      udsp_line_push(&conv->line[1], io[2 * i + 1]);
      xl[i] = delayed(&conv->line[0], depth);
      xr[i] = delayed(&conv->line[1], depth);
    }

    wet(conv, part);
    float *w = conv->tmp;

    for (uint32_t i = 0; i < part; i++) {
      /* the wet's width, mid / side */
      const float mid = 0.5f * (conv->wet[0][i] + conv->wet[1][i]);
      const float s = 0.5f * (conv->wet[0][i] - conv->wet[1][i]) *
                      udsp_smooth_next(&conv->width);

      w[2 * i] = mid + s;
      w[2 * i + 1] = mid - s;
    }

    if (conv->lo_on) {
      udsp_eq_stereo(&conv->lo, w, part);
    }

    if (conv->hi_on) {
      udsp_eq_stereo(&conv->hi, w, part);
    }

    for (uint32_t i = 0; i < part; i++) {
      const float gain = udsp_smooth_next(&conv->gain);
      const float mid = udsp_smooth_next(&conv->mix);

      for (int ch = 0; ch < 2; ch++) {
        io[2 * i + ch] =
            io[2 * i + ch] * (1.0f - mid) + w[2 * i + ch] * gain * mid;
      }
    }

    io += 2 * part;
    frames -= part;
    conv->pos += part;

    if (conv->pos % HEAD == 0) {
      stage_slice(conv); /* at B: what's left of it, before the boundary's */
    }

    for (uint32_t stage_at = 0; stage_at < STAGES; stage_at++) {
      if (conv->pos % BLOCK[stage_at] == 0) {
        stage_run(conv, stage_at);
      }
    }

    if (conv->pos == B) {
      for (int ch = 0; ch < 2; ch++) {
        memmove(conv->cin[ch], conv->cin[ch] + B, (HEAD - 1) * sizeof(float));
      }

      conv->pos = 0;
    }
  }
}

static const DAW_SPLIT SPLIT = {conv_set, NULL, conv_render, NULL};

static void conv_process(void *state, const DAW_PROCESS *proc) {
  ((CONV *)state)->live = 1;
  daw_process_split(state, proc, &SPLIT);
}

/* the response and the predelay */
static uint32_t conv_tail(const void *state) {
  const CONV *conv = state;
  return conv->frames +
         (uint32_t)(conv->p[CONV_PREDELAY] * 0.001f * (float)conv->rate);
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
