#include "effects.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fx/disperse.h"
#include "fx/dyn.h"
#include "fx/eq.h"
#include "fx/gain.h"
#include "fx/line.h"
#include "fx/os.h"
#include "fx/shape.h"
#include "fx/sos.h"
#include "synth/osc.h"
#include "synth/pitch.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE

/* --- daw.delay ---------------------------------------------------------- */

const char *const daw_delay_divs[DAW_DELAY_DIVS] = {
    "1/32", "1/16T", "1/16", "1/16.", "1/8T", "1/8",
    "1/8.", "1/4T",  "1/4",  "1/4.",  "1/2",  "1 bar"};
#define DIVS daw_delay_divs
static const double DIV_BEATS[DAW_DELAY_DIVS] = {
    0.125, 1.0 / 6, 0.25, 0.375, 1.0 / 3, 0.5,
    0.75,  2.0 / 3, 1.0,  1.5,   2.0,     4.0};

double daw_delay_beats(int division) {
  return DIV_BEATS[division < 0                 ? 0
                   : division >= DAW_DELAY_DIVS ? DAW_DELAY_DIVS - 1
                                                : division];
}
int daw_delay_division(double beats) {
  for (int i = 0; i < (int)N(DIV_BEATS); i++) {
    if (fabs(DIV_BEATS[i] - beats) < 1e-9) {
      return i;
    }
  }

  return -1;
}

/* the longest time: a bar at 60 BPM */
#define DLY_MAX_S 4
/* a moving time's glide, ms (the pole's time constant) */
#define DLY_GLIDE_MS 60
/* frames a chunk at most: its reads, the band and the pushes each at
 * once */
#define DLY_CHUNK 256

enum { G_TIME, G_FEEDBACK, G_DLY_OUT };
/* ping pong: off; on -- Ableton's, the input summed into the left, each
 * side's repeats into the other; crossed -- Kilohearts' Delay's (measured,
 * notes/vst-replace.md), each side's input into its own line,
 * the lines feeding each other and each heard on the other side */
static const char *const DLY_PP[] = {"off", "on", "crossed"};
/* the duck: compress -- the wet pulled down by a compressor keyed by the
 * input (below); crossfade -- Kilohearts' Delay's (measured): the mix
 * itself taken towards the dry, by min(1, 10 duck^2 level), the level
 * the input's mean square (both channels) through a 72 ms one-pole, its
 * root: the echoes give way to the input while it plays, back as it
 * stops (the plugin's to 2e-4 of the mix) */
static const char *const DLY_DUCKS[] = {"compress", "crossfade"};
/* the pan: balance -- the wet balanced as it's heard (ours); into lines --
 * Kilohearts' Delay's (measured): the input into each line on sqrt 2 x
 * the equal-power law of the side the line is heard on (unity in the
 * centre, +3 dB on a side's own; crossed, the left's input at the right's
 * gain), the repeats as they come, the dry untouched */
static const char *const DLY_PAN_LAWS[] = {"balance", "into lines"};
#define DLY_XF_MS 72.15
#define DLY_XF_GAIN 10.0f
static const char *const DLY_GROUPS[] = {"Time", "Feedback", "Out"};

static const DAW_PARAM_INFO DLY_INFO[DLY_PARAMS] = {
    {1, "sync", "", 0, 1, 1, TOGGLE, NULL, A, G_TIME, NULL},
    {2, "div left", "", 0, 11, 5, LIST, DIVS, A, G_TIME, "div L"},
    {3, "div right", "", 0, 11, 6, LIST, DIVS, A, G_TIME, "div R"},
    {4, "time left", "ms", 1, 2000, 250, LOG, NULL, A, G_TIME, "ms L"},
    {5, "time right", "ms", 1, 2000, 375, LOG, NULL, A, G_TIME, "ms R"},
    {6, "link", "", 0, 1, 1, TOGGLE, NULL, A, G_TIME, NULL},
    {7, "ping pong", "", 0, 2, 0, LIST, DLY_PP, A, G_FEEDBACK, "pingpong"},
    {8, "feedback", "%", 0, 95, 40, LIN, NULL, A, G_FEEDBACK, "fb"},
    {9, "filter", "", 0, 1, 1, TOGGLE, NULL, A, G_FEEDBACK, NULL},
    {10, "filter freq", "Hz", 50, 18000, 1000, LOG, NULL, A, G_FEEDBACK,
     "freq"},
    {11, "filter width", "oct", 0.5f, 9, 4, LIN, NULL, A, G_FEEDBACK, "width"},
    {12, "dry/wet", "%", 0, 100, 50, LIN, NULL, A, G_DLY_OUT, "mix"},
    {13, "duck", "%", 0, 100, 0, LIN, NULL, A, G_DLY_OUT, NULL},
    {14, "pan", "", -1, 1, 0, LIN, NULL, A, G_DLY_OUT, NULL},
    {15, "tone", "%", -100, 100, 0, LIN, NULL, A, G_FEEDBACK, NULL},
    {16, "duck mode", "", 0, 1, 0, LIST, DLY_DUCKS, A, G_DLY_OUT, "ducking"},
    {17, "pan law", "", 0, 1, 0, LIST, DLY_PAN_LAWS, A, G_DLY_OUT, "panlaw"},
};

/* the tone: Kilohearts' Delay's, measured -- first-order shelves on all
 * the lines give back (so a repeat's compounds), as deep as the time is
 * long (a damping per second, not per repeat): under 0 a high shelf at
 * 1140 Hz, 48.1 dB down a second of delay at -100 %; over 0 a low shelf
 * at 524 Hz, 49.4 dB a second at 100 % (the plugin's to 0.06 dB rms,
 * delays of 50 .. 500 ms) */
#define DLY_TONE_HI_HZ 1140.3f
#define DLY_TONE_LO_HZ 523.8f
#define DLY_TONE_HI_DB 48.11f
#define DLY_TONE_LO_DB 49.38f

/* the duck's compressor: the wet pulled down to where the input stays
 * under its threshold -- an input at -10 dB takes it 30 dB down, gone in
 * a mix -- coming back over its release once the input stops */
#define DLY_DUCK_DB -40.0f
#define DLY_DUCK_KNEE 12.0f
#define DLY_DUCK_ATTACK 2.0f
#define DLY_DUCK_RELEASE 100.0f

