#include "synth_internal.h"

#include <string.h>

#include "fx/dyn.h"
#include "fx/zdf.h"
#include "synth/adsr.h"
#include "synth/lfo.h"
#include "synth/osc.h"
#include "synth/pitch.h"
#include "synth/smooth.h"
#include "voice_expr.h"

#include "cr.h"

/* how far along (0..1) a segment's value is at u (0..1) for curve c:
 * daw_env_shape's power bend, through c-µdsp's log2 / exp2 */
static float bend(float u, float c) {
  if (c == 0.0f || u <= 0.0f || u >= 1.0f) {
    return u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
  }

  const float factor = 1.0f + 3.0f * (c < 0.0f ? -c : c);
  return c > 0.0f ? udsp_exp2f(factor * udsp_log2f(u))
                  : 1.0f - udsp_exp2f(factor * udsp_log2f(1.0f - u));
}

float daw_synth_points_at(const float *params, uint32_t points, double t) {
  int n_points = (int)params[points];
  n_points = n_points > SYN_LFO_POINTS ? SYN_LFO_POINTS : n_points;

  if (n_points <= 0) {
    return 0.0f;
  }

  const float *p = params + points + 1; /* x, y, curve each */
  /* the last point at or before t; before the first, the last a cycle
   * back -- the segment from it to the next (past the last: the first a
   * cycle on) */
  int i = -1;

  for (int k = 0; k < n_points && p[3 * k] <= t; k++) {
    i = k;
  }

  const int a = i < 0 ? n_points - 1 : i;
  const int b = i + 1 < n_points ? i + 1 : 0;
  const double x0 = i < 0 ? p[3 * a] - 1.0 : p[3 * a];
  const double x1 = i + 1 < n_points ? p[3 * b] : p[0] + 1.0;
  const float y0 = p[3 * a + 1];
  const float y1 = p[3 * b + 1];

  if (x1 <= x0) {
    return y1; /* a jump */
  }

  const float u = (float)((t - x0) / (x1 - x0));
  return y0 + (y1 - y0) * bend(u, p[3 * a + 2]);
}

/* --- the state --------------------------------------------------------- */

/* a phase modulation of 1 is this many turns: 8 radians, a bright
 * bell's index */
#define FM_TURNS (8.0f / 6.2831853f)
#define SMOOTH_MS 20

typedef DAW_CR_RAMP RAMP;

static void ramp_next(RAMP *ramp) { daw_cr_next(ramp, SYNTH_CR); }

static void ramp_to(RAMP *ramp, float target, uint32_t pos) {
  daw_cr_to(ramp, target, pos, SYNTH_CR);
}

static void ramp_set(RAMP *ramp, float value, uint32_t pos) {
  daw_cr_set(ramp, value, pos);
}

static float ramp_at(const RAMP *ramp, uint32_t j) {
  return daw_cr_at(ramp, j);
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
  RAMP lv[2]; /* the matrix's offsets to the oscillators' levels */
  /* voice_control()'s exp2s: the oscillators' increments; the filter's
   * settings (NaN at first: never equal) */
  DAW_MEMO inc[2];
  float cutoff_was, res_was;
  int mode_was;
  DAW_VOICE_EXPR ex; /* its note's expressions (m7) */
} SYN_VOICE;

typedef struct {
  float lfo[2];
  float wheel, pressure;
} GLOBAL_MOD;

typedef struct {
  uint32_t rate;
  int live;
  float p[SYN_PARAMS]; /* the plain values, as set */
  /* every knob's value now: the gliding ones' moving, the rest p[] */
  UDSP_SMOOTH sm[SYN_PARAMS];
  uint64_t gliding[(SYN_PARAMS + 63) / 64]; /* sm[]'s not settled */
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
  uint32_t lfo_inc[2]; /* their rates' own increments, unmodulated */
  uint64_t mask;       /* the destinations rows with a source move */
  SYN_VOICE none;      /* no note: the LFOs' rates' sources without one */
  /* the rows with a source, in order */
  uint8_t rows[SYN_MOD_ROWS];
  int n_rows;
  RAMP level[2], volume;
  const DAW_TRANSPORT *tr; /* this process()'s */
  int64_t next_frame;      /* where the next block starts if none is skipped */
  int was_playing;
  float mono[DAW_MAX_BLOCK];
  /* each voice's period before its filter: the filters run side by side */
  float vb[SYNTH_VOICES][SYNTH_CR];
  float b2[SYNTH_CR], bm[SYNTH_CR], be[SYNTH_CR];
} SYNTH;

static float val(const SYNTH *synth, uint32_t i) { return synth->sm[i].value; }

static float clampf(float x, float lo, float hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}

/* dB to a gain, without libm */
static float db_gain(float db) {
  return (float)udsp_exp2(db * (3.321928094887362 / 20.0));
}

static void voice_envelopes(SYNTH *synth, SYN_VOICE *voice) {
  udsp_adsr_set(&voice->amp, synth->p[SYN_AMP_A], synth->p[SYN_AMP_D],
                val(synth, SYN_AMP_S), synth->p[SYN_AMP_R], synth->rate);
  udsp_adsr_set(&voice->env2, synth->p[SYN_ENV2_A], synth->p[SYN_ENV2_D],
                val(synth, SYN_ENV2_S), synth->p[SYN_ENV2_R], synth->rate);
}

