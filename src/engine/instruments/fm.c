#include "fm_internal.h"

#include <string.h>

#include "fx/zdf.h"
#include "synth/lfo.h"
#include "synth/openv.h"
#include "synth/osc.h"
#include "synth/pitch.h"
#include "synth/smooth.h"
#include "synth/wtab.h"

#include "cr.h"

/* --- the matrix's destinations ------------------------------------------ */

static uint32_t mod_row(int r) { return (uint32_t)(FM_MOD1_SRC + 3 * r); }

static int dst_param(int dst) {
  if (dst < 0 || dst >= FM_DSTS) {
    return -1;
  }
  if (dst >= FM_DST_AMT1) {
    return (int)mod_row(dst - FM_DST_AMT1) + 2;
  }
  if (dst >= FM_DST_LEVEL_A && dst < FM_DST_LEVEL_A + FM_OPS) {
    return (int)daw_fm_param(dst - FM_DST_LEVEL_A, FM_P_LEVEL);
  }
  if (dst >= FM_DST_FEEDBACK_A && dst < FM_DST_FEEDBACK_A + FM_OPS) {
    return (int)daw_fm_param(dst - FM_DST_FEEDBACK_A, FM_P_FEEDBACK);
  }
  switch (dst) {
  case FM_DST_CUTOFF:
    return FM_CUTOFF;
  case FM_DST_RES:
    return FM_RES;
  case FM_DST_FILTER_ENV:
    return FM_FILTER_ENV;
  case FM_DST_PENV:
    return FM_PENV_AMOUNT;
  case FM_DST_LFO_RATE:
    return FM_LFO_RATE;
  case FM_DST_VOLUME:
    return FM_VOLUME;
  default:
    return -1; /* pitch */
  }
}

static int dst_of(uint32_t param) {
  for (int d = 0; d < FM_DSTS; d++) {
    if (dst_param(d) == (int)param) {
      return d;
    }
  }
  return -1;
}

/* log2(max / min) of the cutoff's and the LFO rate's knobs */
#define OCT_CUTOFF 9.965784284662087 /* 20 .. 20000 Hz */
#define OCT_RATE 9.643856189774724   /* 0.05 .. 40 Hz */

static double dst_travel(int dst) {
  switch (dst) {
  case FM_DST_PITCH:
    return 0.0;
  case FM_DST_CUTOFF:
    return 60.0 / 12.0 / OCT_CUTOFF;
  default:
    return dst >= 0 && dst < FM_DSTS ? 1.0 : 0.0;
  }
}

static int src_bipolar(int src) {
  return src == FM_SRC_LFO || src == FM_SRC_PENV || src == FM_SRC_KEY;
}

/* --- the algorithms ------------------------------------------------------ */

/* Operator's eleven in its spirit: from the four in one stack to the four
 * side by side. mods: a bit per operator modulating it (A 1, B 2, C 4,
 * D 8); out: the ones heard */
static const struct {
  uint8_t mods[FM_OPS];
  uint8_t out;
} ALGO[FM_ALGORITHMS] = {
    {{0x2, 0x4, 0x8, 0}, 0x1}, /* D > C > B > A */
    {{0x2, 0xc, 0, 0}, 0x1},   /* C + D > B > A */
    {{0x6, 0, 0x8, 0}, 0x1},   /* B + (D > C) > A */
    {{0xe, 0, 0, 0}, 0x1},     /* B + C + D > A */
    {{0x2, 0, 0x8, 0}, 0x5},   /* B > A, D > C */
    {{0x8, 0x8, 0x8, 0}, 0x7}, /* D > A, B and C */
    {{0x2, 0x4, 0, 0}, 0x9},   /* C > B > A, D */
    {{0x6, 0, 0, 0}, 0x9},     /* B + C > A, D */
    {{0x2, 0, 0, 0}, 0xd},     /* B > A, C, D */
    {{0, 0, 0x8, 0}, 0x7},     /* A, B, D > C */
    {{0, 0, 0, 0}, 0xf},       /* A, B, C, D */
};

uint32_t daw_fm_algorithm(int a, uint32_t mods[FM_OPS]) {
  a = a < 0 ? 0 : a >= FM_ALGORITHMS ? FM_ALGORITHMS - 1 : a;
  for (int k = 0; k < FM_OPS; k++) {
    mods[k] = ALGO[a].mods[k];
  }
  return ALGO[a].out;
}

/* --- the waves' tables --------------------------------------------------- */

/* the fixed waves' tables, built once by the first instance's init (the
 * UI side's), read-only after; the sine, noise and the user waves have
 * none here (the sine is exact, a user wave is its instance's) */
static UDSP_WTAB g_tables[FM_WAVES];
static int g_built;

/* a table of a wave as it is at every level: the digital ones (aliasing
 * is their sound) */
static void raw_table(UDSP_WTAB *w, int wave) {
  for (uint32_t i = 0; i <= UDSP_WTAB_SIZE; i++) {
    const float t = (float)(i & (UDSP_WTAB_SIZE - 1)) / (float)UDSP_WTAB_SIZE;
    const float s = udsp_osc_sine(t);
    float v;
    switch (wave) {
    case FM_WAVE_SINE4: /* 16 steps */
      v = (float)(int)((s + 1.0f) * 7.5f + 0.5f) / 7.5f - 1.0f;
      break;
    case FM_WAVE_SINE8: /* 256 */
      v = (float)(int)((s + 1.0f) * 127.5f + 0.5f) / 127.5f - 1.0f;
      break;
    case FM_WAVE_SAW_D:
      v = 2.0f * t - 1.0f;
      break;
    default: /* the square */
      v = t < 0.5f ? 1.0f : -1.0f;
      break;
    }
    for (int l = 0; l < UDSP_WTAB_LEVELS; l++) {
      w->t[l][i] = v;
    }
  }
}

