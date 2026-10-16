#include "synth.h"

#include <string.h>

#include "adsr.h"
#include "lfo.h"
#include "osc.h"
#include "pitch.h"
#include "smooth.h"
#include "zdf.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* --- the parameters ---------------------------------------------------- */

enum {
  G_OSC1,
  G_OSC2,
  G_FM,
  G_FILTER,
  G_AMP,
  G_ENV2,
  G_LFO1,
  G_LFO2,
  G_MATRIX,
  G_VOICE,
};

static const char *const GROUPS[] = {"Osc 1",  "Osc 2", "FM",    "Filter",
                                     "Amp",    "Env 2", "LFO 1", "LFO 2",
                                     "Matrix", "Voice"};

static const char *const WAVES[] = {"sine", "square", "saw", "triangle",
                                    "noise"};
static const char *const RATIOS[] = {"0.5", "1", "2", "3", "4",
                                     "5",   "6", "7", "8"};
static const double RATIO[] = {0.5, 1, 2, 3, 4, 5, 6, 7, 8};
static const char *const FILTERS[] = {"low", "band", "high", "notch"};
static const char *const SHAPES[] = {"sine",   "triangle", "saw up",
                                     "saw dn", "square",   "random"};
/* a synced LFO's cycle */
static const char *const DIVS[] = {"2 bars", "1 bar", "1/2",  "1/4",
                                   "1/8",    "1/16",  "1/32", "1/4T",
                                   "1/8T",   "1/16T", "1/4.", "1/8."};
static const double DIV_BEATS[] = {8,     4,       2,       1,       0.5, 0.25,
                                   0.125, 2.0 / 3, 1.0 / 3, 1.0 / 6, 1.5, 0.75};
static const char *const SRCS[] = {"off", "lfo 1", "lfo 2", "env 2",
                                   "vel", "key",   "wheel", "pressure"};
static const char *const DSTS[] = {"pitch",  "pitch 2", "fm",
                                   "cutoff", "res",     "amp"};
static const char *const MODES[] = {"poly", "mono", "legato"};

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST

