#include "effects.h"

#include <math.h>
#include <string.h>

#include "fx/disperse.h"
#include "fx/dyn.h"
#include "fx/eq.h"
#include "fx/fdn.h"
#include "fx/gain.h"
#include "fx/line.h"
#include "fx/shape.h"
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

double daw_delay_beats(int div) {
  return DIV_BEATS[div < 0                 ? 0
                   : div >= DAW_DELAY_DIVS ? DAW_DELAY_DIVS - 1
                                           : div];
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
static const char *const DLY_GROUPS[] = {"Time", "Feedback", "Out"};

static const DAW_PARAM_INFO DLY_INFO[DLY_PARAMS] = {
    {1, "sync", "", 0, 1, 1, TOGGLE, NULL, A, G_TIME, NULL},
    {2, "div left", "", 0, 11, 5, LIST, DIVS, A, G_TIME, "div L"},
    {3, "div right", "", 0, 11, 6, LIST, DIVS, A, G_TIME, "div R"},
    {4, "time left", "ms", 1, 2000, 250, LOG, NULL, A, G_TIME, "ms L"},
    {5, "time right", "ms", 1, 2000, 375, LOG, NULL, A, G_TIME, "ms R"},
    {6, "link", "", 0, 1, 1, TOGGLE, NULL, A, G_TIME, NULL},
    {7, "ping pong", "", 0, 1, 0, TOGGLE, NULL, A, G_FEEDBACK, "pingpong"},
    {8, "feedback", "%", 0, 95, 40, LIN, NULL, A, G_FEEDBACK, "fb"},
    {9, "filter", "", 0, 1, 1, TOGGLE, NULL, A, G_FEEDBACK, NULL},
    {10, "filter freq", "Hz", 50, 18000, 1000, LOG, NULL, A, G_FEEDBACK,
     "freq"},
    {11, "filter width", "oct", 0.5f, 9, 4, LIN, NULL, A, G_FEEDBACK, "width"},
    {12, "dry/wet", "%", 0, 100, 50, LIN, NULL, A, G_DLY_OUT, "mix"},
    {13, "duck", "%", 0, 100, 0, LIN, NULL, A, G_DLY_OUT, NULL},
    {14, "pan", "", -1, 1, 0, LIN, NULL, A, G_DLY_OUT, NULL},
};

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
  UDSP_SMOOTH gl, gr;    /* the wet's pan */
  UDSP_COMP comp;        /* the duck's */
  UDSP_EQ_BAND lo, hi;   /* the feedback's band */
  UDSP_LINE line[2];
  /* a chunk's times, reads (then the band's, interleaved) and pushes */
  float dt[2][DLY_CHUNK], y[2][DLY_CHUNK], yb[2 * DLY_CHUNK],
      push[2][DLY_CHUNK], gain[DLY_CHUNK];
  float mem[]; /* the lines' */
} DLY;

static uint32_t dly_line(uint32_t rate) {
  return udsp_line_size(DLY_MAX_S * rate + 4);
}

static size_t dly_size(const DAW_SETUP *s) {
  return sizeof(DLY) + 2 * (size_t)dly_line(s->rate) * sizeof(float);
}

static void dly_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  DLY *d = st;
  const uint32_t n = dly_line(s->rate);
  d->rate = s->rate;
  d->bpm = 120.0;
  /* 1 - e^(-1 / frames), without libm's exp (udsp_exp2: the same bits
   * everywhere) */
  d->glide = 1.0f - (float)udsp_exp2(-1.4426950408889634 * 1000.0 /
                                     (DLY_GLIDE_MS * (double)s->rate));
  udsp_line_init(&d->line[0], d->mem, n);
  udsp_line_init(&d->line[1], d->mem + n, n);
  udsp_smooth_init(&d->fb, 0.4f, daw_fx_smooth_frames(s->rate));
  udsp_smooth_init(&d->mix, 0.5f, daw_fx_smooth_frames(s->rate));
  udsp_smooth_init(&d->duck, 0.0f, daw_fx_smooth_frames(s->rate));
  udsp_smooth_init(&d->gl, 1.0f, daw_fx_smooth_frames(s->rate));
  udsp_smooth_init(&d->gr, 1.0f, daw_fx_smooth_frames(s->rate));
  udsp_comp_set(&d->comp, DLY_DUCK_DB, 1e9f, DLY_DUCK_KNEE, DLY_DUCK_ATTACK,
                DLY_DUCK_RELEASE, 0, s->rate);
  udsp_comp_reset(&d->comp);
  udsp_eq_reset(&d->lo);
  udsp_eq_reset(&d->hi);
}

