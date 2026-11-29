#include "eq3.h"

#include <math.h>

#include "fx/eq.h"
#include "fx/gain.h"
#include "fx/xover.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define TOGGLE DAW_SCALE_TOGGLE

enum { G_GAINS, G_SPLIT };
static const char *const GROUPS[] = {"Bands", "Split"};
static const char *const SHAPES[] = {"crossover", "shelves"};

static const DAW_PARAM_INFO INFO[EQ3_PARAMS] = {
    {1, "low", "dB", DAW_EQ3_FLOOR_DB, DAW_EQ3_TOP_DB, 0, LIN, NULL, A, G_GAINS,
     NULL},
    {2, "mid", "dB", DAW_EQ3_FLOOR_DB, DAW_EQ3_TOP_DB, 0, LIN, NULL, A, G_GAINS,
     NULL},
    {3, "high", "dB", DAW_EQ3_FLOOR_DB, DAW_EQ3_TOP_DB, 0, LIN, NULL, A,
     G_GAINS, NULL},
    {4, "freq low", "Hz", 20, 5000, 250, LOG, NULL, A, G_SPLIT, "f low"},
    {5, "freq high", "Hz", 200, 18000, 2500, LOG, NULL, A, G_SPLIT, "f high"},
    {6, "low on", "", 0, 1, 1, TOGGLE, NULL, A, G_GAINS, "L on"},
    {7, "mid on", "", 0, 1, 1, TOGGLE, NULL, A, G_GAINS, "M on"},
    {8, "high on", "", 0, 1, 1, TOGGLE, NULL, A, G_GAINS, "H on"},
    {9, "shape", "", 0, N(SHAPES) - 1, 0, DAW_SCALE_LIST, SHAPES, 0, G_SPLIT,
     NULL},
};

/* Kilohearts' 3-Band EQ's shelves' Q (measured) */
#define SHELF_Q 0.6f

typedef struct {
  uint32_t rate;
  uint32_t pos; /* the control period's frame, from the instance's start */
  int live;
  float p[EQ3_PARAMS];
  UDSP_SMOOTH g[3];   /* the bands' gains, the kills in them */
  UDSP_SMOOTH lo, hi; /* the splits, Hz */
  UDSP_XOVER x;
  float band[2][2 * DAW_MAX_BLOCK]; /* the low and the mid (the high: io) */
  /* shelves: the low and the high shelf, the mid's gain over them where
   * the period began (out0) and now */
  UDSP_EQ_BAND shelf[2];
  float out0, out;
} EQ3;

static size_t eq3_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(EQ3);
}

static int shelves(const EQ3 *e) {
  return (int)e->p[EQ3_SHAPE] == DAW_EQ3_SHELVES;
}

static void retune(EQ3 *e) {
  float hz[2] = {e->lo.value, e->hi.value};
  /* each above the one before: the crossover's splits go up */
  hz[1] = hz[1] < hz[0] ? hz[0] : hz[1];
  udsp_xover_set(&e->x, 3, hz, e->rate);
}

/* a gain's dB, a kill at the shelves' floor (udsp_eq_set holds it there) */
static float db_of(float g) { return g > 1e-4f ? 20.0f * log10f(g) : -80.0f; }

/* the shelves where the gains and the splits are now: into to[2] */
static void shelves_at(const EQ3 *e, UDSP_EQ_BAND to[2]) {
  const float mid = db_of(e->g[1].value);
  udsp_eq_set(&to[0], UDSP_EQ_LOW_SHELF, e->lo.value, SHELF_Q,
              db_of(e->g[0].value) - mid, e->rate);
  udsp_eq_set(&to[1], UDSP_EQ_HIGH_SHELF, e->hi.value, SHELF_Q,
              db_of(e->g[2].value) - mid, e->rate);
}

static void gain(EQ3 *e, int b) {
  const float on = e->p[EQ3_LOW_ON + b] >= 0.5f;
  const float db = e->p[EQ3_LOW + b];
  daw_fx_glide(&e->g[b], on && db > DAW_EQ3_FLOOR_DB ? daw_fx_db(db) : 0.0f,
               e->live);
}

static void eq3_set(void *st, uint32_t i, float x) {
  EQ3 *e = st;
  e->p[i] = x;
  switch (i) {
  case EQ3_FREQ_LOW:
    daw_fx_glide(&e->lo, x, e->live);
    break;
  case EQ3_FREQ_HIGH:
    daw_fx_glide(&e->hi, x, e->live);
    break;
  case EQ3_LOW_ON:
  case EQ3_MID_ON:
  case EQ3_HIGH_ON:
    gain(e, (int)(i - EQ3_LOW_ON));
    break;
  case EQ3_SHAPE: /* from rest */
    udsp_xover_reset(&e->x);
    udsp_eq_reset(&e->shelf[0]);
    udsp_eq_reset(&e->shelf[1]);
    break;
  default:
    gain(e, (int)i);
    break;
  }
  /* before it plays, at once */
  if (!e->live) {
    retune(e);
    shelves_at(e, e->shelf);
    e->out0 = e->out = e->g[1].value;
  } else if (i == EQ3_SHAPE) {
    shelves_at(e, e->shelf);
  }
}