typedef struct {
  uint32_t rate;
  int live;
  float p[DLY_PARAMS];
  double bpm;
  float d[2], target[2]; /* the times, frames: now and where they go */
  float glide;           /* their pole */
  UDSP_SMOOTH fb, mix;   /* fractions */
  UDSP_SMOOTH duck;      /* a fraction */
  UDSP_SMOOTH gl, gr;    /* the wet's pan (balance) */
  UDSP_SMOOTH il, ir;    /* the lines' inputs' (into lines) */
  UDSP_COMP comp;        /* the duck's */
  float xf, xf_pole;     /* the crossfade's mean square, its one-pole */
  UDSP_EQ_BAND lo, hi;   /* the feedback's band */
  UDSP_SMOOTH gh, glo;   /* the tone's shelves' gains */
  float th, tlo;         /* their one-poles' coefficients, g / (1 + g) */
  float sh[2], slo[2];   /* and states */
  UDSP_LINE line[2];
  /* a chunk's times, reads (then the band's, interleaved) and pushes */
  float dt[2][DLY_CHUNK], y[2][DLY_CHUNK], yb[2 * DLY_CHUNK],
      push[2][DLY_CHUNK], gain[DLY_CHUNK];
  float mem[]; /* the lines' */
} DLY;

static uint32_t dly_line(uint32_t rate) {
  return udsp_line_size(DLY_MAX_S * rate + 4);
}

static size_t dly_size(const DAW_SETUP *setup) {
  return sizeof(DLY) + 2 * (size_t)dly_line(setup->rate) * sizeof(float);
}

/* a trapezoidal one-pole's g / (1 + g), g = tan(pi hz / rate) -- the
 * oscillator's sine over its cosine, as c-µdsp's EQ: no libm */
static float dly_pole(float hz, uint32_t rate) {
  const float t = hz / (float)rate;
  const float g = udsp_osc_sine(0.5f * t) / udsp_osc_sine(0.5f * t + 0.25f);
  return g / (1.0f + g);
}

static void dly_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  DLY *delay = state;
  const uint32_t line_len = dly_line(setup->rate);

  delay->rate = setup->rate;
  delay->bpm = 120.0;
  /* 1 - e^(-1 / frames), without libm's exp (udsp_exp2: the same bits
   * everywhere) */
  delay->glide = 1.0f - (float)udsp_exp2(-1.4426950408889634 * 1000.0 /
                                         (DLY_GLIDE_MS * (double)setup->rate));
  udsp_line_init(&delay->line[0], delay->mem, line_len);
  udsp_line_init(&delay->line[1], delay->mem + line_len, line_len);
  udsp_smooth_init(&delay->fb, 0.4f, daw_fx_smooth_frames(setup->rate));
  udsp_smooth_init(&delay->mix, 0.5f, daw_fx_smooth_frames(setup->rate));
  udsp_smooth_init(&delay->duck, 0.0f, daw_fx_smooth_frames(setup->rate));
  udsp_smooth_init(&delay->gl, 1.0f, daw_fx_smooth_frames(setup->rate));
  udsp_smooth_init(&delay->gr, 1.0f, daw_fx_smooth_frames(setup->rate));
  udsp_smooth_init(&delay->il, 1.0f, daw_fx_smooth_frames(setup->rate));
  udsp_smooth_init(&delay->ir, 1.0f, daw_fx_smooth_frames(setup->rate));
  udsp_smooth_init(&delay->gh, 1.0f, daw_fx_smooth_frames(setup->rate));
  udsp_smooth_init(&delay->glo, 1.0f, daw_fx_smooth_frames(setup->rate));
  delay->th = dly_pole(DLY_TONE_HI_HZ, setup->rate);
  delay->tlo = dly_pole(DLY_TONE_LO_HZ, setup->rate);
  delay->sh[0] = delay->sh[1] = delay->slo[0] = delay->slo[1] = 0.0f;
  delay->xf = 0.0f;
  delay->xf_pole = (float)udsp_exp2(-1.4426950408889634 * 1000.0 /
                                    (DLY_XF_MS * (double)setup->rate));
  udsp_comp_set(&delay->comp, DLY_DUCK_DB, 1e9f, DLY_DUCK_KNEE, DLY_DUCK_ATTACK,
                DLY_DUCK_RELEASE, 0, setup->rate);
  udsp_comp_reset(&delay->comp);
  udsp_eq_reset(&delay->lo);
  udsp_eq_reset(&delay->hi);
}

/* the tone's shelves' gains for the tone and the times (their mean) */
static void dly_tone_gains(DLY *delay) {
  const float x = delay->p[DLY_TONE] * 0.01f;
  const float sec =
      0.5f * (delay->target[0] + delay->target[1]) / (float)delay->rate;

  daw_fx_glide(&delay->gh,
               daw_fx_db(x < 0.0f ? x * sec * DLY_TONE_HI_DB : 0.0f),
               delay->live);
  daw_fx_glide(&delay->glo,
               daw_fx_db(x > 0.0f ? -x * sec * DLY_TONE_LO_DB : 0.0f),
               delay->live);
}

/* the times the parameters and the tempo ask for, in frames */
static void dly_targets(DLY *delay) {
  for (int c = 0; c < 2; c++) {
    const int idx = c && delay->p[DLY_LINK] < 0.5f;
    double frames;

    if (delay->p[DLY_SYNC] >= 0.5f) {
      const int division = (int)delay->p[idx ? DLY_DIV_R : DLY_DIV_L];
      frames = DIV_BEATS[division] * 60.0 / delay->bpm * delay->rate;
    }

    else {
      frames =
          (double)delay->p[idx ? DLY_MS_R : DLY_MS_L] * delay->rate / 1000.0;
    }

    const double top = (double)DLY_MAX_S * delay->rate;
    delay->target[c] =
        (float)(frames < 2.0 ? 2.0 : (frames > top ? top : frames));

    if (!delay->live) {
      delay->d[c] = delay->target[c];
    }
  }

  dly_tone_gains(delay);
}

static void dly_band(DLY *delay) {
  const float half = (float)udsp_exp2(0.5 * delay->p[DLY_WIDTH]);
  udsp_eq_set(&delay->lo, UDSP_EQ_LOW_CUT_12, delay->p[DLY_FREQ] / half,
              0.7071f, 0.0f, delay->rate);
  udsp_eq_set(&delay->hi, UDSP_EQ_HIGH_CUT_12, delay->p[DLY_FREQ] * half,
              0.7071f, 0.0f, delay->rate);
}

/* the pan's gains: the wet's for balance, the lines' inputs' for into
 * lines, the other pair at unity */
static void dly_pan(DLY *delay) {
  float l = 1.0f;
  float r = 1.0f;
  float il = 1.0f;
  float ir = 1.0f;

  if (delay->p[DLY_PAN_LAW] >= 0.5f) {
    udsp_pan_gains(delay->p[DLY_PAN], UDSP_PAN_EQUAL_POWER, &il, &ir);
    il *= 1.4142135623730951f;
    ir *= 1.4142135623730951f;
  }

  else {
    udsp_pan_gains(delay->p[DLY_PAN], UDSP_PAN_BALANCE, &l, &r);
  }

  daw_fx_glide(&delay->gl, l, delay->live);
  daw_fx_glide(&delay->gr, r, delay->live);
  daw_fx_glide(&delay->il, il, delay->live);
  daw_fx_glide(&delay->ir, ir, delay->live);
}