/* the times the parameters and the tempo ask for, in frames */
static void dly_targets(DLY *d) {
  for (int c = 0; c < 2; c++) {
    const int k = c && d->p[DLY_LINK] < 0.5f;
    double frames;
    if (d->p[DLY_SYNC] >= 0.5f) {
      const int div = (int)d->p[k ? DLY_DIV_R : DLY_DIV_L];
      frames = DIV_BEATS[div] * 60.0 / d->bpm * d->rate;
    } else {
      frames = (double)d->p[k ? DLY_MS_R : DLY_MS_L] * d->rate / 1000.0;
    }
    const double top = (double)DLY_MAX_S * d->rate;
    d->target[c] = (float)(frames < 2.0 ? 2.0 : (frames > top ? top : frames));
    if (!d->live) {
      d->d[c] = d->target[c];
    }
  }
}

static void dly_band(DLY *d) {
  const float half = (float)udsp_exp2(0.5 * d->p[DLY_WIDTH]);
  udsp_eq_set(&d->lo, UDSP_EQ_LOW_CUT_12, d->p[DLY_FREQ] / half, 0.7071f, 0.0f,
              d->rate);
  udsp_eq_set(&d->hi, UDSP_EQ_HIGH_CUT_12, d->p[DLY_FREQ] * half, 0.7071f, 0.0f,
              d->rate);
}

static void dly_set(void *st, uint32_t i, float x) {
  DLY *d = st;
  d->p[i] = x;
  switch (i) {
  case DLY_FEEDBACK:
    daw_fx_glide(&d->fb, x * 0.01f, d->live);
    break;
  case DLY_MIX:
    daw_fx_glide(&d->mix, x * 0.01f, d->live);
    break;
  case DLY_DUCK:
    daw_fx_glide(&d->duck, x * 0.01f, d->live);
    break;
  case DLY_PAN: {
    float l, r;
    udsp_pan_gains(x, UDSP_PAN_BALANCE, &l, &r);
    daw_fx_glide(&d->gl, l, d->live);
    daw_fx_glide(&d->gr, r, d->live);
    break;
  }
  case DLY_FILTER:
  case DLY_FREQ:
  case DLY_WIDTH:
    dly_band(d);
    break;
  case DLY_PINGPONG:
    break;
  default:
    dly_targets(d);
    break;
  }
}

/* A chunk at a time: the times first (their glide doesn't hear the
 * line), the chunk as long as they're all longer than it -- then nothing
 * it reads is among its own pushes -- the reads, the band and the pushes
 * each at once. The same operations in the same order as a frame at a
 * time, so the same bits. */
