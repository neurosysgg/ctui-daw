#include "eq8.h"

#include <string.h>

#include "fx/eq.h"
#include "fx/gain.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

static const char *const GROUPS[] = {"1", "2", "3", "4",  "5",
                                     "6", "7", "8", "Out"};

/* c-µdsp's UDSP_EQ_SHAPE, in its order */
static const char *const SHAPES[] = {
    "cut 48",  "cut 12",  "low shelf",  "bell",      "notch",      "high shelf",
    "hcut 12", "hcut 48", "band pass",  "matched",   "lo shelf m", "hi shelf m",
    "cut 6",   "hcut 6",  "lo shelf 6", "hi shelf 6"};
_Static_assert(sizeof SHAPES / sizeof *SHAPES == UDSP_EQ_SHAPES,
               "a name for each of c-udsp's shapes");

#define A DAW_PARAM_AUTOMATE

/* band b's five (shown as n = b + 1); ids 1 + 5 b + k, never renumbered */
#define BAND(band, num, on, shape, hz)                                         \
  {1 + 5 * (band),                                                             \
   "band" #num " on",                                                          \
   "",                                                                         \
   0,                                                                          \
   1,                                                                          \
   on,                                                                         \
   DAW_SCALE_TOGGLE,                                                           \
   NULL,                                                                       \
   A,                                                                          \
   band,                                                                       \
   "on"},                                                                      \
      {2 + 5 * (band), "band" #num " shape", "",     0, UDSP_EQ_SHAPES - 1,    \
       shape,          DAW_SCALE_LIST,       SHAPES, A, band,                  \
       "shape"},                                                               \
      {3 + 5 * (band),                                                         \
       "band" #num " freq",                                                    \
       "Hz",                                                                   \
       10,                                                                     \
       22000,                                                                  \
       hz,                                                                     \
       DAW_SCALE_LOG,                                                          \
       NULL,                                                                   \
       A,                                                                      \
       band,                                                                   \
       "freq"},                                                                \
      {4 + 5 * (band),                                                         \
       "band" #num " gain",                                                    \
       "dB",                                                                   \
       -18,                                                                    \
       18,                                                                     \
       0,                                                                      \
       DAW_SCALE_LINEAR,                                                       \
       NULL,                                                                   \
       A,                                                                      \
       band,                                                                   \
       "gain"},                                                                \
      {5 + 5 * (band),                                                         \
       "band" #num " q",                                                       \
       "",                                                                     \
       0.1f,                                                                   \
       18,                                                                     \
       0.71f,                                                                  \
       DAW_SCALE_LOG,                                                          \
       NULL,                                                                   \
       A,                                                                      \
       band,                                                                   \
       "q"}

/* the bands' defaults: Ableton's spread, the cuts off */
static const DAW_PARAM_INFO PARAMS[EQ8_PARAMS] = {
    BAND(0, 1, 0, UDSP_EQ_LOW_CUT_48, 30),
    BAND(1, 2, 1, UDSP_EQ_LOW_SHELF, 100),
    BAND(2, 3, 1, UDSP_EQ_BELL, 250),
    BAND(3, 4, 1, UDSP_EQ_BELL, 800),
    BAND(4, 5, 1, UDSP_EQ_BELL, 2500),
    BAND(5, 6, 1, UDSP_EQ_BELL, 6000),
    BAND(6, 7, 1, UDSP_EQ_HIGH_SHELF, 10000),
    BAND(7, 8, 0, UDSP_EQ_HIGH_CUT_48, 18000),
    {41, "scale", "%", -100, 200, 100, DAW_SCALE_LINEAR, NULL, A, 8, NULL},
    {42, "output", "dB", -24, 24, 0, DAW_SCALE_LINEAR, NULL, A, 8, NULL},
};

typedef struct {
  int on, shape;
  UDSP_SMOOTH freq, gain, q;
  UDSP_EQ_BAND f;
} BAND;

typedef struct {
  uint32_t rate;
  uint32_t pos; /* the control period's frame, from the instance's start */
  int live;
  BAND band[EQ8_BANDS];
  UDSP_SMOOTH scale, out; /* scale a fraction, out a gain */
  DAW_MON_TAP tap;        /* what it puts out, for its spectrum */
} EQ8;

static size_t eq8_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(EQ8);
}