static void dly_set(void *state, uint32_t i, float x) {
  DLY *delay = state;
  delay->p[i] = x;

  switch (i) {
  case DLY_FEEDBACK:
    daw_fx_glide(&delay->fb, x * 0.01f, delay->live);
    break;
  case DLY_MIX:
    daw_fx_glide(&delay->mix, x * 0.01f, delay->live);
    break;
  case DLY_DUCK:
    daw_fx_glide(&delay->duck, x * 0.01f, delay->live);
    break;
  case DLY_PAN:
  case DLY_PAN_LAW:
    dly_pan(delay);
    break;
  case DLY_FILTER:
  case DLY_FREQ:
  case DLY_WIDTH:
    dly_band(delay);
    break;
  case DLY_PINGPONG:
  case DLY_DUCK_MODE:
    break;
  case DLY_TONE:
    dly_tone_gains(delay);
    break;
  default:
    dly_targets(delay);
    break;
  }
}

/* the tone's shelves over `count` interleaved frames: lp + gh hp, then
 * glo lp + hp; the gains are 1 only at 0 */
static void dly_tone(DLY *delay, float *y, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    const float gh = udsp_smooth_next(&delay->gh);
    const float glo = udsp_smooth_next(&delay->glo);

    if (gh == 1.0f && glo == 1.0f) {
      /* back at 0 (a frame at a time: where it lands doesn't depend on
       * the chunks): the frames as they are, the poles at rest */
      delay->sh[0] = delay->sh[1] = delay->slo[0] = delay->slo[1] = 0.0f;
      continue;
    }

    for (int c = 0; c < 2; c++) {
      float x = y[2 * i + c];
      float value = (x - delay->sh[c]) * delay->th;
      float lp = value + delay->sh[c];

      delay->sh[c] = lp + value;
      x = lp + gh * (x - lp);
      value = (x - delay->slo[c]) * delay->tlo;
      lp = value + delay->slo[c];
      delay->slo[c] = lp + value;
      y[2 * i + c] = glo * lp + (x - lp);
    }
  }
}

/* A chunk at a time: the times first (their glide doesn't hear the
 * line), the chunk as long as they're all longer than it -- then nothing
 * it reads is among its own pushes -- the reads, the band and the pushes
 * each at once. The same operations in the same order as a frame at a
 * time, so the same bits. */
static void dly_render(void *state, float *io, uint32_t frames) {
  DLY *delay = state;
  const int filter = delay->p[DLY_FILTER] >= 0.5f;
  const int pp = (int)(delay->p[DLY_PINGPONG] + 0.5f);

  while (frames) {
    const uint32_t want = frames < DLY_CHUNK ? frames : DLY_CHUNK;
    for (int c = 0; c < 2; c++) {
      float t = delay->d[c];
      for (uint32_t i = 0; i < want; i++) {
        t += (delay->target[c] - t) * delay->glide;
        delay->dt[c][i] = t;
      }
    }

    /* the longest start whose times are all longer than it (>= idx + 1);
     * the times are >= 2, so a frame always fits */
    uint32_t idx = 1;
    float lo =
        delay->dt[0][0] < delay->dt[1][0] ? delay->dt[0][0] : delay->dt[1][0];

    while (idx < want) {
      const float a = delay->dt[0][idx] < delay->dt[1][idx] ? delay->dt[0][idx]
                                                            : delay->dt[1][idx];
      lo = a < lo ? a : lo;

      if (lo < (float)idx + 2.0f) {
        break;
      }

      idx++;
    }

    for (int c = 0; c < 2; c++) {
      delay->d[c] = delay->dt[c][idx - 1];
      udsp_line_reads(&delay->line[c], delay->dt[c], delay->y[c], idx);
    }

    for (uint32_t i = 0; i < idx; i++) {
      delay->yb[2 * i] = delay->y[0][i];
      delay->yb[2 * i + 1] = delay->y[1][i];
    }

    if (filter) {
      UDSP_EQ_BAND *const band[2] = {&delay->lo, &delay->hi};
      udsp_eq_chain(band, 2, delay->yb, idx);
    }

    if (!udsp_smooth_settled(&delay->gh) || !udsp_smooth_settled(&delay->glo) ||
        delay->gh.value != 1.0f || delay->glo.value != 1.0f) {
      dly_tone(delay, delay->yb, idx);
    }

    else {
      delay->sh[0] = delay->sh[1] = delay->slo[0] = delay->slo[1] = 0.0f;
    }

    /* the duck's detector listens only while it's in use: turned up, it
     * starts from rest (its attack a couple of ms) */
    const int ducking =
        !udsp_smooth_settled(&delay->duck) || delay->duck.value != 0.0f;
    const int fade = delay->p[DLY_DUCK_MODE] >= 0.5f;
    const int shaped = ducking || !udsp_smooth_settled(&delay->gl) ||
                       !udsp_smooth_settled(&delay->gr) ||
                       delay->gl.value != 1.0f || delay->gr.value != 1.0f;

    if (fade) {
      /* the crossfade's level runs whatever the duck: turned up, it
       * knows the input already */
      udsp_comp_reset(&delay->comp);
      for (uint32_t i = 0; i < idx; i++) {
        const float l = io[2 * i];
        const float r = io[2 * i + 1];

        delay->xf = 0.5f * (l * l + r * r) +
                    delay->xf_pole * (delay->xf - 0.5f * (l * l + r * r));
        delay->gain[i] = sqrtf(delay->xf);
      }
    }

    else if (ducking) {
      udsp_comp_gain(&delay->comp, io, delay->gain, idx);
    }

    else {
      udsp_comp_reset(&delay->comp);
      for (uint32_t i = 0; i < idx; i++) {
        delay->gain[i] = 1.0f;
      }
    }

    const int inpan = !udsp_smooth_settled(&delay->il) ||
                      !udsp_smooth_settled(&delay->ir) ||
                      delay->il.value != 1.0f || delay->ir.value != 1.0f;
    for (uint32_t i = 0; i < idx; i++) {
      const float feedback = udsp_smooth_next(&delay->fb);
      const float mix = udsp_smooth_next(&delay->mix);
      float l = io[2 * i];
      float r = io[2 * i + 1];
      const float dl = l;
      const float dr = r;

      if (inpan) {
        /* a line's input at the gain of the side it's heard on: crossed,
         * the left's line is heard right */
        const float gain_l = udsp_smooth_next(&delay->il);
        const float gain_r = udsp_smooth_next(&delay->ir);

        l *= pp == 2 ? gain_r : gain_l;
        r *= pp == 2 ? gain_l : gain_r;
      }

      float y0 = delay->yb[2 * i];
      float y1 = delay->yb[2 * i + 1];

      if (pp == 2) {
        /* each side into its own line, the lines into each other; heard
         * crossed */
        delay->push[0][i] = l + feedback * y1;
        delay->push[1][i] = r + feedback * y0;
        const float t = y0;

        y0 = y1;
        y1 = t;
      }

      else if (pp) {
        /* the input into the left, each side's repeats into the other */
        delay->push[0][i] = 0.5f * (l + r) + feedback * y1;
        delay->push[1][i] = feedback * y0;
      }

      else {
        delay->push[0][i] = l + feedback * y0;
        delay->push[1][i] = r + feedback * y1;
      }

      /* the duck and the pan on what's heard, not on the repeats */
      float o0 = y0;
      float o1 = y1;
      float mw = mix;

      if (shaped || fade) {
        const float u = udsp_smooth_next(&delay->duck);
        float w = 1.0f;

        if (fade) {
          const float c = DLY_XF_GAIN * u * u * delay->gain[i];
          mw = mix * (1.0f - (c < 1.0f ? c : 1.0f));
        }

        else {
          w = 1.0f - u + u * delay->gain[i];
        }

        o0 *= w * udsp_smooth_next(&delay->gl);
        o1 *= w * udsp_smooth_next(&delay->gr);
      }

      io[2 * i] = dl * (1.0f - mw) + o0 * mw;
      io[2 * i + 1] = dr * (1.0f - mw) + o1 * mw;
    }

    udsp_line_write(&delay->line[0], delay->push[0], idx);
    udsp_line_write(&delay->line[1], delay->push[1], idx);
    io += 2 * idx;
    frames -= idx;
  }
}