static void dly_render(void *st, float *io, uint32_t frames) {
  DLY *d = st;
  const int filter = d->p[DLY_FILTER] >= 0.5f;
  const int pp = d->p[DLY_PINGPONG] >= 0.5f;
  while (frames) {
    const uint32_t want = frames < DLY_CHUNK ? frames : DLY_CHUNK;
    for (int c = 0; c < 2; c++) {
      float t = d->d[c];
      for (uint32_t i = 0; i < want; i++) {
        t += (d->target[c] - t) * d->glide;
        d->dt[c][i] = t;
      }
    }
    /* the longest start whose times are all longer than it (>= k + 1);
     * the times are >= 2, so a frame always fits */
    uint32_t k = 1;
    float lo = d->dt[0][0] < d->dt[1][0] ? d->dt[0][0] : d->dt[1][0];
    while (k < want) {
      const float a = d->dt[0][k] < d->dt[1][k] ? d->dt[0][k] : d->dt[1][k];
      lo = a < lo ? a : lo;
      if (lo < (float)k + 2.0f) {
        break;
      }
      k++;
    }
    for (int c = 0; c < 2; c++) {
      d->d[c] = d->dt[c][k - 1];
      udsp_line_reads(&d->line[c], d->dt[c], d->y[c], k);
    }
    for (uint32_t i = 0; i < k; i++) {
      d->yb[2 * i] = d->y[0][i];
      d->yb[2 * i + 1] = d->y[1][i];
    }
    if (filter) {
      UDSP_EQ_BAND *const band[2] = {&d->lo, &d->hi};
      udsp_eq_chain(band, 2, d->yb, k);
    }
    /* the duck's detector listens only while it's in use: turned up, it
     * starts from rest (its attack a couple of ms) */
    const int ducking = !udsp_smooth_settled(&d->duck) || d->duck.value != 0.0f;
    const int shaped = ducking || !udsp_smooth_settled(&d->gl) ||
                       !udsp_smooth_settled(&d->gr) || d->gl.value != 1.0f ||
                       d->gr.value != 1.0f;
    if (ducking) {
      udsp_comp_gain(&d->comp, io, d->gain, k);
    } else {
      udsp_comp_reset(&d->comp);
      for (uint32_t i = 0; i < k; i++) {
        d->gain[i] = 1.0f;
      }
    }
    for (uint32_t i = 0; i < k; i++) {
      const float fb = udsp_smooth_next(&d->fb), m = udsp_smooth_next(&d->mix);
      const float l = io[2 * i], r = io[2 * i + 1];
      const float y0 = d->yb[2 * i], y1 = d->yb[2 * i + 1];
      if (pp) {
        /* the input into the left, each side's repeats into the other */
        d->push[0][i] = 0.5f * (l + r) + fb * y1;
        d->push[1][i] = fb * y0;
      } else {
        d->push[0][i] = l + fb * y0;
        d->push[1][i] = r + fb * y1;
      }
      /* the duck and the pan on what's heard, not on the repeats */
      float o0 = y0, o1 = y1;
      if (shaped) {
        const float u = udsp_smooth_next(&d->duck);
        const float w = 1.0f - u + u * d->gain[i];
        o0 *= w * udsp_smooth_next(&d->gl);
        o1 *= w * udsp_smooth_next(&d->gr);
      }
      io[2 * i] = l * (1.0f - m) + o0 * m;
      io[2 * i + 1] = r * (1.0f - m) + o1 * m;
    }
    udsp_line_write(&d->line[0], d->push[0], k);
    udsp_line_write(&d->line[1], d->push[1], k);
    io += 2 * k;
    frames -= k;
  }
}

static const DAW_SPLIT DLY_SPLIT = {dly_set, NULL, dly_render};

static void dly_process(void *st, const DAW_PROCESS *p) {
  DLY *d = st;
  const double bpm =
      p->transport && p->transport->bpm > 0.0 ? p->transport->bpm : 120.0;
  /* a tempo change glides the times; the first block's starts there */
  if (bpm != d->bpm) {
    d->bpm = bpm;
    dly_targets(d);
  }
  d->live = 1;
  daw_process_split(st, p, &DLY_SPLIT);
}

/* the repeats, until the feedback has taken them 60 dB down */
static uint32_t dly_tail(const void *st) {
  const DLY *d = st;
  const float fb = d->fb.target;
  const float t = d->target[0] > d->target[1] ? d->target[0] : d->target[1];
  if (fb <= 0.001f) {
    return (uint32_t)t;
  }
  return (uint32_t)((-3.0 / log10(fb) + 1.0) * t);
}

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

static size_t cho_size(const DAW_SETUP *s) {
  return sizeof(CHO) + 2 * (size_t)cho_line(s->rate) * sizeof(float);
}

