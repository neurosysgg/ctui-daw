#include "lfoedit.h"

#include <math.h>

#include "engine/instruments/synth.h"
#include "engine/modulator.h"
#include "rackmod.h"
#include "synth/lfo.h"

/* an LFO drawn by points: its shape parameter and the shape's value for
 * them, its points' parameters (the count's, then x, y, curve each), how
 * many it holds, how it plays them -- a matrix's source v, or a rack's
 * modulator v (d13, an LFO) */
typedef struct {
  uint32_t shape, points;
  int custom, max;
  float (*at)(const float *params, uint32_t points, double phase);
} SOURCE;

static int source(const DAW_DEVICE *device, int value, SOURCE *source) {
  if (!device || value < 0) {
    return 0;
  }

  if (device->type->role == DAW_ROLE_RACK) {
    if (daw_ui_rack_mod_kind(device, value) != DAW_MOD_LFO) {
      return 0;
    }

    *source = (SOURCE){DAW_RACK_MOD(value, DAW_MOD_SHAPE),
                       DAW_RACK_MOD(value, DAW_MOD_POINTS), DAW_MOD_DRAWN,
                       DAW_MOD_MAX_POINTS, daw_synth_points_at};
    return 1;
  }

  const DAW_MOD_MATRIX *matrix = device->type->matrix;
  if (!matrix || value >= (int)matrix->n_sources ||
      matrix->sources[value].points < 0) {
    return 0;
  }

  *source = (SOURCE){(uint32_t)matrix->sources[value].shape,
                     (uint32_t)matrix->sources[value].points,
                     matrix->sources[value].custom, (int)matrix->max_points,
                     matrix->points_at};
  return 1;
}

/* the count's parameter, then x, y, curve each */
static uint32_t base(const DAW_DEVICE *device, int value) {
  SOURCE the_source;
  return source(device, value, &the_source) ? the_source.points : 0;
}

static float clampf(float x, float lo, float hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}

int daw_ui_lfo_has(const DAW_DEVICE *device, int value) {
  SOURCE the_source;
  return source(device, value, &the_source);
}

int daw_ui_lfo_custom(const DAW_DEVICE *device, int value) {
  SOURCE the_source;
  return source(device, value, &the_source) &&
         (int)device->params[the_source.shape] == the_source.custom;
}

uint32_t daw_ui_lfo_shape(const DAW_DEVICE *device, int value) {
  SOURCE the_source;
  return source(device, value, &the_source) ? the_source.shape : 0;
}

int daw_ui_lfo_max(const DAW_DEVICE *device) {
  if (device && device->type->role == DAW_ROLE_RACK) {
    return DAW_MOD_MAX_POINTS;
  }

  return device && device->type->matrix ? (int)device->type->matrix->max_points
                                        : 0;
}

int daw_ui_lfo_n(const DAW_DEVICE *device, int value) {
  const int n_points = (int)device->params[base(device, value)];
  const int max = daw_ui_lfo_max(device);
  return n_points < 0 ? 0 : (n_points > max ? max : n_points);
}

static float *pt(DAW_DEVICE *device, int value, int i) {
  return &device->params[base(device, value) + 1 + 3 * (uint32_t)i];
}

void daw_ui_lfo_point(const DAW_DEVICE *device, int value, int i, float *x,
                      float *y, float *curve) {
  const float *params =
      &device->params[base(device, value) + 1 + 3 * (uint32_t)i];
  *x = params[0];
  *y = params[1];
  *curve = params[2];
}

float daw_ui_lfo_at(const DAW_DEVICE *device, int value, double x) {
  SOURCE the_source;
  if (!source(device, value, &the_source)) {
    return 0.0f;
  }

  if ((int)device->params[the_source.shape] == the_source.custom) {
    return the_source.at(device->params, the_source.points, x);
  }

  UDSP_LFO lfo;
  const int shape = (int)device->params[the_source.shape];

  udsp_lfo_init(&lfo, shape < UDSP_LFO_SHAPES ? (UDSP_LFO_SHAPE)shape : 0,
                0x2545f491u);
  lfo.phase = (uint32_t)(x * 4294967295.0);
  return udsp_lfo_value(&lfo);
}

/* --- edits ---------------------------------------------------------------- */

static void set_n(DAW_DEVICE *device, int value, int count) {
  device->params[base(device, value)] = (float)count;
}

static void put(DAW_DEVICE *device, int value, int i, float x, float y,
                float c) {
  float *params = pt(device, value, i);
  params[0] = x;
  params[1] = y;
  params[2] = c;
}

void daw_ui_lfo_clear(DAW_DEVICE *device, int value) {
  for (int i = 0; i < daw_ui_lfo_max(device); i++) {
    put(device, value, i, 0.0f, 0.0f, 0.0f);
  }

  set_n(device, value, 0);
}