static const DAW_SPLIT DLY_SPLIT = {dly_set, NULL, dly_render, NULL};

static void dly_process(void *state, const DAW_PROCESS *proc) {
  DLY *delay = state;
  const double bpm = proc->transport && proc->transport->bpm > 0.0
                         ? proc->transport->bpm
                         : 120.0;

  /* a tempo change glides the times; the first block's starts there */
  if (bpm != delay->bpm) {
    delay->bpm = bpm;
    dly_targets(delay);
  }

  delay->live = 1;
  daw_process_split(state, proc, &DLY_SPLIT);
}

int daw_delay_response(const float *params, uint32_t rate, double bpm,
                       int count, float span_ms, float *left, float *right) {
  const DAW_SETUP setup = {.rate = rate, .max_block = DAW_MAX_BLOCK};
  DLY *delay = calloc(1, dly_size(&setup));

  if (!delay || count < 1) {
    free(delay);
    return 0;
  }

  dly_init(delay, &setup, NULL);
  delay->bpm = bpm > 0.0 ? bpm : 120.0;

  for (uint32_t i = 0; i < DLY_PARAMS; i++) {
    dly_set(delay, i, params[i]);
  }

  /* the wet alone, unducked */
  dly_set(delay, DLY_MIX, 100.0f);
  dly_set(delay, DLY_DUCK, 0.0f);

  for (int k = 0; k < count; k++) {
    left[k] = right[k] = 0.0f;
  }

  const uint32_t frames = (uint32_t)((double)span_ms * rate / 1000.0);
  const double period = frames / (double)count;
  float io[2 * DLY_CHUNK];

  for (uint32_t f0 = 0; f0 < frames; f0 += DLY_CHUNK) {
    const uint32_t part = frames - f0 < DLY_CHUNK ? frames - f0 : DLY_CHUNK;
    memset(io, 0, sizeof io);

    if (f0 == 0) {
      io[0] = io[1] = 1.0f;
    }

    dly_render(delay, io, part);
    for (uint32_t i = 0; i < part; i++) {
      int idx = (int)((f0 + i) / period);
      idx = idx >= count ? count - 1 : idx;
      const float l = fabsf(io[2 * i]);
      const float r = fabsf(io[2 * i + 1]);

      left[idx] = l > left[idx] ? l : left[idx];
      right[idx] = r > right[idx] ? r : right[idx];
    }
  }

  free(delay);
  return 1;
}

/* the repeats, until the feedback has taken them 60 dB down */
static uint32_t dly_tail(const void *state) {
  const DLY *delay = state;
  const float feedback = delay->fb.target;
  const float t =
      delay->target[0] > delay->target[1] ? delay->target[0] : delay->target[1];

  if (feedback <= 0.001f) {
    return (uint32_t)t;
  }

  return (uint32_t)((-3.0 / log10(feedback) + 1.0) * t);
}