static void cho_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  CHO *c = st;
  const uint32_t n = cho_line(s->rate), f = daw_fx_smooth_frames(s->rate);
  c->rate = s->rate;
  udsp_line_init(&c->line[0], c->mem, n);
  udsp_line_init(&c->line[1], c->mem + n, n);
  udsp_smooth_init(&c->depth, 0.0f, f);
  udsp_smooth_init(&c->delay, 0.0f, f);
  udsp_smooth_init(&c->fb, 0.0f, f);
  udsp_smooth_init(&c->mix, 0.0f, f);
}

static void cho_set(void *st, uint32_t i, float x) {
  CHO *c = st;
  const float ms = (float)c->rate / 1000.0f;
  switch (i) {
  case CHO_MODE:
    c->mode = (int)x;
    break;
  case CHO_RATE:
    c->inc = udsp_osc_inc_hz(x, c->rate);
    break;
  case CHO_DEPTH:
    daw_fx_glide(&c->depth, x * ms, c->live);
    break;
  case CHO_DELAY:
    daw_fx_glide(&c->delay, x * ms, c->live);
    break;
  case CHO_FEEDBACK:
    daw_fx_glide(&c->fb, x * 0.01f, c->live);
    break;
  case CHO_WIDTH:
    c->width = x * 0.0025f; /* 100 %: a quarter turn */
    break;
  default:
    daw_fx_glide(&c->mix, x * 0.01f, c->live);
    break;
  }
}

#define CHO_RUN 64 /* frames: the sweep's delays a run at a time */

/* n frames (up to CHO_RUN): every voice's delays for the run first, then
 * its reads through them -- the run's at once where they all reach back
 * before it (delays from 1 ms: all but the shortest runs at low rates),
 * else a frame at a time, each read before the frame's push */
static void cho_run(CHO *c, float *io, uint32_t n) {
  const int voices = c->mode == 1 ? 3 : (c->mode == 2 ? 1 : 2);
  const float share = 1.0f / (float)voices;
  float depth[CHO_RUN], base[CHO_RUN], fb[CHO_RUN], mix[CHO_RUN];
  float t[CHO_RUN], d[3][2][CHO_RUN];
  udsp_smooth_render(&c->depth, depth, n);
  udsp_smooth_render(&c->delay, base, n);
  udsp_smooth_render(&c->fb, fb, n);
  udsp_smooth_render(&c->mix, mix, n);
  for (uint32_t i = 0; i < n; i++) {
    base[i] += 2.0f;
    t[i] = (float)(c->phase + i * c->inc) * (1.0f / 4294967296.0f);
  }
  c->phase += n * c->inc;
  float lo = base[0];
  for (int v = 0; v < voices; v++) {
    /* the voices spread around the turn; two of them half a turn
     * apart, so one rises while the other falls */
    for (int ch = 0; ch < 2; ch++) {
      float *dv = d[v][ch];
      for (uint32_t i = 0; i < n; i++) {
        float tv = t[i] + (float)v * share;
        if (ch) {
          tv += c->width;
        }
        dv[i] = tv - (float)(int)tv;
      }
      udsp_osc_sines(dv, dv, n);
      for (uint32_t i = 0; i < n; i++) {
        dv[i] = base[i] + depth[i] * 0.5f * (1.0f + dv[i]);
        lo = dv[i] < lo ? dv[i] : lo;
      }
    }
  }
  const int ahead = lo >= (float)(n + 1);
  if (ahead) {
    for (int v = 0; v < voices; v++) {
      udsp_line_reads(&c->line[0], d[v][0], d[v][0], n);
      udsp_line_reads(&c->line[1], d[v][1], d[v][1], n);
    }
  }
  float push[2][CHO_RUN];
  for (uint32_t i = 0; i < n; i++) {
    float y[2] = {0.0f, 0.0f};
    for (int v = 0; v < voices; v++) {
      for (int ch = 0; ch < 2; ch++) {
        y[ch] +=
            ahead ? d[v][ch][i] : udsp_line_read(&c->line[ch], d[v][ch][i]);
      }
    }
    y[0] *= share;
    y[1] *= share;
    const float l = io[2 * i], r = io[2 * i + 1];
    push[0][i] = l + fb[i] * y[0];
    push[1][i] = r + fb[i] * y[1];
    if (!ahead) {
      udsp_line_push(&c->line[0], push[0][i]);
      udsp_line_push(&c->line[1], push[1][i]);
    }
    if (c->mode == 2) {
      io[2 * i] = y[0];
      io[2 * i + 1] = y[1];
    } else {
      const float m = mix[i];
      io[2 * i] = l * (1.0f - m) + y[0] * m;
      io[2 * i + 1] = r * (1.0f - m) + y[1] * m;
    }
  }
  if (ahead) {
    udsp_line_write(&c->line[0], push[0], n);
    udsp_line_write(&c->line[1], push[1], n);
  }
}

