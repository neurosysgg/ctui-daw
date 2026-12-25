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
#include "voice_expr.h"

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

uint32_t daw_fm_algorithm(int algorithm, uint32_t mods[FM_OPS]) {
  algorithm = algorithm < 0                ? 0
              : algorithm >= FM_ALGORITHMS ? FM_ALGORITHMS - 1
                                           : algorithm;
  for (int k = 0; k < FM_OPS; k++) {
    mods[k] = ALGO[algorithm].mods[k];
  }

  return ALGO[algorithm].out;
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
    float value;

    switch (wave) {
    case FM_WAVE_SINE4: /* 16 steps */
      value = (float)(int)((s + 1.0f) * 7.5f + 0.5f) / 7.5f - 1.0f;
      break;
    case FM_WAVE_SINE8: /* 256 */
      value = (float)(int)((s + 1.0f) * 127.5f + 0.5f) / 127.5f - 1.0f;
      break;
    case FM_WAVE_SAW_D:
      value = 2.0f * t - 1.0f;
      break;
    default: /* the square */
      value = t < 0.5f ? 1.0f : -1.0f;
      break;
    }

    for (int count = 0; count < UDSP_WTAB_LEVELS; count++) {
      w->t[count][i] = value;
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

static void ramp_next(RAMP *ramp) { daw_cr_next(ramp, FM_CR); }

static void ramp_to(RAMP *ramp, float target, uint32_t pos) {
  daw_cr_to(ramp, target, pos, FM_CR);
}

static void ramp_set(RAMP *ramp, float value, uint32_t pos) {
  daw_cr_set(ramp, value, pos);
}

static float ramp_at(const RAMP *ramp, uint32_t j) {
  return daw_cr_at(ramp, j);
}

static int ramp_live(const RAMP *ramp) {
  return ramp->base != 0.0f || ramp->step != 0.0f;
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
  DAW_VOICE_EXPR ex; /* its note's expressions (m7) */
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

static float val(const FM *fm, uint32_t i) { return fm->sm[i].value; }

static float op_val(const FM *fm, int idx, int param) {
  return val(fm, daw_fm_param(idx, param));
}

static float clampf(float x, float lo, float hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}

/* dB to a gain, without libm */
static float db_gain(float db) {
  return (float)udsp_exp2(db * (LOG2_10 / 20.0));
}

static float db_gain_memo(DAW_MEMO *memo, float db) {
  if (!daw_memo_hit(memo, db)) {
    memo->y = db_gain(db);
  }

  return (float)memo->y;
}

static int wave_of(const FM *fm, int idx) {
  return (int)fm->p[daw_fm_param(idx, FM_P_WAVE)];
}

static void set_wave(FM *fm, int idx) {
  const int w = wave_of(fm, idx);
  fm->wave[idx] = w == FM_WAVE_SINE || w == FM_WAVE_NOISE ? NULL
                  : w == FM_WAVE_USER                     ? &fm->user[idx]
                                                          : &g_tables[w];

  for (int i = 0; i < FM_VOICES; i++) {
    fm->v[i].op[0][idx].wave = fm->v[i].op[1][idx].wave = fm->wave[idx];
  }
}

static void build_user(FM *fm, int idx) {
  udsp_wtab_build(&fm->user[idx], &fm->p[daw_fm_partial(idx, 1)], FM_PARTIALS);
}

/* operator `idx`'s envelope as its knobs and the time say */
static void shape_of(const FM *fm, int idx, UDSP_OPENV_SHAPE *openv_shape) {
  const float t = (float)udsp_exp2(fm->p[FM_TIME] / 100.0 * LOG2_10);
  const float *params = &fm->p[daw_fm_param(idx, 0)];
  const int loop = (int)params[FM_P_LOOP];

  *openv_shape =
      (UDSP_OPENV_SHAPE){params[FM_P_INITIAL] / 100.0f,
                         params[FM_P_PEAK] / 100.0f,
                         params[FM_P_SUSTAIN] / 100.0f,
                         0.0f,
                         params[FM_P_ATTACK] * t,
                         params[FM_P_DECAY] * t,
                         params[FM_P_RELEASE] * t,
                         params[FM_P_LOOP_TIME] * t,
                         params[FM_P_A_SLOPE],
                         params[FM_P_D_SLOPE],
                         params[FM_P_R_SLOPE],
                         loop == FM_LOOP_LOOP      ? UDSP_OPENV_LOOP
                         : loop == FM_LOOP_TRIGGER ? UDSP_OPENV_TRIGGER
                                                   : UDSP_OPENV_HOLD};
}

/* the filter's or the pitch envelope's (from its first, FM_FENV or
 * FM_PENV) */
static void env_shape_of(const FM *fm, uint32_t env,
                         UDSP_OPENV_SHAPE *openv_shape) {
  const float t = (float)udsp_exp2(fm->p[FM_TIME] / 100.0 * LOG2_10);
  const float *params = &fm->p[env];
  const int loop = (int)params[FM_E_LOOP];

  *openv_shape =
      (UDSP_OPENV_SHAPE){params[FM_E_INITIAL] / 100.0f,
                         params[FM_E_PEAK] / 100.0f,
                         params[FM_E_SUSTAIN] / 100.0f,
                         params[FM_E_END] / 100.0f,
                         params[FM_E_ATTACK] * t,
                         params[FM_E_DECAY] * t,
                         params[FM_E_RELEASE] * t,
                         params[FM_E_LOOP_TIME] * t,
                         params[FM_E_A_SLOPE],
                         params[FM_E_D_SLOPE],
                         params[FM_E_R_SLOPE],
                         loop == FM_LOOP_LOOP      ? UDSP_OPENV_LOOP
                         : loop == FM_LOOP_TRIGGER ? UDSP_OPENV_TRIGGER
                                                   : UDSP_OPENV_HOLD};
}

static void voice_shapes(FM *fm, FM_VOICE *voice) {
  UDSP_OPENV_SHAPE openv_shape;
  for (int k = 0; k < FM_OPS; k++) {
    shape_of(fm, k, &openv_shape);
    udsp_openv_set(&voice->env[k], &openv_shape);
  }

  env_shape_of(fm, FM_FENV, &openv_shape);
  udsp_openv_set(&voice->fenv, &openv_shape);
  env_shape_of(fm, FM_PENV, &openv_shape);
  udsp_openv_set(&voice->penv, &openv_shape);
}

#define BIT(d) ((uint64_t)1 << (d))
#define AMT_BITS (((BIT(FM_MOD_ROWS) - 1)) << FM_DST_AMT1)

/* which destinations the rows with a source move */
static uint64_t mask_of(const FM *fm) {
  uint64_t count = 0;
  for (int r = 0; r < FM_MOD_ROWS; r++) {
    const uint32_t base = daw_fm_mod_row(r);
    const int d = (int)fm->p[base + 1];

    if ((int)fm->p[base] != FM_SRC_OFF && d >= 0 && d < FM_DSTS) {
      count |= BIT(d);
    }
  }

  return count;
}

/* the LFO's increment: its rate, or its division at the tempo */
static uint32_t lfo_inc(const FM *fm) {
  double hz = fm->p[FM_LFO_RATE];
  if (fm->p[FM_LFO_SYNC] >= 0.5f) {
    const double bpm = fm->tr && fm->tr->bpm > 0.0 ? fm->tr->bpm : 120.0;
    hz = bpm / 60.0 / daw_fm_div_beats[(int)fm->p[FM_LFO_DIV]];
  }

  return udsp_osc_inc_hz(hz, fm->rate);
}

size_t daw_fm_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(FM);
}

void daw_fm_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  build_tables();
  FM *fm = state;
  fm->rate = setup->rate;
  const uint32_t frames = fm->rate * SMOOTH_MS / 1000;

  for (uint32_t i = 0; i < FM_PARAMS; i++) {
    fm->p[i] = daw_fm_params[i].def;
    udsp_smooth_init(&fm->sm[i], daw_fm_params[i].def, frames);
  }

  for (int k = 0; k < FM_OPS; k++) {
    build_user(fm, k);
  }

  for (int i = 0; i < FM_VOICES; i++) {
    FM_VOICE *voice = &fm->v[i];
    voice->note = -1;

    for (int k = 0; k < FM_OPS; k++) {
      daw_memo_clear(&voice->inc[0][k]);
      daw_memo_clear(&voice->inc[1][k]);
      daw_memo_clear(&voice->fixed[0][k]);
      daw_memo_clear(&voice->fixed[1][k]);
      daw_memo_clear(&voice->level[k]);
      daw_memo_clear(&voice->key[k]);
    }

    daw_memo_clear(&voice->cutoff);
    voice->cutoff_was = voice->res_was = NAN;

    for (int k = 0; k < FM_OPS; k++) {
      UDSP_OPENV_SHAPE openv_shape;
      shape_of(fm, k, &openv_shape);
      udsp_openv_init(&voice->env[k], &openv_shape, fm->rate);
      voice->rng[0][k] = 0x9e3779b9u + (uint32_t)(i * 8 + k);
      voice->rng[1][k] = 0x7f4a7c15u + (uint32_t)(i * 8 + k);
    }

    UDSP_OPENV_SHAPE openv_shape;
    env_shape_of(fm, FM_FENV, &openv_shape);
    udsp_openv_init(&voice->fenv, &openv_shape, fm->rate);
    env_shape_of(fm, FM_PENV, &openv_shape);
    udsp_openv_init(&voice->penv, &openv_shape, fm->rate);
    udsp_lfo_init(&voice->lfo, UDSP_LFO_SINE, 0x1234567u + (uint32_t)i);
  }

  udsp_lfo_init(&fm->free_lfo, UDSP_LFO_SINE, 0x89abcdeu);
  fm->lfo_inc = fm->free_lfo.inc = lfo_inc(fm);

  for (int k = 0; k < FM_OPS; k++) {
    set_wave(fm, k);
  }

  fm->pos = FM_CR;
}

/* --- control: every FM_CR frames --------------------------------------- */

/* the song's beat at frame j of this process(), playing; -1 not */
static double song_beat(const FM *fm) {
  if (!fm->tr || !fm->tr->playing || fm->tr->bpm <= 0.0) {
    return -1.0;
  }

  return fm->tr->beat + (double)fm->in_block * fm->tr->bpm / 60.0 / fm->rate;
}

/* beat and sync: the attacks again where a repeat comes round in the
 * period starting now */
static void repeats(FM *fm, FM_VOICE *voice, double beat) {
  const double bpm = fm->tr && fm->tr->bpm > 0.0 ? fm->tr->bpm : 120.0;
  for (int k = 0; k < FM_OPS + 2; k++) {
    /* the operators' envelopes, then the filter's and the pitch one */
    UDSP_OPENV *openv = k < FM_OPS    ? &voice->env[k]
                        : k == FM_OPS ? &voice->fenv
                                      : &voice->penv;
    const int loop = (int)fm->p[k < FM_OPS    ? daw_fm_param(k, FM_P_LOOP)
                                : k == FM_OPS ? FM_FENV + FM_E_LOOP
                                              : FM_PENV + FM_E_LOOP];
    const int repeats = (int)fm->p[k < FM_OPS    ? daw_fm_param(k, FM_P_REPEAT)
                                   : k == FM_OPS ? FM_FENV + FM_E_REPEAT
                                                 : FM_PENV + FM_E_REPEAT];
    const double each = daw_fm_repeat_beats[repeats];

    if (loop == FM_LOOP_BEAT) {
      const double frames = each * 60.0 / bpm * fm->rate;
      if ((uint64_t)((double)voice->since / frames) >
          (uint64_t)((double)voice->since_ctl / frames)) {
        udsp_openv_restart(openv);
      }
    }

    else if (loop == FM_LOOP_SYNC && beat >= 0.0 && fm->have_beat &&
             (int64_t)(beat / each) > (int64_t)(fm->beat_ctl / each)) {
      udsp_openv_restart(openv);
    }
  }

  voice->since_ctl = voice->since;
}

/* a voice whose heard operators are done: freed at a period's start (a
 * filter rings on to it, wherever the blocks are cut) */
static void voice_done(FM *fm, FM_VOICE *voice) {
  uint32_t mods[FM_OPS];
  const uint32_t heard = daw_fm_algorithm((int)fm->p[FM_ALGORITHM], mods);

  for (int op_at = 0; op_at < FM_OPS; op_at++) {
    if ((heard & (1u << op_at)) && !udsp_openv_idle(&voice->env[op_at])) {
      return;
    }
  }

  voice->note = -1;
  voice->held = 0;
}

/* a source's value for a voice; 0 (and *on 0) for none */
static float source(const FM *fm, const FM_VOICE *voice, int src, int *on) {
  *on = 1;
  switch (src) {
  case FM_SRC_LFO:
    return voice->lfo_now;
  case FM_SRC_FENV:
    return voice->fenv.value;
  case FM_SRC_PENV:
    return voice->penv.value;
  case FM_SRC_VELOCITY:
    return voice->velocity;
  case FM_SRC_KEY:
    return clampf((float)(voice->pitch - 60.0) / 60.0f, -1.0f, 1.0f);
  case FM_SRC_WHEEL:
    return val(fm, FM_WHEEL);
  case FM_SRC_PRESSURE:
    return val(fm, FM_PRESSURE);
  default:
    *on = 0;
    return 0.0f;
  }
}

/* the matrix's sum for each destination, for a voice: the rows onto
 * other rows' amounts first (by the amounts as set), then the rest (the
 * synth's way) */
static void matrix(const FM *fm, const FM_VOICE *voice, float dst[FM_DSTS]) {
  for (int d = 0; d < FM_DSTS; d++) {
    dst[d] = 0.0f;
  }

  if (!fm->mask) {
    return;
  }

  float amt[FM_MOD_ROWS];
  for (int r = 0; r < FM_MOD_ROWS; r++) {
    amt[r] = val(fm, daw_fm_mod_row(r) + 2);
  }

  if (fm->mask & AMT_BITS) {
    for (int r = 0; r < FM_MOD_ROWS; r++) {
      const uint32_t base = daw_fm_mod_row(r);
      const int d = (int)fm->p[base + 1];
      int on;
      const float x = source(fm, voice, (int)fm->p[base], &on);

      if (on && d >= FM_DST_AMT1) {
        dst[d] += val(fm, base + 2) * x;
      }
    }

    for (int k = 0; k < FM_MOD_ROWS; k++) {
      if (fm->mask & BIT(FM_DST_AMT1 + k)) {
        amt[k] = clampf(amt[k] + 2.0f * dst[FM_DST_AMT1 + k], -1.0f, 1.0f);
      }
    }
  }

  for (int r = 0; r < FM_MOD_ROWS; r++) {
    const uint32_t base = daw_fm_mod_row(r);
    const int d = (int)fm->p[base + 1];
    int on;
    const float x = source(fm, voice, (int)fm->p[base], &on);

    if (on && d < FM_DST_AMT1) {
      dst[d] += amt[r] * x;
    }
  }
}

/* knob i's `value` moved x of its travel, kept in its range */
static float mod_lin(uint32_t i, float value, float x) {
  return clampf(value + x * (daw_fm_params[i].max - daw_fm_params[i].min),
                daw_fm_params[i].min, daw_fm_params[i].max);
}

/* a voice's pitches and levels for the rest of the period, from frame
 * pos of it: at the period's start, or as a note starts */
static void voice_control(FM *fm, FM_VOICE *voice, uint32_t pos) {
  double pitch = voice->pitch;
  if (voice->glide_left) {
    pitch += (voice->glide_from - voice->pitch) *
             ((double)voice->glide_left / voice->glide_len);
    const uint32_t part = FM_CR - pos;

    voice->glide_left = voice->glide_left > part ? voice->glide_left - part : 0;
  }

  voice->cur = pitch;
  float dst[FM_DSTS];
  matrix(fm, voice, dst);
  const uint64_t mask = fm->mask;

  pitch += fm->p[FM_TRANSPOSE] +
           (double)val(fm, FM_BEND) * fm->p[FM_BEND_RANGE] +
           daw_vex(&voice->ex, DAW_EXPR_PITCH);
  if (mask & BIT(FM_DST_PITCH)) {
    pitch += 24.0 * dst[FM_DST_PITCH];
  }

  /* the pitch envelope, on the operators it moves */
  const float pamt =
      mask & BIT(FM_DST_PENV)
          ? mod_lin(FM_PENV_AMOUNT, val(fm, FM_PENV_AMOUNT), dst[FM_DST_PENV])
          : val(fm, FM_PENV_AMOUNT);
  const double pe = (double)pamt * voice->penv.value;
  const double spread = fm->p[FM_SPREAD] / 100.0 * SPREAD_CENTS / 100.0;
  uint32_t mods[FM_OPS];
  const uint32_t heard = daw_fm_algorithm((int)fm->p[FM_ALGORITHM], mods);
  const float vol =
      mask & BIT(FM_DST_VOLUME)
          ? db_gain(mod_lin(FM_VOLUME, val(fm, FM_VOLUME), dst[FM_DST_VOLUME]) -
                    val(fm, FM_VOLUME))
          : 1.0f;

  for (int k = 0; k < FM_OPS; k++) {
    const float *params = &fm->p[daw_fm_param(k, 0)];
    const double opitch =
        pe != 0.0 && fm->p[FM_PENV_A + k] >= 0.5f ? pitch + pe : pitch;
    const float feedback =
        mask & BIT(FM_DST_FEEDBACK_A + k)
            ? mod_lin(daw_fm_param(k, FM_P_FEEDBACK),
                      op_val(fm, k, FM_P_FEEDBACK), dst[FM_DST_FEEDBACK_A + k])
            : op_val(fm, k, FM_P_FEEDBACK);

    for (int side = 0; side < 2; side++) {
      const double det = spread == 0.0 ? 0.0 : side ? spread : -spread;
      double inc;

      if (params[FM_P_FIXED] >= 0.5f) {
        DAW_MEMO *fixed = &voice->fixed[side][k];
        const double x = (det + (opitch - pitch)) / 12.0;

        if (!daw_memo_hit(fixed, x)) {
          fixed->y = udsp_exp2(x);
        }

        inc = (double)udsp_osc_inc_hz(params[FM_P_FREQ], fm->rate) * fixed->y;
      }

      else {
        const int c = (int)params[FM_P_COARSE];
        const double ratio = (c ? c : 0.5) * (1.0 + params[FM_P_FINE] / 1000.0);
        DAW_MEMO *mi = &voice->inc[side][k];

        if (!daw_memo_hit(mi, opitch + det)) {
          mi->y = (double)udsp_note_inc(opitch + det, fm->rate);
        }

        inc = mi->y * ratio;
      }

      UDSP_FMOP *fmop = &voice->op[side][k];
      fmop->inc = inc < 4294967295.0 ? (uint32_t)inc : 0xffffffffu;
      fmop->feedback = feedback / 100.0f * FB_TURNS;
    }

    const float level =
        mask & BIT(FM_DST_LEVEL_A + k)
            ? mod_lin(daw_fm_param(k, FM_P_LEVEL), op_val(fm, k, FM_P_LEVEL),
                      dst[FM_DST_LEVEL_A + k])
            : op_val(fm, k, FM_P_LEVEL);
    float gain =
        level <= LEVEL_OFF ? 0.0f : db_gain_memo(&voice->level[k], level);

    gain *= clampf(1.0f + params[FM_P_VEL] / 100.0f * (voice->velocity - 1.0f),
                   0.0f, 2.0f);
    if (params[FM_P_KEY] != 0.0f) {
      /* 6 dB an octave at 100 % */
      gain *=
          db_gain_memo(&voice->key[k], params[FM_P_KEY] / 100.0f *
                                           (float)(voice->cur - 60.0) * 0.5f);
    }

    if (heard & (1u << k)) {
      gain *= vol * daw_vex_gain(&voice->ex); /* the carriers': the matrix's
                                        * volume, the note's pressure */
    }

    ramp_to(&voice->gain[k], gain, pos);
  }

  if (fm->p[FM_FILTER_ON] >= 0.5f) {
    /* its envelope, key, velocity and the matrix in semitones */
    const float famt = mask & BIT(FM_DST_FILTER_ENV)
                           ? mod_lin(FM_FILTER_ENV, val(fm, FM_FILTER_ENV),
                                     dst[FM_DST_FILTER_ENV])
                           : val(fm, FM_FILTER_ENV);
    const double semis = (double)famt * voice->fenv.value +
                         val(fm, FM_FILTER_KEY) * (voice->cur - 60.0) +
                         fm->p[FM_FILTER_VEL] * voice->velocity +
                         60.0 * dst[FM_DST_CUTOFF] + daw_vex_cutoff(&voice->ex);

    if (!daw_memo_hit(&voice->cutoff, semis / 12.0)) {
      voice->cutoff.y = udsp_exp2(semis / 12.0);
    }

    const float cutoff = (float)(val(fm, FM_CUTOFF) * voice->cutoff.y);
    const float res = clampf(val(fm, FM_RES) + dst[FM_DST_RES], 0.0f, 1.0f);
    const int mode = (int)fm->p[FM_FILTER_MODE];

    if (cutoff != voice->cutoff_was || res != voice->res_was ||
        mode != voice->mode_was) {
      for (int side = 0; side < 2; side++) {
        udsp_zdf_set(&voice->filter[side], cutoff, res, (UDSP_ZDF_MODE)mode,
                     fm->rate);
      }

      voice->cutoff_was = cutoff;
      voice->res_was = res;
      voice->mode_was = mode;
    }
  }

  /* the voice's LFO: the free one's rate, moved by the matrix */
  double inc = fm->lfo_inc;
  if (mask & BIT(FM_DST_LFO_RATE)) {
    inc *= udsp_exp2(dst[FM_DST_LFO_RATE] * OCT_RATE);
    const double lo = udsp_osc_inc_hz(daw_fm_params[FM_LFO_RATE].min, fm->rate);
    const double hi = udsp_osc_inc_hz(daw_fm_params[FM_LFO_RATE].max, fm->rate);

    inc = inc < lo ? lo : (inc > hi ? hi : inc);
  }

  voice->lfo.inc = (uint32_t)inc;
}

/* a period's start: the values the last one ended on, then the new ones */
static void control(FM *fm) {
  if (fm->started) {
    for (uint32_t w = 0; w < N(fm->gliding); w++) {
      for (uint64_t bits = fm->gliding[w]; bits; bits &= bits - 1) {
        const uint32_t p = 64 * w + (uint32_t)__builtin_ctzll(bits);
        udsp_smooth_skip(&fm->sm[p], FM_CR);

        if (udsp_smooth_settled(&fm->sm[p])) {
          fm->gliding[w] &= ~((uint64_t)1 << (p % 64));
        }
      }
    }

    ramp_next(&fm->volume);
  }

  else {
    ramp_set(&fm->volume, db_gain(val(fm, FM_VOLUME)), 0);
    fm->started = 1;
  }

  fm->pos = 0;
  for (int k = 0; k < FM_OPS; k++) {
    if (fm->user_dirty & (1u << k)) {
      build_user(fm, k);
    }
  }

  fm->user_dirty = 0;
  if (fm->env_dirty) {
    for (int i = 0; i < FM_VOICES; i++) {
      voice_shapes(fm, &fm->v[i]);
    }

    fm->env_dirty = 0;
  }

  ramp_to(&fm->volume, db_gain(val(fm, FM_VOLUME)), 0);
  const double beat = song_beat(fm);

  udsp_lfo_advance(&fm->free_lfo, FM_CR);
  fm->lfo_inc = fm->free_lfo.inc = lfo_inc(fm);

  for (int i = 0; i < FM_VOICES; i++) {
    FM_VOICE *voice = &fm->v[i];
    if (voice->note >= 0) {
      voice_done(fm, voice);
    }

    if (voice->note >= 0) {
      for (int k = 0; k < FM_OPS; k++) {
        ramp_next(&voice->gain[k]);
      }

      repeats(fm, voice, beat);
      udsp_lfo_advance(&voice->lfo, FM_CR);
      voice->lfo_now = udsp_lfo_value(&voice->lfo);
      daw_vex_step(&voice->ex);
      voice_control(fm, voice, 0);
    }
  }

  fm->beat_ctl = beat;
  fm->have_beat = beat >= 0.0;
}

/* --- voices ------------------------------------------------------------ */

static void voice_off(FM_VOICE *voice) {
  voice->held = 0;
  for (int k = 0; k < FM_OPS; k++) {
    udsp_openv_gate(&voice->env[k], 0);
  }

  udsp_openv_gate(&voice->fenv, 0);
  udsp_openv_gate(&voice->penv, 0);
}

static void all_off(FM *fm) {
  for (int i = 0; i < FM_VOICES; i++) {
    if (fm->v[i].held) {
      voice_off(&fm->v[i]);
    }
  }

  fm->n_stack = 0;
}

/* the voice to the note, as the synth's (synth.c's voice_go): from
 * silence it starts afresh, every operator at its phase; sounding it
 * goes on from where it is but for the operators that retrigger. gate:
 * the envelopes start again (not a legato step); glide: from the note
 * before */
static void voice_go(FM *fm, FM_VOICE *voice, int note, float velocity,
                     int gate, int glide) {
  if (fm->pos == FM_CR) {
    control(fm);
  }

  const int fresh = voice->note < 0;
  for (int k = 0; k < FM_OPS; k++) {
    const float *params = &fm->p[daw_fm_param(k, 0)];
    if (fresh || (gate && params[FM_P_RETRIG] >= 0.5f)) {
      const uint32_t ph =
          (uint32_t)(uint64_t)(params[FM_P_PHASE] / 360.0 * 4294967296.0);
      for (int side = 0; side < 2; side++) {
        voice->op[side][k].phase = ph;
        if (fresh) {
          voice->op[side][k].y1 = voice->op[side][k].y2 = 0.0f;
        }
      }
    }

    if (fresh) {
      ramp_set(&voice->gain[k], 0.0f, fm->pos);
    }
  }

  if (fresh) {
    udsp_zdf_reset(&voice->filter[0]);
    udsp_zdf_reset(&voice->filter[1]);
  }

  if (gate) {
    /* the LFO from its start, or joining the free one */
    udsp_lfo_reset(&voice->lfo,
                   fm->p[FM_LFO_RETRIG] >= 0.5f ? 0 : fm->free_lfo.phase);
    voice->lfo_now = udsp_lfo_value(&voice->lfo);
  }

  const uint32_t frames =
      (uint32_t)(fm->p[FM_GLIDE] * (float)fm->rate / 1000.0f);
  if (glide && frames && fm->have_last) {
    voice->glide_from = fresh ? fm->last_pitch : voice->cur;
    voice->glide_left = voice->glide_len = frames;
  }

  else {
    voice->glide_left = 0;
  }

  voice->note = note;
  voice->pitch = note;
  voice->held = 1;
  voice->age = ++fm->clock;

  if (gate) {
    voice->velocity = velocity;
    voice->since = voice->since_ctl = 0;

    for (int k = 0; k < FM_OPS; k++) {
      udsp_openv_gate(&voice->env[k], 1);
    }

    udsp_openv_gate(&voice->fenv, 1);
    udsp_openv_gate(&voice->penv, 1);
  }

  fm->last_pitch = note;
  fm->have_last = 1;
  voice_control(fm, voice, fm->pos);
}

/* a voice for a new note: the one already on that key, a free one, the
 * quietest released one, else the oldest held (the synth's rules) */
static FM_VOICE *voice_for(FM *fm, int note) {
  const int count = (int)fm->p[FM_VOICES_N];
  FM_VOICE *free_v = NULL;
  FM_VOICE *released = NULL;
  FM_VOICE *oldest = NULL;
  float quiet = 0.0f;

  for (int i = 0; i < FM_VOICES; i++) {
    FM_VOICE *voice = &fm->v[i];
    if (voice->note == note) {
      return voice;
    }

    if (i >= count) {
      continue; /* past the count: left to finish */
    }

    if (voice->note < 0) {
      free_v = free_v ? free_v : voice;
    }

    else if (!voice->held) {
      float level = 0.0f; /* its carriers' envelopes */
      for (int k = 0; k < FM_OPS; k++) {
        level += voice->env[k].value;
      }

      if (!released || level < quiet) {
        released = voice;
        quiet = level;
      }
    }

    else if (!oldest || voice->age < oldest->age) {
      oldest = voice;
    }
  }

  return free_v ? free_v : (released ? released : oldest);
}

static void stack_remove(FM *fm, int note) {
  for (int i = 0; i < fm->n_stack; i++) {
    if (fm->stack[i] == note) {
      memmove(&fm->stack[i], &fm->stack[i + 1], (size_t)(fm->n_stack - i - 1));
      fm->n_stack--;
      return;
    }
  }
}

/* a note's expression (m7) to the voices playing it */
static void fm_ctl(void *state, const DAW_CTL_EVENT *event) {
  FM *fm = state;
  for (int i = 0; i < FM_VOICES; i++) {
    FM_VOICE *voice = &fm->v[i];
    if (voice->note >= 0 && daw_vex_take(&voice->ex, event) == 2) {
      voice_control(fm, voice, fm->pos); /* there from now */
    }
  }
}

static void fm_note(void *state, const DAW_NOTE_EVENT *event) {
  FM *fm = state;
  if (event->on == DAW_NOTE_CHOKE) {
    all_off(fm);
    return;
  }

  const int mode = (int)fm->p[FM_MODE];
  if (mode == FM_MODE_POLY) {
    if (event->on) {
      FM_VOICE *voice = voice_for(fm, event->pitch);
      daw_vex_start(&voice->ex, event->id, daw_vex_steps(fm->rate, FM_CR));
      voice_go(fm, voice, event->pitch, event->velocity, 1, 1);
    }

    else {
      for (int i = 0; i < FM_VOICES; i++) {
        if (fm->v[i].note == event->pitch && fm->v[i].held) {
          voice_off(&fm->v[i]);
        }
      }
    }

    return;
  }

  FM_VOICE *voice = &fm->v[0];
  if (event->on) {
    const int overlap = fm->n_stack > 0;
    stack_remove(fm, event->pitch);
    fm->stack[fm->n_stack++] = event->pitch;
    const int legato = mode == FM_MODE_LEGATO && overlap;

    daw_vex_start(&voice->ex, event->id, daw_vex_steps(fm->rate, FM_CR));
    voice_go(fm, voice, event->pitch, event->velocity, !legato,
             mode == FM_MODE_MONO || legato);
  }

  else {
    const int top = fm->n_stack ? fm->stack[fm->n_stack - 1] : -1;
    stack_remove(fm, event->pitch);

    if (event->pitch != top || !voice->held) {
      return;
    }

    if (fm->n_stack) {
      voice_go(fm, voice, fm->stack[fm->n_stack - 1], voice->velocity,
               mode == FM_MODE_MONO, 1);
    }

    else {
      voice_off(voice);
    }
  }
}

/* --- parameters -------------------------------------------------------- */

void daw_fm_set(void *state, uint32_t i, float x) {
  FM *fm = state;
  const int was = (int)fm->p[FM_MODE];

  fm->p[i] = x;
  if (daw_fm_smoothed(i) && fm->live) {
    udsp_smooth_to(&fm->sm[i], x);
    if (!udsp_smooth_settled(&fm->sm[i])) {
      fm->gliding[i / 64] |= (uint64_t)1 << (i % 64);
    }
  }

  else {
    udsp_smooth_init(&fm->sm[i], x, fm->sm[i].frames);
  }

  if (i >= FM_PARTIALS1 && i < FM_FILTER_ON) {
    const int part = (int)(i - FM_PARTIALS1) / FM_PARTIALS;
    if (fm->live) {
      fm->user_dirty |= 1u << part; /* rebuilt at the period */
    }

    else {
      build_user(fm, part);
    }

    return;
  }

  if (i >= FM_MOD1_SRC) {
    fm->mask = mask_of(fm);
  }

  else if (i == FM_LFO_SHAPE) {
    const UDSP_LFO_SHAPE lfo_shape =
        (int)x < UDSP_LFO_SHAPES ? (UDSP_LFO_SHAPE)(int)x : UDSP_LFO_SINE;
    fm->free_lfo.shape = lfo_shape;

    for (int value = 0; value < FM_VOICES; value++) {
      fm->v[value].lfo.shape = lfo_shape;
    }
  }

  else if (i >= FM_FENV && i < FM_PENV + FM_E_COUNT) {
    fm->env_dirty = 1;
  }

  else if (i == FM_TIME) {
    fm->env_dirty = 1;
  }

  else if (i == FM_MODE && (int)x != was) {
    all_off(fm);
  }

  else if (i >= FM_OP1 && i < FM_PARTIALS1) {
    const int part = (int)(i - FM_OP1) / FM_P_COUNT;
    const int p = (int)(i - FM_OP1) % FM_P_COUNT;

    if (p == FM_P_WAVE) {
      set_wave(fm, part);
    }

    else if (p >= FM_P_ATTACK && p <= FM_P_LOOP_TIME) {
      fm->env_dirty = 1;
    }
  }

  if (!fm->live && fm->env_dirty) {
    for (int value = 0; value < FM_VOICES; value++) {
      voice_shapes(fm, &fm->v[value]);
    }

    fm->env_dirty = 0;
  }
}

/* --- rendering --------------------------------------------------------- */

static void noise(uint32_t *rng, const float *amp, float *out, uint32_t count) {
  uint32_t x = *rng;
  for (uint32_t i = 0; i < count; i++) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    out[i] = (float)(int32_t)x * (1.0f / 2147483648.0f) * amp[i];
  }

  *rng = x;
}