static const uint32_t DLY_HANDLES[] = {DLY_MS_L, DLY_MS_R, DLY_FEEDBACK};
static const DAW_PICTURE DLY_PICTURES[] = {
    {G_TIME, DAW_PICTURE_TAPS, 0, 2, DLY_HANDLES, N(DLY_HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_delay_type = {
    .id = "daw.delay",
    .name = "Delay",
    .role = DAW_ROLE_EFFECT,
    .n_params = DLY_PARAMS,
    .params = DLY_INFO,
    .size = dly_size,
    .init = dly_init,
    .set_param = dly_set,
    .process = dly_process,
    .tail = dly_tail,
    .groups = DLY_GROUPS,
    .n_groups = N(DLY_GROUPS),
    .pictures = DLY_PICTURES,
    .n_pictures = N(DLY_PICTURES),
};

/* --- daw.chorus --------------------------------------------------------- */

static const char *const CHO_MODES[] = {"chorus", "ensemble", "vibrato"};
#define CHO_MAX_MS 50

static const DAW_PARAM_INFO CHO_INFO[CHO_PARAMS] = {
    {1, "mode", "", 0, 2, 0, LIST, CHO_MODES, A, 0, NULL},
    {2, "rate", "Hz", 0.05f, 10, 0.8f, LOG, NULL, A, 0, NULL},
    {3, "depth", "ms", 0, 10, 2, LIN, NULL, A, 0, NULL},
    {4, "delay", "ms", 1, 30, 7, LOG, NULL, A, 0, NULL},
    {5, "feedback", "%", -90, 90, 0, LIN, NULL, A, 0, "fb"},
    {6, "width", "%", 0, 100, 100, LIN, NULL, A, 0, NULL},
    {7, "dry/wet", "%", 0, 100, 50, LIN, NULL, A, 0, "mix"},
};

typedef struct {
  uint32_t rate;
  int live, mode;
  uint32_t phase, inc;               /* the sweep, a turn in 2^32 */
  float width;                       /* the right's phase offset, turns */
  UDSP_SMOOTH depth, delay, fb, mix; /* frames, frames, fractions */
  UDSP_LINE line[2];
  float mem[]; /* the lines' */
} CHO;

static uint32_t cho_line(uint32_t rate) {
  return udsp_line_size(CHO_MAX_MS * rate / 1000 + 4);
}

static size_t cho_size(const DAW_SETUP *setup) {
  return sizeof(CHO) + 2 * (size_t)cho_line(setup->rate) * sizeof(float);
}

static void cho_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  CHO *chorus = state;
  const uint32_t line_len = cho_line(setup->rate);
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  chorus->rate = setup->rate;
  udsp_line_init(&chorus->line[0], chorus->mem, line_len);
  udsp_line_init(&chorus->line[1], chorus->mem + line_len, line_len);
  udsp_smooth_init(&chorus->depth, 0.0f, frames);
  udsp_smooth_init(&chorus->delay, 0.0f, frames);
  udsp_smooth_init(&chorus->fb, 0.0f, frames);
  udsp_smooth_init(&chorus->mix, 0.0f, frames);
}

static void cho_set(void *state, uint32_t i, float x) {
  CHO *chorus = state;
  const float ms = (float)chorus->rate / 1000.0f;

  switch (i) {
  case CHO_MODE:
    chorus->mode = (int)x;
    break;
  case CHO_RATE:
    chorus->inc = udsp_osc_inc_hz(x, chorus->rate);
    break;
  case CHO_DEPTH:
    daw_fx_glide(&chorus->depth, x * ms, chorus->live);
    break;
  case CHO_DELAY:
    daw_fx_glide(&chorus->delay, x * ms, chorus->live);
    break;
  case CHO_FEEDBACK:
    daw_fx_glide(&chorus->fb, x * 0.01f, chorus->live);
    break;
  case CHO_WIDTH:
    chorus->width = x * 0.0025f; /* 100 %: a quarter turn */
    break;
  default:
    daw_fx_glide(&chorus->mix, x * 0.01f, chorus->live);
    break;
  }
}

#define CHO_RUN 64 /* frames: the sweep's delays a run at a time */

/* `count` frames (up to CHO_RUN): every voice's delays for the run first, then
 * its reads through them -- the run's at once where they all reach back
 * before it (delays from 1 ms: all but the shortest runs at low rates),
 * else a frame at a time, each read before the frame's push */
static void cho_run(CHO *chorus, float *io, uint32_t count) {
  const int voices = chorus->mode == 1 ? 3 : (chorus->mode == 2 ? 1 : 2);
  const float share = 1.0f / (float)voices;
  float depth[CHO_RUN];
  float base[CHO_RUN];
  float fb[CHO_RUN];
  float mix[CHO_RUN];
  float turns[CHO_RUN];
  float delay[3][2][CHO_RUN];

  udsp_smooth_render(&chorus->depth, depth, count);
  udsp_smooth_render(&chorus->delay, base, count);
  udsp_smooth_render(&chorus->fb, fb, count);
  udsp_smooth_render(&chorus->mix, mix, count);

  for (uint32_t i = 0; i < count; i++) {
    base[i] += 2.0f;
    turns[i] =
        (float)(chorus->phase + i * chorus->inc) * (1.0f / 4294967296.0f);
  }

  chorus->phase += count * chorus->inc;
  float lo = base[0];

  for (int value = 0; value < voices; value++) {
    /* the voices spread around the turn; two of them half a turn
     * apart, so one rises while the other falls */
    for (int ch = 0; ch < 2; ch++) {
      float *dv = delay[value][ch];
      for (uint32_t i = 0; i < count; i++) {
        float tv = turns[i] + (float)value * share;
        if (ch) {
          tv += chorus->width;
        }

        dv[i] = tv - (float)(int)tv;
      }

      udsp_osc_sines(dv, dv, count);
      for (uint32_t i = 0; i < count; i++) {
        dv[i] = base[i] + depth[i] * 0.5f * (1.0f + dv[i]);
        lo = dv[i] < lo ? dv[i] : lo;
      }
    }
  }

  const int ahead = lo >= (float)(count + 1);
  if (ahead) {
    for (int value = 0; value < voices; value++) {
      udsp_line_reads(&chorus->line[0], delay[value][0], delay[value][0],
                      count);
      udsp_line_reads(&chorus->line[1], delay[value][1], delay[value][1],
                      count);
    }
  }

  float push[2][CHO_RUN];
  for (uint32_t i = 0; i < count; i++) {
    float y[2] = {0.0f, 0.0f};
    for (int value = 0; value < voices; value++) {
      for (int ch = 0; ch < 2; ch++) {
        y[ch] += ahead ? delay[value][ch][i]
                       : udsp_line_read(&chorus->line[ch], delay[value][ch][i]);
      }
    }

    y[0] *= share;
    y[1] *= share;
    const float l = io[2 * i];
    const float r = io[2 * i + 1];

    push[0][i] = l + fb[i] * y[0];
    push[1][i] = r + fb[i] * y[1];

    if (!ahead) {
      udsp_line_push(&chorus->line[0], push[0][i]);
      udsp_line_push(&chorus->line[1], push[1][i]);
    }

    if (chorus->mode == 2) {
      io[2 * i] = y[0];
      io[2 * i + 1] = y[1];
    }

    else {
      const float mono = mix[i];
      io[2 * i] = l * (1.0f - mono) + y[0] * mono;
      io[2 * i + 1] = r * (1.0f - mono) + y[1] * mono;
    }
  }

  if (ahead) {
    udsp_line_write(&chorus->line[0], push[0], count);
    udsp_line_write(&chorus->line[1], push[1], count);
  }
}

static void cho_render(void *state, float *io, uint32_t frames) {
  while (frames) {
    const uint32_t part = frames < CHO_RUN ? frames : CHO_RUN;
    cho_run(state, io, part);
    io += 2 * part;
    frames -= part;
  }
}

static const DAW_SPLIT CHO_SPLIT = {cho_set, NULL, cho_render, NULL};

static void cho_process(void *state, const DAW_PROCESS *proc) {
  ((CHO *)state)->live = 1;
  daw_process_split(state, proc, &CHO_SPLIT);
}

/* the sweep on (its glides settled long before it sleeps) */
static void cho_idle(void *state, uint32_t frames) {
  CHO *chorus = state;
  chorus->phase += chorus->inc * frames;
}

const DAW_DEVICE_TYPE daw_chorus_type = {
    .id = "daw.chorus",
    .name = "Chorus",
    .role = DAW_ROLE_EFFECT,
    .n_params = CHO_PARAMS,
    .params = CHO_INFO,
    .size = cho_size,
    .init = cho_init,
    .set_param = cho_set,
    .process = cho_process,
    .idle = cho_idle,
};

/* --- daw.saturator ------------------------------------------------------ */

static const char *const CURVES[] = {"soft", "hard", "fold",   "tube",
                                     "root", "tanh", "quintic"};
_Static_assert(sizeof CURVES / sizeof *CURVES == UDSP_SHAPES,
               "a name per c-µdsp shape");
static const char *const SAT_DCS[] = {"10 Hz", "30 Hz", "off"};
/* oversampling: off; 4x; Kilohearts -- 4x and the Distortion's filters
 * after it. The plugin through vst3host (notes/render-tests.md
 * "The top end, looked into"): its small-signal response re 1 kHz -0.5 dB
 * at 10 kHz, -2.0 at 18, -6.6 at 20, -32 at 22, -53 at 24, wet and dry
 * alike, its latency 3 (its impulse's peak at 4); fitted (Steiglitz-
 * McBride) so that our 4x up and down and these sections together are its
 * impulse response 11 frames later, to -52 dB, its magnitude to 0.1 dB
 * under 21 kHz. Driven (drum and chord material, Overdrive and Hard Clip
 * at +6 and +20 dB) ours vs the plugin -14 dB off -> -23..-30 dB, 16-22
 * kHz within 1.6 dB (off: +11 dB at 20-22 kHz). */
static const char *const SAT_OVERSAMPLINGS[] = {"off", "4x", "filtered"};
enum { SAT_OS_OFF, SAT_OS_4X, SAT_OS_KHS };
static const UDSP_SOS_SECTION KHS_DIST[] = {
    {0.0022094828f, -0.00847912033f, 0.00899053653f, -0.628660564f,
     0.13209964f},
    {1.0f, -2.34956571f, 4.00713522f, -0.331766703f, 0.152977216f},
    {1.0f, 0.0485904499f, 3.86280726f, 0.171952687f, 0.174855589f},
    {1.0f, 2.35919865f, 3.53793539f, 0.773857786f, 0.21529112f},
    {1.0f, 1.98865936f, 0.99111393f, 0.21356763f, -0.192241503f},
    {1.0f, 1.77485091f, 0.827859612f, 1.43132891f, 0.671079173f},
};
/* frames late: 4x's up and down 4.6 at DC; the plugin's 3 and the fit's
 * 11 */
#define SAT_OS_LATENCY 5
#define SAT_KHS_LATENCY 14

/* bias, spread and dynamics are Kilohearts' Distortion's, measured
 * through the plugin (notes/vst-replace.md): the curve taken at
 * the input plus the bias, less the curve at the bias (no offset out of
 * silence); spread adds to the left's bias and takes from the right's;
 * dynamics scales the input by a level g before the curve and the result
 * back after -- g = 1 - dynamics + dynamics * the level, a follower on
 * |x| per channel (the gap halved each millisecond rising, a 36 ms
 * release), so at 100 % the curve sees every level as 1 */
enum { G_SHAPER, G_SAT_OUT };
static const char *const SAT_GROUPS[] = {"Shaper", "Out"};
static const DAW_PARAM_INFO SAT_INFO[SAT_PARAMS] = {
    {1, "drive", "dB", -12, 36, 6, LIN, NULL, A, G_SHAPER, NULL},
    {2, "curve", "", 0, UDSP_SHAPES - 1, 0, LIST, CURVES, A, G_SHAPER, NULL},
    {3, "output", "dB", -36, 12, 0, LIN, NULL, A, G_SAT_OUT, NULL},
    {4, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, G_SAT_OUT, "mix"},
    {5, "bias", "", -1, 1, 0, LIN, NULL, A, G_SHAPER, NULL},
    {6, "spread", "", 0, 1, 0, LIN, NULL, A, G_SHAPER, NULL},
    {7, "dynamics", "%", 0, 100, 0, LIN, NULL, A, G_SHAPER, "dyn"},
    {8, "dc filter", "", 0, 2, 0, LIST, SAT_DCS, A, G_SAT_OUT, "dc"},
    {9, "oversampling", "", 0, 2, 0, LIST, SAT_OVERSAMPLINGS, A, G_SAT_OUT,
     "os"},
};

typedef struct {
  int live, dc_kind;
  UDSP_SHAPE curve;
  UDSP_SMOOTH drive, out, mix;   /* gains, a fraction */
  UDSP_SMOOTH bias, spread, dyn; /* as set; dynamics a fraction */
  float env[2], att, rel;        /* the level per channel, its coefficients */
  float att4, rel4;              /* the follower's at 4x */
  float rate;
  UDSP_EQ_BAND dc; /* the offset out: a low cut at 10 Hz (or 30 Hz) */
  int os;          /* SAT_OS_* */
  UDSP_OS ov;
  UDSP_SOS post;               /* Kilohearts': its filters */
  DAW_FX_METER m;              /* the input's peak: the panel's */
  float hi[8 * DAW_MAX_BLOCK]; /* a block at 4x */
} SAT;

static size_t sat_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(SAT);
}

static void sat_dc(SAT *sat, int kind) {
  sat->dc_kind = kind;
  udsp_eq_reset(&sat->dc);
  udsp_eq_set(&sat->dc, UDSP_EQ_LOW_CUT_12, kind == 1 ? 30.0f : 10.0f, 0.7071f,
              0.0f, sat->rate);
}

static void sat_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  SAT *sat = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  udsp_smooth_init(&sat->drive, 1.0f, frames);
  udsp_smooth_init(&sat->out, 1.0f, frames);
  udsp_smooth_init(&sat->mix, 1.0f, frames);
  udsp_smooth_init(&sat->bias, 0.0f, frames);
  udsp_smooth_init(&sat->spread, 0.0f, frames);
  udsp_smooth_init(&sat->dyn, 0.0f, frames);
  sat->env[0] = sat->env[1] = 0.0f;
  sat->att = (float)udsp_exp2(-1000.0 / setup->rate);
  sat->rel =
      (float)udsp_exp2(-1.4426950408889634 * 1000.0 / (36.0 * setup->rate));
  sat->att4 = (float)udsp_exp2(-1000.0 / (4.0 * setup->rate));
  sat->rel4 =
      (float)udsp_exp2(-1.4426950408889634 * 1000.0 / (144.0 * setup->rate));
  sat->rate = (float)setup->rate;
  daw_fx_meter_init(&sat->m);
  sat_dc(sat, 0);
}

