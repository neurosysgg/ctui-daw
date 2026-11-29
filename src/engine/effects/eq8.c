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
#define BAND(b, n, on, shape, hz)                                              \
  {1 + 5 * (b), "band" #n " on", "", 0, 1, on, DAW_SCALE_TOGGLE, NULL, A, b,   \
   "on"},                                                                      \
      {2 + 5 * (b), "band" #n " shape", "",     0, UDSP_EQ_SHAPES - 1,         \
       shape,       DAW_SCALE_LIST,     SHAPES, A, b,                          \
       "shape"},                                                               \
      {3 + 5 * (b), "band" #n " freq", "Hz", 10, 22000,                        \
       hz,          DAW_SCALE_LOG,     NULL, A,  b,                            \
       "freq"},                                                                \
      {4 + 5 * (b), "band" #n " gain", "dB", -18, 18,                          \
       0,           DAW_SCALE_LINEAR,  NULL, A,   b,                           \
       "gain"},                                                                \
      {5 + 5 * (b),   "band" #n " q", "", 0.1f, 18, 0.71f,                     \
       DAW_SCALE_LOG, NULL,           A,  b,    "q"}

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

static size_t eq8_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(EQ8);
}

static void eq8_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  EQ8 *e = st;
  const uint32_t frames = daw_fx_smooth_frames(s->rate);
  e->rate = s->rate;
  for (int b = 0; b < EQ8_BANDS; b++) {
    udsp_smooth_init(&e->band[b].freq, 1000.0f, frames);
    udsp_smooth_init(&e->band[b].gain, 0.0f, frames);
    udsp_smooth_init(&e->band[b].q, 0.71f, frames);
    udsp_eq_reset(&e->band[b].f);
  }
  udsp_smooth_init(&e->scale, 1.0f, frames);
  udsp_smooth_init(&e->out, 1.0f, frames);
}

static void tune(EQ8 *e, int b) {
  BAND *d = &e->band[b];
  udsp_eq_set(&d->f, (UDSP_EQ_SHAPE)d->shape, d->freq.value, d->q.value,
              d->gain.value * e->scale.value, e->rate);
}

static void eq8_set(void *st, uint32_t i, float x) {
  EQ8 *e = st;
  if (i == EQ8_SCALE) {
    daw_fx_glide(&e->scale, x * 0.01f, e->live);
  } else if (i == EQ8_OUTPUT) {
    daw_fx_glide(&e->out, daw_fx_db(x), e->live);
  } else {
    BAND *d = &e->band[i / EQ8_PER_BAND];
    switch (i % EQ8_PER_BAND) {
    case EQ8_ON:
      /* back on: from rest, not from whatever it last held */
      if (!d->on && x >= 0.5f) {
        udsp_eq_reset(&d->f);
      }
      d->on = x >= 0.5f;
      break;
    case EQ8_SHAPE:
      d->shape = (int)x;
      break;
    case EQ8_FREQ:
      daw_fx_glide(&d->freq, x, e->live);
      break;
    case EQ8_GAIN:
      daw_fx_glide(&d->gain, x, e->live);
      break;
    default:
      daw_fx_glide(&d->q, x, e->live);
      break;
    }
  }
  /* playing, a glide reaches the filters a period at a time (render);
   * a shape at once */
  if (!e->live && i != EQ8_OUTPUT) {
    for (int b = 0; b < EQ8_BANDS; b++) {
      tune(e, b);
    }
  } else if (i < EQ8_SCALE && i % EQ8_PER_BAND == EQ8_SHAPE) {
    tune(e, (int)(i / EQ8_PER_BAND));
  }
}

static int band_moving(const EQ8 *e, const BAND *d) {
  return !udsp_smooth_settled(&d->freq) || !udsp_smooth_settled(&d->gain) ||
         !udsp_smooth_settled(&d->q) || !udsp_smooth_settled(&e->scale);
}

/* a bell or a shelf at 0 dB, settled, passes its input as it is (m0 1,
 * m1 = m2 = 0): skipped */
static int band_flat(const EQ8 *e, const BAND *d) {
  const int gains = d->shape == UDSP_EQ_BELL || d->shape == UDSP_EQ_LOW_SHELF ||
                    d->shape == UDSP_EQ_HIGH_SHELF;
  return gains && d->gain.value * e->scale.value == 0.0f &&
         !band_moving(e, d) && d->f.ramp == 0;
}