/* one side of `voice`, `count` frames: the operators from D down, each moved by
 * the ones modulating it, the heard ones summed into out */
static void voice_side(FM *fm, FM_VOICE *voice, int side, uint32_t live,
                       const uint32_t mods[FM_OPS], uint32_t heard, float *out,
                       uint32_t count) {
  for (int op_at = FM_OPS - 1; op_at >= 0; op_at--) {
    UDSP_FMOP *op = &voice->op[side][op_at];
    if (!(live & (1u << op_at))) {
      /* silent: its phase goes on */
      op->phase += op->inc * count;
      continue;
    }

    const float *pm = NULL;
    if (mods[op_at] & live) {
      memset(fm->pm, 0, count * sizeof(float));
      for (int other = op_at + 1; other < FM_OPS; other++) {
        if (mods[op_at] & live & (1u << other)) {
          for (uint32_t i = 0; i < count; i++) {
            fm->pm[i] += fm->out[other][i] * FM_TURNS;
          }
        }
      }

      pm = fm->pm;
    }

    if (wave_of(fm, op_at) == FM_WAVE_NOISE) {
      noise(&voice->rng[side][op_at], fm->amp[op_at], fm->out[op_at], count);
    }

    else {
      udsp_fmop_render(op, pm, fm->amp[op_at], fm->out[op_at], count);
    }

    if (heard & (1u << op_at)) {
      for (uint32_t i = 0; i < count; i++) {
        out[i] += fm->out[op_at][i];
      }
    }
  }
}

