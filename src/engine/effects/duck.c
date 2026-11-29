#include "duck.h"

#include "engine/instruments/synth.h"
#include "engine/modulator.h"
#include "fx.h"
#include "fx/onset.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

static const char *const SHAPE_LABELS[DUCK_SHAPES_N] = {"drawn"};
static const char *const GROUPS[] = {"Cycle", "Key", "Curve"};
enum { G_DUCK, G_KEY, G_CURVE, G_TABLE /* the matrix's: no knobs */ };

#define POINT(i)                                                               \
  {100 + 3 * (i) - 2,                                                          \
   "p" #i " x",                                                                \
   "",                                                                         \
   0.0f,                                                                       \
   1.0f,                                                                       \
   0.0f,                                                                       \
   DAW_SCALE_LINEAR,                                                           \
   NULL,                                                                       \
   DAW_PARAM_EDITOR,                                                           \
   G_CURVE,                                                                    \
   NULL},                                                                      \
      {100 + 3 * (i) - 1,                                                      \
       "p" #i " y",                                                            \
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
    100 + 3 * (i), "p" #i " curve", "", -1.0f, 1.0f, 0.0f, DAW_SCALE_LINEAR,   \
        NULL, DAW_PARAM_EDITOR, G_CURVE, NULL                                  \
  }
#define POINTS4(a) POINT(a), POINT(a + 1), POINT(a + 2), POINT(a + 3)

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

static size_t duck_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(DUCK);
}

static void retune(DUCK *d) {
  udsp_onset_set(&d->onset, (float)d->rate, d->p[DUCK_THRESHOLD], 6.0f,
                 d->p[DUCK_GUARD]);
}

static void duck_set(void *st, uint32_t i, float v) {
  DUCK *d = st;
  if (i >= DUCK_PARAMS) {
    return;
  }
  d->p[i] = v;
  if (i == DUCK_THRESHOLD || i == DUCK_GUARD) {
    retune(d);
  } else if (i == DUCK_DEPTH) {
    daw_fx_glide(&d->depth, v * 0.01f, d->live);
  }
}

static void duck_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  DUCK *d = st;
  d->rate = s->rate;
  d->t = 1.0;
  for (uint32_t i = 0; i < DUCK_PARAMS; i++) {
    d->p[i] = INFO[i].def;
  }
  udsp_onset_init(&d->onset, (float)s->rate);
  udsp_smooth_init(&d->depth, 1.0f, daw_fx_smooth_frames(s->rate));
  retune(d);
}

/* the curve's level (0..1) at t; past its last point (t >= 1 too) that
 * point's; no points: unity */
static float level_at(const DUCK *d, double t) {
  int n = (int)d->p[DUCK_POINTS];
  n = n > DUCK_MAX_POINTS ? DUCK_MAX_POINTS : n;
  if (n < 1) {
    return 1.0f;
  }
  const float *last = &d->p[DUCK_POINTS + 1 + 3 * (n - 1)];
  const float y = t >= last[0] || t >= 1.0
                      ? last[1]
                      : daw_synth_points_at(d->p, DUCK_POINTS, t);
  const float l = (y + 1.0f) * 0.5f;
  return l < 0.0f ? 0.0f : l > 1.0f ? 1.0f : l;
}

static void duck_render(void *st, float *io, uint32_t frames) {
  DUCK *d = st;
  const float *key = d->key ? d->key + (io - d->io) : NULL;
  uint32_t on[64];
  const size_t n_on = key ? udsp_onset_run(&d->onset, key, frames, on, 64) : 0;
  double len;
  if (d->p[DUCK_SYNC] >= 0.5f) {
    len = daw_mod_div_beats((int)d->p[DUCK_DIV]) * 60.0 / d->bpm * d->rate;
  } else {
    len = d->p[DUCK_LENGTH] * 0.001 * d->rate;
  }
  const double dt = len >= 1.0 ? 1.0 / len : 1.0;
  size_t next = 0;
  for (uint32_t i = 0; i < frames; i++) {
    if (next < n_on && on[next] == i) {
      d->t = 0.0;
      next++;
    }
    const float l = level_at(d, d->t);
    const float a = udsp_smooth_next(&d->depth);
    const float g = 1.0f - a * (1.0f - l);
    io[2 * i] *= g;
    io[2 * i + 1] *= g;
    if (d->t < 1.0) {
      d->t += dt;
      d->t = d->t > 1.0 ? 1.0 : d->t;
    }
  }
}

static const DAW_SPLIT SPLIT_AT = {duck_set, NULL, duck_render, NULL};

static void duck_process(void *st, const DAW_PROCESS *p) {
  DUCK *d = st;
  const DAW_BUS *key = daw_process_input(p, 1);
  d->live = 1;
  d->io = p->io;
  d->key = key ? key->data : NULL;
  d->bpm = p->transport && p->transport->bpm > 0 ? p->transport->bpm : 120.0;
  daw_process_split(st, p, &SPLIT_AT);
}

/* a matrix only for its curve's view (the LFO editor's): no rows, nothing
 * a source dropped on a knob would move */
static uint32_t no_row(int r) {
  (void)r;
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