/* an LFO's increment: its rate, or its division at the tempo */
static void lfo_rate(SYNTH *synth, int idx) {
  const uint32_t base = idx ? SYN_LFO2_SHAPE : SYN_LFO1_SHAPE;
  double hz = synth->p[base + 1];

  if (synth->p[base + 2] >= 0.5f) {
    double bpm = synth->tr && synth->tr->bpm > 0.0 ? synth->tr->bpm : 120.0;
    hz = bpm / 60.0 / daw_synth_div_beats[(int)synth->p[base + 3]];
  }

  synth->lfo_inc[idx] = synth->lfo[idx].inc = udsp_osc_inc_hz(hz, synth->rate);
}

#define BIT(d) ((uint64_t)1 << (d))
#define AMT_BITS ((BIT(SYN_MOD_ROWS) - 1) << SYN_DST_AMT1)
#define AMP_ENV_BITS                                                           \
  (BIT(SYN_DST_AMP_A) | BIT(SYN_DST_AMP_D) | BIT(SYN_DST_AMP_S) |              \
   BIT(SYN_DST_AMP_R))
#define ENV2_BITS                                                              \
  (BIT(SYN_DST_ENV2_A) | BIT(SYN_DST_ENV2_D) | BIT(SYN_DST_ENV2_S) |           \
   BIT(SYN_DST_ENV2_R))
#define RATE_BITS (BIT(SYN_DST_LFO1_RATE) | BIT(SYN_DST_LFO2_RATE))

/* a row's source is one (source() gives it) */
static int source_on(int src) {
  return src >= SYN_SRC_LFO1 && src <= SYN_SRC_TIMBRE;
}

/* which destinations the rows with a source move; the rows with one */
static uint64_t mask_of(SYNTH *synth) {
  uint64_t count = 0;
  synth->n_rows = 0;

  for (int r = 0; r < SYN_MOD_ROWS; r++) {
    const uint32_t b = daw_synth_mod_src(r);
    const int d = (int)synth->p[b + 1];

    if ((int)synth->p[b] != SYN_SRC_OFF && d >= 0 && d < SYN_DSTS) {
      count |= BIT(d);
    }

    if (source_on((int)synth->p[b])) {
      synth->rows[synth->n_rows++] = (uint8_t)r;
    }
  }

  return count;
}

/* knob i's `value` moved x of its travel (linear knobs), or x times its
 * travel in octaves (geometric ones), kept in its range */
static float mod_lin(uint32_t i, float value, float x) {
  return clampf(value + x * (daw_synth_params[i].max - daw_synth_params[i].min),
                daw_synth_params[i].min, daw_synth_params[i].max);
}

static float mod_geo(uint32_t i, float value, float x, double octave) {
  return clampf((float)(value * udsp_exp2(x * octave)), daw_synth_params[i].min,
                daw_synth_params[i].max);
}

static size_t synth_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(SYNTH);
}

static void synth_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  SYNTH *synth = state;
  synth->rate = setup->rate;
  const uint32_t frames = synth->rate * SMOOTH_MS / 1000;

  for (uint32_t i = 0; i < SYN_PARAMS; i++) {
    synth->p[i] = daw_synth_params[i].def;
    udsp_smooth_init(&synth->sm[i], daw_synth_params[i].def, frames);
  }

  for (int i = 0; i < SYNTH_VOICES; i++) {
    SYN_VOICE *voice = &synth->v[i];
    voice->note = -1;
    udsp_osc_init(&voice->o1, UDSP_OSC_SAW, 0x9e3779b9u + (uint32_t)i);
    udsp_osc_init(&voice->o2, UDSP_OSC_SQUARE, 0x7f4a7c15u + (uint32_t)i);
    udsp_osc_init(&voice->mod, UDSP_OSC_SINE, 1);
    udsp_zdf_reset(&voice->filter);
    voice_envelopes(synth, voice);
    daw_memo_clear(&voice->inc[0]);
    daw_memo_clear(&voice->inc[1]);
    voice->cutoff_was = voice->res_was = NAN;
  }

  udsp_lfo_init(&synth->lfo[0], UDSP_LFO_SINE, 0x1234567u);
  udsp_lfo_init(&synth->lfo[1], UDSP_LFO_TRIANGLE, 0x89abcdeu);
  lfo_rate(synth, 0);
  lfo_rate(synth, 1);
  synth->none.note = -1;
  synth->none.pitch = 60.0;
  synth->mask = mask_of(synth);
  synth->pos = SYNTH_CR;
}

/* --- control: every SYNTH_CR frames ------------------------------------ */

/* a source's value for a voice; 0 (and *on 0) for none */
static float source(const SYNTH *synth, const SYN_VOICE *voice, float env2,
                    int src, int *on) {
  *on = 1;
  switch (src) {
  case SYN_SRC_LFO1:
    return synth->g.lfo[0];
  case SYN_SRC_LFO2:
    return synth->g.lfo[1];
  case SYN_SRC_ENV2:
    return env2;
  case SYN_SRC_VELOCITY:
    return voice->velocity;
  case SYN_SRC_KEY:
    return clampf((float)(voice->pitch - 60.0) / 60.0f, -1.0f, 1.0f);
  case SYN_SRC_WHEEL:
    return synth->g.wheel;
  case SYN_SRC_PRESSURE:
    return synth->g.pressure;
  case SYN_SRC_NOTE_PRESSURE:
    return daw_vex(&voice->ex, DAW_EXPR_PRESSURE);
  case SYN_SRC_TIMBRE:
    return daw_vex(&voice->ex, DAW_EXPR_TIMBRE);
  default:
    *on = 0;
    return 0.0f;
  }
}

