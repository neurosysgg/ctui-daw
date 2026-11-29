#include "granular.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#include "fx/gain.h"
#include "fx/zdf.h"
#include "synth/adsr.h"
#include "synth/grain.h"
#include "synth/lfo.h"
#include "synth/osc.h"
#include "synth/pitch.h"
#include "synth/sampler.h"
#include "synth/smooth.h"

#include "cr.h"
#include "engine/model.h"
#include "engine/modulator.h"
#include "voice_expr.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* --- the parameters ---------------------------------------------------- */

enum {
  G_SOURCE,
  G_GRAIN,
  G_PITCH,
  G_SPRAY,
  G_AMP,
  G_FILTER,
  G_ENV2,
  G_LFO1,
  G_LFO2,
  G_MATRIX,
  G_VOICE,
};

static const char *const GROUPS[] = {"Source", "Grain",  "Pitch", "Spray",
                                     "Amp",    "Filter", "Env 2", "LFO 1",
                                     "LFO 2",  "Matrix", "Voice"};
static const char *const DIRECTIONS[] = {"forward", "reverse", "random"};
static const char *const TIMINGS[] = {"rate", "note", "beat"};
static const char *const WINDOWS[] = {"hann", "triangle", "tukey", "perc",
                                      "swell"};
static const char *const SNAPS[] = {"free", "semi", "octave"};
static const char *const FILTERS[] = {"off", "low", "band", "high"};
static const char *const SHAPES[] = {"sine",   "triangle", "saw up", "saw down",
                                     "square", "random",   "smooth"};
static const char *const SRCS[] = {"off", "lfo 1", "lfo 2", "env 2",
                                   "vel", "key",   "wheel", "pressure"};
static const char *const DSTS[] = {"position", "pitch",  "spray", "density",
                                   "length",   "pspray", "pan",   "cutoff",
                                   "res",      "amp"};

/* the geometric knobs' travel in octaves */
#define OCT_DENSITY 11.965784284662087 /* 0.5 .. 2000 Hz */
#define OCT_LENGTH 10.965784284662087  /* 1 .. 2000 ms */

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define INT DAW_SCALE_INT
#define LIST DAW_SCALE_LIST
#define TOG DAW_SCALE_TOGGLE