static void build_tables(void) {
  if (g_built) {
    return;
  }
  static const size_t HARM[] = {3, 4, 6, 8, 16, 32, 64};
  float amp[UDSP_WTAB_HARMONICS];
  for (int i = 0; i < 7; i++) {
    udsp_wtab_recipe(UDSP_WTAB_SAW, HARM[i], amp);
    udsp_wtab_build(&g_tables[FM_WAVE_SAW3 + i], amp, UDSP_WTAB_HARMONICS);
    udsp_wtab_recipe(UDSP_WTAB_SQUARE, HARM[i], amp);
    udsp_wtab_build(&g_tables[FM_WAVE_SQUARE3 + i], amp, UDSP_WTAB_HARMONICS);
  }
  udsp_wtab_recipe(UDSP_WTAB_TRIANGLE, UDSP_WTAB_HARMONICS, amp);
  udsp_wtab_build(&g_tables[FM_WAVE_TRIANGLE], amp, UDSP_WTAB_HARMONICS);
  raw_table(&g_tables[FM_WAVE_SINE4], FM_WAVE_SINE4);
  raw_table(&g_tables[FM_WAVE_SINE8], FM_WAVE_SINE8);
  raw_table(&g_tables[FM_WAVE_SAW_D], FM_WAVE_SAW_D);
  raw_table(&g_tables[FM_WAVE_SQUARE_D], FM_WAVE_SQUARE_D);
  g_built = 1;
}

/* --- the state ----------------------------------------------------------- */

/* a modulator at full level moves its carrier's phase this many turns
 * (8 radians: the synth's FM_TURNS); feedback at 100 % a quarter turn a
 * unit of its own output (a sine near a saw) */
#define FM_TURNS (8.0f / 6.2831853f)
#define FB_TURNS 0.25f
#define SMOOTH_MS 20
#define SPREAD_CENTS 25.0 /* each way, at 100 % */
#define LEVEL_OFF -60.0f
#define LOG2_10 3.321928094887362

typedef DAW_CR_RAMP RAMP;

static void ramp_next(RAMP *r) { daw_cr_next(r, FM_CR); }

static void ramp_to(RAMP *r, float target, uint32_t pos) {
  daw_cr_to(r, target, pos, FM_CR);
}

static void ramp_set(RAMP *r, float value, uint32_t pos) {
  daw_cr_set(r, value, pos);
}

static float ramp_at(const RAMP *r, uint32_t j) { return daw_cr_at(r, j); }

static int ramp_live(const RAMP *r) {
  return r->base != 0.0f || r->step != 0.0f;
}

typedef struct {
  int note;     /* sounding (held or releasing); -1 free */
  int held;     /* its key down */
  uint32_t age; /* when it started: older ones are stolen first */
  float velocity;
  double pitch, glide_from; /* the note, gliding to it from glide_from */
  uint32_t glide_left, glide_len;
  double cur; /* the pitch now (glided) */
  UDSP_OPENV env[FM_OPS];
  RAMP gain[FM_OPS];         /* level, velocity and key */
  UDSP_FMOP op[2][FM_OPS];   /* the second side: spread's right */
  uint32_t rng[2][FM_OPS];   /* noise */
  uint64_t since, since_ctl; /* frames since its note started; at the
                              * period's start (beat's repeats) */
  UDSP_OPENV fenv, penv;     /* the filter's and the pitch envelope */
  UDSP_ZDF filter[2];        /* a side each */
  UDSP_LFO lfo;
  float lfo_now; /* its value this period */
  /* voice_control()'s exp2s: the increments' (a side each; a ratio's
   * note, a fixed one's offset), the levels' and key's gains, the
   * cutoff's; the filter's settings */
  DAW_MEMO inc[2][FM_OPS], fixed[2][FM_OPS], level[FM_OPS], key[FM_OPS];
  DAW_MEMO cutoff;
  float cutoff_was, res_was;
  int mode_was;
} FM_VOICE;

typedef struct {
  uint32_t rate;
  int live;
  float p[FM_PARAMS]; /* the plain values, as set */
  /* every knob's value now: the gliding ones' moving, the rest p[] */
  UDSP_SMOOTH sm[FM_PARAMS];
  uint64_t gliding[(FM_PARAMS + 63) / 64]; /* sm[]'s not settled */
  FM_VOICE v[FM_VOICES];
  uint32_t clock;
  double last_pitch;
  int have_last;
  uint8_t stack[128]; /* mono and legato: the keys down, the latest last */
  int n_stack;
  uint32_t pos; /* frames into the control period (FM_CR: one is due) */
  int started;
  RAMP volume;
  const DAW_TRANSPORT *tr; /* this process()'s */
  uint32_t in_block;       /* its frames rendered so far */
  double beat_ctl;         /* the song's beat at the last period (sync) */
  int have_beat;
  int env_dirty;                 /* the envelopes' knobs moved */
  uint32_t user_dirty;           /* a bit per operator whose partials moved */
  const UDSP_WTAB *wave[FM_OPS]; /* NULL: the sine, or noise */
  UDSP_WTAB user[FM_OPS];
  float amp[FM_OPS][FM_CR], out[FM_OPS][FM_CR], pm[FM_CR];
  float side[2][FM_CR];
  float voice[FM_CR], scratch[FM_CR]; /* a side of a voice to filter; the
                                       * envelopes read at periods */
  UDSP_LFO
  free_lfo; /* the LFO free running: a voice not retriggered joins it */
  uint32_t lfo_inc;
  uint64_t mask; /* the destinations rows with a source move */
  int64_t next_frame;
  int was_playing;
} FM;

static float val(const FM *s, uint32_t i) { return s->sm[i].value; }

static float op_val(const FM *s, int k, int p) {
  return val(s, daw_fm_param(k, p));
}

static float clampf(float x, float lo, float hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}

/* dB to a gain, without libm */
static float db_gain(float db) {
  return (float)udsp_exp2(db * (LOG2_10 / 20.0));
}

static float db_gain_memo(DAW_MEMO *m, float db) {
  if (!daw_memo_hit(m, db)) {
    m->y = db_gain(db);
  }
  return (float)m->y;
}

static int wave_of(const FM *s, int k) {
  return (int)s->p[daw_fm_param(k, FM_P_WAVE)];
}

static void set_wave(FM *s, int k) {
  const int w = wave_of(s, k);
  s->wave[k] = w == FM_WAVE_SINE || w == FM_WAVE_NOISE ? NULL
               : w == FM_WAVE_USER                     ? &s->user[k]
                                                       : &g_tables[w];
  for (int i = 0; i < FM_VOICES; i++) {
    s->v[i].op[0][k].wave = s->v[i].op[1][k].wave = s->wave[k];
  }
}

static void build_user(FM *s, int k) {
  udsp_wtab_build(&s->user[k], &s->p[daw_fm_partial(k, 1)], FM_PARTIALS);
}