static void cho_render(void *st, float *io, uint32_t frames) {
  while (frames) {
    const uint32_t n = frames < CHO_RUN ? frames : CHO_RUN;
    cho_run(st, io, n);
    io += 2 * n;
    frames -= n;
  }
}

static const DAW_SPLIT CHO_SPLIT = {cho_set, NULL, cho_render};

static void cho_process(void *st, const DAW_PROCESS *p) {
  ((CHO *)st)->live = 1;
  daw_process_split(st, p, &CHO_SPLIT);
}

/* the sweep on (its glides settled long before it sleeps) */
static void cho_idle(void *st, uint32_t frames) {
  CHO *c = st;
  c->phase += c->inc * frames;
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

static const char *const CURVES[] = {"soft", "hard", "fold", "tube", "root"};
_Static_assert(sizeof CURVES / sizeof *CURVES == UDSP_SHAPES,
               "a name per c-µdsp shape");

static const DAW_PARAM_INFO SAT_INFO[SAT_PARAMS] = {
    {1, "drive", "dB", 0, 36, 6, LIN, NULL, A, 0, NULL},
    {2, "curve", "", 0, UDSP_SHAPES - 1, 0, LIST, CURVES, A, 0, NULL},
    {3, "output", "dB", -36, 12, 0, LIN, NULL, A, 0, NULL},
    {4, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, 0, "mix"},
};

typedef struct {
  int live;
  UDSP_SHAPE curve;
  UDSP_SMOOTH drive, out, mix; /* gains, a fraction */
  UDSP_EQ_BAND dc;             /* the offset out: a low cut at 10 Hz */
} SAT;

static size_t sat_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(SAT);
}

static void sat_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  SAT *t = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  udsp_smooth_init(&t->drive, 1.0f, f);
  udsp_smooth_init(&t->out, 1.0f, f);
  udsp_smooth_init(&t->mix, 1.0f, f);
  udsp_eq_reset(&t->dc);
  udsp_eq_set(&t->dc, UDSP_EQ_LOW_CUT_12, 10.0f, 0.7071f, 0.0f, s->rate);
}

static void sat_set(void *st, uint32_t i, float x) {
  SAT *t = st;
  switch (i) {
  case SAT_DRIVE:
    daw_fx_glide(&t->drive, daw_fx_db(x), t->live);
    break;
  case SAT_CURVE:
    t->curve = (UDSP_SHAPE)(int)x;
    break;
  case SAT_OUTPUT:
    daw_fx_glide(&t->out, daw_fx_db(x), t->live);
    break;
  default:
    daw_fx_glide(&t->mix, x * 0.01f, t->live);
    break;
  }
}

static int sat_settled(const SAT *t) {
  return udsp_smooth_settled(&t->drive) && udsp_smooth_settled(&t->out) &&
         udsp_smooth_settled(&t->mix);
}