/* the ids are what projects store: never renumbered */
static const DAW_PARAM_INFO PARAMS[SYN_PARAMS] = {
    {1, "osc1 wave", "", 0, 4, 2, LIST, WAVES, A, G_OSC1, "wave"},
    {2, "osc1 level", "", 0, 1, 0.8f, LIN, NULL, A, G_OSC1, "level"},
    {3, "osc2 wave", "", 0, 4, 1, LIST, WAVES, A, G_OSC2, "wave"},
    {4, "osc2 level", "", 0, 1, 0, LIN, NULL, A, G_OSC2, "level"},
    {5, "osc2 coarse", "st", -24, 24, 0, DAW_SCALE_INT, NULL, A, G_OSC2,
     "coarse"},
    {6, "osc2 fine", "ct", -50, 50, 0, LIN, NULL, A, G_OSC2, "fine"},
    {7, "fm amount", "", 0, 1, 0, LIN, NULL, A, G_FM, "amount"},
    {8, "fm ratio", "", 0, 8, 1, LIST, RATIOS, A, G_FM, "ratio"},
    {9, "cutoff", "Hz", 20, 20000, 2000, LOG, NULL, A, G_FILTER, NULL},
    {10, "res", "", 0, 1, 0.2f, LIN, NULL, A, G_FILTER, NULL},
    {11, "filter mode", "", 0, 3, 0, LIST, FILTERS, A, G_FILTER, "mode"},
    {12, "filter env", "", -1, 1, 0.3f, LIN, NULL, A, G_FILTER, "env"},
    {13, "filter key", "", 0, 1, 0.5f, LIN, NULL, A, G_FILTER, "key"},
    {14, "attack", "ms", 0.5f, 10000, 2, LOG, NULL, A, G_AMP, NULL},
    {15, "decay", "ms", 1, 10000, 300, LOG, NULL, A, G_AMP, NULL},
    {16, "sustain", "", 0, 1, 0.7f, LIN, NULL, A, G_AMP, NULL},
    {17, "release", "ms", 1, 10000, 200, LOG, NULL, A, G_AMP, NULL},
    {18, "velocity", "", 0, 1, 0.5f, LIN, NULL, A, G_AMP, "vel"},
    {19, "env2 attack", "ms", 0.5f, 10000, 5, LOG, NULL, A, G_ENV2, "attack"},
    {20, "env2 decay", "ms", 1, 10000, 400, LOG, NULL, A, G_ENV2, "decay"},
    {21, "env2 sustain", "", 0, 1, 0, LIN, NULL, A, G_ENV2, "sustain"},
    {22, "env2 release", "ms", 1, 10000, 300, LOG, NULL, A, G_ENV2, "release"},
    {23, "lfo1 shape", "", 0, 5, 0, LIST, SHAPES, A, G_LFO1, "shape"},
    {24, "lfo1 rate", "Hz", 0.05f, 40, 4, LOG, NULL, A, G_LFO1, "rate"},
    {25, "lfo1 sync", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_LFO1, "sync"},
    {26, "lfo1 div", "", 0, 11, 3, LIST, DIVS, A, G_LFO1, "div"},
    {27, "lfo1 retrig", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_LFO1,
     "retrig"},
    {28, "lfo2 shape", "", 0, 5, 1, LIST, SHAPES, A, G_LFO2, "shape"},
    {29, "lfo2 rate", "Hz", 0.05f, 40, 0.5f, LOG, NULL, A, G_LFO2, "rate"},
    {30, "lfo2 sync", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_LFO2, "sync"},
    {31, "lfo2 div", "", 0, 11, 1, LIST, DIVS, A, G_LFO2, "div"},
    {32, "lfo2 retrig", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_LFO2,
     "retrig"},
    {33, "mod1 src", "", 0, 7, 1, LIST, SRCS, A, G_MATRIX, "src 1"},
    {34, "mod1 dst", "", 0, 5, 0, LIST, DSTS, A, G_MATRIX, "dst 1"},
    {35, "mod1 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 1"},
    {36, "mod2 src", "", 0, 7, 6, LIST, SRCS, A, G_MATRIX, "src 2"},
    {37, "mod2 dst", "", 0, 5, 3, LIST, DSTS, A, G_MATRIX, "dst 2"},
    {38, "mod2 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 2"},
    {39, "mod3 src", "", 0, 7, 0, LIST, SRCS, A, G_MATRIX, "src 3"},
    {40, "mod3 dst", "", 0, 5, 0, LIST, DSTS, A, G_MATRIX, "dst 3"},
    {41, "mod3 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 3"},
    {42, "mod4 src", "", 0, 7, 0, LIST, SRCS, A, G_MATRIX, "src 4"},
    {43, "mod4 dst", "", 0, 5, 0, LIST, DSTS, A, G_MATRIX, "dst 4"},
    {44, "mod4 amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX, "amt 4"},
    {45, "mode", "", 0, 2, 0, LIST, MODES, A, G_VOICE, NULL},
    {46, "voices", "", 1, SYNTH_VOICES, 8, DAW_SCALE_INT, NULL, A, G_VOICE,
     NULL},
    {47, "glide", "ms", 0, 2000, 0, LIN, NULL, A, G_VOICE, NULL},
    {48, "bend range", "st", 0, 24, 2, DAW_SCALE_INT, NULL, A, G_VOICE, "bend"},
    {49, "volume", "dB", -48, 6, -12, LIN, NULL, A, G_VOICE, NULL},
    {50, "mod wheel", "", 0, 1, 0, LIN, NULL, A | DAW_PARAM_HIDDEN, G_VOICE,
     NULL},
    {51, "pressure", "", 0, 1, 0, LIN, NULL, A | DAW_PARAM_HIDDEN, G_VOICE,
     NULL},
    {52, "pitch bend", "", -1, 1, 0, LIN, NULL, A | DAW_PARAM_HIDDEN, G_VOICE,
     NULL},
};

/* the ones that glide when they move (the rest are lists, switches and
 * times: they take effect as they are) */
static int smoothed(uint32_t i) {
  switch (i) {
  case SYN_OSC1_LEVEL:
  case SYN_OSC2_LEVEL:
  case SYN_OSC2_FINE:
  case SYN_FM_AMOUNT:
  case SYN_CUTOFF:
  case SYN_RES:
  case SYN_FILTER_ENV:
  case SYN_FILTER_KEY:
  case SYN_AMP_S:
  case SYN_ENV2_S:
  case SYN_MOD1_AMT:
  case SYN_MOD2_AMT:
  case SYN_MOD3_AMT:
  case SYN_MOD4_AMT:
  case SYN_VOLUME:
  case SYN_WHEEL:
  case SYN_PRESSURE:
  case SYN_BEND:
    return 1;
  default:
    return 0;
  }
}

/* --- the state --------------------------------------------------------- */

/* a phase modulation of 1 is this many turns: 8 radians, a bright
 * bell's index */
#define FM_TURNS (8.0f / 6.2831853f)
#define SMOOTH_MS 20

/* A gain ramping over a control period, anchored where it was set: at
 * frame j of the period it is base + step * (j - at + 1), whichever
 * blocks the period is rendered in -- so a render is the same bits at
 * any block size (the engine's cycles, the offline render's blocks). */
typedef struct {
  float base, step;
  uint32_t at;
} RAMP;

/* the value at the period's end: where the next one starts */
static void ramp_next(RAMP *r) {
  r->base += r->step * (float)(SYNTH_CR - r->at);
  r->step = 0.0f;
  r->at = 0;
}

/* to target by the period's end, from where it is at frame pos */
static void ramp_to(RAMP *r, float target, uint32_t pos) {
  if (pos > r->at) {
    r->base += r->step * (float)(pos - r->at);
  }
  r->at = pos;
  r->step = (target - r->base) / (float)(SYNTH_CR - pos);
}

static void ramp_set(RAMP *r, float value, uint32_t pos) {
  *r = (RAMP){value, 0.0f, pos};
}

static float ramp_at(const RAMP *r, uint32_t j) {
  return r->base + r->step * (float)(j - r->at + 1);
}

typedef struct {
  int note;     /* sounding (held or releasing); -1 free */
  int held;     /* its key down (the gate on) */
  uint32_t age; /* when it started: older ones are stolen first */
  float velocity;
  double pitch, glide_from; /* the note, gliding to it from glide_from */
  uint32_t glide_left, glide_len;
  double cur; /* the pitch now (glided) */
  UDSP_OSC o1, o2, mod;
  UDSP_ZDF filter;
  UDSP_ADSR amp, env2;
  RAMP fm, gain;
} SYN_VOICE;

typedef struct {
  float lfo[2];
  float wheel, pressure;
} GLOBAL_MOD;

typedef struct {
  uint32_t rate;
  int live;
  float p[SYN_PARAMS];        /* the plain values, as set */
  UDSP_SMOOTH sm[SYN_PARAMS]; /* the gliding ones' values now */
  SYN_VOICE v[SYNTH_VOICES];
  uint32_t clock;
  double last_pitch; /* the note played last: where a glide starts */
  int have_last;
  /* mono and legato: the keys down, the latest last */
  uint8_t stack[128];
  int n_stack;
  /* the control period: frames into it (SYNTH_CR: one is due) */
  uint32_t pos;
  int started;
  GLOBAL_MOD g; /* the period's */
  UDSP_LFO lfo[2];
  RAMP level[2], volume;
  const DAW_TRANSPORT *tr; /* this process()'s */
  int64_t next_frame;      /* where the next block starts if none is skipped */
  int was_playing;
  float mono[DAW_MAX_BLOCK];
  float b1[SYNTH_CR], b2[SYNTH_CR], bm[SYNTH_CR], be[SYNTH_CR];
} SYNTH;

static float val(const SYNTH *s, uint32_t i) {
  return smoothed(i) ? s->sm[i].value : s->p[i];
}

static float clampf(float x, float lo, float hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}

/* dB to a gain, without libm */
static float db_gain(float db) {
  return (float)udsp_exp2(db * (3.321928094887362 / 20.0));
}

static void voice_envelopes(SYNTH *s, SYN_VOICE *v) {
  udsp_adsr_set(&v->amp, s->p[SYN_AMP_A], s->p[SYN_AMP_D], val(s, SYN_AMP_S),
                s->p[SYN_AMP_R], s->rate);
  udsp_adsr_set(&v->env2, s->p[SYN_ENV2_A], s->p[SYN_ENV2_D],
                val(s, SYN_ENV2_S), s->p[SYN_ENV2_R], s->rate);
}

/* an LFO's increment: its rate, or its division at the tempo */
static void lfo_rate(SYNTH *s, int k) {
  const uint32_t base = k ? SYN_LFO2_SHAPE : SYN_LFO1_SHAPE;
  double hz = s->p[base + 1];
  if (s->p[base + 2] >= 0.5f) {
    double bpm = s->tr && s->tr->bpm > 0.0 ? s->tr->bpm : 120.0;
    hz = bpm / 60.0 / DIV_BEATS[(int)s->p[base + 3]];
  }
  s->lfo[k].inc = udsp_osc_inc_hz(hz, s->rate);
}

static size_t synth_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(SYNTH);
}

