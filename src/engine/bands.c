#include "bands.h"

#include <string.h>

#include "fx/dyn.h"
#include "fx/xover.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define SPLIT(k, hz)                                                           \
  {10 + (k),      "split " #k, "Hz", 20.0f, 20000.0f, hz,                      \
   DAW_SCALE_LOG, NULL,        0,    0,     NULL}
/* the same ids and ranges as the effect rack's (devices.c) */
static const DAW_PARAM_INFO INFO[] = {
    SPLIT(1, 120.0f),
    SPLIT(2, 2500.0f),
    SPLIT(3, 6000.0f),
    SPLIT(4, 12000.0f),
    {20, "bands", "", 1.0f, DAW_RACK_BANDS_MAX, 1.0f, DAW_SCALE_INT, NULL,
     DAW_PARAM_HIDDEN, 0, NULL},
    {21, "12 dB", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_TOGGLE, NULL,
     DAW_PARAM_HIDDEN, 0, NULL},
};

typedef struct {
  uint32_t rate, pos, at;
  int live, bands, lr2;
  const float *io; /* the block's start: where a render's piece is */
  UDSP_XOVER x;
  UDSP_SMOOTH split[DAW_BANDS_N]; /* octaves over 1 kHz: an even glide */
  float band[DAW_RACK_BANDS_MAX][2 * DAW_MAX_BLOCK];
} BANDS;

static size_t bands_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(BANDS);
}

static void bands_xover(BANDS *b) {
  float hz[DAW_BANDS_N];
  for (int k = 0; k < DAW_BANDS_N; k++) {
    hz[k] = 1000.0f * udsp_exp2f(b->split[k].value);
    hz[k] = k && hz[k] < hz[k - 1] ? hz[k - 1] : hz[k]; /* crossed: held */
  }
  if (b->lr2) {
    udsp_xover_set_lr2(&b->x, b->bands, hz, b->rate);
  } else {
    udsp_xover_set(&b->x, b->bands, hz, b->rate);
  }
}

static void bands_set(void *st, uint32_t i, float v) {
  BANDS *b = st;
  if (i == DAW_BANDS_N) {
    b->bands = (int)v;
  } else if (i == DAW_BANDS_N + 1) {
    b->lr2 = v >= 0.5f;
  } else if (i < DAW_BANDS_N) {
    daw_fx_glide(&b->split[i], udsp_log2f(v * 0.001f), b->live);
  }
  if (!b->live || i >= DAW_BANDS_N) {
    bands_xover(b);
  }
}

static void bands_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  BANDS *b = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  b->rate = s->rate;
  b->bands = 1;
  udsp_xover_reset(&b->x);
  for (int k = 0; k < DAW_BANDS_N; k++) {
    udsp_smooth_init(&b->split[k], 0.0f, f);
  }
}

static int settled(const BANDS *b) {
  for (int k = 0; k < b->bands - 1; k++) {
    if (!udsp_smooth_settled(&b->split[k])) {
      return 0;
    }
  }
  return 1;
}

static void bands_render(void *st, float *io, uint32_t frames) {
  BANDS *b = st;
  b->at = (uint32_t)((io - b->io) / 2);
  while (frames) {
    if (b->pos == 0 && !settled(b)) {
      for (int k = 0; k < DAW_BANDS_N; k++) {
        udsp_smooth_skip(&b->split[k], DAW_FX_STEP);
      }
      bands_xover(b);
    }
    /* settled, the rest at once: the same bits as a period at a time */
    const uint32_t n = settled(b) ? frames : daw_fx_chunk(b->pos, frames);
    float *out[DAW_RACK_BANDS_MAX];
    for (int k = 0; k < DAW_RACK_BANDS_MAX; k++) {
      out[k] = b->band[k] + (size_t)b->at * 2;
    }
    udsp_xover_split(&b->x, io, out, n);
    io += 2 * n;
    b->at += n;
    frames -= n;
    b->pos = (b->pos + n) % DAW_FX_STEP;
  }
}

static const DAW_SPLIT SPLIT_AT = {bands_set, NULL, bands_render};

static void bands_process(void *st, const DAW_PROCESS *p) {
  BANDS *b = st;
  b->live = 1;
  b->io = p->io;
  daw_process_split(st, p, &SPLIT_AT);
}

const float *daw_bands_out(const void *st, uint32_t k) {
  const BANDS *b = st;
  return b->band[k < DAW_RACK_BANDS_MAX ? k : 0];
}

const DAW_DEVICE_TYPE daw_bands_type = {
    .id = "daw.bands",
    .name = "Bands",
    .role = DAW_ROLE_EFFECT,
    .n_params = N(INFO),
    .params = INFO,
    .size = bands_size,
    .init = bands_init,
    .set_param = bands_set,
    .process = bands_process,
};