static void sat_render(void *st, float *io, uint32_t frames) {
  SAT *t = st;
  uint32_t i = 0;
  /* gliding a frame at a time; settled, the rest at once in c-µdsp's
   * lanes (the same bits) */
  for (; i < frames && !sat_settled(t); i++) {
    const float g = udsp_smooth_next(&t->drive), o = udsp_smooth_next(&t->out);
    const float m = udsp_smooth_next(&t->mix);
    for (int c = 0; c < 2; c++) {
      const float x = io[2 * i + c];
      const float w = udsp_shape1(t->curve, x * g);
      io[2 * i + c] = (x * (1.0f - m) + w * m) * o;
    }
  }
  if (i < frames) {
    udsp_shape_mix(io + 2 * i, 2 * (size_t)(frames - i), t->curve,
                   t->drive.value, t->mix.value, t->out.value);
  }
  udsp_eq_stereo(&t->dc, io, frames);
}

static const DAW_SPLIT SAT_SPLIT = {sat_set, NULL, sat_render};

static void sat_process(void *st, const DAW_PROCESS *p) {
  ((SAT *)st)->live = 1;
  daw_process_split(st, p, &SAT_SPLIT);
}

const DAW_DEVICE_TYPE daw_saturator_type = {
    .id = "daw.saturator",
    .name = "Saturator",
    .role = DAW_ROLE_EFFECT,
    .n_params = SAT_PARAMS,
    .params = SAT_INFO,
    .size = sat_size,
    .init = sat_init,
    .set_param = sat_set,
    .process = sat_process,
};

/* --- daw.reverb --------------------------------------------------------- */

enum { G_INPUT, G_TAIL, G_REV_OUT };
static const char *const REV_GROUPS[] = {"Input", "Tail", "Output"};

static const DAW_PARAM_INFO REV_INFO[REV_PARAMS] = {
    {1, "predelay", "ms", 0, 250, 10, LIN, NULL, A, G_INPUT, "pre"},
    {2, "size", "%", 20, 200, 100, LOG, NULL, A, G_TAIL, NULL},
    {3, "decay", "s", 0.2f, 60, 2.5f, LOG, NULL, A, G_TAIL, NULL},
    {4, "damping", "Hz", 500, 20000, 6000, LOG, NULL, A, G_TAIL, "damp"},
    {5, "diffusion", "%", 0, 100, 60, LIN, NULL, A, G_INPUT, "diffuse"},
    {6, "modulation", "%", 0, 100, 30, LIN, NULL, A, G_TAIL, "mod"},
    {7, "width", "%", 0, 100, 100, LIN, NULL, A, G_REV_OUT, NULL},
    {8, "low cut", "Hz", 20, 2000, 100, LOG, NULL, A, G_REV_OUT, "lo cut"},
    {9, "high cut", "Hz", 1000, 20000, 12000, LOG, NULL, A, G_REV_OUT,
     "hi cut"},
    {10, "dry/wet", "%", 0, 100, 30, LIN, NULL, A, G_REV_OUT, "mix"},
};

typedef struct {
  uint32_t rate, pos;
  int live;
  float p[REV_PARAMS];
  UDSP_SMOOTH size, decay, mix; /* a factor, seconds, a fraction */
  UDSP_EQ_BAND lo, hi;          /* on the wet */
  UDSP_FDN f;
  float wet[2 * DAW_MAX_BLOCK];
  float mem[]; /* the FDN's */
} REV;

static size_t rev_size(const DAW_SETUP *s) {
  return sizeof(REV) + udsp_fdn_floats(s->rate) * sizeof(float);
}

static void rev_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  REV *r = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  r->rate = s->rate;
  udsp_fdn_init(&r->f, r->mem, s->rate);
  udsp_smooth_init(&r->size, 1.0f, f);
  udsp_smooth_init(&r->decay, 2.5f, f);
  udsp_smooth_init(&r->mix, 0.3f, f);
  udsp_eq_reset(&r->lo);
  udsp_eq_reset(&r->hi);
}

