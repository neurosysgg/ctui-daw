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

static size_t rackmix_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(RACKMIX);
}

static void rackmix_set(void *st, uint32_t i, float v) {
  RACKMIX *m = st;
  if (i == RACKMIX_MIX) {
    m->mix = v * 0.01f;
  } else if (i == RACKMIX_GAIN) {
    m->gain = daw_fx_db(v);
  }
  daw_fx_glide(&m->wet, m->gain * m->mix, m->live);
  daw_fx_glide(&m->dry, m->gain * (1.0f - m->mix), m->live);
}

static void rackmix_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  RACKMIX *m = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  m->mix = m->gain = 1.0f;
  udsp_smooth_init(&m->wet, 1.0f, f);
  udsp_smooth_init(&m->dry, 0.0f, f);
}

static void rackmix_render(void *st, float *io, uint32_t frames) {
  RACKMIX *m = st;
  const float *dry = m->dry_in ? m->dry_in + (io - m->io) : NULL;
  if (udsp_smooth_settled(&m->wet) && udsp_smooth_settled(&m->dry)) {
    const float w = m->wet.value, d = m->dry.value;
    if (dry && d != 0.0f) {
      for (uint32_t i = 0; i < 2 * frames; i++) {
        io[i] = io[i] * w + dry[i] * d;
      }
    } else if (w != 1.0f) {
      for (uint32_t i = 0; i < 2 * frames; i++) {
        io[i] *= w;
      }
    } /* else at unity: io as it is */
    return;
  }
  for (uint32_t i = 0; i < frames; i++) {
    const float w = udsp_smooth_next(&m->wet), d = udsp_smooth_next(&m->dry);
    io[2 * i] = io[2 * i] * w + (dry ? dry[2 * i] * d : 0.0f);
    io[2 * i + 1] = io[2 * i + 1] * w + (dry ? dry[2 * i + 1] * d : 0.0f);
  }
}

static const DAW_SPLIT SPLIT_AT = {rackmix_set, NULL, rackmix_render, NULL};

static void rackmix_process(void *st, const DAW_PROCESS *p) {
  RACKMIX *m = st;
  const DAW_BUS *dry = daw_process_input(p, 1);
  m->live = 1;
  m->io = p->io;
  m->dry_in = dry ? dry->data : NULL;
  daw_process_split(st, p, &SPLIT_AT);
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
