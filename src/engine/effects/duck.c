#include "duck.h"

#include "engine/instruments/synth.h"
#include "engine/modulator.h"
#include "fx.h"
#include "fx/onset.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

static const char *const SHAPE_LABELS[DUCK_SHAPES_N] = {"drawn"};
static const char *const GROUPS[] = {"Cycle", "Key", "Curve"};
enum { G_DUCK, G_KEY, G_CURVE, G_TABLE /* the matrix's: no knobs */ };

#define POINT(point)                                                           \
  {100 + 3 * (point) - 2,                                                      \
   "p" #point " x",                                                            \
   "",                                                                         \
   0.0f,                                                                       \
   1.0f,                                                                       \
   0.0f,                                                                       \
   DAW_SCALE_LINEAR,                                                           \
   NULL,                                                                       \
   DAW_PARAM_EDITOR,                                                           \
   G_CURVE,                                                                    \
   NULL},                                                                      \
      {100 + 3 * (point) - 1,                                                  \
       "p" #point " y",                                                        \
       "",                                                                     \
       -1.0f,                                                                  \
       1.0f,                                                                   \
       0.0f,                                                                   \
       DAW_SCALE_LINEAR,                                                       \
       NULL,                                                                   \
       DAW_PARAM_EDITOR,                                                       \
       G_CURVE,                                                                \
       NULL},                                                                  \
  {                                                                            \
    100 + 3 * (point), "p" #point " curve", "", -1.0f, 1.0f, 0.0f,             \
        DAW_SCALE_LINEAR, NULL, DAW_PARAM_EDITOR, G_CURVE, NULL                \
  }
#define POINTS4(first)                                                         \
  POINT(first), POINT(first + 1), POINT(first + 2), POINT(first + 3)

static const DAW_PARAM_INFO INFO[DUCK_PARAMS] = {
    {1, "depth", "%", 0.0f, 100.0f, 100.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, G_CURVE, "Depth"},
    {2, "sync", "", 0.0f, 1.0f, 1.0f, DAW_SCALE_TOGGLE, NULL,
     DAW_PARAM_AUTOMATE, G_DUCK, "Sync"},
    {3, "div", "", 0.0f, DAW_MOD_DIVS_N - 1, 3.0f, DAW_SCALE_LIST,
     DAW_MOD_DIV_LABELS, DAW_PARAM_AUTOMATE, G_DUCK, "Div"},
    {4, "length", "ms", 10.0f, 4000.0f, 250.0f, DAW_SCALE_LOG, NULL,
     DAW_PARAM_AUTOMATE, G_DUCK, "Length"},
    {5, "threshold", "dB", -60.0f, 0.0f, -30.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, G_KEY, "Thresh"},
    {6, "guard", "ms", 5.0f, 500.0f, 40.0f, DAW_SCALE_LOG, NULL,
     DAW_PARAM_AUTOMATE, G_KEY, "Guard"},
    {7, "shape", "", 0.0f, DUCK_SHAPES_N - 1, 0.0f, DAW_SCALE_LIST,
     SHAPE_LABELS, DAW_PARAM_HIDDEN, G_CURVE, "Shape"},
    {100, "points", "", 0.0f, DUCK_MAX_POINTS, 2.0f, DAW_SCALE_INT, NULL,
     DAW_PARAM_EDITOR, G_CURVE, NULL},
    /* the default: silence (y -1) to unity (y 1) over the cycle, bent
     * -2/3 (1 - (1 - t)^3) */
    {101, "p1 x", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_EDITOR, G_CURVE, NULL},
    {102, "p1 y", "", -1.0f, 1.0f, -1.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_EDITOR, G_CURVE, NULL},
    {103, "p1 curve", "", -1.0f, 1.0f, -2.0f / 3.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_EDITOR, G_CURVE, NULL},
    {104, "p2 x", "", 0.0f, 1.0f, 1.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_EDITOR, G_CURVE, NULL},
    {105, "p2 y", "", -1.0f, 1.0f, 1.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_EDITOR, G_CURVE, NULL},
    {106, "p2 curve", "", -1.0f, 1.0f, 0.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_EDITOR, G_CURVE, NULL},
    POINT(3),
    POINT(4),
    POINT(5),
    POINT(6),
    POINT(7),
    POINT(8),
    POINTS4(9),
    POINTS4(13),
    POINTS4(17),
    POINTS4(21),
    POINTS4(25),
    POINTS4(29),
};
_Static_assert(N(INFO) == DUCK_PARAMS, "a parameter's info each");

static const DAW_BUS_INFO INPUTS[] = {
    {"Main", DAW_BUS_MAIN, 2, DAW_BUS_DEFAULT_ACTIVE},
    {"Key", DAW_BUS_AUX, 2, 0},
};

typedef struct {
  float p[DUCK_PARAMS];
  uint32_t rate;
  int live;
  UDSP_ONSET onset;
  UDSP_SMOOTH depth;     /* 0..1 */
  double t;              /* along the cycle, 0..1; 1 resting */
  double bpm;            /* the block's tempo */
  const float *io, *key; /* the block's start, its key's */
} DUCK;

static size_t duck_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(DUCK);
}