static void rev_tune(REV *r) {
  udsp_fdn_set(&r->f, r->size.value, r->decay.value, r->p[REV_DAMPING],
               r->p[REV_DIFFUSION] * 0.01f, r->p[REV_MODULATION] * 0.01f,
               r->p[REV_PREDELAY], r->p[REV_WIDTH] * 0.01f);
}

static void rev_set(void *st, uint32_t i, float x) {
  REV *r = st;
  r->p[i] = x;
  switch (i) {
  case REV_SIZE:
    daw_fx_glide(&r->size, x * 0.01f, r->live);
    break;
  case REV_DECAY:
    daw_fx_glide(&r->decay, x, r->live);
    break;
  case REV_MIX:
    daw_fx_glide(&r->mix, x * 0.01f, r->live);
    return;
  case REV_LOW_CUT:
    udsp_eq_set(&r->lo, UDSP_EQ_LOW_CUT_12, x, 0.7071f, 0.0f, r->rate);
    return;
  case REV_HIGH_CUT:
    udsp_eq_set(&r->hi, UDSP_EQ_HIGH_CUT_12, x, 0.7071f, 0.0f, r->rate);
    return;
  default:
    break;
  }
  rev_tune(r);
}

static void rev_render(void *st, float *io, uint32_t frames) {
  REV *r = st;
  while (frames) {
    if (r->pos == 0 &&
        !(udsp_smooth_settled(&r->size) && udsp_smooth_settled(&r->decay))) {
      udsp_smooth_skip(&r->size, DAW_FX_STEP);
      udsp_smooth_skip(&r->decay, DAW_FX_STEP);
      rev_tune(r);
    }
    /* settled, the rest at once: the same bits as a period at a time */
    const uint32_t k =
        udsp_smooth_settled(&r->size) && udsp_smooth_settled(&r->decay)
            ? frames
            : daw_fx_chunk(r->pos, frames);
    udsp_fdn_stereo(&r->f, io, r->wet, k);
    UDSP_EQ_BAND *const cuts[2] = {&r->lo, &r->hi};
    udsp_eq_chain(cuts, 2, r->wet, k);
    for (uint32_t i = 0; i < k; i++) {
      const float m = udsp_smooth_next(&r->mix);
      io[2 * i] = io[2 * i] * (1.0f - m) + r->wet[2 * i] * m;
      io[2 * i + 1] = io[2 * i + 1] * (1.0f - m) + r->wet[2 * i + 1] * m;
    }
    io += 2 * k;
    frames -= k;
    r->pos = (uint32_t)((r->pos + k) % DAW_FX_STEP);
  }
}

static const DAW_SPLIT REV_SPLIT = {rev_set, NULL, rev_render};

static void rev_process(void *st, const DAW_PROCESS *p) {
  ((REV *)st)->live = 1;
  daw_process_split(st, p, &REV_SPLIT);
}

/* 60 dB down after the decay, the predelay before it */
static uint32_t rev_tail(const void *st) {
  const REV *r = st;
  return (uint32_t)((r->decay.target + r->p[REV_PREDELAY] * 0.001f) *
                    (float)r->rate);
}

static void rev_idle(void *st, uint32_t frames) {
  REV *r = st;
  udsp_fdn_idle(&r->f, frames);
  r->pos = (uint32_t)((r->pos + frames) % DAW_FX_STEP);
}

const DAW_DEVICE_TYPE daw_reverb_type = {
    .id = "daw.reverb",
    .name = "Reverb",
    .role = DAW_ROLE_EFFECT,
    .n_params = REV_PARAMS,
    .params = REV_INFO,
    .size = rev_size,
    .init = rev_init,
    .set_param = rev_set,
    .process = rev_process,
    .tail = rev_tail,
    .idle = rev_idle,
    .groups = REV_GROUPS,
    .n_groups = N(REV_GROUPS),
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

static size_t dis_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(DIS);
}

/* Hz as octaves over 1 kHz (dyn.h's log2: no libm), so the frequency
 * glides evenly to the ear */
static float dis_oct(float hz) { return udsp_log2f(hz * 0.001f); }