/* operator k's envelope as its knobs and the time say */
static void shape_of(const FM *s, int k, UDSP_OPENV_SHAPE *sh) {
  const float t = (float)udsp_exp2(s->p[FM_TIME] / 100.0 * LOG2_10);
  const float *p = &s->p[daw_fm_param(k, 0)];
  const int loop = (int)p[FM_P_LOOP];
  *sh = (UDSP_OPENV_SHAPE){p[FM_P_INITIAL] / 100.0f,
                           p[FM_P_PEAK] / 100.0f,
                           p[FM_P_SUSTAIN] / 100.0f,
                           0.0f,
                           p[FM_P_ATTACK] * t,
                           p[FM_P_DECAY] * t,
                           p[FM_P_RELEASE] * t,
                           p[FM_P_LOOP_TIME] * t,
                           p[FM_P_A_SLOPE],
                           p[FM_P_D_SLOPE],
                           p[FM_P_R_SLOPE],
                           loop == FM_LOOP_LOOP      ? UDSP_OPENV_LOOP
                           : loop == FM_LOOP_TRIGGER ? UDSP_OPENV_TRIGGER
                                                     : UDSP_OPENV_HOLD};
}

/* the filter's or the pitch envelope's (from its first, FM_FENV or
 * FM_PENV) */
static void env_shape_of(const FM *s, uint32_t e, UDSP_OPENV_SHAPE *sh) {
  const float t = (float)udsp_exp2(s->p[FM_TIME] / 100.0 * LOG2_10);
  const float *p = &s->p[e];
  const int loop = (int)p[FM_E_LOOP];
  *sh = (UDSP_OPENV_SHAPE){p[FM_E_INITIAL] / 100.0f,
                           p[FM_E_PEAK] / 100.0f,
                           p[FM_E_SUSTAIN] / 100.0f,
                           p[FM_E_END] / 100.0f,
                           p[FM_E_ATTACK] * t,
                           p[FM_E_DECAY] * t,
                           p[FM_E_RELEASE] * t,
                           p[FM_E_LOOP_TIME] * t,
                           p[FM_E_A_SLOPE],
                           p[FM_E_D_SLOPE],
                           p[FM_E_R_SLOPE],
                           loop == FM_LOOP_LOOP      ? UDSP_OPENV_LOOP
                           : loop == FM_LOOP_TRIGGER ? UDSP_OPENV_TRIGGER
                                                     : UDSP_OPENV_HOLD};
}

static void voice_shapes(FM *s, FM_VOICE *v) {
  UDSP_OPENV_SHAPE sh;
  for (int k = 0; k < FM_OPS; k++) {
    shape_of(s, k, &sh);
    udsp_openv_set(&v->env[k], &sh);
  }
  env_shape_of(s, FM_FENV, &sh);
  udsp_openv_set(&v->fenv, &sh);
  env_shape_of(s, FM_PENV, &sh);
  udsp_openv_set(&v->penv, &sh);
}

#define BIT(d) ((uint64_t)1 << (d))
#define AMT_BITS (((BIT(FM_MOD_ROWS) - 1)) << FM_DST_AMT1)

/* which destinations the rows with a source move */
static uint64_t mask_of(const FM *s) {
  uint64_t m = 0;
  for (int r = 0; r < FM_MOD_ROWS; r++) {
    const uint32_t b = mod_row(r);
    const int d = (int)s->p[b + 1];
    if ((int)s->p[b] != FM_SRC_OFF && d >= 0 && d < FM_DSTS) {
      m |= BIT(d);
    }
  }
  return m;
}

/* the LFO's increment: its rate, or its division at the tempo */
static uint32_t lfo_inc(const FM *s) {
  double hz = s->p[FM_LFO_RATE];
  if (s->p[FM_LFO_SYNC] >= 0.5f) {
    const double bpm = s->tr && s->tr->bpm > 0.0 ? s->tr->bpm : 120.0;
    hz = bpm / 60.0 / daw_fm_div_beats[(int)s->p[FM_LFO_DIV]];
  }
  return udsp_osc_inc_hz(hz, s->rate);
}

static size_t fm_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(FM);
}

static void fm_init(void *st, const DAW_SETUP *setup, const void *data) {
  (void)data;
  build_tables();
  FM *s = st;
  s->rate = setup->rate;
  const uint32_t frames = s->rate * SMOOTH_MS / 1000;
  for (uint32_t i = 0; i < FM_PARAMS; i++) {
    s->p[i] = daw_fm_params[i].def;
    udsp_smooth_init(&s->sm[i], daw_fm_params[i].def, frames);
  }
  for (int k = 0; k < FM_OPS; k++) {
    build_user(s, k);
  }
  for (int i = 0; i < FM_VOICES; i++) {
    FM_VOICE *v = &s->v[i];
    v->note = -1;
    for (int k = 0; k < FM_OPS; k++) {
      daw_memo_clear(&v->inc[0][k]);
      daw_memo_clear(&v->inc[1][k]);
      daw_memo_clear(&v->fixed[0][k]);
      daw_memo_clear(&v->fixed[1][k]);
      daw_memo_clear(&v->level[k]);
      daw_memo_clear(&v->key[k]);
    }
    daw_memo_clear(&v->cutoff);
    v->cutoff_was = v->res_was = NAN;
    for (int k = 0; k < FM_OPS; k++) {
      UDSP_OPENV_SHAPE sh;
      shape_of(s, k, &sh);
      udsp_openv_init(&v->env[k], &sh, s->rate);
      v->rng[0][k] = 0x9e3779b9u + (uint32_t)(i * 8 + k);
      v->rng[1][k] = 0x7f4a7c15u + (uint32_t)(i * 8 + k);
    }
    UDSP_OPENV_SHAPE sh;
    env_shape_of(s, FM_FENV, &sh);
    udsp_openv_init(&v->fenv, &sh, s->rate);
    env_shape_of(s, FM_PENV, &sh);
    udsp_openv_init(&v->penv, &sh, s->rate);
    udsp_lfo_init(&v->lfo, UDSP_LFO_SINE, 0x1234567u + (uint32_t)i);
  }
  udsp_lfo_init(&s->free_lfo, UDSP_LFO_SINE, 0x89abcdeu);
  s->lfo_inc = s->free_lfo.inc = lfo_inc(s);
  for (int k = 0; k < FM_OPS; k++) {
    set_wave(s, k);
  }
  s->pos = FM_CR;
}

