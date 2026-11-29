#include "receive.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* -70 dB: silence, as the Utility's */
#define FLOOR_DB -70.0f

static const DAW_PARAM_INFO INFO[RECEIVE_PARAMS] = {
    {1, "gain", "dB", FLOOR_DB, 24.0f, 0.0f, DAW_SCALE_LINEAR, NULL, 0, 0,
     NULL},
};

static const DAW_BUS_INFO INPUTS[] = {
    {"Main", DAW_BUS_MAIN, 2, DAW_BUS_DEFAULT_ACTIVE},
    {"Source", DAW_BUS_AUX, 2, 0},
};

typedef struct {
  int live;
  UDSP_SMOOTH gain;      /* linear */
  const float *io, *src; /* the block's start, its source's */
} RECEIVE;

static size_t receive_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(RECEIVE);
}

static void receive_set(void *st, uint32_t i, float v) {
  RECEIVE *r = st;
  if (i == RECEIVE_GAIN) {
    daw_fx_glide(&r->gain, v <= FLOOR_DB ? 0.0f : daw_fx_db(v), r->live);
  }
}

static void receive_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  RECEIVE *r = st;
  udsp_smooth_init(&r->gain, 1.0f, daw_fx_smooth_frames(s->rate));
}

static void receive_render(void *st, float *io, uint32_t frames) {
  RECEIVE *r = st;
  const float *src = r->src ? r->src + (io - r->io) : NULL;
  if (!src) {
    return;
  }
  if (udsp_smooth_settled(&r->gain)) {
    const float g = r->gain.value;
    if (g != 0.0f) {
      for (uint32_t i = 0; i < 2 * frames; i++) {
        io[i] += src[i] * g;
      }
    }
    return;
  }
  for (uint32_t i = 0; i < frames; i++) {
    const float g = udsp_smooth_next(&r->gain);
    io[2 * i] += src[2 * i] * g;
    io[2 * i + 1] += src[2 * i + 1] * g;
  }
}

static const DAW_SPLIT SPLIT_AT = {receive_set, NULL, receive_render, NULL};

static void receive_process(void *st, const DAW_PROCESS *p) {
  RECEIVE *r = st;
  const DAW_BUS *src = daw_process_input(p, 1);
  r->live = 1;
  r->io = p->io;
  r->src = src ? src->data : NULL;
  daw_process_split(st, p, &SPLIT_AT);
}

const DAW_DEVICE_TYPE daw_receive_type = {
    .id = "daw.receive",
    .name = "Receive",
    .role = DAW_ROLE_EFFECT,
    .n_params = N(INFO),
    .params = INFO,
    .size = receive_size,
    .init = receive_init,
    .set_param = receive_set,
    .process = receive_process,
    .inputs = INPUTS,
    .n_inputs = N(INPUTS),
};