/* the matrix's sum for each target, for a voice: the rows onto other
 * rows' amounts first (by the amounts as set), then the rest in order */
static void matrix(const SYNTH *synth, const SYN_VOICE *voice, float env2,
                   float dst[SYN_DSTS]) {
  for (int d = 0; d < SYN_DSTS; d++) {
    dst[d] = 0.0f;
  }

  dst[SYN_DST_AMP] = 1.0f;
  float amt[SYN_MOD_ROWS];

  for (int j = 0; j < synth->n_rows; j++) {
    const int row = synth->rows[j];
    amt[row] = val(synth, daw_synth_mod_src(row) + 2);
  }

  if (synth->mask & AMT_BITS) {
    for (int j = 0; j < synth->n_rows; j++) {
      const uint32_t base = daw_synth_mod_src(synth->rows[j]);
      const int d = (int)synth->p[base + 1];
      int on;
      const float x = source(synth, voice, env2, (int)synth->p[base], &on);

      if (on && d >= SYN_DST_AMT1) {
        dst[d] += val(synth, base + 2) * x;
      }
    }

    for (int j = 0; j < synth->n_rows; j++) {
      const int row = synth->rows[j];
      if (synth->mask & BIT(SYN_DST_AMT1 + row)) {
        amt[row] =
            clampf(amt[row] + 2.0f * dst[SYN_DST_AMT1 + row], -1.0f, 1.0f);
      }
    }
  }

  for (int j = 0; j < synth->n_rows; j++) {
    const int row = synth->rows[j];
    const uint32_t base = daw_synth_mod_src(row);
    int on;
    const float x = source(synth, voice, env2, (int)synth->p[base], &on);
    const int d = (int)synth->p[base + 1];

    if (!on || d >= SYN_DST_AMT1) {
      continue;
    }

    if (d == SYN_DST_AMP) {
      dst[d] *= clampf(1.0f + amt[row] * x, 0.0f, 2.0f);
    }

    else {
      dst[d] += amt[row] * x;
    }
  }
}

/* a voice's envelopes as the matrix moves their knobs */
static void voice_envelopes_mod(SYNTH *synth, SYN_VOICE *voice,
                                const float *dst) {
  const uint64_t mask = synth->mask;
  if (mask & AMP_ENV_BITS) {
    udsp_adsr_set(
        &voice->amp,
        mask & BIT(SYN_DST_AMP_A) ? mod_geo(SYN_AMP_A, synth->p[SYN_AMP_A],
                                            dst[SYN_DST_AMP_A], OCT_ATTACK)
                                  : synth->p[SYN_AMP_A],
        mask & BIT(SYN_DST_AMP_D) ? mod_geo(SYN_AMP_D, synth->p[SYN_AMP_D],
                                            dst[SYN_DST_AMP_D], OCT_TIME)
                                  : synth->p[SYN_AMP_D],
        mask & BIT(SYN_DST_AMP_S)
            ? mod_lin(SYN_AMP_S, val(synth, SYN_AMP_S), dst[SYN_DST_AMP_S])
            : val(synth, SYN_AMP_S),
        mask & BIT(SYN_DST_AMP_R) ? mod_geo(SYN_AMP_R, synth->p[SYN_AMP_R],
                                            dst[SYN_DST_AMP_R], OCT_TIME)
                                  : synth->p[SYN_AMP_R],
        synth->rate);
  }

  if (mask & ENV2_BITS) {
    udsp_adsr_set(
        &voice->env2,
        mask & BIT(SYN_DST_ENV2_A) ? mod_geo(SYN_ENV2_A, synth->p[SYN_ENV2_A],
                                             dst[SYN_DST_ENV2_A], OCT_ATTACK)
                                   : synth->p[SYN_ENV2_A],
        mask & BIT(SYN_DST_ENV2_D) ? mod_geo(SYN_ENV2_D, synth->p[SYN_ENV2_D],
                                             dst[SYN_DST_ENV2_D], OCT_TIME)
                                   : synth->p[SYN_ENV2_D],
        mask & BIT(SYN_DST_ENV2_S)
            ? mod_lin(SYN_ENV2_S, val(synth, SYN_ENV2_S), dst[SYN_DST_ENV2_S])
            : val(synth, SYN_ENV2_S),
        mask & BIT(SYN_DST_ENV2_R) ? mod_geo(SYN_ENV2_R, synth->p[SYN_ENV2_R],
                                             dst[SYN_DST_ENV2_R], OCT_TIME)
                                   : synth->p[SYN_ENV2_R],
        synth->rate);
  }
}

static int ramp_live(const RAMP *ramp) {
  return ramp->base != 0.0f || ramp->step != 0.0f;
}

/* a voice's pitch, filter and gains for the rest of the period, from
 * frame pos of it: at the period's start, or as a note starts */