static void eq8_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  EQ8 *eq = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  eq->rate = setup->rate;
  for (int band = 0; band < EQ8_BANDS; band++) {
    udsp_smooth_init(&eq->band[band].freq, 1000.0f, frames);
    udsp_smooth_init(&eq->band[band].gain, 0.0f, frames);
    udsp_smooth_init(&eq->band[band].q, 0.71f, frames);
    udsp_eq_reset(&eq->band[band].f);
  }

  udsp_smooth_init(&eq->scale, 1.0f, frames);
  udsp_smooth_init(&eq->out, 1.0f, frames);
}

static void tune(EQ8 *eq, int band) {
  BAND *other_band = &eq->band[band];
  udsp_eq_set(&other_band->f, (UDSP_EQ_SHAPE)other_band->shape,
              other_band->freq.value, other_band->q.value,
              other_band->gain.value * eq->scale.value, eq->rate);
}

static void eq8_set(void *state, uint32_t i, float x) {
  EQ8 *eq = state;
  if (i == EQ8_SCALE) {
    daw_fx_glide(&eq->scale, x * 0.01f, eq->live);
  }

  else if (i == EQ8_OUTPUT) {
    daw_fx_glide(&eq->out, daw_fx_db(x), eq->live);
  }

  else {
    BAND *band = &eq->band[i / EQ8_PER_BAND];
    switch (i % EQ8_PER_BAND) {
    case EQ8_ON:
      /* back on: from rest, not from whatever it last held */
      if (!band->on && x >= 0.5f) {
        udsp_eq_reset(&band->f);
      }

      band->on = x >= 0.5f;
      break;
    case EQ8_SHAPE:
      band->shape = (int)x;
      break;
    case EQ8_FREQ:
      daw_fx_glide(&band->freq, x, eq->live);
      break;
    case EQ8_GAIN:
      daw_fx_glide(&band->gain, x, eq->live);
      break;
    default:
      daw_fx_glide(&band->q, x, eq->live);
      break;
    }
  }

  /* playing, a glide reaches the filters a period at a time (render);
   * a shape at once */
  if (!eq->live && i != EQ8_OUTPUT) {
    for (int b = 0; b < EQ8_BANDS; b++) {
      tune(eq, b);
    }
  }

  else if (i < EQ8_SCALE && i % EQ8_PER_BAND == EQ8_SHAPE) {
    tune(eq, (int)(i / EQ8_PER_BAND));
  }
}

static int band_moving(const EQ8 *eq, const BAND *band) {
  return !udsp_smooth_settled(&band->freq) ||
         !udsp_smooth_settled(&band->gain) || !udsp_smooth_settled(&band->q) ||
         !udsp_smooth_settled(&eq->scale);
}

/* a bell or a shelf at 0 dB, settled, passes its input as it is (m0 1,
 * m1 = m2 = 0): skipped */
static int band_flat(const EQ8 *eq, const BAND *band) {
  const int gains = band->shape == UDSP_EQ_BELL ||
                    band->shape == UDSP_EQ_LOW_SHELF ||
                    band->shape == UDSP_EQ_HIGH_SHELF;
  return gains && band->gain.value * eq->scale.value == 0.0f &&
         !band_moving(eq, band) && band->f.ramp == 0;
}

/* nothing gliding or ramping: the periods' updates would change nothing */
static int eq8_quiet(const EQ8 *eq) {
  if (!udsp_smooth_settled(&eq->scale) || !udsp_smooth_settled(&eq->out)) {
    return 0;
  }

  for (int band = 0; band < EQ8_BANDS; band++) {
    if (band_moving(eq, &eq->band[band]) || eq->band[band].f.ramp) {
      return 0;
    }
  }

  return 1;
}

