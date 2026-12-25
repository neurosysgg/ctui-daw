#include "rackmix.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* the same ids and ranges as the effect rack's (devices.c) */
static const DAW_PARAM_INFO INFO[RACKMIX_PARAMS] = {
    {2000, "dry/wet", "%", 0.0f, 100.0f, 100.0f, DAW_SCALE_LINEAR, NULL, 0, 0,
     NULL},
    {2001, "gain", "dB", -70.0f, 24.0f, 0.0f, DAW_SCALE_LINEAR, NULL, 0, 0,
     NULL},
};

static const DAW_BUS_INFO INPUTS[] = {
    {"Main", DAW_BUS_MAIN, 2, DAW_BUS_DEFAULT_ACTIVE},
    {"Dry", DAW_BUS_AUX, 2, 0},
};

typedef struct {
  int live;
  float mix, gain;          /* 0..1, linear */
  UDSP_SMOOTH wet, dry;     /* gain * mix, gain * (1 - mix) */
  const float *io, *dry_in; /* the block's start, its dry input's */
} RACKMIX;

static size_t rackmix_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(RACKMIX);
}

static void rackmix_set(void *state, uint32_t i, float value) {
  RACKMIX *rackmix = state;
  if (i == RACKMIX_MIX) {
    rackmix->mix = value * 0.01f;
  }

  else if (i == RACKMIX_GAIN) {
    rackmix->gain = daw_fx_db(value);
  }

  daw_fx_glide(&rackmix->wet, rackmix->gain * rackmix->mix, rackmix->live);
  daw_fx_glide(&rackmix->dry, rackmix->gain * (1.0f - rackmix->mix),
               rackmix->live);
}

static void rackmix_init(void *state, const DAW_SETUP *setup,
                         const void *data) {
  (void)data;
  RACKMIX *rackmix = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  rackmix->mix = rackmix->gain = 1.0f;
  udsp_smooth_init(&rackmix->wet, 1.0f, frames);
  udsp_smooth_init(&rackmix->dry, 0.0f, frames);
}

static void rackmix_render(void *state, float *io, uint32_t frames) {
  RACKMIX *rackmix = state;
  const float *dry =
      rackmix->dry_in ? rackmix->dry_in + (io - rackmix->io) : NULL;

  if (udsp_smooth_settled(&rackmix->wet) &&
      udsp_smooth_settled(&rackmix->dry)) {
    const float w = rackmix->wet.value;
    const float depth = rackmix->dry.value;

    if (dry && depth != 0.0f) {
      for (uint32_t i = 0; i < 2 * frames; i++) {
        io[i] = io[i] * w + dry[i] * depth;
      }
    }

    else if (w != 1.0f) {
      for (uint32_t i = 0; i < 2 * frames; i++) {
        io[i] *= w;
      }
    } /* else at unity: io as it is */

    return;
  }

  for (uint32_t i = 0; i < frames; i++) {
    const float w = udsp_smooth_next(&rackmix->wet);
    const float depth = udsp_smooth_next(&rackmix->dry);

    io[2 * i] = io[2 * i] * w + (dry ? dry[2 * i] * depth : 0.0f);
    io[2 * i + 1] = io[2 * i + 1] * w + (dry ? dry[2 * i + 1] * depth : 0.0f);
  }
}

static const DAW_SPLIT SPLIT_AT = {rackmix_set, NULL, rackmix_render, NULL};

static void rackmix_process(void *state, const DAW_PROCESS *proc) {
  RACKMIX *rackmix = state;
  const DAW_BUS *dry = daw_process_input(proc, 1);

  rackmix->live = 1;
  rackmix->io = proc->io;
  rackmix->dry_in = dry ? dry->data : NULL;
  daw_process_split(state, proc, &SPLIT_AT);
}

const DAW_DEVICE_TYPE daw_rackmix_type = {
    .id = "daw.rackmix",
    .name = "Rack mix",
    .role = DAW_ROLE_EFFECT,
    .n_params = N(INFO),
    .params = INFO,
    .size = rackmix_size,
    .init = rackmix_init,
    .set_param = rackmix_set,
    .process = rackmix_process,
    .inputs = INPUTS,
    .n_inputs = N(INPUTS),
};