static void voice_control(SYNTH *synth, SYN_VOICE *voice, uint32_t pos) {
  double pitch = voice->pitch;
  if (voice->glide_left) {
    pitch += (voice->glide_from - voice->pitch) *
             ((double)voice->glide_left / voice->glide_len);
    const uint32_t part = SYNTH_CR - pos;

    voice->glide_left = voice->glide_left > part ? voice->glide_left - part : 0;
  }

  voice->cur = pitch;
  const float env2 = voice->env2.value;
  float dst[SYN_DSTS];
  matrix(synth, voice, env2, dst);

  const uint64_t mask = synth->mask;
  const double bend = (double)val(synth, SYN_BEND) * synth->p[SYN_BEND_RANGE];
  const double p1 = pitch + bend + daw_vex(&voice->ex, DAW_EXPR_PITCH) +
                    24.0 * dst[SYN_DST_PITCH];
  const float fine = mask & BIT(SYN_DST_FINE2)
                         ? mod_lin(SYN_OSC2_FINE, val(synth, SYN_OSC2_FINE),
                                   dst[SYN_DST_FINE2])
                         : val(synth, SYN_OSC2_FINE);
  const double p2 = p1 + synth->p[SYN_OSC2_COARSE] + fine / 100.0 +
                    24.0 * dst[SYN_DST_PITCH2];

  if (!daw_memo_hit(&voice->inc[0], p1)) {
    voice->o1.inc = udsp_note_inc(p1, synth->rate);
  }

  if (!daw_memo_hit(&voice->inc[1], p2)) {
    voice->o2.inc = udsp_note_inc(p2, synth->rate);
  }

  const double minc =
      (double)voice->o1.inc * daw_synth_ratio[(int)synth->p[SYN_FM_RATIO]];
  voice->mod.inc = minc < 2147483647.0 ? (uint32_t)minc : 2147483647u;
  ramp_to(&voice->fm,
          clampf(val(synth, SYN_FM_AMOUNT) + dst[SYN_DST_FM], 0.0f, 1.0f) *
              FM_TURNS,
          pos);

  /* the filter: its envelope, key tracking and the matrix in semitones */
  const float fenv = mask & BIT(SYN_DST_FILTER_ENV)
                         ? mod_lin(SYN_FILTER_ENV, val(synth, SYN_FILTER_ENV),
                                   dst[SYN_DST_FILTER_ENV])
                         : val(synth, SYN_FILTER_ENV);
  const float fkey = mask & BIT(SYN_DST_FILTER_KEY)
                         ? mod_lin(SYN_FILTER_KEY, val(synth, SYN_FILTER_KEY),
                                   dst[SYN_DST_FILTER_KEY])
                         : val(synth, SYN_FILTER_KEY);
  const double semis =
      60.0 * fenv * env2 + fkey * (pitch - 60.0) + 60.0 * dst[SYN_DST_CUTOFF];
  const float cutoff =
      (float)(val(synth, SYN_CUTOFF) * udsp_exp2(semis / 12.0));
  const float res = val(synth, SYN_RES) + dst[SYN_DST_RES];
  const int mode = (int)synth->p[SYN_FILTER_MODE];

  if (cutoff != voice->cutoff_was || res != voice->res_was ||
      mode != voice->mode_was) {
    udsp_zdf_set(&voice->filter, cutoff, res, (UDSP_ZDF_MODE)mode, synth->rate);
    voice->cutoff_was = cutoff;
    voice->res_was = res;
    voice->mode_was = mode;
  }

  /* velocity and the matrix's amp (and volume: the dB it moves) */
  const float vs = mask & BIT(SYN_DST_VELOCITY)
                       ? mod_lin(SYN_VELOCITY, val(synth, SYN_VELOCITY),
                                 dst[SYN_DST_VELOCITY])
                       : val(synth, SYN_VELOCITY);
  float amp = dst[SYN_DST_AMP];

  if (mask & BIT(SYN_DST_VOLUME)) {
    const float vol = val(synth, SYN_VOLUME);
    amp *= db_gain(mod_lin(SYN_VOLUME, vol, dst[SYN_DST_VOLUME]) - vol);
  }

  ramp_to(&voice->gain, (1.0f - vs + vs * voice->velocity) * amp, pos);

  /* the levels' offsets, back to none once no row moves them */
  for (int k = 0; k < 2; k++) {
    const uint32_t lp = k ? SYN_OSC2_LEVEL : SYN_OSC1_LEVEL;
    const int d = k ? SYN_DST_LEVEL2 : SYN_DST_LEVEL1;

    if (mask & BIT(d)) {
      ramp_to(&voice->lv[k],
              mod_lin(lp, val(synth, lp), dst[d]) - val(synth, lp), pos);
    }

    else if (ramp_live(&voice->lv[k])) {
      ramp_to(&voice->lv[k], 0.0f, pos);
    }
  }

  voice_envelopes_mod(synth, voice, dst);
}

/* the LFOs' rates for the next period: as set, or moved by the matrix
 * (the newest voice's sources, none's without a note) */