static void sat_set(void *state, uint32_t i, float x) {
  SAT *sat = state;
  switch (i) {
  case SAT_DRIVE:
    daw_fx_glide(&sat->drive, daw_fx_db(x), sat->live);
    break;
  case SAT_CURVE:
    sat->curve = (UDSP_SHAPE)(int)x;
    break;
  case SAT_OUTPUT:
    daw_fx_glide(&sat->out, daw_fx_db(x), sat->live);
    break;
  case SAT_BIAS:
    daw_fx_glide(&sat->bias, x, sat->live);
    break;
  case SAT_SPREAD:
    daw_fx_glide(&sat->spread, x, sat->live);
    break;
  case SAT_DYNAMICS:
    daw_fx_glide(&sat->dyn, x * 0.01f, sat->live);
    break;
  case SAT_DC:
    if ((int)x != sat->dc_kind) {
      sat_dc(sat, (int)x);
    }

    break;
  case SAT_OVERSAMPLING:
    if ((int)x != sat->os) {
      sat->os = (int)x;
      udsp_os_reset(&sat->ov);
      udsp_sos_init(&sat->post, KHS_DIST,
                    (int)(sizeof KHS_DIST / sizeof *KHS_DIST));
    }

    break;
  default:
    daw_fx_glide(&sat->mix, x * 0.01f, sat->live);
    break;
  }
}

static int sat_settled(const SAT *sat) {
  return udsp_smooth_settled(&sat->drive) && udsp_smooth_settled(&sat->out) &&
         udsp_smooth_settled(&sat->mix);
}