static void dis_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  DIS *d = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  d->rate = s->rate;
  udsp_smooth_init(&d->amount, 32.0f, f);
  udsp_smooth_init(&d->oct, 0.0f, f);
  udsp_smooth_init(&d->pinch, 1.0f, f);
  udsp_smooth_init(&d->spread, 0.0f, f);
  udsp_smooth_init(&d->mix, 1.0f, f);
  udsp_disperse_reset(&d->d);
}

static void dis_tune(DIS *d) {
  udsp_disperse_set(&d->d, d->amount.value,
                    1000.0f * (float)udsp_exp2(d->oct.value), d->pinch.value,
                    d->spread.value, d->rate);
}

static void dis_set(void *st, uint32_t i, float x) {
  DIS *d = st;
  switch (i) {
  case DIS_AMOUNT:
    daw_fx_glide(&d->amount, x, d->live);
    break;
  case DIS_FREQ:
    daw_fx_glide(&d->oct, dis_oct(x), d->live);
    break;
  case DIS_PINCH:
    daw_fx_glide(&d->pinch, x, d->live);
    break;
  case DIS_SPREAD:
    daw_fx_glide(&d->spread, x, d->live);
    break;
  default:
    daw_fx_glide(&d->mix, x * 0.01f, d->live);
    return;
  }
  dis_tune(d);
}

static int dis_settled(const DIS *d) {
  return udsp_smooth_settled(&d->amount) && udsp_smooth_settled(&d->oct) &&
         udsp_smooth_settled(&d->pinch) && udsp_smooth_settled(&d->spread);
}

static void dis_render(void *st, float *io, uint32_t frames) {
  DIS *d = st;
  while (frames) {
    if (d->pos == 0 && !dis_settled(d)) {
      udsp_smooth_skip(&d->amount, DAW_FX_STEP);
      udsp_smooth_skip(&d->oct, DAW_FX_STEP);
      udsp_smooth_skip(&d->pinch, DAW_FX_STEP);
      udsp_smooth_skip(&d->spread, DAW_FX_STEP);
      dis_tune(d);
    }
    /* settled, the rest at once: the same bits as a period at a time
     * (c-µdsp's wavefront pays its head and tail once a call) */
    const uint32_t k = dis_settled(d) ? frames : daw_fx_chunk(d->pos, frames);
    memcpy(d->dry, io, 2 * k * sizeof(float));
    udsp_disperse_stereo(&d->d, io, k);
    for (uint32_t i = 0; i < k; i++) {
      const float m = udsp_smooth_next(&d->mix);
      io[2 * i] = d->dry[2 * i] * (1.0f - m) + io[2 * i] * m;
      io[2 * i + 1] = d->dry[2 * i + 1] * (1.0f - m) + io[2 * i + 1] * m;
    }
    io += 2 * k;
    frames -= k;
    d->pos = (d->pos + k) % DAW_FX_STEP;
  }
}

static const DAW_SPLIT DIS_SPLIT = {dis_set, NULL, dis_render};

static void dis_process(void *st, const DAW_PROCESS *p) {
  ((DIS *)st)->live = 1;
  daw_process_split(st, p, &DIS_SPLIT);
}

/* the smear's length: each stage delays its frequency by 2 Q / (pi f)
 * at most, the lowest stage's the longest; twice that for its ring */
static uint32_t dis_tail(const void *st) {
  const DIS *d = st;
  const float lo =
      1000.0f * (float)udsp_exp2(d->oct.target - 0.5f * d->spread.target);
  const double s = 2.0 * d->amount.target * 2.0 * d->pinch.target /
                   (3.141592653589793 * (lo < 10.0f ? 10.0f : lo));
  return (uint32_t)(s * d->rate) + 1;
}

static void dis_idle(void *st, uint32_t frames) {
  DIS *d = st;
  d->pos = (uint32_t)((d->pos + frames) % DAW_FX_STEP);
}

const DAW_DEVICE_TYPE daw_disperser_type = {
    .id = "daw.disperser",
    .name = "Disperser",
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