static void lfo_mod(SYNTH *synth) {
  if (!(synth->mask & RATE_BITS)) {
    synth->lfo[0].inc = synth->lfo_inc[0];
    synth->lfo[1].inc = synth->lfo_inc[1];
    return;
  }

  const SYN_VOICE *none = &synth->none;
  for (int i = 0; i < SYNTH_VOICES; i++) {
    const SYN_VOICE *voice = &synth->v[i];
    if (voice->note >= 0 && (none == &synth->none || voice->age > none->age)) {
      none = voice;
    }
  }

  float dst[SYN_DSTS];
  matrix(synth, none, none->env2.value, dst);
  const double lo =
      udsp_osc_inc_hz(daw_synth_params[SYN_LFO1_RATE].min, synth->rate);
  const double hi =
      udsp_osc_inc_hz(daw_synth_params[SYN_LFO1_RATE].max, synth->rate);

  for (int k = 0; k < 2; k++) {
    const int d = k ? SYN_DST_LFO2_RATE : SYN_DST_LFO1_RATE;
    double inc = synth->lfo_inc[k];

    if (synth->mask & BIT(d)) {
      inc *= udsp_exp2(dst[d] * OCT_RATE);
      inc = inc < lo ? lo : (inc > hi ? hi : inc);
    }

    synth->lfo[k].inc = (uint32_t)inc;
  }
}

/* a period's start: the values the last one ended on, then the new ones */
static void control(SYNTH *synth) {
  if (synth->started) {
    udsp_lfo_advance(&synth->lfo[0], SYNTH_CR);
    udsp_lfo_advance(&synth->lfo[1], SYNTH_CR);

    for (uint32_t w = 0; w < N(synth->gliding); w++) {
      for (uint64_t bits = synth->gliding[w]; bits; bits &= bits - 1) {
        const uint32_t p = 64 * w + (uint32_t)__builtin_ctzll(bits);
        udsp_smooth_skip(&synth->sm[p], SYNTH_CR);

        if (udsp_smooth_settled(&synth->sm[p])) {
          synth->gliding[w] &= ~((uint64_t)1 << (p % 64));
        }

        if (p == SYN_AMP_S || p == SYN_ENV2_S) {
          for (int i = 0; i < SYNTH_VOICES; i++) {
            UDSP_ADSR *adsr =
                p == SYN_AMP_S ? &synth->v[i].amp : &synth->v[i].env2;
            adsr->sustain = synth->sm[p].value;
          }
        }
      }
    }

    ramp_next(&synth->level[0]);
    ramp_next(&synth->level[1]);
    ramp_next(&synth->volume);
  }

  else {
    /* the first: levels where they're set, not ramped from 0 */
    ramp_set(&synth->level[0], val(synth, SYN_OSC1_LEVEL), 0);
    ramp_set(&synth->level[1], val(synth, SYN_OSC2_LEVEL), 0);
    ramp_set(&synth->volume, db_gain(val(synth, SYN_VOLUME)), 0);
    synth->started = 1;
  }

  synth->pos = 0;
  synth->g = (GLOBAL_MOD){
      {udsp_lfo_value(&synth->lfo[0]), udsp_lfo_value(&synth->lfo[1])},
      val(synth, SYN_WHEEL),
      val(synth, SYN_PRESSURE)};

  for (int k = 0; k < 2; k++) {
    if ((int)synth->p[k ? SYN_LFO2_SHAPE : SYN_LFO1_SHAPE] == SYN_LFO_CUSTOM) {
      synth->g.lfo[k] =
          daw_synth_points_at(synth->p, k ? SYN_LFO2_POINTS : SYN_LFO1_POINTS,
                              synth->lfo[k].phase * (1.0 / 4294967296.0));
    }
  }

  ramp_to(&synth->level[0], val(synth, SYN_OSC1_LEVEL), 0);
  ramp_to(&synth->level[1], val(synth, SYN_OSC2_LEVEL), 0);
  ramp_to(&synth->volume, db_gain(val(synth, SYN_VOLUME)), 0);

  for (int i = 0; i < SYNTH_VOICES; i++) {
    SYN_VOICE *voice = &synth->v[i];
    if (voice->note >= 0) {
      ramp_next(&voice->fm);
      ramp_next(&voice->gain);
      ramp_next(&voice->lv[0]);
      ramp_next(&voice->lv[1]);
      daw_vex_step(&voice->ex); /* a period a step */
      voice_control(synth, voice, 0);
    }
  }

  lfo_mod(synth);
}

/* --- voices ------------------------------------------------------------ */

static void voice_off(SYN_VOICE *voice) {
  voice->held = 0;
  udsp_adsr_gate(&voice->amp, 0);
  udsp_adsr_gate(&voice->env2, 0);
}

static void all_off(SYNTH *synth) {
  for (int i = 0; i < SYNTH_VOICES; i++) {
    if (synth->v[i].held) {
      voice_off(&synth->v[i]);
    }
  }

  synth->n_stack = 0;
}

/* the voice to the note: from silence its oscillators and filter start
 * afresh (a note sounds the same every time); a voice still sounding
 * goes on from where it is, so a steal or a retrigger doesn't click.
 * gate: the envelopes start again (not for a legato step); glide: from
 * the note before */