/* `count` frames of `voice`, from frame pos of the period, added to the sides
 * */
static void voice_render(FM *fm, FM_VOICE *voice, uint32_t pos,
                         uint32_t count) {
  uint32_t mods[FM_OPS];
  const uint32_t heard = daw_fm_algorithm((int)fm->p[FM_ALGORITHM], mods);
  uint32_t live = 0;

  for (int op_at = 0; op_at < FM_OPS; op_at++) {
    udsp_openv_render(&voice->env[op_at], fm->amp[op_at], count);
    if (ramp_live(&voice->gain[op_at])) {
      live |= 1u << op_at;
      for (uint32_t i = 0; i < count; i++) {
        fm->amp[op_at][i] *= ramp_at(&voice->gain[op_at], pos + i);
      }
    }
  }

  udsp_openv_render(&voice->fenv, fm->scratch, count); /* read at the periods */
  udsp_openv_render(&voice->penv, fm->scratch, count);
  const int sides = fm->p[FM_SPREAD] > 0.0f ? 2 : 1;

  for (int side = 0; side < sides; side++) {
    if (fm->p[FM_FILTER_ON] >= 0.5f) {
      memset(fm->voice, 0, count * sizeof(float));
      voice_side(fm, voice, side, live, mods, heard, fm->voice, count);
      udsp_zdf_mono(&voice->filter[side], fm->voice, count);

      for (uint32_t i = 0; i < count; i++) {
        fm->side[side][i] += fm->voice[i];
      }
    }

    else {
      /* straight in: the bits d8b's were */
      voice_side(fm, voice, side, live, mods, heard, fm->side[side], count);
    }
  }

  voice->since += count;
}