/* --- control: every FM_CR frames --------------------------------------- */

/* the song's beat at frame j of this process(), playing; -1 not */
static double song_beat(const FM *s) {
  if (!s->tr || !s->tr->playing || s->tr->bpm <= 0.0) {
    return -1.0;
  }
  return s->tr->beat + (double)s->in_block * s->tr->bpm / 60.0 / s->rate;
}

/* beat and sync: the attacks again where a repeat comes round in the
 * period starting now */
static void repeats(FM *s, FM_VOICE *v, double beat) {
  const double bpm = s->tr && s->tr->bpm > 0.0 ? s->tr->bpm : 120.0;
  for (int k = 0; k < FM_OPS + 2; k++) {
    /* the operators' envelopes, then the filter's and the pitch one */
    UDSP_OPENV *e = k < FM_OPS ? &v->env[k] : k == FM_OPS ? &v->fenv : &v->penv;
    const int loop = (int)s->p[k < FM_OPS    ? daw_fm_param(k, FM_P_LOOP)
                               : k == FM_OPS ? FM_FENV + FM_E_LOOP
                                             : FM_PENV + FM_E_LOOP];
    const int rep = (int)s->p[k < FM_OPS    ? daw_fm_param(k, FM_P_REPEAT)
                              : k == FM_OPS ? FM_FENV + FM_E_REPEAT
                                            : FM_PENV + FM_E_REPEAT];
    const double each = daw_fm_repeat_beats[rep];
    if (loop == FM_LOOP_BEAT) {
      const double frames = each * 60.0 / bpm * s->rate;
      if ((uint64_t)((double)v->since / frames) >
          (uint64_t)((double)v->since_ctl / frames)) {
        udsp_openv_restart(e);
      }
    } else if (loop == FM_LOOP_SYNC && beat >= 0.0 && s->have_beat &&
               (int64_t)(beat / each) > (int64_t)(s->beat_ctl / each)) {
      udsp_openv_restart(e);
    }
  }
  v->since_ctl = v->since;
}

/* a voice whose heard operators are done: freed at a period's start (a
 * filter rings on to it, wherever the blocks are cut) */
static void voice_done(FM *s, FM_VOICE *v) {
  uint32_t mods[FM_OPS];
  const uint32_t heard = daw_fm_algorithm((int)s->p[FM_ALGORITHM], mods);
  for (int o = 0; o < FM_OPS; o++) {
    if ((heard & (1u << o)) && !udsp_openv_idle(&v->env[o])) {
      return;
    }
  }
  v->note = -1;
  v->held = 0;
}

/* a source's value for a voice; 0 (and *on 0) for none */
static float source(const FM *s, const FM_VOICE *v, int src, int *on) {
  *on = 1;
  switch (src) {
  case FM_SRC_LFO:
    return v->lfo_now;
  case FM_SRC_FENV:
    return v->fenv.value;
  case FM_SRC_PENV:
    return v->penv.value;
  case FM_SRC_VELOCITY:
    return v->velocity;
  case FM_SRC_KEY:
    return clampf((float)(v->pitch - 60.0) / 60.0f, -1.0f, 1.0f);
  case FM_SRC_WHEEL:
    return val(s, FM_WHEEL);
  case FM_SRC_PRESSURE:
    return val(s, FM_PRESSURE);
  default:
    *on = 0;
    return 0.0f;
  }
}

/* the matrix's sum for each destination, for a voice: the rows onto
 * other rows' amounts first (by the amounts as set), then the rest (the
 * synth's way) */
static void matrix(const FM *s, const FM_VOICE *v, float dst[FM_DSTS]) {
  for (int d = 0; d < FM_DSTS; d++) {
    dst[d] = 0.0f;
  }
  if (!s->mask) {
    return;
  }
  float amt[FM_MOD_ROWS];
  for (int r = 0; r < FM_MOD_ROWS; r++) {
    amt[r] = val(s, mod_row(r) + 2);
  }
  if (s->mask & AMT_BITS) {
    for (int r = 0; r < FM_MOD_ROWS; r++) {
      const uint32_t b = mod_row(r);
      const int d = (int)s->p[b + 1];
      int on;
      const float x = source(s, v, (int)s->p[b], &on);
      if (on && d >= FM_DST_AMT1) {
        dst[d] += val(s, b + 2) * x;
      }
    }
    for (int k = 0; k < FM_MOD_ROWS; k++) {
      if (s->mask & BIT(FM_DST_AMT1 + k)) {
        amt[k] = clampf(amt[k] + 2.0f * dst[FM_DST_AMT1 + k], -1.0f, 1.0f);
      }
    }
  }
  for (int r = 0; r < FM_MOD_ROWS; r++) {
    const uint32_t b = mod_row(r);
    const int d = (int)s->p[b + 1];
    int on;
    const float x = source(s, v, (int)s->p[b], &on);
    if (on && d < FM_DST_AMT1) {
      dst[d] += amt[r] * x;
    }
  }
}

/* knob i's value v moved x of its travel, kept in its range */
static float mod_lin(uint32_t i, float v, float x) {
  return clampf(v + x * (daw_fm_params[i].max - daw_fm_params[i].min),
                daw_fm_params[i].min, daw_fm_params[i].max);
}

/* a voice's pitches and levels for the rest of the period, from frame
 * pos of it: at the period's start, or as a note starts */