static void voice_go(SYNTH *synth, SYN_VOICE *voice, int note, float velocity,
                     int gate, int glide) {
  if (synth->pos == SYNTH_CR) {
    control(synth);
  }

  const int fresh = voice->note < 0;
  if (fresh) {
    voice->o1.phase = voice->o2.phase = voice->mod.phase = 0;
    udsp_zdf_reset(&voice->filter);
    voice->amp.value = voice->env2.value = 0.0f;
    ramp_set(&voice->fm, 0.0f, synth->pos);
    ramp_set(&voice->gain, 0.0f, synth->pos);
    ramp_set(&voice->lv[0], 0.0f, synth->pos);
    ramp_set(&voice->lv[1], 0.0f, synth->pos);
  }

  float glide_ms = synth->p[SYN_GLIDE];
  if (synth->mask & BIT(SYN_DST_GLIDE)) {
    /* the note's own sources: its velocity and key, its envelope from 0 */
    SYN_VOICE probe = *voice;
    probe.pitch = note;
    probe.velocity = gate ? velocity : voice->velocity;
    float dst[SYN_DSTS];

    matrix(synth, &probe, gate ? 0.0f : voice->env2.value, dst);
    glide_ms = mod_lin(SYN_GLIDE, glide_ms, dst[SYN_DST_GLIDE]);
  }

  const uint32_t frames = (uint32_t)(glide_ms * (float)synth->rate / 1000.0f);
  if (glide && frames && synth->have_last) {
    voice->glide_from = fresh ? synth->last_pitch : voice->cur;
    voice->glide_left = voice->glide_len = frames;
  }

  else {
    voice->glide_left = 0;
  }

  voice->note = note;
  voice->pitch = note;
  voice->held = 1;
  voice->age = ++synth->clock;

  if (gate) {
    voice->velocity = velocity;
    udsp_adsr_gate(&voice->amp, 1);
    udsp_adsr_gate(&voice->env2, 1);
  }

  synth->last_pitch = note;
  synth->have_last = 1;
  voice_control(synth, voice, synth->pos);
}

/* a voice for a new note: the one already on that key, a free one, the
 * quietest released one, else the oldest held */
static SYN_VOICE *voice_for(SYNTH *synth, int note) {
  const int count = (int)synth->p[SYN_VOICES];
  SYN_VOICE *free_v = NULL;
  SYN_VOICE *released = NULL;
  SYN_VOICE *oldest = NULL;

  for (int i = 0; i < SYNTH_VOICES; i++) {
    SYN_VOICE *voice = &synth->v[i];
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
      released = !released || voice->amp.value < released->amp.value ? voice
                                                                     : released;
    }

    else if (!oldest || voice->age < oldest->age) {
      oldest = voice;
    }
  }

  return free_v ? free_v : (released ? released : oldest);
}

static void stack_remove(SYNTH *synth, int note) {
  for (int i = 0; i < synth->n_stack; i++) {
    if (synth->stack[i] == note) {
      memmove(&synth->stack[i], &synth->stack[i + 1],
              (size_t)(synth->n_stack - i - 1));
      synth->n_stack--;
      return;
    }
  }
}

/* `voice`'s note now id's: its expressions at rest */
static void ex_start(const SYNTH *synth, SYN_VOICE *voice, uint32_t id) {
  daw_vex_start(&voice->ex, id, daw_vex_steps(synth->rate, SYNTH_CR));
}

/* a note's expression (m7) to the voices playing it */
static void synth_ctl(void *state, const DAW_CTL_EVENT *event) {
  SYNTH *synth = state;
  for (int i = 0; i < SYNTH_VOICES; i++) {
    SYN_VOICE *voice = &synth->v[i];
    if (voice->note >= 0 && daw_vex_take(&voice->ex, event) == 2) {
      voice_control(synth, voice, synth->pos); /* there from now */
    }
  }
}

static void synth_note(void *state, const DAW_NOTE_EVENT *event) {
  SYNTH *synth = state;
  if (event->on == DAW_NOTE_CHOKE) {
    all_off(synth); /* released: the synth's own release */
    return;
  }

  const int mode = (int)synth->p[SYN_MODE];
  if (mode == SYN_MODE_POLY) {
    if (event->on) {
      SYN_VOICE *voice = voice_for(synth, event->pitch);
      ex_start(synth, voice, event->id);
      voice_go(synth, voice, event->pitch, event->velocity, 1, 1);
    }

    else {
      for (int i = 0; i < SYNTH_VOICES; i++) {
        if (synth->v[i].note == event->pitch && synth->v[i].held) {
          voice_off(&synth->v[i]);
        }
      }
    }
  }

  else {
    /* one voice, the latest key down; legato doesn't start the
     * envelopes again (nor glide) unless the keys don't overlap */
    SYN_VOICE *voice = &synth->v[0];
    if (event->on) {
      const int overlap = synth->n_stack > 0;
      stack_remove(synth, event->pitch);
      synth->stack[synth->n_stack++] = event->pitch;
      const int legato = mode == SYN_MODE_LEGATO && overlap;

      ex_start(synth, voice, event->id);
      voice_go(synth, voice, event->pitch, event->velocity, !legato,
               mode == SYN_MODE_MONO || legato);
    }

    else {
      const int top = synth->n_stack ? synth->stack[synth->n_stack - 1] : -1;
      stack_remove(synth, event->pitch);

      if (event->pitch != top || !voice->held) {
        return;
      }

      if (synth->n_stack) {
        /* back to the key still down */
        voice_go(synth, voice, synth->stack[synth->n_stack - 1],
                 voice->velocity, mode == SYN_MODE_MONO, 1);
      }

      else {
        voice_off(voice);
      }
    }
  }

  for (int k = 0; k < 2 && event->on; k++) {
    if (synth->p[k ? SYN_LFO2_RETRIG : SYN_LFO1_RETRIG] >= 0.5f) {
      udsp_lfo_reset(&synth->lfo[k], 0);
    }
  }
}

