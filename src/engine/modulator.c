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

double daw_mod_div_beats(int division) {
  return DIV_BEATS[division < 0                 ? 0
                   : division >= DAW_MOD_DIVS_N ? DAW_MOD_DIVS_N - 1
                                                : division];
}

const char *const DAW_MOD_RETRIG_LABELS[] = {"off", "on", "once"};
_Static_assert(sizeof DAW_MOD_RETRIG_LABELS / sizeof *DAW_MOD_RETRIG_LABELS ==
                   DAW_MOD_RETRIGS_N,
               "a label per retrigger");

#define TURN 4294967296.0

static float next_random(DAW_MOD_STATE *mod_state) {
  uint32_t x = mod_state->rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  mod_state->rng = x;

  return (float)(int32_t)x * (1.0f / 2147483648.0f);
}

void daw_mods_init(DAW_MODS *mods, uint32_t seed) {
  *mods = (DAW_MODS){0};
  for (int k = 0; k < DAW_RACK_MODS; k++) {
    DAW_MOD_STATE *mod_state = &mods->m[k];
    mod_state->rng = (seed + 0x9e3779b9u * (uint32_t)(k + 1)) | 1u;
    mod_state->from = mod_state->to = next_random(mod_state);
  }
}

static const float *fields(const float *params, int idx) {
  return params + DAW_RACK_MOD(idx, 0);
}

static int div_of(const float *frame) {
  const int d = (int)frame[DAW_MOD_DIV];
  return d < 0 ? 0 : d >= DAW_MOD_DIVS_N ? DAW_MOD_DIVS_N - 1 : d;
}

double daw_mod_hz(const float *params, int idx, double bpm) {
  const float *frame = fields(params, idx);
  if (frame[DAW_MOD_SYNC] >= 0.5f) {
    return (bpm > 0.0 ? bpm : 120.0) / 60.0 / DIV_BEATS[div_of(frame)];
  }

  return frame[DAW_MOD_RATE];
}

void daw_mods_block(DAW_MODS *mods, const float *params,
                    const DAW_TRANSPORT *transport, uint32_t frames,
                    uint32_t ahead) {
  const int playing = transport && transport->playing;
  const int jumped =
      playing && (!mods->was_playing || transport->frame != mods->next_frame);

  mods->was_playing = (uint8_t)playing;
  mods->next_frame = transport ? transport->frame + frames : 0;

  if (!jumped) {
    return;
  }

  for (int k = 0; k < DAW_RACK_MODS; k++) {
    const float *frame = fields(params, k);
    DAW_MOD_STATE *mod_state = &mods->m[k];
    const int kind = (int)frame[DAW_MOD_KIND];

    mod_state->once = 0;
    if (kind == DAW_MOD_OFF || kind == DAW_MOD_ENV ||
        frame[DAW_MOD_SYNC] < 0.5f) {
      continue;
    }

    const double cycles = transport->beat / DIV_BEATS[div_of(frame)];
    const double frac = cycles - (double)(int64_t)cycles;
    const int64_t at = (int64_t)(frac * TURN);
    const int64_t inc = (int64_t)udsp_osc_inc_hz(
        daw_mod_hz(params, k, transport->bpm), transport->rate);
    /* the phase the tick before the block's first had: that tick then
     * steps it to the grid's, `ahead` frames on (a first tick doesn't
     * step) */
    const int64_t back =
        mod_state->started ? (int64_t)ahead - DAW_MOD_CR : ahead;

    mod_state->phase = (uint32_t)(at + back * inc);
  }
}

#define SLOPE_RANGE 6.0f /* c-µdsp's openv.h's: 2^6 between the ends */

/* x (0..1 of a segment) bent by slope: (2^kx - 1) / (2^bend_factor - 1),
 * `bend_factor` the slope's range -- x itself at 0 */
float daw_mod_bend(float x, float slope) {
  const float bend_factor = (slope < -1.0f  ? -1.0f
                             : slope > 1.0f ? 1.0f
                                            : slope) *
                            SLOPE_RANGE;
  if (bend_factor == 0.0f || x <= 0.0f || x >= 1.0f) {
    return x <= 0.0f ? 0.0f : x >= 1.0f ? 1.0f : x;
  }

  return (udsp_exp2f(bend_factor * x) - 1.0f) /
         (udsp_exp2f(bend_factor) - 1.0f);
}

/* where along a segment bent by slope it is at y: bend's inverse */
static float unbend(float y, float slope) {
  const float bend_factor = (slope < -1.0f  ? -1.0f
                             : slope > 1.0f ? 1.0f
                                            : slope) *
                            SLOPE_RANGE;
  if (bend_factor == 0.0f || y <= 0.0f || y >= 1.0f) {
    return y <= 0.0f ? 0.0f : y >= 1.0f ? 1.0f : y;
  }

  return udsp_log2f(1.0f + y * (udsp_exp2f(bend_factor) - 1.0f)) / bend_factor;
}

void daw_mods_note(DAW_MODS *mods, const float *params, int on) {
  if (on) {
    mods->held++;
  }

  else if (mods->held) {
    mods->held--;
  }

  for (int k = 0; k < DAW_RACK_MODS; k++) {
    const float *frame = fields(params, k);
    DAW_MOD_STATE *mod_state = &mods->m[k];
    const int kind = (int)frame[DAW_MOD_KIND];

    if (kind == DAW_MOD_ENV) {
      if (on) {
        mod_state->stage = DAW_ENV_ATTACK;
        mod_state->lin = unbend(mod_state->env, frame[DAW_MOD_A_SLOPE]);
      }

      else if (!mods->held && mod_state->stage != DAW_ENV_IDLE) {
        mod_state->stage = DAW_ENV_RELEASE;
        mod_state->rel = mod_state->lin = mod_state->env;
      }
    }

    else if (on && (kind == DAW_MOD_LFO || kind == DAW_MOD_RANDOM) &&
             frame[DAW_MOD_RETRIG] >= 0.5f) {
      mod_state->phase = 0;
      mod_state->started = 0; /* the tick it's at doesn't step it on */
      mod_state->once = frame[DAW_MOD_RETRIG] >= 1.5f;
    }
  }
}