/* the follower over a block, the levels kept */
static void sat_follow(SAT *sat, const float *io, uint32_t frames) {
  for (int c = 0; c < 2; c++) {
    float env_now = sat->env[c];
    for (uint32_t i = 0; i < frames; i++) {
      const float a = fabsf(io[2 * i + c]);
      env_now = a + (a > env_now ? sat->att : sat->rel) * (env_now - a);
    }

    sat->env[c] = env_now;
  }
}

/* bias, spread or dynamics in: a frame at a time */
static void sat_shaped(SAT *sat, float *io, uint32_t frames) {
  for (uint32_t i = 0; i < frames; i++) {
    const float gain = udsp_smooth_next(&sat->drive);
    const float out = udsp_smooth_next(&sat->out);
    const float mix = udsp_smooth_next(&sat->mix);
    const float b = udsp_smooth_next(&sat->bias);
    const float sp = udsp_smooth_next(&sat->spread);
    const float depth = udsp_smooth_next(&sat->dyn);

    for (int c = 0; c < 2; c++) {
      const float x = io[2 * i + c];
      const float a = fabsf(x);
      const float env_now = sat->env[c] =
          a + (a > sat->env[c] ? sat->att : sat->rel) * (sat->env[c] - a);
      const float l = 1.0f - depth + depth * env_now;
      const float level = l > 1e-6f ? l : 1e-6f;
      const float bb = c ? b - sp : b + sp;
      const float w = level * (udsp_shape1(sat->curve, x * gain / level + bb) -
                               udsp_shape1(sat->curve, bb));

      io[2 * i + c] = (x * (1.0f - mix) + w * mix) * out;
    }
  }
}

/* at 4x: the curve, the mix and the follower at the oversampled rate, the
 * gains gliding a frame at a time; Kilohearts', its filters after */
static void sat_os(SAT *sat, float *io, uint32_t frames) {
  udsp_os_up(&sat->ov, io, sat->hi, frames, 4);
  for (uint32_t i = 0; i < frames; i++) {
    const float gain = udsp_smooth_next(&sat->drive);
    const float out = udsp_smooth_next(&sat->out);
    const float mix = udsp_smooth_next(&sat->mix);
    const float b = udsp_smooth_next(&sat->bias);
    const float sp = udsp_smooth_next(&sat->spread);
    const float depth = udsp_smooth_next(&sat->dyn);
    /* the bias's own shape, a frame's (fmaxf's answer below, NaN too,
     * without libm's call) */
    const float bb[2] = {b + sp, b - sp};
    const float sb[2] = {udsp_shape1(sat->curve, bb[0]),
                         udsp_shape1(sat->curve, bb[1])};

    for (int j = 0; j < 4; j++) {
      float *h = sat->hi + 8 * i + 2 * j;
      for (int c = 0; c < 2; c++) {
        const float x = h[c];
        const float a = fabsf(x);
        const float env_now = sat->env[c] =
            a + (a > sat->env[c] ? sat->att4 : sat->rel4) * (sat->env[c] - a);
        const float l = 1.0f - depth + depth * env_now;
        const float level = l > 1e-6f ? l : 1e-6f;
        const float w =
            level * (udsp_shape1(sat->curve, x * gain / level + bb[c]) - sb[c]);

        h[c] = (x * (1.0f - mix) + w * mix) * out;
      }
    }
  }

  udsp_os_down(&sat->ov, sat->hi, io, frames, 4);
  if (sat->os == SAT_OS_KHS) {
    udsp_sos_stereo(&sat->post, io, frames);
  }
}

static void sat_render(void *state, float *io, uint32_t frames) {
  SAT *sat = state;
  daw_fx_meter_peak(&sat->m, io, frames);

  if (sat->os != SAT_OS_OFF) {
    for (uint32_t k = 0; k < frames; k += DAW_MAX_BLOCK) {
      const uint32_t part =
          frames - k < DAW_MAX_BLOCK ? frames - k : DAW_MAX_BLOCK;
      sat_os(sat, io + 2 * (size_t)k, part);
    }
  }

  else if (!udsp_smooth_settled(&sat->bias) ||
           !udsp_smooth_settled(&sat->spread) ||
           !udsp_smooth_settled(&sat->dyn) || sat->bias.value != 0.0f ||
           sat->spread.value != 0.0f || sat->dyn.value != 0.0f) {
    sat_shaped(sat, io, frames);
  }

  else {
    sat_follow(sat, io, frames);
    uint32_t i = 0;

    /* gliding a frame at a time; settled, the rest at once in c-µdsp's
     * lanes (the same bits) */
    for (; i < frames && !sat_settled(sat); i++) {
      const float gain = udsp_smooth_next(&sat->drive);
      const float out = udsp_smooth_next(&sat->out);
      const float mix = udsp_smooth_next(&sat->mix);

      for (int c = 0; c < 2; c++) {
        const float x = io[2 * i + c];
        const float w = udsp_shape1(sat->curve, x * gain);

        io[2 * i + c] = (x * (1.0f - mix) + w * mix) * out;
      }
    }

    if (i < frames) {
      udsp_shape_mix(io + 2 * i, 2 * (size_t)(frames - i), sat->curve,
                     sat->drive.value, sat->mix.value, sat->out.value);
    }
  }

  if (sat->dc_kind != 2) {
    udsp_eq_stereo(&sat->dc, io, frames);
  }
}

static const DAW_SPLIT SAT_SPLIT = {sat_set, NULL, sat_render, NULL};

static uint32_t sat_latency(const void *state) {
  const int os = ((const SAT *)state)->os;
  return os == SAT_OS_KHS  ? SAT_KHS_LATENCY
         : os == SAT_OS_4X ? SAT_OS_LATENCY
                           : 0;
}

static void sat_process(void *state, const DAW_PROCESS *proc) {
  SAT *sat = state;
  sat->live = 1;
  daw_process_split(state, proc, &SAT_SPLIT);
  daw_fx_meter_publish(&sat->m, 1.0f);
}

float daw_saturator_curve(const float *params, float x, int c) {
  const UDSP_SHAPE curve = (UDSP_SHAPE)(int)params[SAT_CURVE];
  const float gain = daw_fx_db(params[SAT_DRIVE]);
  const float out_gain = daw_fx_db(params[SAT_OUTPUT]);
  const float mix = params[SAT_MIX] * 0.01f;
  const float depth = params[SAT_DYNAMICS] * 0.01f;
  const float b = c ? params[SAT_BIAS] - params[SAT_SPREAD]
                    : params[SAT_BIAS] + params[SAT_SPREAD];
  /* (the follower settled on a steady level: |x|) */
  const float l = 1.0f - depth + depth * fabsf(x);
  const float level = l > 1e-6f ? l : 1e-6f;
  const float w = level * (udsp_shape1(curve, x * gain / level + b) -
                           udsp_shape1(curve, b));

  return (x * (1.0f - mix) + w * mix) * out_gain;
}