static void retune(DUCK *duck) {
  udsp_onset_set(&duck->onset, (float)duck->rate, duck->p[DUCK_THRESHOLD], 6.0f,
                 duck->p[DUCK_GUARD]);
}

static void duck_set(void *state, uint32_t i, float value) {
  DUCK *duck = state;
  if (i >= DUCK_PARAMS) {
    return;
  }

  duck->p[i] = value;
  if (i == DUCK_THRESHOLD || i == DUCK_GUARD) {
    retune(duck);
  }

  else if (i == DUCK_DEPTH) {
    daw_fx_glide(&duck->depth, value * 0.01f, duck->live);
  }
}

static void duck_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  DUCK *duck = state;

  duck->rate = setup->rate;
  duck->t = 1.0;

  for (uint32_t i = 0; i < DUCK_PARAMS; i++) {
    duck->p[i] = INFO[i].def;
  }

  udsp_onset_init(&duck->onset, (float)setup->rate);
  udsp_smooth_init(&duck->depth, 1.0f, daw_fx_smooth_frames(setup->rate));
  retune(duck);
}

/* the curve's level (0..1) at t; past its last point (t >= 1 too) that
 * point's; no points: unity */
static float level_at(const DUCK *duck, double t) {
  int count = (int)duck->p[DUCK_POINTS];
  count = count > DUCK_MAX_POINTS ? DUCK_MAX_POINTS : count;

  if (count < 1) {
    return 1.0f;
  }

  const float *last = &duck->p[DUCK_POINTS + 1 + 3 * (count - 1)];
  const float y = t >= last[0] || t >= 1.0
                      ? last[1]
                      : daw_synth_points_at(duck->p, DUCK_POINTS, t);
  const float l = (y + 1.0f) * 0.5f;

  return l < 0.0f ? 0.0f : l > 1.0f ? 1.0f : l;
}

static void duck_render(void *state, float *io, uint32_t frames) {
  DUCK *duck = state;
  const float *key = duck->key ? duck->key + (io - duck->io) : NULL;
  uint32_t on[64];
  const size_t n_on =
      key ? udsp_onset_run(&duck->onset, key, frames, on, 64) : 0;
  double len;

  if (duck->p[DUCK_SYNC] >= 0.5f) {
    len = daw_mod_div_beats((int)duck->p[DUCK_DIV]) * 60.0 / duck->bpm *
          duck->rate;
  }

  else {
    len = duck->p[DUCK_LENGTH] * 0.001 * duck->rate;
  }

  const double dt = len >= 1.0 ? 1.0 / len : 1.0;
  size_t next = 0;

  for (uint32_t i = 0; i < frames; i++) {
    if (next < n_on && on[next] == i) {
      duck->t = 0.0;
      next++;
    }

    const float l = level_at(duck, duck->t);
    const float a = udsp_smooth_next(&duck->depth);
    const float gain = 1.0f - a * (1.0f - l);

    io[2 * i] *= gain;
    io[2 * i + 1] *= gain;

    if (duck->t < 1.0) {
      duck->t += dt;
      duck->t = duck->t > 1.0 ? 1.0 : duck->t;
    }
  }
}

static const DAW_SPLIT SPLIT_AT = {duck_set, NULL, duck_render, NULL};

static void duck_process(void *state, const DAW_PROCESS *proc) {
  DUCK *duck = state;
  const DAW_BUS *key = daw_process_input(proc, 1);

  duck->live = 1;
  duck->io = proc->io;
  duck->key = key ? key->data : NULL;
  duck->bpm = proc->transport && proc->transport->bpm > 0 ? proc->transport->bpm
                                                          : 120.0;
  daw_process_split(state, proc, &SPLIT_AT);
}

/* a matrix only for its curve's view (the LFO editor's): no rows, nothing
 * a source dropped on a knob would move */
static uint32_t no_row(int row) {
  (void)row;
  return 0;
}
static int no_dst(uint32_t param) {
  (void)param;
  return -1;
}
static int no_param(int dst) {
  (void)dst;
  return -1;
}
static double no_travel(int dst) {
  (void)dst;
  return 0.0;
}
static int unipolar(int src) {
  (void)src;
  return 0;
}

static const DAW_MOD_MATRIX MATRIX = {
    .group = G_TABLE,
    .rows = 0,
    .row = no_row,
    .dst_of = no_dst,
    .dst_param = no_param,
    .travel = no_travel,
    .bipolar = unipolar,
    .sources = {{G_CURVE, 0, DUCK_SHAPE, DUCK_SHAPE, DUCK_SHAPE_DRAWN,
                 DUCK_POINTS}},
    .n_sources = 1,
    .max_points = DUCK_MAX_POINTS,
    .points_at = daw_synth_points_at,
};

const DAW_DEVICE_TYPE daw_duck_type = {
    .id = "daw.duck",
    .name = "Duck",
    .role = DAW_ROLE_EFFECT,
    .n_params = DUCK_PARAMS,
    .params = INFO,
    .size = duck_size,
    .init = duck_init,
    .set_param = duck_set,
    .process = duck_process,
    .inputs = INPUTS,
    .n_inputs = N(INPUTS),
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .matrix = &MATRIX,
};
