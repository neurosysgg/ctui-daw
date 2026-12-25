#include "external.h"

#include "engine/midisend.h"
#include "fx/gain.h"
#include "synth/smooth.h"

enum { EX_CHANNEL, EX_GAIN, EX_LATENCY, EX_PARAMS };

static const DAW_PARAM_INFO EX_INFO[EX_PARAMS] = {
    {1, "channel", "", 1, 16, 1, DAW_SCALE_INT, NULL, 0, 0, "chan"},
    {2, "gain", "dB", -36, 36, 0, DAW_SCALE_LINEAR, NULL, DAW_PARAM_AUTOMATE, 0,
     NULL},
    {3, "hardware latency", "ms", 0, 500, 0, DAW_SCALE_LINEAR, NULL, 0, 0,
     "latency"},
};

#define EX_GLIDE_MS 20

typedef struct {
  DAW_MIDISEND send;
  UDSP_SMOOTH gain;
  uint32_t latency; /* frames */
} EX;

static size_t ex_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(EX);
}

static void ex_set(void *state, uint32_t index, float value) {
  EX *x = state;
  if (index == EX_CHANNEL) {
    daw_midisend_channel(&x->send, value);
  }

  else if (index == EX_GAIN) {
    udsp_smooth_to(&x->gain, udsp_db_gain(value));
  }

  else if (index == EX_LATENCY) {
    const double f = (double)value * x->send.rate / 1000.0;
    x->latency = f > 0 ? (uint32_t)(f + 0.5) : 0;
  }
}

static void ex_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  EX *x = state;

  daw_midisend_init(&x->send, setup->rate);
  udsp_smooth_init(&x->gain, 1.0f, x->send.rate * EX_GLIDE_MS / 1000);
}

static void ex_process(void *state, const DAW_PROCESS *proc) {
  EX *x = state;
  /* the parameters at their offsets (the gain gliding from the block's
   * start), the notes out at once */
  daw_midisend_block(&x->send, proc, EX_CHANNEL, ex_set, x, NULL);

  if (udsp_smooth_settled(&x->gain) && x->gain.value == 1.0f) {
    return;
  }

  for (uint32_t k = 0; k < proc->frames; k++) {
    const float gain = udsp_smooth_next(&x->gain);
    proc->io[2 * k] *= gain;
    proc->io[2 * k + 1] *= gain;
  }
}

static uint32_t ex_latency(const void *state) {
  return ((const EX *)state)->latency;
}

const DAW_DEVICE_TYPE daw_external_type = {
    .id = "daw.external",
    .name = "External Instrument",
    .role = DAW_ROLE_INSTRUMENT,
    .n_params = EX_PARAMS,
    .params = EX_INFO,
    .size = ex_size,
    .init = ex_init,
    .set_param = ex_set,
    .process = ex_process,
    .latency = ex_latency,
    .sends_midi = 1,
    .takes_audio = 1,
};
