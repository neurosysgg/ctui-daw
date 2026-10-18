#include "lfoedit.h"

#include <math.h>

#include "lfo.h"

static const DAW_MOD_MATRIX *mx(const DAW_DEVICE *d) {
  return d ? d->type->matrix : NULL;
}

/* the count's parameter, then x, y, curve each */
static uint32_t base(const DAW_DEVICE *d, int v) {
  return (uint32_t)mx(d)->sources[v].points;
}

static float clampf(float x, float lo, float hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}

int daw_ui_lfo_has(const DAW_DEVICE *d, int v) {
  const DAW_MOD_MATRIX *m = mx(d);
  return m && v >= 0 && v < (int)m->n_sources && m->sources[v].points >= 0;
}

int daw_ui_lfo_custom(const DAW_DEVICE *d, int v) {
  const DAW_MOD_MATRIX *m = mx(d);
  return daw_ui_lfo_has(d, v) &&
         (int)d->params[m->sources[v].shape] == m->sources[v].custom;
}

int daw_ui_lfo_max(const DAW_DEVICE *d) { return (int)mx(d)->max_points; }

int daw_ui_lfo_n(const DAW_DEVICE *d, int v) {
  const int n = (int)d->params[base(d, v)], max = daw_ui_lfo_max(d);
  return n < 0 ? 0 : (n > max ? max : n);
}

static float *pt(DAW_DEVICE *d, int v, int i) {
  return &d->params[base(d, v) + 1 + 3 * (uint32_t)i];
}

void daw_ui_lfo_point(const DAW_DEVICE *d, int v, int i, float *x, float *y,
                      float *curve) {
  const float *p = &d->params[base(d, v) + 1 + 3 * (uint32_t)i];
  *x = p[0];
  *y = p[1];
  *curve = p[2];
}

float daw_ui_lfo_at(const DAW_DEVICE *d, int v, double x) {
  const DAW_MOD_MATRIX *m = mx(d);
  if (daw_ui_lfo_custom(d, v)) {
    return m->points_at(d->params, base(d, v), x);
  }
  UDSP_LFO l;
  const int shape = (int)d->params[m->sources[v].shape];
  udsp_lfo_init(&l, shape < UDSP_LFO_SHAPES ? (UDSP_LFO_SHAPE)shape : 0,
                0x2545f491u);
  l.phase = (uint32_t)(x * 4294967295.0);
  return udsp_lfo_value(&l);
}

/* --- edits ---------------------------------------------------------------- */

static void set_n(DAW_DEVICE *d, int v, int n) {
  d->params[base(d, v)] = (float)n;
}

static void put(DAW_DEVICE *d, int v, int i, float x, float y, float c) {
  float *p = pt(d, v, i);
  p[0] = x;
  p[1] = y;
  p[2] = c;
}

void daw_ui_lfo_clear(DAW_DEVICE *d, int v) {
  for (int i = 0; i < daw_ui_lfo_max(d); i++) {
    put(d, v, i, 0.0f, 0.0f, 0.0f);
  }
  set_n(d, v, 0);
}

void daw_ui_lfo_from_shape(DAW_DEVICE *d, int v, int shape) {
  daw_ui_lfo_clear(d, v);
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
  int n = 4;
  switch (shape) {
  case UDSP_LFO_TRIANGLE:
    src = TRI;
    n = 3;
    break;
  case UDSP_LFO_SAW_UP:
    src = UP;
    n = 2;
    break;
  case UDSP_LFO_SAW_DOWN:
    src = DOWN;
    n = 2;
    break;
  case UDSP_LFO_SQUARE:
    src = SQUARE;
    break;
  case UDSP_LFO_RANDOM: {
    /* eight held steps: a jump at each */
    UDSP_LFO l;
    udsp_lfo_init(&l, UDSP_LFO_RANDOM, 0x2545f491u);
    const int steps = 8;
    for (int k = 0, at = 0; k < steps && at + 1 < daw_ui_lfo_max(d); k++) {
      udsp_lfo_reset(&l, 0);
      const float y = l.held;
      put(d, v, at++, (float)k / steps, y, 0.0f);
      put(d, v, at++, (float)(k + 1) / steps, y, 0.0f);
      set_n(d, v, at);
    }
    return;
  }
  default:
    break;
  }
  for (int i = 0; i < n; i++) {
    put(d, v, i, src[i][0], src[i][1], src[i][2]);
  }
  set_n(d, v, n);
}