static void voice_control(FM *s, FM_VOICE *v, uint32_t pos) {
  double pitch = v->pitch;
  if (v->glide_left) {
    pitch +=
        (v->glide_from - v->pitch) * ((double)v->glide_left / v->glide_len);
    const uint32_t k = FM_CR - pos;
    v->glide_left = v->glide_left > k ? v->glide_left - k : 0;
  }
  v->cur = pitch;
  float dst[FM_DSTS];
  matrix(s, v, dst);
  const uint64_t m = s->mask;
  pitch += s->p[FM_TRANSPOSE] + (double)val(s, FM_BEND) * s->p[FM_BEND_RANGE];
  if (m & BIT(FM_DST_PITCH)) {
    pitch += 24.0 * dst[FM_DST_PITCH];
  }
  /* the pitch envelope, on the operators it moves */
  const float pamt =
      m & BIT(FM_DST_PENV)
          ? mod_lin(FM_PENV_AMOUNT, val(s, FM_PENV_AMOUNT), dst[FM_DST_PENV])
          : val(s, FM_PENV_AMOUNT);
  const double pe = (double)pamt * v->penv.value;
  const double spread = s->p[FM_SPREAD] / 100.0 * SPREAD_CENTS / 100.0;
  uint32_t mods[FM_OPS];
  const uint32_t heard = daw_fm_algorithm((int)s->p[FM_ALGORITHM], mods);
  const float vol =
      m & BIT(FM_DST_VOLUME)
          ? db_gain(mod_lin(FM_VOLUME, val(s, FM_VOLUME), dst[FM_DST_VOLUME]) -
                    val(s, FM_VOLUME))
          : 1.0f;
  for (int k = 0; k < FM_OPS; k++) {
    const float *p = &s->p[daw_fm_param(k, 0)];
    const double opitch =
        pe != 0.0 && s->p[FM_PENV_A + k] >= 0.5f ? pitch + pe : pitch;
    const float fb =
        m & BIT(FM_DST_FEEDBACK_A + k)
            ? mod_lin(daw_fm_param(k, FM_P_FEEDBACK),
                      op_val(s, k, FM_P_FEEDBACK), dst[FM_DST_FEEDBACK_A + k])
            : op_val(s, k, FM_P_FEEDBACK);
    for (int side = 0; side < 2; side++) {
      const double det = spread == 0.0 ? 0.0 : side ? spread : -spread;
      double inc;
      if (p[FM_P_FIXED] >= 0.5f) {
        DAW_MEMO *mi = &v->fixed[side][k];
        const double x = (det + (opitch - pitch)) / 12.0;
        if (!daw_memo_hit(mi, x)) {
          mi->y = udsp_exp2(x);
        }
        inc = (double)udsp_osc_inc_hz(p[FM_P_FREQ], s->rate) * mi->y;
      } else {
        const int c = (int)p[FM_P_COARSE];
        const double ratio = (c ? c : 0.5) * (1.0 + p[FM_P_FINE] / 1000.0);
        DAW_MEMO *mi = &v->inc[side][k];
        if (!daw_memo_hit(mi, opitch + det)) {
          mi->y = (double)udsp_note_inc(opitch + det, s->rate);
        }
        inc = mi->y * ratio;
      }
      UDSP_FMOP *o = &v->op[side][k];
      o->inc = inc < 4294967295.0 ? (uint32_t)inc : 0xffffffffu;
      o->feedback = fb / 100.0f * FB_TURNS;
    }
    const float lv =
        m & BIT(FM_DST_LEVEL_A + k)
            ? mod_lin(daw_fm_param(k, FM_P_LEVEL), op_val(s, k, FM_P_LEVEL),
                      dst[FM_DST_LEVEL_A + k])
            : op_val(s, k, FM_P_LEVEL);
    float g = lv <= LEVEL_OFF ? 0.0f : db_gain_memo(&v->level[k], lv);
    g *= clampf(1.0f + p[FM_P_VEL] / 100.0f * (v->velocity - 1.0f), 0.0f, 2.0f);
    if (p[FM_P_KEY] != 0.0f) { /* 6 dB an octave at 100 % */
      g *= db_gain_memo(&v->key[k],
                        p[FM_P_KEY] / 100.0f * (float)(v->cur - 60.0) * 0.5f);
    }
    if (heard & (1u << k)) {
      g *= vol; /* the volume the matrix moves: the carriers' */
    }
    ramp_to(&v->gain[k], g, pos);
  }
  if (s->p[FM_FILTER_ON] >= 0.5f) {
    /* its envelope, key, velocity and the matrix in semitones */
    const float famt = m & BIT(FM_DST_FILTER_ENV)
                           ? mod_lin(FM_FILTER_ENV, val(s, FM_FILTER_ENV),
                                     dst[FM_DST_FILTER_ENV])
                           : val(s, FM_FILTER_ENV);
    const double semis =
        (double)famt * v->fenv.value + val(s, FM_FILTER_KEY) * (v->cur - 60.0) +
        s->p[FM_FILTER_VEL] * v->velocity + 60.0 * dst[FM_DST_CUTOFF];
    if (!daw_memo_hit(&v->cutoff, semis / 12.0)) {
      v->cutoff.y = udsp_exp2(semis / 12.0);
    }
    const float cutoff = (float)(val(s, FM_CUTOFF) * v->cutoff.y);
    const float res = clampf(val(s, FM_RES) + dst[FM_DST_RES], 0.0f, 1.0f);
    const int mode = (int)s->p[FM_FILTER_MODE];
    if (cutoff != v->cutoff_was || res != v->res_was || mode != v->mode_was) {
      for (int side = 0; side < 2; side++) {
        udsp_zdf_set(&v->filter[side], cutoff, res, (UDSP_ZDF_MODE)mode,
                     s->rate);
      }
      v->cutoff_was = cutoff;
      v->res_was = res;
      v->mode_was = mode;
    }
  }
  /* the voice's LFO: the free one's rate, moved by the matrix */
  double inc = s->lfo_inc;
  if (m & BIT(FM_DST_LFO_RATE)) {
    inc *= udsp_exp2(dst[FM_DST_LFO_RATE] * OCT_RATE);
    const double lo = udsp_osc_inc_hz(daw_fm_params[FM_LFO_RATE].min, s->rate),
                 hi = udsp_osc_inc_hz(daw_fm_params[FM_LFO_RATE].max, s->rate);
    inc = inc < lo ? lo : (inc > hi ? hi : inc);
  }
  v->lfo.inc = (uint32_t)inc;
}

