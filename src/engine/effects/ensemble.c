#include "ensemble.h"

#include <math.h>

#include "fx/line.h"
#include "synth/lfo.h"
#include "synth/osc.h"

#include "fx.h"

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LIST DAW_SCALE_LIST

static const char *const MOTIONS[] = {"symmetric", "random"};

static const DAW_PARAM_INFO INFO[ENS_PARAMS] = {
    {1, "voices", "", 1, DAW_ENSEMBLE_VOICES, 6, LIN, NULL, A, 0, NULL},
    {2, "detune", "%", 0, 100, 25, LIN, NULL, A, 0, NULL},
    {3, "spread", "%", 0, 100, 50, LIN, NULL, A, 0, NULL},
    {4, "motion", "", 0, 1, 0, LIST, MOTIONS, A, 0, NULL},
    {5, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, 0, "mix"},
};

#define ENS_RUN 32

typedef struct {
  uint32_t rate;
  int live, voices, random;
  uint32_t centre; /* frames: the latency, the dry's delay */
  float span;      /* frames either way */
  UDSP_SMOOTH spread, mix;
  UDSP_LFO path[DAW_ENSEMBLE_VOICES]; /* symmetric: the pairs' the first 8 */
  UDSP_LINE line[2];
  float mem[]; /* the lines' */
} ENS;

static uint32_t ens_line(uint32_t rate) {
  const float most = DAW_ENSEMBLE_CENTRE_MS + DAW_ENSEMBLE_SPAN_MS;
  return udsp_line_size((uint32_t)(most * (float)rate / 1000.0f) + 4);
}

static size_t ens_size(const DAW_SETUP *setup) {
  return sizeof(ENS) + 2 * (size_t)ens_line(setup->rate) * sizeof(float);
}

static void ens_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  ENS *ensemble = state;
  const uint32_t line_len = ens_line(setup->rate);
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  ensemble->rate = setup->rate;
  ensemble->centre =
      (uint32_t)(DAW_ENSEMBLE_CENTRE_MS * (float)setup->rate / 1000.0f + 0.5f);
  ensemble->span = DAW_ENSEMBLE_SPAN_MS * (float)setup->rate / 1000.0f;
  udsp_line_init(&ensemble->line[0], ensemble->mem, line_len);
  udsp_line_init(&ensemble->line[1], ensemble->mem + line_len, line_len);
  udsp_smooth_init(&ensemble->spread, 0.5f, frames);
  udsp_smooth_init(&ensemble->mix, 1.0f, frames);
  ensemble->voices = 6;

  /* every path its own seed, and somewhere else along its turn: the
   * voices start on the move, apart */
  for (uint32_t k = 0; k < DAW_ENSEMBLE_VOICES; k++) {
    udsp_lfo_init(&ensemble->path[k], UDSP_LFO_SMOOTH, 0x9e3779b9u * (k + 1));
    ensemble->path[k].phase = 0x61c88647u * k;
  }
}

static void ens_set(void *state, uint32_t i, float x) {
  ENS *ensemble = state;
  switch (i) {
  case ENS_VOICES: {
    const int value = (int)(x + 0.5f);
    ensemble->voices = value < 2                     ? 2
                       : value > DAW_ENSEMBLE_VOICES ? DAW_ENSEMBLE_VOICES
                                                     : value;
    break;
  }

  case ENS_DETUNE: {
    const float depth = x * 0.01f;
    const uint32_t inc = udsp_osc_inc_hz(
        (1.0f + 20.0f * depth * depth) / DAW_ENSEMBLE_TURN_S, ensemble->rate);

    for (int k = 0; k < DAW_ENSEMBLE_VOICES; k++) {
      ensemble->path[k].inc = inc;
    }

    break;
  }

  case ENS_SPREAD:
    daw_fx_glide(&ensemble->spread, x * 0.01f, ensemble->live);
    break;
  case ENS_MOTION:
    ensemble->random = x >= 0.5f;
    break;
  default:
    daw_fx_glide(&ensemble->mix, x * 0.01f, ensemble->live);
    break;
  }
}

/* a path's `count` values, a frame on each */
static void path_run(UDSP_LFO *lfo, float *out, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    udsp_lfo_advance(lfo, 1);
    out[i] = udsp_lfo_value(lfo);
  }
}