static void eq8_render(void *state, float *io, uint32_t frames) {
  EQ8 *eq = state;
  while (frames) {
    if (eq->pos == 0) {
      /* a glide moves the coefficients a period at a time, ramping
       * them across it to where the values are at its end */
      int moving[EQ8_BANDS];
      for (int band = 0; band < EQ8_BANDS; band++) {
        moving[band] = band_moving(eq, &eq->band[band]);
      }

      for (int band = 0; band < EQ8_BANDS; band++) {
        if (moving[band]) {
          udsp_smooth_skip(&eq->band[band].freq, DAW_FX_STEP);
          udsp_smooth_skip(&eq->band[band].gain, DAW_FX_STEP);
          udsp_smooth_skip(&eq->band[band].q, DAW_FX_STEP);
        }
      }

      udsp_smooth_skip(&eq->scale, DAW_FX_STEP);
      for (int band = 0; band < EQ8_BANDS; band++) {
        if (moving[band]) {
          BAND *other_band = &eq->band[band];
          UDSP_EQ_BAND to;
          udsp_eq_set(&to, (UDSP_EQ_SHAPE)other_band->shape,
                      other_band->freq.value, other_band->q.value,
                      other_band->gain.value * eq->scale.value, eq->rate);
          udsp_eq_ramp(&other_band->f, &to, DAW_FX_STEP);
        }
      }
    }

    /* settled, the rest at once: the same bits as a period at a time */
    const uint32_t idx = eq8_quiet(eq) ? frames : daw_fx_chunk(eq->pos, frames);
    UDSP_EQ_BAND *on[EQ8_BANDS];
    int count = 0;

    for (int band = 0; band < EQ8_BANDS; band++) {
      BAND *other_band = &eq->band[band];
      if (other_band->on && !band_flat(eq, other_band)) {
        on[count++] = &other_band->f;
      }
    }

    udsp_eq_chain(on, count, io, idx);
    uint32_t i = 0;

    for (; i < idx && !udsp_smooth_settled(&eq->out); i++) {
      const float gain = udsp_smooth_next(&eq->out);
      io[2 * i] *= gain;
      io[2 * i + 1] *= gain;
    }

    if (eq->out.value != 1.0f) {
      udsp_gain_stereo(io + 2 * i, idx - i, eq->out.value, eq->out.value);
    }

    io += 2 * idx;
    frames -= idx;
    eq->pos = (uint32_t)((eq->pos + idx) % DAW_FX_STEP);
  }
}

static const DAW_SPLIT SPLIT = {eq8_set, NULL, eq8_render, NULL};

static void eq8_process(void *state, const DAW_PROCESS *proc) {
  EQ8 *eq = state;
  eq->live = 1;
  daw_process_split(state, proc, &SPLIT);
  daw_mon_tap_write(&eq->tap, proc->io, proc->frames);
}

DAW_MON_TAP *daw_eq8_tap(const void *state) {
  return &((EQ8 *)(uintptr_t)state)->tap;
}

static void eq8_idle(void *state, uint32_t frames) {
  EQ8 *eq = state;
  eq->pos = (uint32_t)((eq->pos + frames) % DAW_FX_STEP);
}

/* a high Q at a low frequency rings for a while: Q / (pi f) seconds to
 * fall by e, a generous bound */
static uint32_t eq8_tail(const void *state) {
  const EQ8 *eq = state;
  return eq->rate / 2;
}

float daw_eq8_curve(const float *params, float hz, uint32_t rate) {
  float gain = daw_fx_db(params[EQ8_OUTPUT]);
  for (int b = 0; b < EQ8_BANDS; b++) {
    const float *p = params + EQ8_BAND(b);
    if (p[EQ8_ON] < 0.5f) {
      continue;
    }

    UDSP_EQ_BAND eq_band;
    udsp_eq_set(&eq_band, (UDSP_EQ_SHAPE)(int)p[EQ8_SHAPE], p[EQ8_FREQ],
                p[EQ8_Q], p[EQ8_GAIN] * params[EQ8_SCALE] * 0.01f, rate);
    gain *= udsp_eq_response(&eq_band, hz, rate);
  }

  return gain;
}

/* its curve (src/ui/curve.h), in Out's group, before the bands' knobs:
 * each band's frequency and gain its node */
#define NODE(band) EQ8_BAND(band) + EQ8_FREQ, EQ8_BAND(band) + EQ8_GAIN
static const uint32_t HANDLES[] = {NODE(0), NODE(1), NODE(2), NODE(3),
                                   NODE(4), NODE(5), NODE(6), NODE(7)};
static const DAW_PICTURE PICTURES[] = {{EQ8_BANDS /* Out */, DAW_PICTURE_CURVE,
                                        0, 6, HANDLES, N(HANDLES), 0,
                                        EQ8_BANDS}};

const DAW_DEVICE_TYPE daw_eq8_type = {
    .id = "daw.eq8",
    .name = "Parametric EQ",
    .role = DAW_ROLE_EFFECT,
    .n_params = EQ8_PARAMS,
    .params = PARAMS,
    .size = eq8_size,
    .init = eq8_init,
    .set_param = eq8_set,
    .process = eq8_process,
    .tail = eq8_tail,
    .idle = eq8_idle,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};