static void synth_init(void *st, const DAW_SETUP *setup, const void *data) {
  (void)data;
  SYNTH *s = st;
  s->rate = setup->rate;
  const uint32_t frames = s->rate * SMOOTH_MS / 1000;
  for (uint32_t i = 0; i < SYN_PARAMS; i++) {
    s->p[i] = PARAMS[i].def;
    udsp_smooth_init(&s->sm[i], PARAMS[i].def, frames);
  }
  for (int i = 0; i < SYNTH_VOICES; i++) {
    SYN_VOICE *v = &s->v[i];
    v->note = -1;
    udsp_osc_init(&v->o1, UDSP_OSC_SAW, 0x9e3779b9u + (uint32_t)i);
    udsp_osc_init(&v->o2, UDSP_OSC_SQUARE, 0x7f4a7c15u + (uint32_t)i);
    udsp_osc_init(&v->mod, UDSP_OSC_SINE, 1);
    udsp_zdf_reset(&v->filter);
    voice_envelopes(s, v);
  }
  udsp_lfo_init(&s->lfo[0], UDSP_LFO_SINE, 0x1234567u);
  udsp_lfo_init(&s->lfo[1], UDSP_LFO_TRIANGLE, 0x89abcdeu);
  lfo_rate(s, 0);
  lfo_rate(s, 1);
  s->pos = SYNTH_CR;
}