/* --- parameters -------------------------------------------------------- */

static void synth_set(void *state, uint32_t i, float x) {
  SYNTH *synth = state;
  const int was = (int)synth->p[SYN_MODE];

  synth->p[i] = x;
  if (daw_synth_smoothed(i) && synth->live) {
    udsp_smooth_to(&synth->sm[i], x);
    if (!udsp_smooth_settled(&synth->sm[i])) {
      synth->gliding[i / 64] |= (uint64_t)1 << (i % 64);
    }
  }

  else {
    udsp_smooth_init(&synth->sm[i], x, synth->sm[i].frames);
  }

  if (daw_synth_params[i].group == G_MATRIX) {
    const uint64_t was_mask = synth->mask;
    synth->mask = mask_of(synth);

    if ((was_mask ^ synth->mask) & (AMP_ENV_BITS | ENV2_BITS)) {
      for (int k = 0; k < SYNTH_VOICES; k++) {
        voice_envelopes(synth,
                        &synth->v[k]); /* a row gone: the knobs' own again */
      }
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
      voice_envelopes(synth, &synth->v[k]);
    }

    break;
  case SYN_OSC1_WAVE:
  case SYN_OSC2_WAVE:
    for (int k = 0; k < SYNTH_VOICES; k++) {
      UDSP_OSC *osc = i == SYN_OSC1_WAVE ? &synth->v[k].o1 : &synth->v[k].o2;
      osc->wave = (UDSP_OSC_WAVE)(int)x;
    }

    break;
  case SYN_LFO1_SHAPE:
  case SYN_LFO2_SHAPE: /* drawn: its points read in control() instead */
    synth->lfo[i == SYN_LFO2_SHAPE].shape =
        (int)x < UDSP_LFO_SHAPES ? (UDSP_LFO_SHAPE)(int)x : UDSP_LFO_SINE;
    break;
  case SYN_LFO1_RATE:
  case SYN_LFO1_SYNC:
  case SYN_LFO1_DIV:
    lfo_rate(synth, 0);
    break;
  case SYN_LFO2_RATE:
  case SYN_LFO2_SYNC:
  case SYN_LFO2_DIV:
    lfo_rate(synth, 1);
    break;
  case SYN_MODE:
    if ((int)x != was) {
      all_off(synth);
    }

    break;
  default:
    break;
  }
}

/* --- rendering --------------------------------------------------------- */

/* k frames of voice v, from frame pos of the period, added to out */
/* a voice's period up to its filter, into b1 */
static void voice_source(SYNTH *synth, SYN_VOICE *voice, float *b1,
                         uint32_t pos, uint32_t count) {
  udsp_adsr_skip(&voice->env2, count); /* only read at the periods' starts */

  /* osc 1, phase-modulated while FM is (or is ramping) on */
  if (voice->fm.base != 0.0f || voice->fm.step != 0.0f) {
    udsp_osc_render(&voice->mod, synth->bm, count);
    for (uint32_t i = 0; i < count; i++) {
      synth->bm[i] *= ramp_at(&voice->fm, pos + i);
    }

    udsp_osc_render_pm(&voice->o1, synth->bm, b1, count);
  }

  else {
    udsp_osc_render(&voice->o1, b1, count);
  }

  /* the mix, the levels ramped */
  const RAMP *level = &synth->level[0];
  const RAMP *the_ramp = &synth->level[1];

  if (ramp_live(&voice->lv[0]) || ramp_live(&voice->lv[1])) {
    /* the matrix moves them: each voice's own */
    const RAMP *o1 = &voice->lv[0];
    const RAMP *o2 = &voice->lv[1];

    if (ramp_live(the_ramp) || ramp_live(o2)) {
      udsp_osc_render(&voice->o2, synth->b2, count);
      for (uint32_t i = 0; i < count; i++) {
        b1[i] =
            b1[i] * (ramp_at(level, pos + i) + ramp_at(o1, pos + i)) +
            synth->b2[i] * (ramp_at(the_ramp, pos + i) + ramp_at(o2, pos + i));
      }
    }

    else {
      for (uint32_t i = 0; i < count; i++) {
        b1[i] *= ramp_at(level, pos + i) + ramp_at(o1, pos + i);
      }
    }
  }

  else if (the_ramp->base != 0.0f || the_ramp->step != 0.0f) {
    udsp_osc_render(&voice->o2, synth->b2, count);
    for (uint32_t i = 0; i < count; i++) {
      b1[i] = b1[i] * ramp_at(level, pos + i) +
              synth->b2[i] * ramp_at(the_ramp, pos + i);
    }
  }

  else {
    for (uint32_t i = 0; i < count; i++) {
      b1[i] *= ramp_at(level, pos + i);
    }
  }
}

/* and after it, the amp, into out */
static void voice_amp(SYNTH *synth, SYN_VOICE *voice, const float *b1,
                      float *out, uint32_t pos, uint32_t count) {
  udsp_adsr_render(&voice->amp, synth->be, count);
  for (uint32_t i = 0; i < count; i++) {
    out[i] += b1[i] * synth->be[i] * ramp_at(&voice->gain, pos + i);
  }

  if (udsp_adsr_idle(&voice->amp)) {
    voice->note = -1;
    voice->held = 0;
  }
}

