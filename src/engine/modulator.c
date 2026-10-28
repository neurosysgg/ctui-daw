#include "modulator.h"

#include "engine/instruments/synth.h"
#include "fx/dyn.h"
#include "synth/lfo.h"
#include "synth/osc.h"

const char *const DAW_MOD_KIND_LABELS[] = {"off", "lfo", "random", "envelope"};
_Static_assert(sizeof DAW_MOD_KIND_LABELS / sizeof *DAW_MOD_KIND_LABELS ==
                   DAW_MOD_KINDS_N,
               "a label per kind");
/* c-µdsp's first five, in its order (its random is the random kind), then
 * the points drawn */
const char *const DAW_MOD_SHAPE_LABELS[] = {"sine",   "triangle", "saw up",
                                            "saw dn", "square",   "drawn"};
_Static_assert(sizeof DAW_MOD_SHAPE_LABELS / sizeof *DAW_MOD_SHAPE_LABELS ==
                   DAW_MOD_SHAPES_N,
               "a label per shape");
_Static_assert(DAW_MOD_MAX_POINTS == SYN_LFO_POINTS &&
                   DAW_MOD_FIELDS ==
                       DAW_MOD_POINTS + 1 + 3 * DAW_MOD_MAX_POINTS,
               "the synth's points: its count, x, y, curve each");
/* a synced cycle: the synth's divisions */
const char *const DAW_MOD_DIV_LABELS[] = {"2 bars", "1 bar", "1/2",  "1/4",
                                          "1/8",    "1/16",  "1/32", "1/4T",
                                          "1/8T",   "1/16T", "1/4.", "1/8."};
static const double DIV_BEATS[] = {8,     4,       2,       1,       0.5, 0.25,
                                   0.125, 2.0 / 3, 1.0 / 3, 1.0 / 6, 1.5, 0.75};

double daw_mod_div_beats(int div) {
  return DIV_BEATS[div < 0                 ? 0
                   : div >= DAW_MOD_DIVS_N ? DAW_MOD_DIVS_N - 1
                                           : div];
}

const char *const DAW_MOD_RETRIG_LABELS[] = {"off", "on", "once"};
_Static_assert(sizeof DAW_MOD_RETRIG_LABELS / sizeof *DAW_MOD_RETRIG_LABELS ==
                   DAW_MOD_RETRIGS_N,
               "a label per retrigger");

#define TURN 4294967296.0

static float next_random(DAW_MOD_STATE *m) {
  uint32_t x = m->rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  m->rng = x;
  return (float)(int32_t)x * (1.0f / 2147483648.0f);
}

void daw_mods_init(DAW_MODS *s, uint32_t seed) {
  *s = (DAW_MODS){0};
  for (int k = 0; k < DAW_RACK_MODS; k++) {
    DAW_MOD_STATE *m = &s->m[k];
    m->rng = (seed + 0x9e3779b9u * (uint32_t)(k + 1)) | 1u;
    m->from = m->to = next_random(m);
  }
}

static const float *fields(const float *params, int k) {
  return params + DAW_RACK_MOD(k, 0);
}

static int div_of(const float *f) {
  const int d = (int)f[DAW_MOD_DIV];
  return d < 0 ? 0 : d >= DAW_MOD_DIVS_N ? DAW_MOD_DIVS_N - 1 : d;
}

double daw_mod_hz(const float *params, int k, double bpm) {
  const float *f = fields(params, k);
  if (f[DAW_MOD_SYNC] >= 0.5f) {
    return (bpm > 0.0 ? bpm : 120.0) / 60.0 / DIV_BEATS[div_of(f)];
  }
  return f[DAW_MOD_RATE];
}