/* --- control: every SYNTH_CR frames ------------------------------------ */

/* the matrix's sum for each target, for a voice */
static void matrix(const SYNTH *s, const SYN_VOICE *v, float env2,
                   float dst[SYN_DSTS]) {
  for (int d = 0; d < SYN_DSTS; d++) {
    dst[d] = 0.0f;
  }
  dst[SYN_DST_AMP] = 1.0f;
  for (int m = 0; m < 4; m++) {
    const uint32_t base = SYN_MOD1_SRC + 3u * (uint32_t)m;
    const float amt = val(s, base + 2);
    float x;
    switch ((int)s->p[base]) {
    case SYN_SRC_LFO1:
      x = s->g.lfo[0];
      break;
    case SYN_SRC_LFO2:
      x = s->g.lfo[1];
      break;
    case SYN_SRC_ENV2:
      x = env2;
      break;
    case SYN_SRC_VELOCITY:
      x = v->velocity;
      break;
    case SYN_SRC_KEY:
      x = clampf((float)(v->pitch - 60.0) / 60.0f, -1.0f, 1.0f);
      break;
    case SYN_SRC_WHEEL:
      x = s->g.wheel;
      break;
    case SYN_SRC_PRESSURE:
      x = s->g.pressure;
      break;
    default:
      continue;
    }
    const int d = (int)s->p[base + 1];
    if (d == SYN_DST_AMP) {
      dst[d] *= clampf(1.0f + amt * x, 0.0f, 2.0f);
    } else {
      dst[d] += amt * x;
    }
  }
}

/* a voice's pitch, filter and gains for the rest of the period, from
 * frame pos of it: at the period's start, or as a note starts */