/* an envelope a tick on: its stage's segment, dt seconds -- lin along it
 * as a line would go, the level from it through the stage's slope */
static float envelope(DAW_MOD_STATE *mod_state, const float *frame, float dt) {
  const float sus = frame[DAW_MOD_SUSTAIN] * 0.01f;
  switch (mod_state->stage) {
  case DAW_ENV_ATTACK:
    mod_state->lin += dt * 1000.0f / frame[DAW_MOD_ATTACK];
    if (mod_state->lin >= 1.0f) {
      mod_state->lin = 1.0f;
      mod_state->stage = DAW_ENV_DECAY;
    }

    mod_state->env = daw_mod_bend(mod_state->lin, frame[DAW_MOD_A_SLOPE]);
    break;
  case DAW_ENV_DECAY:
    mod_state->lin -= (1.0f - sus) * dt * 1000.0f / frame[DAW_MOD_DECAY];
    if (mod_state->lin <= sus) {
      mod_state->lin = sus;
      mod_state->stage = DAW_ENV_SUSTAIN;
    }

    mod_state->env =
        frame[DAW_MOD_D_SLOPE] == 0.0f || sus >= 1.0f
            ? mod_state->lin
            : 1.0f - (1.0f - sus) *
                         daw_mod_bend((1.0f - mod_state->lin) / (1.0f - sus),
                                      frame[DAW_MOD_D_SLOPE]);
    break;
  case DAW_ENV_SUSTAIN:
    mod_state->env = mod_state->lin = sus;
    break;
  case DAW_ENV_RELEASE:
    mod_state->lin -= mod_state->rel * dt * 1000.0f / frame[DAW_MOD_RELEASE];
    if (mod_state->lin <= 0.0f) {
      mod_state->lin = 0.0f;
      mod_state->stage = DAW_ENV_IDLE;
    }

    mod_state->env =
        frame[DAW_MOD_R_SLOPE] == 0.0f || mod_state->rel <= 0.0f
            ? mod_state->lin
            : mod_state->rel *
                  (1.0f - daw_mod_bend(1.0f - mod_state->lin / mod_state->rel,
                                       frame[DAW_MOD_R_SLOPE]));
    break;
  default:
    mod_state->env = mod_state->lin = 0.0f;
    break;
  }

  return mod_state->env;
}

static float lfo(const DAW_MOD_STATE *mod_state, const float *frame) {
  int shape = (int)frame[DAW_MOD_SHAPE];
  shape = shape < 0 || shape >= DAW_MOD_SHAPES_N ? 0 : shape;
  const uint32_t off =
      (uint32_t)(int64_t)(frame[DAW_MOD_PHASE] / 360.0f * TURN);

  if (shape == DAW_MOD_DRAWN) {
    return daw_synth_points_at(frame, DAW_MOD_POINTS,
                               (double)(uint32_t)(mod_state->phase + off) /
                                   TURN);
  }

  const UDSP_LFO lfo = {.shape = (UDSP_LFO_SHAPE)shape,
                        .phase = mod_state->phase + off,
                        .rng = 1};
  return udsp_lfo_value(&lfo);
}

static float random_at(const DAW_MOD_STATE *mod_state, const float *frame) {
  const float smooth = frame[DAW_MOD_SMOOTH] * 0.01f;
  if (smooth <= 0.0f) {
    return mod_state->to;
  }

  float u = (float)((double)mod_state->phase / TURN) / smooth;
  u = u > 1.0f ? 1.0f : u;
  return mod_state->from + (mod_state->to - mod_state->from) * u;
}

void daw_mods_tick(DAW_MODS *mods, const float *params, double bpm,
                   uint32_t rate) {
  mods->ticked = 1;
  for (int k = 0; k < DAW_RACK_MODS; k++) {
    const float *frame = fields(params, k);
    DAW_MOD_STATE *mod_state = &mods->m[k];
    const int kind = (int)frame[DAW_MOD_KIND];

    if (kind == DAW_MOD_ENV) {
      mod_state->value =
          envelope(mod_state, frame, (float)DAW_MOD_CR / (float)rate);
      continue;
    }

    if (kind != DAW_MOD_LFO && kind != DAW_MOD_RANDOM) {
      mod_state->value = 0.0f;
      continue;
    }

    if (mod_state->started && mod_state->once != 2) {
      const uint64_t inc = udsp_osc_inc_hz(daw_mod_hz(params, k, bpm), rate);
      const uint64_t to = (uint64_t)mod_state->phase + inc * DAW_MOD_CR;

      if ((to >> 32) && mod_state->once) {
        /* its one cycle played: held at its end */
        mod_state->once = 2;
        mod_state->phase = UINT32_MAX;
      }

      else {
        if (to >> 32) {
          /* a turn passed: the next random step */
          mod_state->from = mod_state->to;
          mod_state->to = next_random(mod_state);
        }

        mod_state->phase = (uint32_t)to;
      }
    }

    mod_state->started = 1;
    float value = kind == DAW_MOD_LFO ? lfo(mod_state, frame)
                                      : random_at(mod_state, frame);

    if (frame[DAW_MOD_UNIPOLAR] >= 0.5f) {
      value = (value + 1.0f) * 0.5f;
    }

    mod_state->value = value;
  }
}