static void synth_render(void *state, float *io, uint32_t frames) {
  SYNTH *synth = state;
  for (uint32_t at = 0; at < frames;) {
    if (synth->pos == SYNTH_CR) {
      control(synth);
    }

    const uint32_t left = SYNTH_CR - synth->pos;
    const uint32_t part = frames - at < left ? frames - at : left;
    float *mono = synth->mono + at;
    memset(mono, 0, part * sizeof(float));
    UDSP_ZDF *zdfs[SYNTH_VOICES];
    float *x[SYNTH_VOICES];
    int on[SYNTH_VOICES];
    size_t count = 0;

    for (int i = 0; i < SYNTH_VOICES; i++) {
      if (synth->v[i].note >= 0) {
        voice_source(synth, &synth->v[i], synth->vb[i], synth->pos, part);
        zdfs[count] = &synth->v[i].filter;
        x[count] = synth->vb[i];
        on[count++] = i;
      }
    }

    /* the voices' filters side by side: their chains overlap */
    udsp_zdf_monos(zdfs, x, count, part);
    for (size_t j = 0; j < count; j++) {
      voice_amp(synth, &synth->v[on[j]], synth->vb[on[j]], mono, synth->pos,
                part);
    }

    for (uint32_t i = 0; i < part; i++) {
      const float y = mono[i] * ramp_at(&synth->volume, synth->pos + i);
      io[2 * (at + i)] = y;
      io[2 * (at + i) + 1] = y;
    }

    synth->pos += part;
    at += part;
  }
}

static const DAW_SPLIT SPLIT = {synth_set, synth_note, synth_render, synth_ctl};

static void synth_process(void *state, const DAW_PROCESS *proc) {
  SYNTH *synth = state;
  synth->live = 1;
  synth->tr = proc->transport;
  const int playing = synth->tr && synth->tr->playing;

  /* a synced LFO follows the tempo, and starts on the grid where the
   * transport starts or jumps (in between it runs on: the same bits at
   * any block size) */
  for (int k = 0; k < 2; k++) {
    const uint32_t sync = k ? SYN_LFO2_SYNC : SYN_LFO1_SYNC;
    if (synth->p[sync] < 0.5f) {
      continue;
    }

    lfo_rate(synth, k);
    if (playing &&
        (!synth->was_playing || synth->tr->frame != synth->next_frame)) {
      double cycles =
          synth->tr->beat / daw_synth_div_beats[(int)synth->p[sync + 1]];
      double frac = cycles - (double)(int64_t)cycles;

      synth->lfo[k].phase = (uint32_t)(frac * 4294967296.0);
    }
  }

  synth->was_playing = playing;
  synth->next_frame = synth->tr ? synth->tr->frame + proc->frames : 0;
  daw_process_split(state, proc, &SPLIT);
}

/* the release, from full scale: the longest a note sounds on */
static uint32_t synth_tail(const void *state) {
  const SYNTH *synth = state;
  return (uint32_t)(synth->p[SYN_AMP_R] * (float)synth->rate / 1000.0f) + 1;
}

static int synth_midi_param(const DAW_DEVICE_TYPE *type, uint32_t controller) {
  (void)type;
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

uint32_t daw_synth_voices(const void *state, int *notes) {
  const SYNTH *synth = state;
  uint32_t count = 0;

  for (int i = 0; i < SYNTH_VOICES; i++) {
    if (synth->v[i].note >= 0) {
      if (notes) {
        notes[count] = synth->v[i].note;
      }

      count++;
    }
  }

  return count;
}

static uint32_t mod_row(int row) { return daw_synth_mod_src(row); }

static const DAW_MOD_MATRIX MATRIX = {
    .group = G_MATRIX,
    .rows = SYN_MOD_ROWS,
    .row = mod_row,
    .dst_of = daw_synth_dst_of,
    .dst_param = daw_synth_dst_param,
    .travel = daw_synth_dst_travel,
    .bipolar = daw_synth_src_bipolar,
    .sources = {{G_ENV2, SYN_SRC_ENV2, -1, SYN_ENV2_A, -1, -1},
                {G_LFO1, SYN_SRC_LFO1, SYN_LFO1_SHAPE, SYN_LFO1_SHAPE,
                 SYN_LFO_CUSTOM, SYN_LFO1_POINTS},
                {G_LFO2, SYN_SRC_LFO2, SYN_LFO2_SHAPE, SYN_LFO2_SHAPE,
                 SYN_LFO_CUSTOM, SYN_LFO2_POINTS}},
    .n_sources = 3,
    .max_points = SYN_LFO_POINTS,
    .points_at = daw_synth_points_at,
};

const DAW_DEVICE_TYPE daw_synth_type = {
    .id = "daw.synth",
    .name = "Synth",
    .role = DAW_ROLE_INSTRUMENT,
    .n_params = SYN_PARAMS,
    .params = daw_synth_params,
    .size = synth_size,
    .init = synth_init,
    .set_param = synth_set,
    .process = synth_process,
    .tail = synth_tail,
    .groups = daw_synth_groups,
    .n_groups = G_COUNT,
    .midi_param = synth_midi_param,
    .matrix = &MATRIX,
};