static void voice_control(SYNTH *s, SYN_VOICE *v, uint32_t pos) {
  double pitch = v->pitch;
  if (v->glide_left) {
    pitch +=
        (v->glide_from - v->pitch) * ((double)v->glide_left / v->glide_len);
    const uint32_t k = SYNTH_CR - pos;
    v->glide_left = v->glide_left > k ? v->glide_left - k : 0;
  }
  v->cur = pitch;
  const float env2 = v->env2.value;
  float dst[SYN_DSTS];
  matrix(s, v, env2, dst);

  const double bend = (double)val(s, SYN_BEND) * s->p[SYN_BEND_RANGE];
  const double p1 = pitch + bend + 24.0 * dst[SYN_DST_PITCH];
  const double p2 = p1 + s->p[SYN_OSC2_COARSE] + val(s, SYN_OSC2_FINE) / 100.0 +
                    24.0 * dst[SYN_DST_PITCH2];
  v->o1.inc = udsp_note_inc(p1, s->rate);
  v->o2.inc = udsp_note_inc(p2, s->rate);
  const double minc = (double)v->o1.inc * RATIO[(int)s->p[SYN_FM_RATIO]];
  v->mod.inc = minc < 2147483647.0 ? (uint32_t)minc : 2147483647u;
  ramp_to(&v->fm,
          clampf(val(s, SYN_FM_AMOUNT) + dst[SYN_DST_FM], 0.0f, 1.0f) *
              FM_TURNS,
          pos);

  /* the filter: its envelope, key tracking and the matrix in semitones */
  const double semis = 60.0 * val(s, SYN_FILTER_ENV) * env2 +
                       val(s, SYN_FILTER_KEY) * (pitch - 60.0) +
                       60.0 * dst[SYN_DST_CUTOFF];
  const float cutoff = (float)(val(s, SYN_CUTOFF) * udsp_exp2(semis / 12.0));
  udsp_zdf_set(&v->filter, cutoff, val(s, SYN_RES) + dst[SYN_DST_RES],
               (UDSP_ZDF_MODE)(int)s->p[SYN_FILTER_MODE], s->rate);

  /* velocity and the matrix's amp */
  const float vs = val(s, SYN_VELOCITY);
  ramp_to(&v->gain, (1.0f - vs + vs * v->velocity) * dst[SYN_DST_AMP], pos);
}

/* a period's start: the values the last one ended on, then the new ones */
static void control(SYNTH *s) {
  if (s->started) {
    udsp_lfo_advance(&s->lfo[0], SYNTH_CR);
    udsp_lfo_advance(&s->lfo[1], SYNTH_CR);
    for (uint32_t p = 0; p < SYN_PARAMS; p++) {
      if (udsp_smooth_settled(&s->sm[p])) {
        continue;
      }
      udsp_smooth_skip(&s->sm[p], SYNTH_CR);
      if (p == SYN_AMP_S || p == SYN_ENV2_S) {
        for (int i = 0; i < SYNTH_VOICES; i++) {
          UDSP_ADSR *e = p == SYN_AMP_S ? &s->v[i].amp : &s->v[i].env2;
          e->sustain = s->sm[p].value;
        }
      }
    }
    ramp_next(&s->level[0]);
    ramp_next(&s->level[1]);
    ramp_next(&s->volume);
  } else {
    /* the first: levels where they're set, not ramped from 0 */
    ramp_set(&s->level[0], val(s, SYN_OSC1_LEVEL), 0);
    ramp_set(&s->level[1], val(s, SYN_OSC2_LEVEL), 0);
    ramp_set(&s->volume, db_gain(val(s, SYN_VOLUME)), 0);
    s->started = 1;
  }
  s->pos = 0;
  s->g = (GLOBAL_MOD){{udsp_lfo_value(&s->lfo[0]), udsp_lfo_value(&s->lfo[1])},
                      val(s, SYN_WHEEL),
                      val(s, SYN_PRESSURE)};
  ramp_to(&s->level[0], val(s, SYN_OSC1_LEVEL), 0);
  ramp_to(&s->level[1], val(s, SYN_OSC2_LEVEL), 0);
  ramp_to(&s->volume, db_gain(val(s, SYN_VOLUME)), 0);
  for (int i = 0; i < SYNTH_VOICES; i++) {
    SYN_VOICE *v = &s->v[i];
    if (v->note >= 0) {
      ramp_next(&v->fm);
      ramp_next(&v->gain);
      voice_control(s, v, 0);
    }
  }
}