#define ROW(n, id)                                                             \
  {id, "mod" #n " src", "",       0, GRN_SRCS - 1, 0, LIST, SRCS,              \
   A,  G_MATRIX,        "src " #n},                                            \
      {id + 1, "mod" #n " dst", "",       0, GRN_DSTS - 1, 0, LIST, DSTS,      \
       A,      G_MATRIX,        "dst " #n},                                    \
  {                                                                            \
    id + 2, "mod" #n " amount", "", -1, 1, 0, LIN, NULL, A, G_MATRIX,          \
        "amt " #n                                                              \
  }

/* the ids are what projects store: never renumbered */
static const DAW_PARAM_INFO PARAMS[GRN_PARAMS] = {
    {1, "position", "%", 0, 100, 0, LIN, NULL, A, G_SOURCE, "pos"},
    {2, "scan", "x", -4, 4, 1, LIN, NULL, A, G_SOURCE, NULL},
    {3, "spray", "%", 0, 100, 2, LIN, NULL, A, G_SOURCE, NULL},
    {4, "direction", "", 0, 2, 0, LIST, DIRECTIONS, A, G_SOURCE, "dir"},
    {5, "timing", "", 0, 2, 0, LIST, TIMINGS, A, G_GRAIN, NULL},
    {6, "density", "Hz", 0.5f, 2000, 30, LOG, NULL, A, G_GRAIN, NULL},
    {7, "division", "", 0, DAW_MOD_DIVS_N - 1, 4, LIST, DAW_MOD_DIV_LABELS, A,
     G_GRAIN, "div"},
    {8, "jitter", "", 0, 1, 0, LIN, NULL, A, G_GRAIN, NULL},
    {9, "length", "ms", 1, 2000, 80, LOG, NULL, A, G_GRAIN, NULL},
    {10, "window", "", 0, 4, 0, LIST, WINDOWS, A, G_GRAIN, NULL},
    {11, "transpose", "st", -48, 48, 0, INT, NULL, A, G_PITCH, "transp"},
    {12, "fine", "ct", -100, 100, 0, LIN, NULL, A, G_PITCH, NULL},
    {13, "root", "", 0, 127, 60, INT, NULL, A, G_PITCH, NULL},
    {14, "key track", "", 0, 1, 1, TOG, NULL, A, G_PITCH, "key"},
    {15, "bend range", "st", 0, 24, 2, INT, NULL, A, G_PITCH, "bend"},
    {16, "pitch spray", "st", 0, 24, 0, LIN, NULL, A, G_SPRAY, "pitch"},
    {17, "pitch snap", "", 0, 2, 0, LIST, SNAPS, A, G_SPRAY, "snap"},
    {18, "pan spray", "", 0, 1, 0.3f, LIN, NULL, A, G_SPRAY, "pan"},
    {19, "level spray", "", 0, 1, 0, LIN, NULL, A, G_SPRAY, "level"},
    {20, "attack", "ms", 0.5f, 10000, 20, LOG, NULL, A, G_AMP, NULL},
    {21, "decay", "ms", 1, 30000, 1000, LOG, NULL, A, G_AMP, NULL},
    {22, "sustain", "", 0, 1, 1, LIN, NULL, A, G_AMP, NULL},
    {23, "release", "ms", 1, 10000, 300, LOG, NULL, A, G_AMP, NULL},
    {24, "velocity", "", 0, 1, 1, LIN, NULL, A, G_AMP, "vel"},
    {25, "volume", "dB", -48, 12, 0, LIN, NULL, A, G_AMP, NULL},
    {26, "filter mode", "", 0, 3, 0, LIST, FILTERS, A, G_FILTER, "mode"},
    {27, "cutoff", "Hz", 20, 20000, 20000, LOG, NULL, A, G_FILTER, NULL},
    {28, "res", "", 0, 1, 0.1f, LIN, NULL, A, G_FILTER, NULL},
    {29, "env2 attack", "ms", 0.5f, 10000, 10, LOG, NULL, A, G_ENV2, "attack"},
    {30, "env2 decay", "ms", 1, 30000, 400, LOG, NULL, A, G_ENV2, "decay"},
    {31, "env2 sustain", "", 0, 1, 0, LIN, NULL, A, G_ENV2, "sustain"},
    {32, "env2 release", "ms", 1, 10000, 200, LOG, NULL, A, G_ENV2, "release"},
    {33, "lfo1 shape", "", 0, 6, 0, LIST, SHAPES, A, G_LFO1, "shape"},
    {34, "lfo1 rate", "Hz", 0.05f, 40, 1, LOG, NULL, A, G_LFO1, "rate"},
    {35, "lfo1 sync", "", 0, 1, 0, TOG, NULL, A, G_LFO1, "sync"},
    {36, "lfo1 division", "", 0, DAW_MOD_DIVS_N - 1, 4, LIST,
     DAW_MOD_DIV_LABELS, A, G_LFO1, "div"},
    {37, "lfo1 retrigger", "", 0, 1, 0, TOG, NULL, A, G_LFO1, "retrig"},
    {38, "lfo2 shape", "", 0, 6, 5, LIST, SHAPES, A, G_LFO2, "shape"},
    {39, "lfo2 rate", "Hz", 0.05f, 40, 4, LOG, NULL, A, G_LFO2, "rate"},
    {40, "lfo2 sync", "", 0, 1, 0, TOG, NULL, A, G_LFO2, "sync"},
    {41, "lfo2 division", "", 0, DAW_MOD_DIVS_N - 1, 4, LIST,
     DAW_MOD_DIV_LABELS, A, G_LFO2, "div"},
    {42, "lfo2 retrigger", "", 0, 1, 0, TOG, NULL, A, G_LFO2, "retrig"},
    ROW(1, 43),
    ROW(2, 46),
    ROW(3, 49),
    ROW(4, 52),
    ROW(5, 55),
    ROW(6, 58),
    ROW(7, 61),
    ROW(8, 64),
    {67, "voices", "", 1, GRANULAR_VOICES, 8, INT, NULL, A, G_VOICE, NULL},
    {68, "mod wheel", "", 0, 1, 0, LIN, NULL, A | DAW_PARAM_HIDDEN, G_VOICE,
     NULL},
    {69, "pressure", "", 0, 1, 0, LIN, NULL, A | DAW_PARAM_HIDDEN, G_VOICE,
     NULL},
    {70, "pitch bend", "", -1, 1, 0, LIN, NULL, A | DAW_PARAM_HIDDEN, G_VOICE,
     NULL},
};

static int smoothed(uint32_t i) {
  return i == GRN_POSITION || i == GRN_SCAN || i == GRN_SPRAY ||
         i == GRN_FINE || i == GRN_VOLUME || i == GRN_CUTOFF || i == GRN_RES ||
         i == GRN_SUSTAIN || i == GRN_WHEEL || i == GRN_PRESSURE ||
         i == GRN_BEND;
}

/* --- the state --------------------------------------------------------- */

#define SMOOTH_MS 20
#define CHOKE_MS 5.0f

typedef struct {
  int on;
  int note;
  int held;
  int choked;
  uint32_t age;
  uint32_t rng;     /* a generator of its own: never another voice's turn */
  uint64_t wait;    /* Q32 frames to the next grain */
  uint64_t period;  /* Q32 frames between grains, this control period */
  double scan;      /* frames the position has moved on since the note */
  double semis;     /* the grains' pitch from the sample's, this period */
  float vel, key;   /* the matrix's sources */
  float gain;       /* velocity */
  float env2;       /* its value at the period's start */
  float position;   /* 0..1 of the sample, this period's */
  float spray;      /* 0..1 of the sample */
  float pspray;     /* semitones */
  float grain_gain; /* by the overlap */
  uint32_t length;  /* frames */
  DAW_CR_RAMP amp;  /* the matrix's */
  UDSP_ADSR env, mod;
  UDSP_ZDF filter[2];
  DAW_VOICE_EXPR ex; /* its note's expressions (m7) */
  uint64_t active;   /* bit i: grain[i] plays */
  UDSP_GRAIN grain[GRANULAR_GRAINS];
} GVOICE;

typedef struct {
  uint32_t rate;
  int live;
  const DAW_SAMPLE *smp; /* whole, or NULL: silent */
  const DAW_TRANSPORT *tr;
  float p[GRN_PARAMS];
  UDSP_SMOOTH sm[GRN_PARAMS];
  GVOICE v[GRANULAR_VOICES];
  UDSP_LFO lfo[2];
  float lfo_value[2];
  uint32_t clock;
  uint32_t pos; /* into the control period */
  int started;
  int was_playing;
  int64_t next_frame;
  DAW_CR_RAMP volume;
  DAW_MEMO volume_db;
  float window[UDSP_GRAIN_SHAPES][UDSP_GRAIN_TABLE + 1];
  float mix[DAW_MAX_BLOCK * 2];
  float out[GRANULAR_CR * 2], ch[2][GRANULAR_CR], envelope[GRANULAR_CR];
} GRANULAR;

static float val(const GRANULAR *s, uint32_t i) {
  return smoothed(i) ? s->sm[i].value : s->p[i];
}

static float db_gain(float db) {
  return (float)udsp_exp2(db * (3.321928094887362 / 20.0));
}

/* in [0, 1): xorshift32 */
static float draw(GVOICE *v) {
  uint32_t x = v->rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  v->rng = x;
  return (float)(x >> 8) * (1.0f / 16777216.0f);
}

/* in [-1, 1) */
static float draw2(GVOICE *v) { return draw(v) * 2.0f - 1.0f; }

static float volume_gain(GRANULAR *s) {
  const float db = val(s, GRN_VOLUME);
  if (!daw_memo_hit(&s->volume_db, db)) {
    s->volume_db.y = db_gain(db);
  }
  return (float)s->volume_db.y;
}

static size_t granular_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(GRANULAR);
}

static void lfo_rate(GRANULAR *s, int k) {
  const uint32_t base = k ? GRN_LFO2_SHAPE : GRN_LFO1_SHAPE;
  double hz = s->p[base + 1];
  if (s->p[base + 2] >= 0.5f) {
    const double bpm = s->tr && s->tr->bpm > 0.0 ? s->tr->bpm : 120.0;
    hz = bpm / 60.0 / daw_mod_div_beats((int)s->p[base + 3]);
  }
  s->lfo[k].inc = udsp_osc_inc_hz(hz, s->rate);
}

static void voice_envelopes(const GRANULAR *s, GVOICE *v) {
  udsp_adsr_set(&v->env, s->p[GRN_ATTACK], s->p[GRN_DECAY], val(s, GRN_SUSTAIN),
                v->choked ? CHOKE_MS : s->p[GRN_RELEASE], s->rate);
  udsp_adsr_set(&v->mod, s->p[GRN_ENV2_A], s->p[GRN_ENV2_D], s->p[GRN_ENV2_S],
                s->p[GRN_ENV2_R], s->rate);
}

static void granular_init(void *st, const DAW_SETUP *setup, const void *data) {
  GRANULAR *s = st;
  s->rate = setup->rate;
  s->smp = data;
  if (s->smp && (!s->smp->frames || !s->smp->frame_count || !s->smp->rate ||
                 !s->smp->channels)) {
    s->smp = NULL;
  }
  daw_memo_clear(&s->volume_db);
  const uint32_t frames = s->rate * SMOOTH_MS / 1000;
  for (uint32_t i = 0; i < GRN_PARAMS; i++) {
    s->p[i] = PARAMS[i].def;
    udsp_smooth_init(&s->sm[i], PARAMS[i].def, frames);
  }
  for (int i = 0; i < UDSP_GRAIN_SHAPES; i++) {
    udsp_grain_window(s->window[i], (UDSP_GRAIN_SHAPE)i);
  }
  udsp_lfo_init(&s->lfo[0], UDSP_LFO_SINE, 0x1234567u);
  udsp_lfo_init(&s->lfo[1], UDSP_LFO_RANDOM, 0x89abcdeu);
  lfo_rate(s, 0);
  lfo_rate(s, 1);
  s->pos = GRANULAR_CR;
}

/* --- control: every GRANULAR_CR frames --------------------------------- */

static float source(const GRANULAR *s, const GVOICE *v, int src) {
  switch (src) {
  case GRN_SRC_LFO1:
    return s->lfo_value[0];
  case GRN_SRC_LFO2:
    return s->lfo_value[1];
  case GRN_SRC_ENV2:
    return v->env2;
  case GRN_SRC_VELOCITY:
    return v->vel;
  case GRN_SRC_KEY:
    return v->key;
  case GRN_SRC_WHEEL:
    return val(s, GRN_WHEEL);
  case GRN_SRC_PRESSURE:
    return val(s, GRN_PRESSURE);
  default:
    return 0.0f;
  }
}

static float clamp(float x, float lo, float hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}

/* what the knobs and the matrix make of v for the period ahead */
static void voice_control(GRANULAR *s, GVOICE *v) {
  float m[GRN_DSTS] = {0};
  for (int r = 0; r < GRANULAR_ROWS; r++) {
    const uint32_t row = GRN_MOD1_SRC + 3 * (uint32_t)r;
    const int src = (int)s->p[row];
    if (src != GRN_SRC_OFF) {
      m[(int)s->p[row + 1]] += source(s, v, src) * s->p[row + 2];
    }
  }
  float at = val(s, GRN_POSITION) * 0.01f + m[GRN_DST_POSITION];
  v->position = at - (float)floor(at);
  v->spray = clamp(val(s, GRN_SPRAY) * 0.01f + m[GRN_DST_SPRAY], 0.0f, 1.0f);
  v->pspray = clamp(s->p[GRN_PITCH_SPRAY] + m[GRN_DST_PITCH_SPRAY] * 24.0f,
                    0.0f, 24.0f);

  const double bend = (double)val(s, GRN_BEND) * s->p[GRN_BEND_RANGE] +
                      (double)m[GRN_DST_PITCH] * 24.0 +
                      daw_vex(&v->ex, DAW_EXPR_PITCH);
  const double shift =
      (double)s->p[GRN_TRANSPOSE] + (double)val(s, GRN_FINE) / 100.0;
  const int timing = (int)s->p[GRN_TIMING];
  /* the sample's own pitch is what its root plays at, its rate's left to
   * the step */
  double hz = s->p[GRN_DENSITY];
  if (timing == GRN_TIME_NOTE) {
    hz = 440.0 * udsp_exp2(((double)v->note - 69.0 + bend) / 12.0);
    v->semis = shift;
  } else {
    v->semis = shift + bend;
    if (s->p[GRN_KEYTRACK] >= 0.5f) {
      v->semis += (double)v->note - (double)s->p[GRN_ROOT];
    }
    if (timing == GRN_TIME_BEAT) {
      const double bpm = s->tr && s->tr->bpm > 0.0 ? s->tr->bpm : 120.0;
      hz = bpm / 60.0 / daw_mod_div_beats((int)s->p[GRN_DIV]);
    } else if (m[GRN_DST_DENSITY] != 0.0f) {
      hz *= udsp_exp2((double)m[GRN_DST_DENSITY] * OCT_DENSITY);
    }
  }
  const double period = (double)s->rate / hz;
  double length = (double)s->p[GRN_LENGTH];
  if (m[GRN_DST_LENGTH] != 0.0f) {
    length *= udsp_exp2((double)m[GRN_DST_LENGTH] * OCT_LENGTH);
  }
  length *= (double)s->rate * 0.001;
  /* no more overlap than the cloud has room for */
  const double room = period * (GRANULAR_GRAINS - 2);
  length = length < room ? length : room;
  length = length < 1.0 ? 1.0 : length;
  v->length = (uint32_t)length;
  v->period = (uint64_t)(period * 4294967296.0);
  const double overlap = length / period;
  v->grain_gain = overlap > 1.0 ? (float)(1.0 / sqrt(overlap)) : 1.0f;

  const int mode = (int)s->p[GRN_FILTER_MODE];
  if (mode != 0) {
    double hzc = val(s, GRN_CUTOFF);
    if (m[GRN_DST_CUTOFF] != 0.0f) {
      hzc *= udsp_exp2((double)m[GRN_DST_CUTOFF] * 5.0);
    }
    const float up = daw_vex_cutoff(&v->ex); /* the note's timbre */
    if (up != 0.0f) {
      hzc *= udsp_exp2(up / 12.0);
    }
    const float cut = clamp((float)hzc, 20.0f, 20000.0f);
    const float res = clamp(val(s, GRN_RES) + m[GRN_DST_RES], 0.0f, 1.0f);
    for (int c = 0; c < 2; c++) {
      udsp_zdf_set(&v->filter[c], cut, res, (UDSP_ZDF_MODE)(mode - 1), s->rate);
    }
  }
  /* the matrix's, the note's pressure on it */
  daw_cr_to(&v->amp,
            clamp(1.0f + m[GRN_DST_AMP], 0.0f, 2.0f) * daw_vex_gain(&v->ex),
            s->pos, GRANULAR_CR);
}

static void control(GRANULAR *s) {
  const double n = s->smp ? (double)s->smp->frame_count : 1.0;
  const double rate = s->smp ? (double)s->smp->rate / s->rate : 1.0;
  if (s->started) {
    for (uint32_t p = 0; p < GRN_PARAMS; p++) {
      if (udsp_smooth_settled(&s->sm[p])) {
        continue;
      }
      udsp_smooth_skip(&s->sm[p], GRANULAR_CR);
      if (p == GRN_SUSTAIN) {
        for (int i = 0; i < GRANULAR_VOICES; i++) {
          s->v[i].env.sustain = s->sm[p].value;
        }
      }
    }
    daw_cr_next(&s->volume, GRANULAR_CR);
    udsp_lfo_advance(&s->lfo[0], GRANULAR_CR);
    udsp_lfo_advance(&s->lfo[1], GRANULAR_CR);
  } else {
    daw_cr_set(&s->volume, volume_gain(s), 0);
    s->started = 1;
  }
  s->pos = 0;
  daw_cr_to(&s->volume, volume_gain(s), 0, GRANULAR_CR);
  s->lfo_value[0] = udsp_lfo_value(&s->lfo[0]);
  s->lfo_value[1] = udsp_lfo_value(&s->lfo[1]);
  const double scan = (double)val(s, GRN_SCAN) * rate * GRANULAR_CR;
  for (int i = 0; i < GRANULAR_VOICES; i++) {
    GVOICE *v = &s->v[i];
    if (!v->on) {
      continue;
    }
    v->scan += scan;
    v->scan -= n * floor(v->scan / n);
    daw_cr_next(&v->amp, GRANULAR_CR);
    daw_vex_step(&v->ex);
    voice_control(s, v);
  }
}

/* --- voices ------------------------------------------------------------ */

static GVOICE *voice_for(GRANULAR *s) {
  const int n = (int)s->p[GRN_VOICES];
  GVOICE *released = NULL, *oldest = NULL;
  for (int i = 0; i < n; i++) {
    GVOICE *v = &s->v[i];
    if (!v->on) {
      return v;
    }
    if (!v->held || v->choked) {
      released = !released || v->env.value < released->env.value ? v : released;
    } else if (!oldest || v->age < oldest->age) {
      oldest = v;
    }
  }
  return released ? released : oldest;
}

static void voice_start(GRANULAR *s, int note, float velocity, uint32_t id) {
  if (s->pos == GRANULAR_CR) {
    control(s);
  }
  GVOICE *v = voice_for(s);
  if (!v) {
    return;
  }
  /* a stolen voice starts afresh, as the sampler's */
  memset(v, 0, offsetof(GVOICE, grain));
  daw_vex_start(&v->ex, id, daw_vex_steps(s->rate, GRANULAR_CR));
  v->on = 1;
  v->note = note;
  v->held = 1;
  v->age = ++s->clock;
  /* never 0, and apart from voice to voice and note to note */
  v->rng = (0x2545f491u ^ (v->age * 0x9e3779b9u)) | 1u;
  v->vel = velocity;
  v->key = clamp(((float)note - 60.0f) / 60.0f, -1.0f, 1.0f);
  const float track = s->p[GRN_VELOCITY];
  v->gain = 1.0f - track + track * velocity * velocity;
  udsp_zdf_reset(&v->filter[0]);
  udsp_zdf_reset(&v->filter[1]);
  voice_envelopes(s, v);
  udsp_adsr_gate(&v->env, 1);
  udsp_adsr_gate(&v->mod, 1);
  for (int k = 0; k < 2; k++) {
    if (s->p[k ? GRN_LFO2_RETRIG : GRN_LFO1_RETRIG] >= 0.5f) {
      udsp_lfo_reset(&s->lfo[k], 0);
      s->lfo_value[k] = udsp_lfo_value(&s->lfo[k]);
    }
  }
  daw_cr_set(&v->amp, 1.0f, s->pos);
  voice_control(s, v);
}

/* a note's expression (m7) to the voices playing it */
static void granular_ctl(void *st, const DAW_CTL_EVENT *ev) {
  GRANULAR *s = st;
  for (int i = 0; i < GRANULAR_VOICES; i++) {
    GVOICE *v = &s->v[i];
    if (v->on && daw_vex_take(&v->ex, ev) == 2) {
      voice_control(s, v); /* there from now */
    }
  }
}

static void granular_note(void *st, const DAW_NOTE_EVENT *ev) {
  GRANULAR *s = st;
  if (!s->smp) {
    return;
  }
  if (ev->on == DAW_NOTE_CHOKE) {
    for (int i = 0; i < GRANULAR_VOICES; i++) {
      GVOICE *v = &s->v[i];
      if (v->on && !v->choked) {
        v->choked = 1;
        v->held = 0;
        voice_envelopes(s, v);
        udsp_adsr_gate(&v->env, 0);
      }
    }
    return;
  }
  const int note = ev->pitch & 127;
  if (ev->on) {
    voice_start(s, note, ev->velocity, ev->id);
    return;
  }
  for (int i = 0; i < GRANULAR_VOICES; i++) {
    GVOICE *v = &s->v[i];
    if (v->on && v->held && v->note == note) {
      v->held = 0;
      udsp_adsr_gate(&v->env, 0);
      udsp_adsr_gate(&v->mod, 0);
    }
  }
}

static void granular_set(void *st, uint32_t i, float x) {
  GRANULAR *s = st;
  s->p[i] = x;
  if (smoothed(i)) {
    if (s->live) {
      udsp_smooth_to(&s->sm[i], x);
    } else {
      udsp_smooth_init(&s->sm[i], x, s->sm[i].frames);
    }
  }
  switch (i) {
  case GRN_ATTACK:
  case GRN_DECAY:
  case GRN_RELEASE:
  case GRN_ENV2_A:
  case GRN_ENV2_D:
  case GRN_ENV2_S:
  case GRN_ENV2_R:
    for (int k = 0; k < GRANULAR_VOICES; k++) {
      voice_envelopes(s, &s->v[k]);
    }
    break;
  case GRN_LFO1_SHAPE:
  case GRN_LFO2_SHAPE:
    s->lfo[i == GRN_LFO2_SHAPE].shape = (UDSP_LFO_SHAPE)(int)x;
    break;
  case GRN_LFO1_RATE:
  case GRN_LFO1_SYNC:
  case GRN_LFO1_DIV:
    lfo_rate(s, 0);
    break;
  case GRN_LFO2_RATE:
  case GRN_LFO2_SYNC:
  case GRN_LFO2_DIV:
    lfo_rate(s, 1);
    break;
  default:
    break;
  }
}

/* --- rendering --------------------------------------------------------- */

/* the next grain of v, whose wait's whole frames ran out; what's left of
 * the wait (a frame's fraction) moves where it reads, so a train in note
 * timing keeps its pitch between whole frames */
static void spawn(GRANULAR *s, GVOICE *v) {
  const double frac = (double)(uint32_t)v->wait * (1.0 / 4294967296.0);
  const float jitter = s->p[GRN_JITTER];
  double wait = (double)v->period;
  if (jitter > 0.0f) {
    wait *= 1.0 + (double)(jitter * draw2(v));
  }
  v->wait += wait < 4294967296.0 ? 1ull << 32 : (uint64_t)wait;
  const int slot = v->active == UINT64_MAX ? -1 : __builtin_ctzll(~v->active);
  if (slot < 0) {
    return; /* length is held to fit: only a jitter's bunching gets here */
  }

  double semis = v->semis;
  if (v->pspray > 0.0f) {
    double d = (double)(v->pspray * draw2(v));
    const int snap = (int)s->p[GRN_SNAP];
    if (snap == GRN_SNAP_SEMITONE) {
      d = floor(d + 0.5);
    } else if (snap == GRN_SNAP_OCTAVE) {
      d = 12.0 * floor(d / 12.0 + 0.5);
    }
    semis += d;
  }
  const DAW_SAMPLE *smp = s->smp;
  const int64_t step =
      (int64_t)udsp_sampler_step_q32(semis, smp->rate, s->rate);
  const double n = (double)smp->frame_count;
  const double span = (double)v->length * (double)step / 4294967296.0;
  double at = (double)v->position * n + v->scan;
  at -= n * floor(at / n);
  if (v->spray > 0.0f) {
    at += (double)(v->spray * draw2(v)) * n;
  }
  /* the whole grain inside the sample, when it fits */
  const double last = span < n ? n - span : 0.0;
  at = at < 0.0 ? 0.0 : (at > last ? last : at);

  int dir = (int)s->p[GRN_DIRECTION];
  if (dir == GRN_RANDOM) {
    dir = draw(v) < 0.5f ? GRN_FORWARD : GRN_REVERSE;
  }
  float gl = 1.0f, gr = 1.0f;
  const float pan = s->p[GRN_PAN_SPRAY];
  if (pan > 0.0f) {
    udsp_pan_gains(pan * draw2(v), UDSP_PAN_BALANCE, &gl, &gr);
  }
  float g = v->gain * v->grain_gain;
  const float level = s->p[GRN_LEVEL_SPRAY];
  if (level > 0.0f) {
    g *= 1.0f - level * draw(v);
  }
  const double start = dir == GRN_REVERSE ? at + span : at;
  const double from = frac * (double)step;
  int64_t pos = (int64_t)(start * 4294967296.0);
  pos = dir == GRN_REVERSE ? pos + (int64_t)from : pos - (int64_t)from;
  udsp_grain_start(&v->grain[slot], pos, dir == GRN_REVERSE ? -step : step,
                   v->length, gl * g, gr * g);
  v->active |= 1ull << slot;
}

/* k frames of v into s->out: grains start at their frames, the run cut
 * there, so every frame is summed in slot order whatever the blocks */
static void grains_render(GRANULAR *s, GVOICE *v, uint32_t k) {
  const DAW_SAMPLE *smp = s->smp;
  const float *table = s->window[(int)s->p[GRN_WINDOW]];
  memset(s->out, 0, 2 * k * sizeof(float));
  for (uint32_t at = 0; at < k;) {
    while (!(v->wait >> 32)) {
      spawn(s, v);
    }
    const uint64_t whole = v->wait >> 32;
    const uint32_t run = whole < k - at ? (uint32_t)whole : k - at;
    for (uint64_t m = v->active; m; m &= m - 1) {
      const int i = __builtin_ctzll(m);
      udsp_grain_render(&v->grain[i], smp->frames, smp->channels,
                        smp->frame_count, table, s->out + 2 * at, run);
      if (!v->grain[i].left) {
        v->active &= ~(1ull << i);
      }
    }
    v->wait -= (uint64_t)run << 32;
    at += run;
  }
}

static void voice_render(GRANULAR *s, GVOICE *v, float *mix, uint32_t k) {
  grains_render(s, v, k);
  if ((int)s->p[GRN_FILTER_MODE] != 0) {
    for (uint32_t i = 0; i < k; i++) {
      s->ch[0][i] = s->out[2 * i];
      s->ch[1][i] = s->out[2 * i + 1];
    }
    udsp_zdf_mono(&v->filter[0], s->ch[0], k);
    udsp_zdf_mono(&v->filter[1], s->ch[1], k);
    for (uint32_t i = 0; i < k; i++) {
      s->out[2 * i] = s->ch[0][i];
      s->out[2 * i + 1] = s->ch[1][i];
    }
  }
  udsp_adsr_render(&v->env, s->envelope, k);
  udsp_adsr_skip(&v->mod, k);
  v->env2 = v->mod.value;
  for (uint32_t i = 0; i < k; i++) {
    const float g = s->envelope[i] * daw_cr_at(&v->amp, s->pos + i);
    mix[2 * i] += s->out[2 * i] * g;
    mix[2 * i + 1] += s->out[2 * i + 1] * g;
  }
  if (udsp_adsr_idle(&v->env)) {
    v->on = 0;
  }
}

static void granular_render(void *st, float *io, uint32_t frames) {
  GRANULAR *s = st;
  for (uint32_t at = 0; at < frames;) {
    if (s->pos == GRANULAR_CR) {
      control(s);
    }
    const uint32_t left = GRANULAR_CR - s->pos;
    const uint32_t k = frames - at < left ? frames - at : left;
    float *mix = s->mix + 2 * at;
    memset(mix, 0, 2 * k * sizeof(float));
    for (int i = 0; i < GRANULAR_VOICES; i++) {
      if (s->v[i].on) {
        voice_render(s, &s->v[i], mix, k);
      }
    }
    for (uint32_t i = 0; i < k; i++) {
      const float g = daw_cr_at(&s->volume, s->pos + i);
      io[2 * (at + i)] = mix[2 * i] * g;
      io[2 * (at + i) + 1] = mix[2 * i + 1] * g;
    }
    s->pos += k;
    at += k;
  }
}

static const DAW_SPLIT SPLIT = {granular_set, granular_note, granular_render,
                                granular_ctl};

static void granular_process(void *st, const DAW_PROCESS *p) {
  GRANULAR *s = st;
  s->live = 1;
  s->tr = p->transport;
  const int playing = s->tr && s->tr->playing;
  /* a synced LFO as the synth's: on the grid where the transport starts
   * or jumps, running on in between */
  for (int k = 0; k < 2; k++) {
    const uint32_t sync = k ? GRN_LFO2_SYNC : GRN_LFO1_SYNC;
    if (s->p[sync] < 0.5f) {
      continue;
    }
    lfo_rate(s, k);
    if (playing && (!s->was_playing || s->tr->frame != s->next_frame)) {
      const double cycles =
          s->tr->beat / daw_mod_div_beats((int)s->p[sync + 1]);
      const double frac = cycles - (double)(int64_t)cycles;
      s->lfo[k].phase = (uint32_t)(frac * 4294967296.0);
    }
  }
  s->was_playing = playing;
  s->next_frame = s->tr ? s->tr->frame + p->frames : 0;
  daw_process_split(st, p, &SPLIT);
}

static uint32_t granular_tail(const void *st) {
  const GRANULAR *s = st;
  return (uint32_t)(s->p[GRN_RELEASE] * (float)s->rate / 1000.0f) + 1;
}

static int granular_midi_param(const DAW_DEVICE_TYPE *t, uint32_t controller) {
  (void)t;
  switch (controller) {
  case 1:
    return GRN_WHEEL;
  case DAW_CTL_PRESSURE:
    return GRN_PRESSURE;
  case DAW_CTL_BEND:
    return GRN_BEND;
  default:
    return -1;
  }
}

uint32_t daw_granular_voices(const void *st, int *notes) {
  const GRANULAR *s = st;
  uint32_t n = 0;
  for (int i = 0; i < GRANULAR_VOICES; i++) {
    if (s->v[i].on) {
      if (notes) {
        notes[n] = s->v[i].note;
      }
      n++;
    }
  }
  return n;
}

uint32_t daw_granular_grains(const void *st) {
  const GRANULAR *s = st;
  uint32_t n = 0;
  for (int i = 0; i < GRANULAR_VOICES; i++) {
    if (s->v[i].on) {
      n += (uint32_t)__builtin_popcountll(s->v[i].active);
    }
  }
  return n;
}

/* --- the matrix, as the panel knows it ----------------------------------- */

static uint32_t mod_row(int r) { return GRN_MOD1_SRC + 3 * (uint32_t)r; }

/* the knob each destination moves (-1: none) */
static const int DST_PARAM[GRN_DSTS] = {
    [GRN_DST_POSITION] = GRN_POSITION,
    [GRN_DST_PITCH] = -1,
    [GRN_DST_SPRAY] = GRN_SPRAY,
    [GRN_DST_DENSITY] = GRN_DENSITY,
    [GRN_DST_LENGTH] = GRN_LENGTH,
    [GRN_DST_PITCH_SPRAY] = GRN_PITCH_SPRAY,
    [GRN_DST_PAN_SPRAY] = GRN_PAN_SPRAY,
    [GRN_DST_CUTOFF] = GRN_CUTOFF,
    [GRN_DST_RES] = GRN_RES,
    [GRN_DST_AMP] = -1,
};

static int dst_param(int dst) {
  return dst >= 0 && dst < GRN_DSTS ? DST_PARAM[dst] : -1;
}

static int dst_of(uint32_t param) {
  for (int d = 0; d < GRN_DSTS; d++) {
    if (DST_PARAM[d] == (int)param) {
      return d;
    }
  }
  return -1;
}

static double dst_travel(int dst) {
  switch (dst) {
  case GRN_DST_PITCH:
  case GRN_DST_AMP:
    return 0.0;
  case GRN_DST_CUTOFF:
    return 5.0 / 9.965784284662087; /* of 20 .. 20000 Hz */
  default:
    return dst >= 0 && dst < GRN_DSTS ? 1.0 : 0.0;
  }
}

static int src_bipolar(int src) {
  return src == GRN_SRC_LFO1 || src == GRN_SRC_LFO2 || src == GRN_SRC_KEY;
}

static const DAW_MOD_MATRIX MATRIX = {
    .group = G_MATRIX,
    .rows = GRANULAR_ROWS,
    .row = mod_row,
    .dst_of = dst_of,
    .dst_param = dst_param,
    .travel = dst_travel,
    .bipolar = src_bipolar,
    .sources = {{G_LFO1, GRN_SRC_LFO1, GRN_LFO1_SHAPE, GRN_LFO1_SHAPE, -1, -1},
                {G_LFO2, GRN_SRC_LFO2, GRN_LFO2_SHAPE, GRN_LFO2_SHAPE, -1, -1},
                {G_ENV2, GRN_SRC_ENV2, -1, GRN_ENV2_A, -1, -1}},
    .n_sources = 3,
};

/* the sample across the panel's height: where it plays from, clicked to
 * pick another */
static const DAW_PICTURE PICTURES[] = {
    {G_SOURCE, DAW_PICTURE_SAMPLE, 0, 4, NULL, 0, 0, 0}};

const DAW_DEVICE_TYPE daw_granular_type = {
    .id = "daw.granular",
    .name = "Granular",
    .role = DAW_ROLE_INSTRUMENT,
    .n_params = GRN_PARAMS,
    .params = PARAMS,
    .size = granular_size,
    .init = granular_init,
    .set_param = granular_set,
    .process = granular_process,
    .tail = granular_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .midi_param = granular_midi_param,
    .matrix = &MATRIX,
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};