/* `count` frames (up to ENS_RUN): every read reaches back before the run (the
 * centre less the span: 4.3 ms), so the run's reads first, its pushes
 * after */
static void ens_run(ENS *ensemble, float *io, uint32_t count) {
  const int voices = ensemble->voices;
  const int paths = ensemble->random ? voices : (voices + 1) / 2;
  /* zeroed: the sines and paths fill all of a run, the analyzers can't
   * see `count`'s bound */
  float spectrum[ENS_RUN];
  float mix[ENS_RUN];
  float near[ENS_RUN] = {0};
  float far[ENS_RUN] = {0};
  float val[DAW_ENSEMBLE_VOICES][ENS_RUN] = {{0}};

  udsp_smooth_render(&ensemble->spread, spectrum, count);
  udsp_smooth_render(&ensemble->mix, mix, count);

  /* the equal-power law: a side's gain cos (pi / 4 (1 -+ spread)) */
  for (uint32_t i = 0; i < count; i++) {
    far[i] = (1.0f - spectrum[i]) * 0.125f;
    near[i] = far[i] + 0.25f;
  }

  udsp_osc_sines(near, near, count);
  udsp_osc_sines(far, far, count);
  const float gain = sqrtf(2.0f / (float)voices);
  const float mid = sqrtf(1.0f / (float)voices);

  for (int k = 0; k < paths; k++) {
    path_run(&ensemble->path[k], val[k], count);
  }

  float wet[2][ENS_RUN] = {{0}};
  float delay[ENS_RUN];
  float tap[ENS_RUN];

  for (int value = 0; value < voices; value++) {
    const int pair = value / 2;
    const int odd = value & 1;
    const float *params = val[ensemble->random ? value : pair];
    const float span =
        ensemble->random || !odd ? ensemble->span : -ensemble->span;
    const float sign = pair & 1 ? -gain : gain;

    for (uint32_t i = 0; i < count; i++) {
      delay[i] = (float)ensemble->centre + span * params[i];
    }

    for (int ch = 0; ch < 2; ch++) {
      udsp_line_reads(&ensemble->line[ch], delay, tap, count);
      /* even voices lean right, odd ones left; an odd count's first in
       * the middle */
      const float *side = (ch == 0) == (odd != 0) ? near : far;

      if (voices & 1 && value == 0) {
        for (uint32_t i = 0; i < count; i++) {
          wet[ch][i] += mid * tap[i];
        }
      }

      else {
        for (uint32_t i = 0; i < count; i++) {
          wet[ch][i] += sign * side[i] * tap[i];
        }
      }
    }
  }

  for (uint32_t i = 0; i < count; i++) {
    delay[i] = (float)ensemble->centre;
  }

  for (int ch = 0; ch < 2; ch++) {
    float x[ENS_RUN] = {0};
    udsp_line_reads(&ensemble->line[ch], delay, tap, count);

    for (uint32_t i = 0; i < count; i++) {
      x[i] = io[2 * i + ch];
      io[2 * i + ch] = tap[i] * (1.0f - mix[i]) + wet[ch][i] * mix[i];
    }

    udsp_line_write(&ensemble->line[ch], x, count);
  }
}

static void ens_render(void *state, float *io, uint32_t frames) {
  while (frames) {
    const uint32_t part = frames < ENS_RUN ? frames : ENS_RUN;
    ens_run(state, io, part);
    io += 2 * part;
    frames -= part;
  }
}

static const DAW_SPLIT ENS_SPLIT = {ens_set, NULL, ens_render, NULL};

static void ens_process(void *state, const DAW_PROCESS *proc) {
  ((ENS *)state)->live = 1;
  daw_process_split(state, proc, &ENS_SPLIT);
}

static uint32_t ens_latency(const void *state) {
  return ((const ENS *)state)->centre;
}

/* the latest voice's last echo */
static uint32_t ens_tail(const void *state) {
  const ENS *ensemble = state;
  return ensemble->centre + (uint32_t)ensemble->span + 4;
}

const DAW_DEVICE_TYPE daw_ensemble_type = {
    .id = "daw.ensemble",
    .name = "Ensemble",
    .role = DAW_ROLE_EFFECT,
    .n_params = ENS_PARAMS,
    .params = INFO,
    .size = ens_size,
    .init = ens_init,
    .set_param = ens_set,
    .process = ens_process,
    .latency = ens_latency,
    .tail = ens_tail,
};