/* nothing gliding or ramping: the periods' updates would change nothing */
static int eq8_quiet(const EQ8 *e) {
  if (!udsp_smooth_settled(&e->scale) || !udsp_smooth_settled(&e->out)) {
    return 0;
  }
  for (int b = 0; b < EQ8_BANDS; b++) {
    if (band_moving(e, &e->band[b]) || e->band[b].f.ramp) {
      return 0;
    }
  }
  return 1;
}

static void eq8_render(void *st, float *io, uint32_t frames) {
  EQ8 *e = st;
  while (frames) {
    if (e->pos == 0) {
      /* a glide moves the coefficients a period at a time, ramping
       * them across it to where the values are at its end */
      int moving[EQ8_BANDS];
      for (int b = 0; b < EQ8_BANDS; b++) {
        moving[b] = band_moving(e, &e->band[b]);
      }
      for (int b = 0; b < EQ8_BANDS; b++) {
        if (moving[b]) {
          udsp_smooth_skip(&e->band[b].freq, DAW_FX_STEP);
          udsp_smooth_skip(&e->band[b].gain, DAW_FX_STEP);
          udsp_smooth_skip(&e->band[b].q, DAW_FX_STEP);
        }
      }
      udsp_smooth_skip(&e->scale, DAW_FX_STEP);
      for (int b = 0; b < EQ8_BANDS; b++) {
        if (moving[b]) {
          BAND *d = &e->band[b];
          UDSP_EQ_BAND to;
          udsp_eq_set(&to, (UDSP_EQ_SHAPE)d->shape, d->freq.value, d->q.value,
                      d->gain.value * e->scale.value, e->rate);
          udsp_eq_ramp(&d->f, &to, DAW_FX_STEP);
        }
      }
    }
    /* settled, the rest at once: the same bits as a period at a time */
    const uint32_t k = eq8_quiet(e) ? frames : daw_fx_chunk(e->pos, frames);
    UDSP_EQ_BAND *on[EQ8_BANDS];
    int n = 0;
    for (int b = 0; b < EQ8_BANDS; b++) {
      BAND *d = &e->band[b];
      if (d->on && !band_flat(e, d)) {
        on[n++] = &d->f;
      }
    }
    udsp_eq_chain(on, n, io, k);
    uint32_t i = 0;
    for (; i < k && !udsp_smooth_settled(&e->out); i++) {
      const float g = udsp_smooth_next(&e->out);
      io[2 * i] *= g;
      io[2 * i + 1] *= g;
    }
    if (e->out.value != 1.0f) {
      udsp_gain_stereo(io + 2 * i, k - i, e->out.value, e->out.value);
    }
    io += 2 * k;
    frames -= k;
    e->pos = (uint32_t)((e->pos + k) % DAW_FX_STEP);
  }
}

static const DAW_SPLIT SPLIT = {eq8_set, NULL, eq8_render, NULL};

static void eq8_process(void *st, const DAW_PROCESS *p) {
  EQ8 *e = st;
  e->live = 1;
  daw_process_split(st, p, &SPLIT);
  daw_mon_tap_write(&e->tap, p->io, p->frames);
}

DAW_MON_TAP *daw_eq8_tap(const void *state) {
  return &((EQ8 *)(uintptr_t)state)->tap;
}

static void eq8_idle(void *st, uint32_t frames) {
  EQ8 *e = st;
  e->pos = (uint32_t)((e->pos + frames) % DAW_FX_STEP);
}

/* a high Q at a low frequency rings for a while: Q / (pi f) seconds to
 * fall by e, a generous bound */
static uint32_t eq8_tail(const void *st) {
  const EQ8 *e = st;
  return e->rate / 2;
}

float daw_eq8_curve(const float *params, float hz, uint32_t rate) {
  float g = daw_fx_db(params[EQ8_OUTPUT]);
  for (int b = 0; b < EQ8_BANDS; b++) {
    const float *p = params + EQ8_BAND(b);
    if (p[EQ8_ON] < 0.5f) {
      continue;
    }
    UDSP_EQ_BAND f;
    udsp_eq_set(&f, (UDSP_EQ_SHAPE)(int)p[EQ8_SHAPE], p[EQ8_FREQ], p[EQ8_Q],
                p[EQ8_GAIN] * params[EQ8_SCALE] * 0.01f, rate);
    g *= udsp_eq_response(&f, hz, rate);
  }
  return g;
}

/* its curve (src/ui/curve.h), in Out's group, before the bands' knobs:
 * each band's frequency and gain its node */
#define NODE(b) EQ8_BAND(b) + EQ8_FREQ, EQ8_BAND(b) + EQ8_GAIN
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