static void eq3_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  EQ3 *e = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  e->rate = s->rate;
  for (int b = 0; b < 3; b++) {
    e->p[EQ3_LOW_ON + b] = 1.0f;
    udsp_smooth_init(&e->g[b], 1.0f, f);
  }
  udsp_smooth_init(&e->lo, 250.0f, f);
  udsp_smooth_init(&e->hi, 2500.0f, f);
  udsp_xover_reset(&e->x);
  retune(e);
  udsp_eq_reset(&e->shelf[0]);
  udsp_eq_reset(&e->shelf[1]);
  shelves_at(e, e->shelf);
  e->out0 = e->out = 1.0f;
}

static void crossover_render(EQ3 *e, float *io, uint32_t frames) {
  while (frames) {
    const int moving =
        !udsp_smooth_settled(&e->lo) || !udsp_smooth_settled(&e->hi);
    /* a glide moves the splits a period at a time, from its start */
    if (moving && e->pos == 0) {
      udsp_smooth_skip(&e->lo, DAW_FX_STEP);
      udsp_smooth_skip(&e->hi, DAW_FX_STEP);
      retune(e);
    }
    const uint32_t k = moving ? daw_fx_chunk(e->pos, frames) : frames;
    float *const out[3] = {e->band[0], e->band[1], io};
    udsp_xover_split(&e->x, io, out, k);
    for (uint32_t i = 0; i < k; i++) {
      const float a = udsp_smooth_next(&e->g[0]),
                  b = udsp_smooth_next(&e->g[1]),
                  c = udsp_smooth_next(&e->g[2]);
      io[2 * i] = e->band[0][2 * i] * a + e->band[1][2 * i] * b + io[2 * i] * c;
      io[2 * i + 1] = e->band[0][2 * i + 1] * a + e->band[1][2 * i + 1] * b +
                      io[2 * i + 1] * c;
    }
    io += 2 * k;
    frames -= k;
    e->pos = (uint32_t)((e->pos + k) % DAW_FX_STEP);
  }
}

static int gliding(const EQ3 *e) {
  for (int b = 0; b < 3; b++) {
    if (!udsp_smooth_settled(&e->g[b])) {
      return 1;
    }
  }
  return !udsp_smooth_settled(&e->lo) || !udsp_smooth_settled(&e->hi);
}

/* the gains and the splits move a period at a time: the shelves ramped
 * across it to where they are at its end, the mid's gain along it */
static void shelves_render(EQ3 *e, float *io, uint32_t frames) {
  while (frames) {
    if (e->pos == 0) {
      if (gliding(e)) {
        for (int b = 0; b < 3; b++) {
          udsp_smooth_skip(&e->g[b], DAW_FX_STEP);
        }
        udsp_smooth_skip(&e->lo, DAW_FX_STEP);
        udsp_smooth_skip(&e->hi, DAW_FX_STEP);
        UDSP_EQ_BAND to[2];
        shelves_at(e, to);
        udsp_eq_ramp(&e->shelf[0], &to[0], DAW_FX_STEP);
        udsp_eq_ramp(&e->shelf[1], &to[1], DAW_FX_STEP);
      }
      e->out0 = e->out;
    }
    /* settled, the rest at once: the same bits as a period at a time */
    const float to = e->g[1].value;
    const int quiet =
        !gliding(e) && !e->shelf[0].ramp && !e->shelf[1].ramp && e->out0 == to;
    const uint32_t k = quiet ? frames : daw_fx_chunk(e->pos, frames);
    UDSP_EQ_BAND *const both[2] = {&e->shelf[0], &e->shelf[1]};
    udsp_eq_chain(both, 2, io, k);
    if (e->out0 == to) {
      udsp_gain_stereo(io, k, to, to);
    } else {
      const float d = (to - e->out0) / (float)DAW_FX_STEP;
      for (uint32_t i = 0; i < k; i++) {
        const float g = e->out0 + d * (float)(e->pos + i + 1);
        io[2 * i] *= g;
        io[2 * i + 1] *= g;
      }
    }
    e->out = e->pos + k >= DAW_FX_STEP || quiet ? to : e->out;
    io += 2 * k;
    frames -= k;
    e->pos = (uint32_t)((e->pos + k) % DAW_FX_STEP);
  }
}

static void eq3_render(void *st, float *io, uint32_t frames) {
  EQ3 *e = st;
  if (shelves(e)) {
    shelves_render(e, io, frames);
  } else {
    crossover_render(e, io, frames);
  }
}

static const DAW_SPLIT SPLIT = {eq3_set, NULL, eq3_render, NULL};

static void eq3_process(void *st, const DAW_PROCESS *p) {
  ((EQ3 *)st)->live = 1;
  daw_process_split(st, p, &SPLIT);
}

static void eq3_idle(void *st, uint32_t frames) {
  EQ3 *e = st;
  e->pos = (uint32_t)((e->pos + frames) % DAW_FX_STEP);
}

const DAW_DEVICE_TYPE daw_eq3_type = {
    .id = "daw.eq3",
    .name = "3-Band EQ",
    .role = DAW_ROLE_EFFECT,
    .n_params = EQ3_PARAMS,
    .params = INFO,
    .size = eq3_size,
    .init = eq3_init,
    .set_param = eq3_set,
    .process = eq3_process,
    .idle = eq3_idle,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
};