/* --- voices ------------------------------------------------------------ */

static void voice_off(SYN_VOICE *v) {
  v->held = 0;
  udsp_adsr_gate(&v->amp, 0);
  udsp_adsr_gate(&v->env2, 0);
}

static void all_off(SYNTH *s) {
  for (int i = 0; i < SYNTH_VOICES; i++) {
    if (s->v[i].held) {
      voice_off(&s->v[i]);
    }
  }
  s->n_stack = 0;
}

/* the voice to the note: from silence its oscillators and filter start
 * afresh (a note sounds the same every time); a voice still sounding
 * goes on from where it is, so a steal or a retrigger doesn't click.
 * gate: the envelopes start again (not for a legato step); glide: from
 * the note before */
static void voice_go(SYNTH *s, SYN_VOICE *v, int note, float velocity, int gate,
                     int glide) {
  if (s->pos == SYNTH_CR) {
    control(s);
  }
  const int fresh = v->note < 0;
  if (fresh) {
    v->o1.phase = v->o2.phase = v->mod.phase = 0;
    udsp_zdf_reset(&v->filter);
    v->amp.value = v->env2.value = 0.0f;
    ramp_set(&v->fm, 0.0f, s->pos);
    ramp_set(&v->gain, 0.0f, s->pos);
  }
  const uint32_t frames =
      (uint32_t)(s->p[SYN_GLIDE] * (float)s->rate / 1000.0f);
  if (glide && frames && s->have_last) {
    v->glide_from = fresh ? s->last_pitch : v->cur;
    v->glide_left = v->glide_len = frames;
  } else {
    v->glide_left = 0;
  }
  v->note = note;
  v->pitch = note;
  v->held = 1;
  v->age = ++s->clock;
  if (gate) {
    v->velocity = velocity;
    udsp_adsr_gate(&v->amp, 1);
    udsp_adsr_gate(&v->env2, 1);
  }
  s->last_pitch = note;
  s->have_last = 1;
  voice_control(s, v, s->pos);
}

/* a voice for a new note: the one already on that key, a free one, the
 * quietest released one, else the oldest held */
static SYN_VOICE *voice_for(SYNTH *s, int note) {
  const int n = (int)s->p[SYN_VOICES];
  SYN_VOICE *free_v = NULL, *released = NULL, *oldest = NULL;
  for (int i = 0; i < SYNTH_VOICES; i++) {
    SYN_VOICE *v = &s->v[i];
    if (v->note == note) {
      return v;
    }
    if (i >= n) {
      continue; /* past the count: left to finish */
    }
    if (v->note < 0) {
      free_v = free_v ? free_v : v;
    } else if (!v->held) {
      released = !released || v->amp.value < released->amp.value ? v : released;
    } else if (!oldest || v->age < oldest->age) {
      oldest = v;
    }
  }
  return free_v ? free_v : (released ? released : oldest);
}

static void stack_remove(SYNTH *s, int note) {
  for (int i = 0; i < s->n_stack; i++) {
    if (s->stack[i] == note) {
      memmove(&s->stack[i], &s->stack[i + 1], (size_t)(s->n_stack - i - 1));
      s->n_stack--;
      return;
    }
  }
}