void daw_mods_block(DAW_MODS *s, const float *params, const DAW_TRANSPORT *tr,
                    uint32_t frames, uint32_t ahead) {
  const int playing = tr && tr->playing;
  const int jumped = playing && (!s->was_playing || tr->frame != s->next_frame);
  s->was_playing = (uint8_t)playing;
  s->next_frame = tr ? tr->frame + frames : 0;
  if (!jumped) {
    return;
  }
  for (int k = 0; k < DAW_RACK_MODS; k++) {
    const float *f = fields(params, k);
    DAW_MOD_STATE *m = &s->m[k];
    const int kind = (int)f[DAW_MOD_KIND];
    m->once = 0;
    if (kind == DAW_MOD_OFF || kind == DAW_MOD_ENV || f[DAW_MOD_SYNC] < 0.5f) {
      continue;
    }
    const double cycles = tr->beat / DIV_BEATS[div_of(f)];
    const double frac = cycles - (double)(int64_t)cycles;
    const int64_t at = (int64_t)(frac * TURN);
    const int64_t inc =
        (int64_t)udsp_osc_inc_hz(daw_mod_hz(params, k, tr->bpm), tr->rate);
    /* the phase the tick before the block's first had: that tick then
     * steps it to the grid's, `ahead` frames on (a first tick doesn't
     * step) */
    const int64_t back = m->started ? (int64_t)ahead - DAW_MOD_CR : ahead;
    m->phase = (uint32_t)(at + back * inc);
  }
}

#define SLOPE_RANGE 6.0f /* c-µdsp's openv.h's: 2^6 between the ends */

/* x (0..1 of a segment) bent by slope: (2^kx - 1) / (2^k - 1), k the
 * slope's range -- x itself at 0 */
float daw_mod_bend(float x, float slope) {
  const float k = (slope < -1.0f  ? -1.0f
                   : slope > 1.0f ? 1.0f
                                  : slope) *
                  SLOPE_RANGE;
  if (k == 0.0f || x <= 0.0f || x >= 1.0f) {
    return x <= 0.0f ? 0.0f : x >= 1.0f ? 1.0f : x;
  }
  return (udsp_exp2f(k * x) - 1.0f) / (udsp_exp2f(k) - 1.0f);
}

/* where along a segment bent by slope it is at y: bend's inverse */
static float unbend(float y, float slope) {
  const float k = (slope < -1.0f  ? -1.0f
                   : slope > 1.0f ? 1.0f
                                  : slope) *
                  SLOPE_RANGE;
  if (k == 0.0f || y <= 0.0f || y >= 1.0f) {
    return y <= 0.0f ? 0.0f : y >= 1.0f ? 1.0f : y;
  }
  return udsp_log2f(1.0f + y * (udsp_exp2f(k) - 1.0f)) / k;
}

void daw_mods_note(DAW_MODS *s, const float *params, int on) {
  if (on) {
    s->held++;
  } else if (s->held) {
    s->held--;
  }
  for (int k = 0; k < DAW_RACK_MODS; k++) {
    const float *f = fields(params, k);
    DAW_MOD_STATE *m = &s->m[k];
    const int kind = (int)f[DAW_MOD_KIND];
    if (kind == DAW_MOD_ENV) {
      if (on) {
        m->stage = DAW_ENV_ATTACK;
        m->lin = unbend(m->env, f[DAW_MOD_A_SLOPE]);
      } else if (!s->held && m->stage != DAW_ENV_IDLE) {
        m->stage = DAW_ENV_RELEASE;
        m->rel = m->lin = m->env;
      }
    } else if (on && (kind == DAW_MOD_LFO || kind == DAW_MOD_RANDOM) &&
               f[DAW_MOD_RETRIG] >= 0.5f) {
      m->phase = 0;
      m->started = 0; /* the tick it's at doesn't step it on */
      m->once = f[DAW_MOD_RETRIG] >= 1.5f;
    }
  }
}

/* an envelope a tick on: its stage's segment, dt seconds -- lin along it
 * as a line would go, the level from it through the stage's slope */
