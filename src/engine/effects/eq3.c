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

static size_t eq3_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(EQ3);
}

static int shelves(const EQ3 *eq3) {
  return (int)eq3->p[EQ3_SHAPE] == DAW_EQ3_SHELVES;
}

static void retune(EQ3 *eq3) {
  float hz[2] = {eq3->lo.value, eq3->hi.value};
  /* each above the one before: the crossover's splits go up */
  hz[1] = hz[1] < hz[0] ? hz[0] : hz[1];
  udsp_xover_set(&eq3->x, 3, hz, eq3->rate);
}

/* a gain's dB, a kill at the shelves' floor (udsp_eq_set holds it there) */
static float db_of(float gain) {
  return gain > 1e-4f ? 20.0f * log10f(gain) : -80.0f;
}

/* the shelves where the gains and the splits are now: into to[2] */
static void shelves_at(const EQ3 *eq3, UDSP_EQ_BAND to[2]) {
  const float mid = db_of(eq3->g[1].value);
  udsp_eq_set(&to[0], UDSP_EQ_LOW_SHELF, eq3->lo.value, SHELF_Q,
              db_of(eq3->g[0].value) - mid, eq3->rate);
  udsp_eq_set(&to[1], UDSP_EQ_HIGH_SHELF, eq3->hi.value, SHELF_Q,
              db_of(eq3->g[2].value) - mid, eq3->rate);
}

static void gain(EQ3 *eq3, int b) {
  const float on = eq3->p[EQ3_LOW_ON + b] >= 0.5f;
  const float db = eq3->p[EQ3_LOW + b];

  daw_fx_glide(&eq3->g[b], on && db > DAW_EQ3_FLOOR_DB ? daw_fx_db(db) : 0.0f,
               eq3->live);
}

static void eq3_set(void *state, uint32_t i, float x) {
  EQ3 *eq3 = state;
  eq3->p[i] = x;

  switch (i) {
  case EQ3_FREQ_LOW:
    daw_fx_glide(&eq3->lo, x, eq3->live);
    break;
  case EQ3_FREQ_HIGH:
    daw_fx_glide(&eq3->hi, x, eq3->live);
    break;
  case EQ3_LOW_ON:
  case EQ3_MID_ON:
  case EQ3_HIGH_ON:
    gain(eq3, (int)(i - EQ3_LOW_ON));
    break;
  case EQ3_SHAPE: /* from rest */
    udsp_xover_reset(&eq3->x);
    udsp_eq_reset(&eq3->shelf[0]);
    udsp_eq_reset(&eq3->shelf[1]);
    break;
  default:
    gain(eq3, (int)i);
    break;
  }

  /* before it plays, at once */
  if (!eq3->live) {
    retune(eq3);
    shelves_at(eq3, eq3->shelf);
    eq3->out0 = eq3->out = eq3->g[1].value;
  }

  else if (i == EQ3_SHAPE) {
    shelves_at(eq3, eq3->shelf);
  }
}

static void eq3_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  EQ3 *eq3 = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  eq3->rate = setup->rate;
  for (int b = 0; b < 3; b++) {
    eq3->p[EQ3_LOW_ON + b] = 1.0f;
    udsp_smooth_init(&eq3->g[b], 1.0f, frames);
  }

  udsp_smooth_init(&eq3->lo, 250.0f, frames);
  udsp_smooth_init(&eq3->hi, 2500.0f, frames);
  udsp_xover_reset(&eq3->x);
  retune(eq3);
  udsp_eq_reset(&eq3->shelf[0]);
  udsp_eq_reset(&eq3->shelf[1]);
  shelves_at(eq3, eq3->shelf);
  eq3->out0 = eq3->out = 1.0f;
}