void daw_saturator_read(const void *state, DAW_SAT_READING *out) {
  float gain;
  daw_fx_meter_read(&((const SAT *)state)->m, &out->level, &gain, &out->blocks);
}

static const uint32_t SAT_HANDLES[] = {SAT_DRIVE, SAT_BIAS};
static const DAW_PICTURE SAT_PICTURES[] = {
    {G_SHAPER, DAW_PICTURE_SHAPER, 0, 1, SAT_HANDLES, N(SAT_HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_saturator_type = {
    .id = "daw.saturator",
    .name = "Saturation",
    .role = DAW_ROLE_EFFECT,
    .n_params = SAT_PARAMS,
    .params = SAT_INFO,
    .size = sat_size,
    .init = sat_init,
    .set_param = sat_set,
    .process = sat_process,
    .latency = sat_latency,
    .groups = SAT_GROUPS,
    .n_groups = N(SAT_GROUPS),
    .pictures = SAT_PICTURES,
    .n_pictures = N(SAT_PICTURES),
};

/* --- daw.disperser (d10b) ----------------------------------------------- */

static const DAW_PARAM_INFO DIS_INFO[DIS_PARAMS] = {
    {1, "amount", "", 0, UDSP_DISPERSE_MAX, 32, LIN, NULL, A, 0, NULL},
    {2, "frequency", "Hz", 20, 20000, 1000, LOG, NULL, A, 0, "freq"},
    {3, "pinch", "", 0.25f, 20, 1, LOG, NULL, A, 0, NULL},
    {4, "spread", "oct", 0, 6, 0, LIN, NULL, A, 0, NULL},
    {5, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, 0, "mix"},
};

typedef struct {
  uint32_t rate, pos;
  int live;
  /* the amount, the frequency (as octaves: a glide even across them),
   * the pinch, the spread, the mix */
  UDSP_SMOOTH amount, oct, pinch, spread, mix;
  UDSP_DISPERSE d;
  float dry[2 * DAW_MAX_BLOCK];
} DIS;

static size_t dis_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(DIS);
}

/* Hz as octaves over 1 kHz (dyn.h's log2: no libm), so the frequency
 * glides evenly to the ear */
static float dis_oct(float hz) { return udsp_log2f(hz * 0.001f); }

static void dis_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  DIS *distortion = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  distortion->rate = setup->rate;
  udsp_smooth_init(&distortion->amount, 32.0f, frames);
  udsp_smooth_init(&distortion->oct, 0.0f, frames);
  udsp_smooth_init(&distortion->pinch, 1.0f, frames);
  udsp_smooth_init(&distortion->spread, 0.0f, frames);
  udsp_smooth_init(&distortion->mix, 1.0f, frames);
  udsp_disperse_reset(&distortion->d);
}

static void dis_tune(DIS *distortion) {
  udsp_disperse_set(&distortion->d, distortion->amount.value,
                    1000.0f * (float)udsp_exp2(distortion->oct.value),
                    distortion->pinch.value, distortion->spread.value,
                    distortion->rate);
}

static void dis_set(void *state, uint32_t i, float x) {
  DIS *distortion = state;
  switch (i) {
  case DIS_AMOUNT:
    daw_fx_glide(&distortion->amount, x, distortion->live);
    break;
  case DIS_FREQ:
    daw_fx_glide(&distortion->oct, dis_oct(x), distortion->live);
    break;
  case DIS_PINCH:
    daw_fx_glide(&distortion->pinch, x, distortion->live);
    break;
  case DIS_SPREAD:
    daw_fx_glide(&distortion->spread, x, distortion->live);
    break;
  default:
    daw_fx_glide(&distortion->mix, x * 0.01f, distortion->live);
    return;
  }

  dis_tune(distortion);
}

static int dis_settled(const DIS *distortion) {
  return udsp_smooth_settled(&distortion->amount) &&
         udsp_smooth_settled(&distortion->oct) &&
         udsp_smooth_settled(&distortion->pinch) &&
         udsp_smooth_settled(&distortion->spread);
}

static void dis_render(void *state, float *io, uint32_t frames) {
  DIS *distortion = state;
  while (frames) {
    if (distortion->pos == 0 && !dis_settled(distortion)) {
      udsp_smooth_skip(&distortion->amount, DAW_FX_STEP);
      udsp_smooth_skip(&distortion->oct, DAW_FX_STEP);
      udsp_smooth_skip(&distortion->pinch, DAW_FX_STEP);
      udsp_smooth_skip(&distortion->spread, DAW_FX_STEP);
      dis_tune(distortion);
    }

    /* settled, the rest at once: the same bits as a period at a time
     * (c-µdsp's wavefront pays its head and tail once a call) */
    const uint32_t idx = dis_settled(distortion)
                             ? frames
                             : daw_fx_chunk(distortion->pos, frames);
    memcpy(distortion->dry, io, 2 * idx * sizeof(float));
    udsp_disperse_stereo(&distortion->d, io, idx);

    for (uint32_t i = 0; i < idx; i++) {
      const float mix = udsp_smooth_next(&distortion->mix);
      io[2 * i] = distortion->dry[2 * i] * (1.0f - mix) + io[2 * i] * mix;
      io[2 * i + 1] =
          distortion->dry[2 * i + 1] * (1.0f - mix) + io[2 * i + 1] * mix;
    }

    io += 2 * idx;
    frames -= idx;
    distortion->pos = (distortion->pos + idx) % DAW_FX_STEP;
  }
}

static const DAW_SPLIT DIS_SPLIT = {dis_set, NULL, dis_render, NULL};

static void dis_process(void *state, const DAW_PROCESS *proc) {
  ((DIS *)state)->live = 1;
  daw_process_split(state, proc, &DIS_SPLIT);
}

/* the smear's length: each stage delays its frequency by 2 Q / (pi f)
 * at most, the lowest stage's the longest; twice that for its ring */
static uint32_t dis_tail(const void *state) {
  const DIS *distortion = state;
  const float lo = 1000.0f * (float)udsp_exp2(distortion->oct.target -
                                              0.5f * distortion->spread.target);
  const double s = 2.0 * distortion->amount.target * 2.0 *
                   distortion->pinch.target /
                   (3.141592653589793 * (lo < 10.0f ? 10.0f : lo));

  return (uint32_t)(s * distortion->rate) + 1;
}

static void dis_idle(void *state, uint32_t frames) {
  DIS *distortion = state;
  distortion->pos = (uint32_t)((distortion->pos + frames) % DAW_FX_STEP);
}

const DAW_DEVICE_TYPE daw_disperser_type = {
    .id = "daw.disperser",
    .name = "Dispersion",
    .role = DAW_ROLE_EFFECT,
    .n_params = DIS_PARAMS,
    .params = DIS_INFO,
    .size = dis_size,
    .init = dis_init,
    .set_param = dis_set,
    .process = dis_process,
    .tail = dis_tail,
    .idle = dis_idle,
};