static float envelope(DAW_MOD_STATE *m, const float *f, float dt) {
  const float sus = f[DAW_MOD_SUSTAIN] * 0.01f;
  switch (m->stage) {
  case DAW_ENV_ATTACK:
    m->lin += dt * 1000.0f / f[DAW_MOD_ATTACK];
    if (m->lin >= 1.0f) {
      m->lin = 1.0f;
      m->stage = DAW_ENV_DECAY;
    }
    m->env = daw_mod_bend(m->lin, f[DAW_MOD_A_SLOPE]);
    break;
  case DAW_ENV_DECAY:
    m->lin -= (1.0f - sus) * dt * 1000.0f / f[DAW_MOD_DECAY];
    if (m->lin <= sus) {
      m->lin = sus;
      m->stage = DAW_ENV_SUSTAIN;
    }
    m->env =
        f[DAW_MOD_D_SLOPE] == 0.0f || sus >= 1.0f
            ? m->lin
            : 1.0f - (1.0f - sus) * daw_mod_bend((1.0f - m->lin) / (1.0f - sus),
                                                 f[DAW_MOD_D_SLOPE]);
    break;
  case DAW_ENV_SUSTAIN:
    m->env = m->lin = sus;
    break;
  case DAW_ENV_RELEASE:
    m->lin -= m->rel * dt * 1000.0f / f[DAW_MOD_RELEASE];
    if (m->lin <= 0.0f) {
      m->lin = 0.0f;
      m->stage = DAW_ENV_IDLE;
    }
    m->env = f[DAW_MOD_R_SLOPE] == 0.0f || m->rel <= 0.0f
                 ? m->lin
                 : m->rel * (1.0f - daw_mod_bend(1.0f - m->lin / m->rel,
                                                 f[DAW_MOD_R_SLOPE]));
    break;
  default:
    m->env = m->lin = 0.0f;
    break;
  }
  return m->env;
}

static float lfo(const DAW_MOD_STATE *m, const float *f) {
  int shape = (int)f[DAW_MOD_SHAPE];
  shape = shape < 0 || shape >= DAW_MOD_SHAPES_N ? 0 : shape;
  const uint32_t off = (uint32_t)(int64_t)(f[DAW_MOD_PHASE] / 360.0f * TURN);
  if (shape == DAW_MOD_DRAWN) {
    return daw_synth_points_at(f, DAW_MOD_POINTS,
                               (double)(uint32_t)(m->phase + off) / TURN);
  }
  const UDSP_LFO l = {
      .shape = (UDSP_LFO_SHAPE)shape, .phase = m->phase + off, .rng = 1};
  return udsp_lfo_value(&l);
}

static float random_at(const DAW_MOD_STATE *m, const float *f) {
  const float smooth = f[DAW_MOD_SMOOTH] * 0.01f;
  if (smooth <= 0.0f) {
    return m->to;
  }
  float u = (float)((double)m->phase / TURN) / smooth;
  u = u > 1.0f ? 1.0f : u;
  return m->from + (m->to - m->from) * u;
}

void daw_mods_tick(DAW_MODS *s, const float *params, double bpm,
                   uint32_t rate) {
  s->ticked = 1;
  for (int k = 0; k < DAW_RACK_MODS; k++) {
    const float *f = fields(params, k);
    DAW_MOD_STATE *m = &s->m[k];
    const int kind = (int)f[DAW_MOD_KIND];
    if (kind == DAW_MOD_ENV) {
      m->value = envelope(m, f, (float)DAW_MOD_CR / (float)rate);
      continue;
    }
    if (kind != DAW_MOD_LFO && kind != DAW_MOD_RANDOM) {
      m->value = 0.0f;
      continue;
    }
    if (m->started && m->once != 2) {
      const uint64_t inc = udsp_osc_inc_hz(daw_mod_hz(params, k, bpm), rate);
      const uint64_t to = (uint64_t)m->phase + inc * DAW_MOD_CR;
      if ((to >> 32) && m->once) { /* its one cycle played: held at its end */
        m->once = 2;
        m->phase = UINT32_MAX;
      } else {
        if (to >> 32) { /* a turn passed: the next random step */
          m->from = m->to;
          m->to = next_random(m);
        }
        m->phase = (uint32_t)to;
      }
    }
    m->started = 1;
    float v = kind == DAW_MOD_LFO ? lfo(m, f) : random_at(m, f);
    if (f[DAW_MOD_UNIPOLAR] >= 0.5f) {
      v = (v + 1.0f) * 0.5f;
    }
    m->value = v;
  }
}