static void crossover_render(EQ3 *eq3, float *io, uint32_t frames) {
  while (frames) {
    const int moving =
        !udsp_smooth_settled(&eq3->lo) || !udsp_smooth_settled(&eq3->hi);
    /* a glide moves the splits a period at a time, from its start */
    if (moving && eq3->pos == 0) {
      udsp_smooth_skip(&eq3->lo, DAW_FX_STEP);
      udsp_smooth_skip(&eq3->hi, DAW_FX_STEP);
      retune(eq3);
    }

    const uint32_t idx = moving ? daw_fx_chunk(eq3->pos, frames) : frames;
    float *const out[3] = {eq3->band[0], eq3->band[1], io};

    udsp_xover_split(&eq3->x, io, out, idx);
    for (uint32_t i = 0; i < idx; i++) {
      const float a = udsp_smooth_next(&eq3->g[0]);
      const float b = udsp_smooth_next(&eq3->g[1]);
      const float c = udsp_smooth_next(&eq3->g[2]);

      io[2 * i] =
          eq3->band[0][2 * i] * a + eq3->band[1][2 * i] * b + io[2 * i] * c;
      io[2 * i + 1] = eq3->band[0][2 * i + 1] * a +
                      eq3->band[1][2 * i + 1] * b + io[2 * i + 1] * c;
    }

    io += 2 * idx;
    frames -= idx;
    eq3->pos = (uint32_t)((eq3->pos + idx) % DAW_FX_STEP);
  }
}

static int gliding(const EQ3 *eq3) {
  for (int b = 0; b < 3; b++) {
    if (!udsp_smooth_settled(&eq3->g[b])) {
      return 1;
    }
  }

  return !udsp_smooth_settled(&eq3->lo) || !udsp_smooth_settled(&eq3->hi);
}

/* the gains and the splits move a period at a time: the shelves ramped
 * across it to where they are at its end, the mid's gain along it */
static void shelves_render(EQ3 *eq3, float *io, uint32_t frames) {
  while (frames) {
    if (eq3->pos == 0) {
      if (gliding(eq3)) {
        for (int b = 0; b < 3; b++) {
          udsp_smooth_skip(&eq3->g[b], DAW_FX_STEP);
        }

        udsp_smooth_skip(&eq3->lo, DAW_FX_STEP);
        udsp_smooth_skip(&eq3->hi, DAW_FX_STEP);
        UDSP_EQ_BAND to[2];

        shelves_at(eq3, to);
        udsp_eq_ramp(&eq3->shelf[0], &to[0], DAW_FX_STEP);
        udsp_eq_ramp(&eq3->shelf[1], &to[1], DAW_FX_STEP);
      }

      eq3->out0 = eq3->out;
    }

    /* settled, the rest at once: the same bits as a period at a time */
    const float to = eq3->g[1].value;
    const int quiet = !gliding(eq3) && !eq3->shelf[0].ramp &&
                      !eq3->shelf[1].ramp && eq3->out0 == to;
    const uint32_t idx = quiet ? frames : daw_fx_chunk(eq3->pos, frames);
    UDSP_EQ_BAND *const both[2] = {&eq3->shelf[0], &eq3->shelf[1]};

    udsp_eq_chain(both, 2, io, idx);
    if (eq3->out0 == to) {
      udsp_gain_stereo(io, idx, to, to);
    }

    else {
      const float depth = (to - eq3->out0) / (float)DAW_FX_STEP;
      for (uint32_t i = 0; i < idx; i++) {
        const float gain = eq3->out0 + depth * (float)(eq3->pos + i + 1);
        io[2 * i] *= gain;
        io[2 * i + 1] *= gain;
      }
    }

    eq3->out = eq3->pos + idx >= DAW_FX_STEP || quiet ? to : eq3->out;
    io += 2 * idx;
    frames -= idx;
    eq3->pos = (uint32_t)((eq3->pos + idx) % DAW_FX_STEP);
  }
}

static void eq3_render(void *state, float *io, uint32_t frames) {
  EQ3 *eq3 = state;
  if (shelves(eq3)) {
    shelves_render(eq3, io, frames);
  }

  else {
    crossover_render(eq3, io, frames);
  }
}

static const DAW_SPLIT SPLIT = {eq3_set, NULL, eq3_render, NULL};

static void eq3_process(void *state, const DAW_PROCESS *proc) {
  ((EQ3 *)state)->live = 1;
  daw_process_split(state, proc, &SPLIT);
}

static void eq3_idle(void *state, uint32_t frames) {
  EQ3 *eq3 = state;
  eq3->pos = (uint32_t)((eq3->pos + frames) % DAW_FX_STEP);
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