/* a period's start: the values the last one ended on, then the new ones */
static void control(FM *s) {
  if (s->started) {
    for (uint32_t w = 0; w < N(s->gliding); w++) {
      for (uint64_t bits = s->gliding[w]; bits; bits &= bits - 1) {
        const uint32_t p = 64 * w + (uint32_t)__builtin_ctzll(bits);
        udsp_smooth_skip(&s->sm[p], FM_CR);
        if (udsp_smooth_settled(&s->sm[p])) {
          s->gliding[w] &= ~((uint64_t)1 << (p % 64));
        }
      }
    }
    ramp_next(&s->volume);
  } else {
    ramp_set(&s->volume, db_gain(val(s, FM_VOLUME)), 0);
    s->started = 1;
  }
  s->pos = 0;
  for (int k = 0; k < FM_OPS; k++) {
    if (s->user_dirty & (1u << k)) {
      build_user(s, k);
    }
  }
  s->user_dirty = 0;
  if (s->env_dirty) {
    for (int i = 0; i < FM_VOICES; i++) {
      voice_shapes(s, &s->v[i]);
    }
    s->env_dirty = 0;
  }
  ramp_to(&s->volume, db_gain(val(s, FM_VOLUME)), 0);
  const double beat = song_beat(s);
  udsp_lfo_advance(&s->free_lfo, FM_CR);
  s->lfo_inc = s->free_lfo.inc = lfo_inc(s);
  for (int i = 0; i < FM_VOICES; i++) {
    FM_VOICE *v = &s->v[i];
    if (v->note >= 0) {
      voice_done(s, v);
    }
    if (v->note >= 0) {
      for (int k = 0; k < FM_OPS; k++) {
        ramp_next(&v->gain[k]);
      }
      repeats(s, v, beat);
      udsp_lfo_advance(&v->lfo, FM_CR);
      v->lfo_now = udsp_lfo_value(&v->lfo);
      voice_control(s, v, 0);
    }
  }
  s->beat_ctl = beat;
  s->have_beat = beat >= 0.0;
}

/* --- voices ------------------------------------------------------------ */

static void voice_off(FM_VOICE *v) {
  v->held = 0;
  for (int k = 0; k < FM_OPS; k++) {
    udsp_openv_gate(&v->env[k], 0);
  }
  udsp_openv_gate(&v->fenv, 0);
  udsp_openv_gate(&v->penv, 0);
}

static void all_off(FM *s) {
  for (int i = 0; i < FM_VOICES; i++) {
    if (s->v[i].held) {
      voice_off(&s->v[i]);
    }
  }
  s->n_stack = 0;
}

/* the voice to the note, as the synth's (synth.c's voice_go): from
 * silence it starts afresh, every operator at its phase; sounding it
 * goes on from where it is but for the operators that retrigger. gate:
 * the envelopes start again (not a legato step); glide: from the note
 * before */
static void voice_go(FM *s, FM_VOICE *v, int note, float velocity, int gate,
                     int glide) {
  if (s->pos == FM_CR) {
    control(s);
  }
  const int fresh = v->note < 0;
  for (int k = 0; k < FM_OPS; k++) {
    const float *p = &s->p[daw_fm_param(k, 0)];
    if (fresh || (gate && p[FM_P_RETRIG] >= 0.5f)) {
      const uint32_t ph =
          (uint32_t)(uint64_t)(p[FM_P_PHASE] / 360.0 * 4294967296.0);
      for (int side = 0; side < 2; side++) {
        v->op[side][k].phase = ph;
        if (fresh) {
          v->op[side][k].y1 = v->op[side][k].y2 = 0.0f;
        }
      }
    }
    if (fresh) {
      ramp_set(&v->gain[k], 0.0f, s->pos);
    }
  }
  if (fresh) {
    udsp_zdf_reset(&v->filter[0]);
    udsp_zdf_reset(&v->filter[1]);
  }
  if (gate) { /* the LFO from its start, or joining the free one */
    udsp_lfo_reset(&v->lfo,
                   s->p[FM_LFO_RETRIG] >= 0.5f ? 0 : s->free_lfo.phase);
    v->lfo_now = udsp_lfo_value(&v->lfo);
  }
  const uint32_t frames = (uint32_t)(s->p[FM_GLIDE] * (float)s->rate / 1000.0f);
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
    v->since = v->since_ctl = 0;
    for (int k = 0; k < FM_OPS; k++) {
      udsp_openv_gate(&v->env[k], 1);
    }
    udsp_openv_gate(&v->fenv, 1);
    udsp_openv_gate(&v->penv, 1);
  }
  s->last_pitch = note;
  s->have_last = 1;
  voice_control(s, v, s->pos);
}

/* a voice for a new note: the one already on that key, a free one, the
 * quietest released one, else the oldest held (the synth's rules) */
static FM_VOICE *voice_for(FM *s, int note) {
  const int n = (int)s->p[FM_VOICES_N];
  FM_VOICE *free_v = NULL, *released = NULL, *oldest = NULL;
  float quiet = 0.0f;
  for (int i = 0; i < FM_VOICES; i++) {
    FM_VOICE *v = &s->v[i];
    if (v->note == note) {
      return v;
    }
    if (i >= n) {
      continue; /* past the count: left to finish */
    }
    if (v->note < 0) {
      free_v = free_v ? free_v : v;
    } else if (!v->held) {
      float level = 0.0f; /* its carriers' envelopes */
      for (int k = 0; k < FM_OPS; k++) {
        level += v->env[k].value;
      }
      if (!released || level < quiet) {
        released = v;
        quiet = level;
      }
    } else if (!oldest || v->age < oldest->age) {
      oldest = v;
    }
  }
  return free_v ? free_v : (released ? released : oldest);
}

static void stack_remove(FM *s, int note) {
  for (int i = 0; i < s->n_stack; i++) {
    if (s->stack[i] == note) {
      memmove(&s->stack[i], &s->stack[i + 1], (size_t)(s->n_stack - i - 1));
      s->n_stack--;
      return;
    }
  }
}

static void fm_note(void *st, const DAW_NOTE_EVENT *ev) {
  FM *s = st;
  if (ev->on == DAW_NOTE_CHOKE) {
    all_off(s);
    return;
  }
  const int mode = (int)s->p[FM_MODE];
  if (mode == FM_MODE_POLY) {
    if (ev->on) {
      voice_go(s, voice_for(s, ev->pitch), ev->pitch, ev->velocity, 1, 1);
    } else {
      for (int i = 0; i < FM_VOICES; i++) {
        if (s->v[i].note == ev->pitch && s->v[i].held) {
          voice_off(&s->v[i]);
        }
      }
    }
    return;
  }
  FM_VOICE *v = &s->v[0];
  if (ev->on) {
    const int overlap = s->n_stack > 0;
    stack_remove(s, ev->pitch);
    s->stack[s->n_stack++] = ev->pitch;
    const int legato = mode == FM_MODE_LEGATO && overlap;
    voice_go(s, v, ev->pitch, ev->velocity, !legato,
             mode == FM_MODE_MONO || legato);
  } else {
    const int top = s->n_stack ? s->stack[s->n_stack - 1] : -1;
    stack_remove(s, ev->pitch);
    if (ev->pitch != top || !v->held) {
      return;
    }
    if (s->n_stack) {
      voice_go(s, v, s->stack[s->n_stack - 1], v->velocity,
               mode == FM_MODE_MONO, 1);
    } else {
      voice_off(v);
    }
  }
}