int daw_ui_lfo_make_custom(DAW_DEVICE *d, int v) {
  if (!daw_ui_lfo_has(d, v) || daw_ui_lfo_custom(d, v)) {
    return 0;
  }
  const DAW_MOD_MATRIX *m = mx(d);
  if (!daw_ui_lfo_n(d, v)) {
    daw_ui_lfo_from_shape(d, v, (int)d->params[m->sources[v].shape]);
  }
  d->params[m->sources[v].shape] = (float)m->sources[v].custom;
  return 1;
}

int daw_ui_lfo_insert(DAW_DEVICE *d, int v, float x, float y) {
  const int n = daw_ui_lfo_n(d, v);
  if (n >= daw_ui_lfo_max(d)) {
    return -1;
  }
  x = clampf(x, 0.0f, 1.0f);
  y = clampf(y, -1.0f, 1.0f);
  int at = 0;
  while (at < n && pt(d, v, at)[0] <= x) {
    at++;
  }
  for (int i = n; i > at; i--) {
    const float *q = pt(d, v, i - 1);
    put(d, v, i, q[0], q[1], q[2]);
  }
  put(d, v, at, x, y, 0.0f);
  set_n(d, v, n + 1);
  return at;
}

void daw_ui_lfo_remove(DAW_DEVICE *d, int v, int i) {
  const int n = daw_ui_lfo_n(d, v);
  if (i < 0 || i >= n) {
    return;
  }
  for (int k = i; k + 1 < n; k++) {
    const float *q = pt(d, v, k + 1);
    put(d, v, k, q[0], q[1], q[2]);
  }
  put(d, v, n - 1, 0.0f, 0.0f, 0.0f);
  set_n(d, v, n - 1);
}

void daw_ui_lfo_move(DAW_DEVICE *d, int v, int i, float x, float y) {
  const int n = daw_ui_lfo_n(d, v);
  if (i < 0 || i >= n) {
    return;
  }
  const float lo = i > 0 ? pt(d, v, i - 1)[0] : 0.0f;
  const float hi = i + 1 < n ? pt(d, v, i + 1)[0] : 1.0f;
  float *p = pt(d, v, i);
  p[0] = clampf(x, lo, hi);
  p[1] = clampf(y, -1.0f, 1.0f);
}

void daw_ui_lfo_curve(DAW_DEVICE *d, int v, int i, float curve) {
  if (i >= 0 && i < daw_ui_lfo_n(d, v)) {
    pt(d, v, i)[2] = clampf(curve, -1.0f, 1.0f);
  }
}

/* --- where ---------------------------------------------------------------- */

int daw_ui_lfo_near(const DAW_DEVICE *d, int v, double x, double tol) {
  int best = -1;
  double bd = tol;
  for (int i = 0; i < daw_ui_lfo_n(d, v); i++) {
    float px, py, pc;
    daw_ui_lfo_point(d, v, i, &px, &py, &pc);
    const double dd = fabs(px - x);
    if (dd <= bd) {
      bd = dd;
      best = i;
    }
  }
  return best;
}

int daw_ui_lfo_segment(const DAW_DEVICE *d, int v, double x) {
  const int n = daw_ui_lfo_n(d, v);
  int at = n - 1;
  for (int i = 0; i < n; i++) {
    float px, py, pc;
    daw_ui_lfo_point(d, v, i, &px, &py, &pc);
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