static void synth_note(void *st, const DAW_NOTE_EVENT *ev) {
  SYNTH *s = st;
  const int mode = (int)s->p[SYN_MODE];
  if (mode == SYN_MODE_POLY) {
    if (ev->on) {
      voice_go(s, voice_for(s, ev->pitch), ev->pitch, ev->velocity, 1, 1);
    } else {
      for (int i = 0; i < SYNTH_VOICES; i++) {
        if (s->v[i].note == ev->pitch && s->v[i].held) {
          voice_off(&s->v[i]);
        }
      }
    }
  } else {
    /* one voice, the latest key down; legato doesn't start the
     * envelopes again (nor glide) unless the keys don't overlap */
    SYN_VOICE *v = &s->v[0];
    if (ev->on) {
      const int overlap = s->n_stack > 0;
      stack_remove(s, ev->pitch);
      s->stack[s->n_stack++] = ev->pitch;
      const int legato = mode == SYN_MODE_LEGATO && overlap;
      voice_go(s, v, ev->pitch, ev->velocity, !legato,
               mode == SYN_MODE_MONO || legato);
    } else {
      const int top = s->n_stack ? s->stack[s->n_stack - 1] : -1;
      stack_remove(s, ev->pitch);
      if (ev->pitch != top || !v->held) {
        return;
      }
      if (s->n_stack) {
        /* back to the key still down */
        voice_go(s, v, s->stack[s->n_stack - 1], v->velocity,
                 mode == SYN_MODE_MONO, 1);
      } else {
        voice_off(v);
      }
    }
  }
  for (int k = 0; k < 2 && ev->on; k++) {
    if (s->p[k ? SYN_LFO2_RETRIG : SYN_LFO1_RETRIG] >= 0.5f) {
      udsp_lfo_reset(&s->lfo[k], 0);
    }
  }
}

/* --- parameters -------------------------------------------------------- */

static void synth_set(void *st, uint32_t i, float x) {
  SYNTH *s = st;
  const int was = (int)s->p[SYN_MODE];
  s->p[i] = x;
  if (smoothed(i)) {
    if (s->live) {
      udsp_smooth_to(&s->sm[i], x);
    } else {
      udsp_smooth_init(&s->sm[i], x, s->sm[i].frames);
    }
  }
  switch (i) {
  case SYN_AMP_A:
  case SYN_AMP_D:
  case SYN_AMP_S: /* playing: it glides (control()), from where it is */
  case SYN_AMP_R:
  case SYN_ENV2_A:
  case SYN_ENV2_D:
  case SYN_ENV2_S:
  case SYN_ENV2_R:
    for (int k = 0; k < SYNTH_VOICES; k++) {
      voice_envelopes(s, &s->v[k]);
    }
    break;
  case SYN_OSC1_WAVE:
  case SYN_OSC2_WAVE:
    for (int k = 0; k < SYNTH_VOICES; k++) {
      UDSP_OSC *o = i == SYN_OSC1_WAVE ? &s->v[k].o1 : &s->v[k].o2;
      o->wave = (UDSP_OSC_WAVE)(int)x;
    }
    break;
  case SYN_LFO1_SHAPE:
  case SYN_LFO2_SHAPE:
    s->lfo[i == SYN_LFO2_SHAPE].shape = (UDSP_LFO_SHAPE)(int)x;
    break;
  case SYN_LFO1_RATE:
  case SYN_LFO1_SYNC:
  case SYN_LFO1_DIV:
    lfo_rate(s, 0);
    break;
  case SYN_LFO2_RATE:
  case SYN_LFO2_SYNC:
  case SYN_LFO2_DIV:
    lfo_rate(s, 1);
    break;
  case SYN_MODE:
    if ((int)x != was) {
      all_off(s);
    }
    break;
  default:
    break;
  }
}

/* --- rendering --------------------------------------------------------- */

/* k frames of voice v, from frame pos of the period, added to out */
static void voice_render(SYNTH *s, SYN_VOICE *v, float *out, uint32_t pos,
                         uint32_t k) {
  udsp_adsr_render(&v->env2, s->be, k); /* read at the periods' starts */

  /* osc 1, phase-modulated while FM is (or is ramping) on */
  if (v->fm.base != 0.0f || v->fm.step != 0.0f) {
    udsp_osc_render(&v->mod, s->bm, k);
    for (uint32_t i = 0; i < k; i++) {
      s->bm[i] *= ramp_at(&v->fm, pos + i);
    }
    udsp_osc_render_pm(&v->o1, s->bm, s->b1, k);
  } else {
    udsp_osc_render(&v->o1, s->b1, k);
  }

  /* the mix, the levels ramped */
  const RAMP *l1 = &s->level[0], *l2 = &s->level[1];
  if (l2->base != 0.0f || l2->step != 0.0f) {
    udsp_osc_render(&v->o2, s->b2, k);
    for (uint32_t i = 0; i < k; i++) {
      s->b1[i] =
          s->b1[i] * ramp_at(l1, pos + i) + s->b2[i] * ramp_at(l2, pos + i);
    }
  } else {
    for (uint32_t i = 0; i < k; i++) {
      s->b1[i] *= ramp_at(l1, pos + i);
    }
  }

  udsp_zdf_mono(&v->filter, s->b1, k);

  udsp_adsr_render(&v->amp, s->be, k);
  for (uint32_t i = 0; i < k; i++) {
    out[i] += s->b1[i] * s->be[i] * ramp_at(&v->gain, pos + i);
  }
  if (udsp_adsr_idle(&v->amp)) {
    v->note = -1;
    v->held = 0;
  }
}