/* --- parameters -------------------------------------------------------- */

static void fm_set(void *st, uint32_t i, float x) {
  FM *s = st;
  const int was = (int)s->p[FM_MODE];
  s->p[i] = x;
  if (daw_fm_smoothed(i) && s->live) {
    udsp_smooth_to(&s->sm[i], x);
    if (!udsp_smooth_settled(&s->sm[i])) {
      s->gliding[i / 64] |= (uint64_t)1 << (i % 64);
    }
  } else {
    udsp_smooth_init(&s->sm[i], x, s->sm[i].frames);
  }
  if (i >= FM_PARTIALS1 && i < FM_FILTER_ON) {
    const int k = (int)(i - FM_PARTIALS1) / FM_PARTIALS;
    if (s->live) {
      s->user_dirty |= 1u << k; /* rebuilt at the period */
    } else {
      build_user(s, k);
    }
    return;
  }
  if (i >= FM_MOD1_SRC) {
    s->mask = mask_of(s);
  } else if (i == FM_LFO_SHAPE) {
    const UDSP_LFO_SHAPE sh =
        (int)x < UDSP_LFO_SHAPES ? (UDSP_LFO_SHAPE)(int)x : UDSP_LFO_SINE;
    s->free_lfo.shape = sh;
    for (int v = 0; v < FM_VOICES; v++) {
      s->v[v].lfo.shape = sh;
    }
  } else if (i >= FM_FENV && i < FM_PENV + FM_E_COUNT) {
    s->env_dirty = 1;
  } else if (i == FM_TIME) {
    s->env_dirty = 1;
  } else if (i == FM_MODE && (int)x != was) {
    all_off(s);
  } else if (i >= FM_OP1 && i < FM_PARTIALS1) {
    const int k = (int)(i - FM_OP1) / FM_P_COUNT;
    const int p = (int)(i - FM_OP1) % FM_P_COUNT;
    if (p == FM_P_WAVE) {
      set_wave(s, k);
    } else if (p >= FM_P_ATTACK && p <= FM_P_LOOP_TIME) {
      s->env_dirty = 1;
    }
  }
  if (!s->live && s->env_dirty) {
    for (int v = 0; v < FM_VOICES; v++) {
      voice_shapes(s, &s->v[v]);
    }
    s->env_dirty = 0;
  }
}

/* --- rendering --------------------------------------------------------- */

static void noise(uint32_t *rng, const float *amp, float *out, uint32_t n) {
  uint32_t x = *rng;
  for (uint32_t i = 0; i < n; i++) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    out[i] = (float)(int32_t)x * (1.0f / 2147483648.0f) * amp[i];
  }
  *rng = x;
}

/* one side of voice v, k frames: the operators from D down, each moved by
 * the ones modulating it, the heard ones summed into out */
static void voice_side(FM *s, FM_VOICE *v, int side, uint32_t live,
                       const uint32_t mods[FM_OPS], uint32_t heard, float *out,
                       uint32_t k) {
  for (int o = FM_OPS - 1; o >= 0; o--) {
    UDSP_FMOP *op = &v->op[side][o];
    if (!(live & (1u << o))) { /* silent: its phase goes on */
      op->phase += op->inc * k;
      continue;
    }
    const float *pm = NULL;
    if (mods[o] & live) {
      memset(s->pm, 0, k * sizeof(float));
      for (int m = o + 1; m < FM_OPS; m++) {
        if (mods[o] & live & (1u << m)) {
          for (uint32_t i = 0; i < k; i++) {
            s->pm[i] += s->out[m][i] * FM_TURNS;
          }
        }
      }
      pm = s->pm;
    }
    if (wave_of(s, o) == FM_WAVE_NOISE) {
      noise(&v->rng[side][o], s->amp[o], s->out[o], k);
    } else {
      udsp_fmop_render(op, pm, s->amp[o], s->out[o], k);
    }
    if (heard & (1u << o)) {
      for (uint32_t i = 0; i < k; i++) {
        out[i] += s->out[o][i];
      }
    }
  }
}

/* k frames of voice v, from frame pos of the period, added to the sides */
static void voice_render(FM *s, FM_VOICE *v, uint32_t pos, uint32_t k) {
  uint32_t mods[FM_OPS];
  const uint32_t heard = daw_fm_algorithm((int)s->p[FM_ALGORITHM], mods);
  uint32_t live = 0;
  for (int o = 0; o < FM_OPS; o++) {
    udsp_openv_render(&v->env[o], s->amp[o], k);
    if (ramp_live(&v->gain[o])) {
      live |= 1u << o;
      for (uint32_t i = 0; i < k; i++) {
        s->amp[o][i] *= ramp_at(&v->gain[o], pos + i);
      }
    }
  }
  udsp_openv_render(&v->fenv, s->scratch, k); /* read at the periods */
  udsp_openv_render(&v->penv, s->scratch, k);
  const int sides = s->p[FM_SPREAD] > 0.0f ? 2 : 1;
  for (int side = 0; side < sides; side++) {
    if (s->p[FM_FILTER_ON] >= 0.5f) {
      memset(s->voice, 0, k * sizeof(float));
      voice_side(s, v, side, live, mods, heard, s->voice, k);
      udsp_zdf_mono(&v->filter[side], s->voice, k);
      for (uint32_t i = 0; i < k; i++) {
        s->side[side][i] += s->voice[i];
      }
    } else { /* straight in: the bits d8b's were */
      voice_side(s, v, side, live, mods, heard, s->side[side], k);
    }
  }
  v->since += k;
}