static void fm_render(void *state, float *io, uint32_t frames) {
  FM *fm = state;
  for (uint32_t at = 0; at < frames;) {
    if (fm->pos == FM_CR) {
      control(fm);
    }

    const uint32_t left = FM_CR - fm->pos;
    const uint32_t part = frames - at < left ? frames - at : left;

    memset(fm->side[0], 0, part * sizeof(float));
    memset(fm->side[1], 0, part * sizeof(float));

    for (int i = 0; i < FM_VOICES; i++) {
      if (fm->v[i].note >= 0) {
        voice_render(fm, &fm->v[i], fm->pos, part);
      }
    }

    const float *r = fm->p[FM_SPREAD] > 0.0f ? fm->side[1] : fm->side[0];
    for (uint32_t i = 0; i < part; i++) {
      const float gain = ramp_at(&fm->volume, fm->pos + i);
      io[2 * (at + i)] = fm->side[0][i] * gain;
      io[2 * (at + i) + 1] = r[i] * gain;
    }

    fm->pos += part;
    fm->in_block += part;
    at += part;
  }
}

static const DAW_SPLIT SPLIT = {daw_fm_set, fm_note, fm_render, fm_ctl};

void daw_fm_process(void *state, const DAW_PROCESS *proc) {
  FM *fm = state;
  fm->live = 1;
  fm->tr = proc->transport;
  fm->in_block = 0;
  /* a synced LFO starts on the grid where the transport starts or jumps
   * (in between it runs on: the same bits at any block size) */
  const int playing = fm->tr && fm->tr->playing;

  if (fm->p[FM_LFO_SYNC] >= 0.5f && playing &&
      (!fm->was_playing || fm->tr->frame != fm->next_frame)) {
    const double cycles =
        fm->tr->beat / daw_fm_div_beats[(int)fm->p[FM_LFO_DIV]];
    fm->free_lfo.phase =
        (uint32_t)((cycles - (double)(int64_t)cycles) * 4294967296.0);
  }

  fm->was_playing = playing;
  fm->next_frame = fm->tr ? fm->tr->frame + proc->frames : 0;
  daw_process_split(state, proc, &SPLIT);
}

/* the longest release, from full scale: the longest a note sounds on */
uint32_t daw_fm_tail(const void *state) {
  const FM *fm = state;
  const double t = udsp_exp2(fm->p[FM_TIME] / 100.0 * LOG2_10);
  float ms = 0.0f;

  for (int k = 0; k < FM_OPS; k++) {
    const float r = fm->p[daw_fm_param(k, FM_P_RELEASE)];
    ms = r > ms ? r : ms;
  }

  return (uint32_t)(ms * t * fm->rate / 1000.0) + 1;
}

uint32_t daw_fm_voices(const void *state, int *notes) {
  const FM *fm = state;
  uint32_t count = 0;

  for (int i = 0; i < FM_VOICES; i++) {
    if (fm->v[i].note >= 0) {
      if (notes) {
        notes[count] = fm->v[i].note;
      }

      count++;
    }
  }

  return count;
}
