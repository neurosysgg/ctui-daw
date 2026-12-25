#include "maximizer.h"

#include "fx/dyn.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR

static const char *const GROUPS[] = {"Limiter"};

static const DAW_PARAM_INFO INFO[MX_PARAMS] = {
    {1, "gain", "dB", 0, 20, 0, LIN, NULL, A, 0, NULL},
    {2, "ceiling", "dB", -20, 0, -0.1f, LIN, NULL, A, 0, "ceil"},
};

/* the model's constants, fitted through the plugin on three songs and
 * the drum / chord material at two levels each (0.93 dB off on their
 * spectra, where a lookahead limiter alone is 1.39 and gain alone 2.42) */
static const UDSP_MAXIM_FIT FIT = {
    .over_db = 0.876f,
    .link = 0.596f,
    .lookahead = 13,
    .release_ms = 7.2f,
    .knee_db = 1.235f,
    .crossover_hz = 1176.0f,
    .weight_lo = 0.880f,
    .weight_hi = 0.477f,
};

typedef struct {
  uint32_t rate;
  float p[MX_PARAMS];
  UDSP_MAXIM m;
  DAW_FX_METER meter; /* the input's peak, the gain: the panel's */
} MX;

static size_t mx_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(MX);
}

static void mx_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  MX *maximizer = state;

  maximizer->rate = setup->rate;
  udsp_maxim_reset(&maximizer->m);
  udsp_maxim_set(&maximizer->m, &FIT, 0.0f, -0.1f, maximizer->rate);
  daw_fx_meter_init(&maximizer->meter);
}

static void mx_set(void *state, uint32_t i, float x) {
  MX *maximizer = state;
  maximizer->p[i] = x;
  udsp_maxim_set(&maximizer->m, &FIT, maximizer->p[MX_GAIN],
                 maximizer->p[MX_CEILING], maximizer->rate);
}

static void mx_render(void *state, float *io, uint32_t frames) {
  MX *maximizer = state;
  daw_fx_meter_peak(&maximizer->meter, io, frames);
  udsp_maxim_stereo(&maximizer->m, io, frames);
}

static const DAW_SPLIT SPLIT = {mx_set, NULL, mx_render, NULL};

static void mx_process(void *state, const DAW_PROCESS *proc) {
  MX *maximizer = state;
  daw_process_split(state, proc, &SPLIT);
  daw_fx_meter_publish(&maximizer->meter,
                       udsp_gain_from_db(-maximizer->m.reduction));
}

static void mx_idle(void *state, uint32_t frames) {
  udsp_maxim_idle(&((MX *)state)->m, frames);
}

static uint32_t mx_latency(const void *state) {
  (void)state;
  return 2 * FIT.lookahead - 1;
}

/* the delay, then the crossover's low pass ringing out (10 ms) */
static uint32_t mx_tail(const void *state) {
  return mx_latency(state) + ((const MX *)state)->rate / 100;
}

static const uint32_t HANDLES[] = {MX_CEILING};
static const DAW_PICTURE PICTURES[] = {
    {0, DAW_PICTURE_TRANSFER, 0, 1, HANDLES, N(HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_maximizer_type = {
    .id = "daw.maximizer",
    .name = "Mastering Limiter",
    .role = DAW_ROLE_EFFECT,
    .n_params = MX_PARAMS,
    .params = INFO,
    .size = mx_size,
    .init = mx_init,
    .set_param = mx_set,
    .process = mx_process,
    .latency = mx_latency,
    .tail = mx_tail,
    .idle = mx_idle,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};

void daw_maximizer_read(const void *state, DAW_DYN_READING *out) {
  daw_fx_meter_read(&((const MX *)state)->meter, &out->level, &out->gain,
                    &out->blocks);
}

/* its gain into the ceiling (the soft clip's knee under it left out) */
float daw_maximizer_curve(const float *params, float in_db) {
  const float x = in_db + params[MX_GAIN];
  return x < params[MX_CEILING] ? x : params[MX_CEILING];
}