static void fm_render(void *st, float *io, uint32_t frames) {
  FM *s = st;
  for (uint32_t at = 0; at < frames;) {
    if (s->pos == FM_CR) {
      control(s);
    }
    const uint32_t left = FM_CR - s->pos;
    const uint32_t k = frames - at < left ? frames - at : left;
    memset(s->side[0], 0, k * sizeof(float));
    memset(s->side[1], 0, k * sizeof(float));
    for (int i = 0; i < FM_VOICES; i++) {
      if (s->v[i].note >= 0) {
        voice_render(s, &s->v[i], s->pos, k);
      }
    }
    const float *r = s->p[FM_SPREAD] > 0.0f ? s->side[1] : s->side[0];
    for (uint32_t i = 0; i < k; i++) {
      const float g = ramp_at(&s->volume, s->pos + i);
      io[2 * (at + i)] = s->side[0][i] * g;
      io[2 * (at + i) + 1] = r[i] * g;
    }
    s->pos += k;
    s->in_block += k;
    at += k;
  }
}

static const DAW_SPLIT SPLIT = {fm_set, fm_note, fm_render};

static void fm_process(void *st, const DAW_PROCESS *p) {
  FM *s = st;
  s->live = 1;
  s->tr = p->transport;
  s->in_block = 0;
  /* a synced LFO starts on the grid where the transport starts or jumps
   * (in between it runs on: the same bits at any block size) */
  const int playing = s->tr && s->tr->playing;
  if (s->p[FM_LFO_SYNC] >= 0.5f && playing &&
      (!s->was_playing || s->tr->frame != s->next_frame)) {
    const double cycles = s->tr->beat / daw_fm_div_beats[(int)s->p[FM_LFO_DIV]];
    s->free_lfo.phase =
        (uint32_t)((cycles - (double)(int64_t)cycles) * 4294967296.0);
  }
  s->was_playing = playing;
  s->next_frame = s->tr ? s->tr->frame + p->frames : 0;
  daw_process_split(st, p, &SPLIT);
}

/* the longest release, from full scale: the longest a note sounds on */
static uint32_t fm_tail(const void *st) {
  const FM *s = st;
  const double t = udsp_exp2(s->p[FM_TIME] / 100.0 * LOG2_10);
  float ms = 0.0f;
  for (int k = 0; k < FM_OPS; k++) {
    const float r = s->p[daw_fm_param(k, FM_P_RELEASE)];
    ms = r > ms ? r : ms;
  }
  return (uint32_t)(ms * t * s->rate / 1000.0) + 1;
}

static int fm_midi_param(const DAW_DEVICE_TYPE *t, uint32_t controller) {
  (void)t;
  switch (controller) {
  case 1:
    return FM_WHEEL;
  case DAW_CTL_PRESSURE:
    return FM_PRESSURE;
  case DAW_CTL_BEND:
    return FM_BEND;
  default:
    return -1;
  }
}

uint32_t daw_fm_voices(const void *st, int *notes) {
  const FM *s = st;
  uint32_t n = 0;
  for (int i = 0; i < FM_VOICES; i++) {
    if (s->v[i].note >= 0) {
      if (notes) {
        notes[n] = s->v[i].note;
      }
      n++;
    }
  }
  return n;
}

static const DAW_MOD_MATRIX MATRIX = {
    .group = G_MATRIX,
    .rows = FM_MOD_ROWS,
    .row = mod_row,
    .dst_of = dst_of,
    .dst_param = dst_param,
    .travel = dst_travel,
    .bipolar = src_bipolar,
    .sources = {{G_LFO, FM_SRC_LFO, FM_LFO_SHAPE, FM_LFO_SHAPE, -1, -1},
                {G_FENV, FM_SRC_FENV, -1, FM_FENV, -1, -1},
                {G_PENV, FM_SRC_PENV, -1, FM_PENV, -1, -1}},
    .n_sources = 3,
};

/* the panel's pictures (d8d): the algorithm in Voice, each operator's
 * wave and envelope in theirs (the filter's and the pitch envelope are
 * the matrix's sources: drawn as those) */
static const DAW_PICTURE PICTURES[] = {
    {G_VOICE, DAW_PICTURE_ALGORITHM, 0},  {G_OSC + 0, DAW_PICTURE_WAVE, 0},
    {G_ENV + 0, DAW_PICTURE_ENVELOPE, 0}, {G_OSC + 1, DAW_PICTURE_WAVE, 1},
    {G_ENV + 1, DAW_PICTURE_ENVELOPE, 1}, {G_OSC + 2, DAW_PICTURE_WAVE, 2},
    {G_ENV + 2, DAW_PICTURE_ENVELOPE, 2}, {G_OSC + 3, DAW_PICTURE_WAVE, 3},
    {G_ENV + 3, DAW_PICTURE_ENVELOPE, 3},
};

/* a matrix row takes its modulation from source src */
static int src_used(const float *p, int src) {
  for (int r = 0; r < FM_MOD_ROWS; r++) {
    if ((int)p[mod_row(r)] == src) {
      return 1;
    }
  }
  return 0;
}

/* what a new instance starts folded (the user's call, session 245): the
 * sections its sound leaves unused -- a silent operator and its
 * envelope, the filter while off, the envelopes and the LFO nothing
 * takes */
static uint32_t fm_folded(const float *p) {
  uint32_t f = 0;
  for (int k = 0; k < FM_OPS; k++) {
    if (p[daw_fm_param(k, FM_P_LEVEL)] <=
        daw_fm_params[daw_fm_param(k, FM_P_LEVEL)].min) {
      f |= 1u << (G_OSC + k) | 1u << (G_ENV + k);
    }
  }
  if (p[FM_FILTER_ON] < 0.5f) {
    f |= 1u << G_FILTER;
    f |= src_used(p, FM_SRC_FENV) ? 0 : 1u << G_FENV;
  }
  if (p[FM_PENV_AMOUNT] == 0.0f && !src_used(p, FM_SRC_PENV)) {
    f |= 1u << G_PENV;
  }
  if (!src_used(p, FM_SRC_LFO)) {
    f |= 1u << G_LFO;
  }
  return f;
}

const DAW_DEVICE_TYPE daw_fm_type = {
    .id = "daw.fm",
    .name = "FM",
    .role = DAW_ROLE_INSTRUMENT,
    .n_params = FM_PARAMS,
    .params = daw_fm_params,
    .size = fm_size,
    .init = fm_init,
    .set_param = fm_set,
    .process = fm_process,
    .tail = fm_tail,
    .groups = daw_fm_groups,
    .n_groups = G_COUNT,
    .midi_param = fm_midi_param,
    .matrix = &MATRIX,
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
    .folded = fm_folded,
};