static void synth_render(void *st, float *io, uint32_t frames) {
  SYNTH *s = st;
  for (uint32_t at = 0; at < frames;) {
    if (s->pos == SYNTH_CR) {
      control(s);
    }
    const uint32_t left = SYNTH_CR - s->pos;
    const uint32_t k = frames - at < left ? frames - at : left;
    float *mono = s->mono + at;
    memset(mono, 0, k * sizeof(float));
    for (int i = 0; i < SYNTH_VOICES; i++) {
      if (s->v[i].note >= 0) {
        voice_render(s, &s->v[i], mono, s->pos, k);
      }
    }
    for (uint32_t i = 0; i < k; i++) {
      const float x = mono[i] * ramp_at(&s->volume, s->pos + i);
      io[2 * (at + i)] = x;
      io[2 * (at + i) + 1] = x;
    }
    s->pos += k;
    at += k;
  }
}

static const DAW_SPLIT SPLIT = {synth_set, synth_note, synth_render};

static void synth_process(void *st, const DAW_PROCESS *p) {
  SYNTH *s = st;
  s->live = 1;
  s->tr = p->transport;
  const int playing = s->tr && s->tr->playing;
  /* a synced LFO follows the tempo, and starts on the grid where the
   * transport starts or jumps (in between it runs on: the same bits at
   * any block size) */
  for (int k = 0; k < 2; k++) {
    const uint32_t sync = k ? SYN_LFO2_SYNC : SYN_LFO1_SYNC;
    if (s->p[sync] < 0.5f) {
      continue;
    }
    lfo_rate(s, k);
    if (playing && (!s->was_playing || s->tr->frame != s->next_frame)) {
      double cycles = s->tr->beat / DIV_BEATS[(int)s->p[sync + 1]];
      double frac = cycles - (double)(int64_t)cycles;
      s->lfo[k].phase = (uint32_t)(frac * 4294967296.0);
    }
  }
  s->was_playing = playing;
  s->next_frame = s->tr ? s->tr->frame + p->frames : 0;
  daw_process_split(st, p, &SPLIT);
}

/* the release, from full scale: the longest a note sounds on */
static uint32_t synth_tail(const void *st) {
  const SYNTH *s = st;
  return (uint32_t)(s->p[SYN_AMP_R] * (float)s->rate / 1000.0f) + 1;
}

static int synth_midi_param(uint32_t controller) {
  switch (controller) {
  case 1:
    return SYN_WHEEL;
  case DAW_CTL_PRESSURE:
    return SYN_PRESSURE;
  case DAW_CTL_BEND:
    return SYN_BEND;
  default:
    return -1;
  }
}

uint32_t daw_synth_voices(const void *st, int *notes) {
  const SYNTH *s = st;
  uint32_t n = 0;
  for (int i = 0; i < SYNTH_VOICES; i++) {
    if (s->v[i].note >= 0) {
      if (notes) {
        notes[n] = s->v[i].note;
      }
      n++;
    }
  }
  return n;
}

const DAW_DEVICE_TYPE daw_synth_type = {
    .id = "daw.synth",
    .name = "Synth",
    .role = DAW_ROLE_INSTRUMENT,
    .n_params = SYN_PARAMS,
    .params = PARAMS,
    .size = synth_size,
    .init = synth_init,
    .set_param = synth_set,
    .process = synth_process,
    .tail = synth_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .midi_param = synth_midi_param,
};