void daw_ui_lfo_from_shape(DAW_DEVICE *device, int value, int shape) {
  daw_ui_lfo_clear(device, value);
  /* a sine's quarters bent the way they turn (a power of ~1.7: within 3 %
   * of it) */
  static const float SINE[][3] = {{0.0f, 0.0f, -0.23f},
                                  {0.25f, 1.0f, 0.23f},
                                  {0.5f, 0.0f, -0.23f},
                                  {0.75f, -1.0f, 0.23f}};
  static const float TRI[][3] = {
      {0.0f, 0.0f, 0.0f}, {0.25f, 1.0f, 0.0f}, {0.75f, -1.0f, 0.0f}};
  static const float UP[][3] = {{0.0f, -1.0f, 0.0f}, {1.0f, 1.0f, 0.0f}};
  static const float DOWN[][3] = {{0.0f, 1.0f, 0.0f}, {1.0f, -1.0f, 0.0f}};
  static const float SQUARE[][3] = {{0.0f, 1.0f, 0.0f},
                                    {0.5f, 1.0f, 0.0f},
                                    {0.5f, -1.0f, 0.0f},
                                    {1.0f, -1.0f, 0.0f}};
  const float (*src)[3] = SINE;
  int count = 4;

  switch (shape) {
  case UDSP_LFO_TRIANGLE:
    src = TRI;
    count = 3;
    break;
  case UDSP_LFO_SAW_UP:
    src = UP;
    count = 2;
    break;
  case UDSP_LFO_SAW_DOWN:
    src = DOWN;
    count = 2;
    break;
  case UDSP_LFO_SQUARE:
    src = SQUARE;
    break;
  case UDSP_LFO_RANDOM: {
    /* eight held steps: a jump at each */
    UDSP_LFO lfo;
    udsp_lfo_init(&lfo, UDSP_LFO_RANDOM, 0x2545f491u);

    const int steps = 8;
    for (int k = 0, at = 0; k < steps && at + 1 < daw_ui_lfo_max(device); k++) {
      udsp_lfo_reset(&lfo, 0);
      const float y = lfo.held;

      put(device, value, at++, (float)k / steps, y, 0.0f);
      put(device, value, at++, (float)(k + 1) / steps, y, 0.0f);
      set_n(device, value, at);
    }

    return;
  }

  default:
    break;
  }

  for (int i = 0; i < count; i++) {
    put(device, value, i, src[i][0], src[i][1], src[i][2]);
  }

  set_n(device, value, count);
}

int daw_ui_lfo_make_custom(DAW_DEVICE *device, int value) {
  SOURCE the_source;
  if (!source(device, value, &the_source) ||
      (int)device->params[the_source.shape] == the_source.custom) {
    return 0;
  }

  if (!daw_ui_lfo_n(device, value)) {
    daw_ui_lfo_from_shape(device, value, (int)device->params[the_source.shape]);
  }

  device->params[the_source.shape] = (float)the_source.custom;
  return 1;
}

int daw_ui_lfo_insert(DAW_DEVICE *device, int value, float x, float y) {
  const int count = daw_ui_lfo_n(device, value);
  if (count >= daw_ui_lfo_max(device)) {
    return -1;
  }

  x = clampf(x, 0.0f, 1.0f);
  y = clampf(y, -1.0f, 1.0f);
  int at = 0;

  while (at < count && pt(device, value, at)[0] <= x) {
    at++;
  }

  for (int i = count; i > at; i--) {
    const float *q = pt(device, value, i - 1);
    put(device, value, i, q[0], q[1], q[2]);
  }

  put(device, value, at, x, y, 0.0f);
  set_n(device, value, count + 1);
  return at;
}

void daw_ui_lfo_remove(DAW_DEVICE *device, int value, int i) {
  const int count = daw_ui_lfo_n(device, value);
  if (i < 0 || i >= count) {
    return;
  }

  for (int k = i; k + 1 < count; k++) {
    const float *q = pt(device, value, k + 1);
    put(device, value, k, q[0], q[1], q[2]);
  }

  put(device, value, count - 1, 0.0f, 0.0f, 0.0f);
  set_n(device, value, count - 1);
}

void daw_ui_lfo_move(DAW_DEVICE *device, int value, int i, float x, float y) {
  const int count = daw_ui_lfo_n(device, value);
  if (i < 0 || i >= count) {
    return;
  }

  const float lo = i > 0 ? pt(device, value, i - 1)[0] : 0.0f;
  const float hi = i + 1 < count ? pt(device, value, i + 1)[0] : 1.0f;
  float *params = pt(device, value, i);

  params[0] = clampf(x, lo, hi);
  params[1] = clampf(y, -1.0f, 1.0f);
}

void daw_ui_lfo_curve(DAW_DEVICE *device, int value, int i, float curve) {
  if (i >= 0 && i < daw_ui_lfo_n(device, value)) {
    pt(device, value, i)[2] = clampf(curve, -1.0f, 1.0f);
  }
}

/* --- where ---------------------------------------------------------------- */

int daw_ui_lfo_near(const DAW_DEVICE *device, int value, double x,
                    double tolerance) {
  int best = -1;
  double bd = tolerance;

  for (int i = 0; i < daw_ui_lfo_n(device, value); i++) {
    float px;
    float py;
    float percent;
    daw_ui_lfo_point(device, value, i, &px, &py, &percent);

    const double dd = fabs(px - x);
    if (dd <= bd) {
      bd = dd;
      best = i;
    }
  }

  return best;
}

int daw_ui_lfo_segment(const DAW_DEVICE *device, int value, double x) {
  const int count = daw_ui_lfo_n(device, value);
  int at = count - 1;

  for (int i = 0; i < count; i++) {
    float px;
    float py;
    float percent;
    daw_ui_lfo_point(device, value, i, &px, &py, &percent);

    if (px <= x) {
      at = i;
    }
  }

  return at;
}

double daw_ui_lfo_snap(double x, int steps) {
  x = floor(x * steps + 0.5) / steps;
  return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
}
