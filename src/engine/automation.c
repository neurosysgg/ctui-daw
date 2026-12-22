#include "automation.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "control.h"
#include "fx/gain.h"

#define PI 3.14159265358979323846

const DAW_PARAM_INFO daw_mixer_params[3] = {
    {1, "volume", "dB", -60.0f, 6.0f, 0.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
    {2, "pan", "", -1.0f, 1.0f, 0.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
    {3, "send", "dB", -60.0f, 0.0f, -60.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
};

const DAW_PARAM_INFO *daw_mixer_param(uint32_t param) {
  return &daw_mixer_params[param < DAW_MIXER_SEND ? param : DAW_MIXER_SEND];
}

float daw_mixer_db_gain(float db) {
  return db <= -60.0f ? 0.0f : udsp_db_gain(db);
}

float daw_mixer_gain_db(float gain) {
  return gain <= 0.001f ? -60.0f : 20.0f * log10f(gain);
}

DAW_ENVELOPE *daw_env_find(const DAW_TRACK *t, DAW_AUTO_KIND kind,
                           uint32_t device, uint32_t param) {
  for (size_t i = 0; i < t->n_envs; i++) {
    DAW_ENVELOPE *e = t->envs[i];
    if (e->kind == kind && e->param == param &&
        (kind == DAW_AUTO_MIXER || e->device == device)) {
      return e;
    }
  }
  return NULL;
}

DAW_ENVELOPE *daw_env_get(DAW_TRACK *t, DAW_AUTO_KIND kind, uint32_t device,
                          uint32_t param) {
  DAW_ENVELOPE *e = daw_env_find(t, kind, device, param);
  if (e) {
    return e;
  }
  DAW_ENVELOPE **a = realloc(t->envs, (t->n_envs + 1) * sizeof(*a));
  e = calloc(1, sizeof(*e));
  if (!a || !e) {
    if (a) {
      t->envs = a;
    }
    free(e);
    return NULL;
  }
  t->envs = a;
  e->kind = (uint8_t)kind;
  e->device = kind == DAW_AUTO_MIXER ? 0 : device;
  e->param = param;
  t->envs[t->n_envs++] = e;
  return e;
}

double daw_env_shape(double t, float curve) {
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  if (curve == 0.0f) {
    return t;
  }
  /* a power bend, its exponent up to 4 (or 1/4) at the ends */
  const double k = 1.0 + 3.0 * fabs((double)curve);
  return curve > 0.0f ? pow(t, k) : 1.0 - pow(1.0 - t, k);
}

int daw_env_count(float curve) {
  /* -1 one, 0 nine, 1 thirty-two: finer at the low end, where a count
   * tells most */
  const double u = ((double)curve + 1.0) / 2.0;
  const long n = 1 + lround(31.0 * (u < 0.0 ? 0.0 : (u > 1.0 ? 1.0 : u * u)));
  return (int)n;
}

double daw_env_seg(double t, float curve, uint8_t shape) {
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  switch (shape) {
  case DAW_AUTO_EXP: {
    const double a = 12.0 * (double)curve;
    if (fabs(a) < 1e-6) {
      return t;
    }
    return expm1(a * t) / expm1(a);
  }
  case DAW_AUTO_SCURVE:
    return t < 0.5 ? daw_env_shape(2.0 * t, curve) / 2.0
                   : 0.5 + daw_env_shape(2.0 * t - 1.0, -curve) / 2.0;
  case DAW_AUTO_HOLD:
    return 0.0;
  case DAW_AUTO_STAIRS: {
    /* n levels from the first value to the second, each as long */
    const int n = daw_env_count(curve) + 1;
    const double k = floor(t * n);
    return (k >= n ? n - 1 : k) / (double)(n - 1);
  }
  case DAW_AUTO_SMOOTH_STAIRS: {
    const int n = daw_env_count(curve);
    /* each step flat for its first half, eased up over its second */
    const double x = t * n, k = floor(x);
    if (k >= n) {
      return 1.0;
    }
    const double f = 2.0 * (x - k) - 1.0;
    return (k + (f <= 0.0 ? 0.0 : (1.0 - cos(PI * f)) / 2.0)) / n;
  }
  case DAW_AUTO_PULSE: {
    /* low then high, n times: it ends high, where the next point is */
    const int n = 2 * daw_env_count(curve);
    const long k = (long)floor(t * n);
    return k >= n ? 1.0 : (double)(k & 1);
  }
  case DAW_AUTO_WAVE: {
    /* an odd count of half cycles: it ends at the second value */
    const int n = 2 * daw_env_count(curve) - 1;
    return (1.0 - cos(PI * n * t)) / 2.0;
  }
  default:
    return daw_env_shape(t, curve);
  }
}

static const char *const SHAPE_ID[DAW_AUTO_SHAPES] = {
    "curve",  "exp",           "s-curve", "hold",
    "stairs", "smooth-stairs", "pulse",   "wave"};
static const char *const SHAPE_LABEL[DAW_AUTO_SHAPES] = {
    "Single curve", "Exponential",   "Double curve", "Hold",
    "Stairs",       "Smooth stairs", "Pulse",        "Wave"};

const char *daw_env_shape_id(uint8_t shape) {
  return SHAPE_ID[shape < DAW_AUTO_SHAPES ? shape : 0];
}

const char *daw_env_shape_label(uint8_t shape) {
  return SHAPE_LABEL[shape < DAW_AUTO_SHAPES ? shape : 0];
}

int daw_env_shape_of(const char *id) {
  for (int k = 0; id && k < DAW_AUTO_SHAPES; k++) {
    if (!strcmp(id, SHAPE_ID[k])) {
      return k;
    }
  }
  return -1;
}

double daw_env_at(const DAW_ENVELOPE *e, int64_t tick) {
  const size_t n = e->n_points;
  if (!n) {
    return -1.0;
  }
  const DAW_AUTO_POINT *p = e->points;
  if (tick < p[0].tick) {
    return p[0].value;
  }
  /* the last point at or before tick */
  size_t lo = 0, hi = n;
  while (hi - lo > 1) {
    const size_t mid = (lo + hi) / 2;
    if (p[mid].tick <= tick) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  if (lo + 1 >= n) {
    return p[lo].value;
  }
  const double len = (double)(p[lo + 1].tick - p[lo].tick);
  const double s =
      daw_env_seg((double)(tick - p[lo].tick) / len, p[lo].curve, p[lo].shape);
  return p[lo].value + (p[lo + 1].value - p[lo].value) * s;
}

double daw_env_at_frames(const int64_t *frame, const float *value,
                         const float *curve, const uint8_t *shape, size_t n,
                         int64_t at) {
  if (!n) {
    return -1.0;
  }
  if (at < frame[0]) {
    return value[0];
  }
  size_t lo = 0, hi = n;
  while (hi - lo > 1) {
    const size_t mid = (lo + hi) / 2;
    if (frame[mid] <= at) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  if (lo + 1 >= n) {
    return value[lo];
  }
  const double len = (double)(frame[lo + 1] - frame[lo]);
  const double s =
      daw_env_seg((double)(at - frame[lo]) / len, curve[lo], shape[lo]);
  return value[lo] + (value[lo + 1] - value[lo]) * s;
}

int daw_env_insert(DAW_ENVELOPE *e, int64_t tick, float value) {
  if (e->n_points == e->cap_points) {
    const size_t cap = e->cap_points ? e->cap_points * 2 : 16;
    DAW_AUTO_POINT *a = realloc(e->points, cap * sizeof(*a));
    if (!a) {
      return -1;
    }
    e->points = a;
    e->cap_points = cap;
  }
  size_t at = e->n_points;
  while (at > 0 && e->points[at - 1].tick > tick) {
    at--;
  }
  memmove(&e->points[at + 1], &e->points[at],
          (e->n_points - at) * sizeof(*e->points));
  e->points[at] = (DAW_AUTO_POINT){.tick = tick,
                                   .value = value < 0.0f   ? 0.0f
                                            : value > 1.0f ? 1.0f
                                                           : value};
  e->n_points++;
  return (int)at;
}

void daw_env_remove(DAW_ENVELOPE *e, size_t at) {
  if (at >= e->n_points) {
    return;
  }
  memmove(&e->points[at], &e->points[at + 1],
          (e->n_points - at - 1) * sizeof(*e->points));
  e->n_points--;
}

void daw_env_clear(DAW_ENVELOPE *e, int64_t from, int64_t to) {
  size_t n = 0;
  for (size_t i = 0; i < e->n_points; i++) {
    if (e->points[i].tick < from || e->points[i].tick >= to) {
      e->points[n++] = e->points[i];
    }
  }
  e->n_points = n;
}

size_t daw_env_thin(DAW_ENVELOPE *e, float tolerance) {
  return daw_env_thin_range(e, INT64_MIN, INT64_MAX, tolerance);
}

size_t daw_env_thin_range(DAW_ENVELOPE *e, int64_t from, int64_t to,
                          float tolerance) {
  size_t gone = 0;
  /* a point between two kept ones, on their straight line: dropped (the
   * next one then measured from the last kept) */
  size_t i = 1;
  while (e->n_points > 2 && i + 1 < e->n_points) {
    const DAW_AUTO_POINT *a = &e->points[i - 1], *b = &e->points[i],
                         *c = &e->points[i + 1];
    const double len = (double)(c->tick - a->tick);
    const double line = len > 0.0
                            ? a->value + (c->value - a->value) *
                                             ((double)(b->tick - a->tick) / len)
                            : a->value;
    if (b->tick >= from && b->tick < to && a->curve == 0.0f &&
        b->curve == 0.0f && a->shape == DAW_AUTO_CURVE &&
        b->shape == DAW_AUTO_CURVE && b->tick != a->tick &&
        b->tick != c->tick && fabs(line - b->value) <= tolerance) {
      daw_env_remove(e, i);
      gone++;
    } else {
      i++;
    }
  }
  return gone;
}

const DAW_PARAM_INFO *daw_env_info(const DAW_PROJECT *p, const DAW_TRACK *t,
                                   const DAW_ENVELOPE *e, DAW_DEVICE **dev) {
  (void)t;
  if (dev) {
    *dev = NULL;
  }
  if (e->kind == DAW_AUTO_MIXER) {
    return daw_mixer_param(e->param);
  }
  DAW_DEVICE *d = daw_project_device((DAW_PROJECT *)p, e->device);
  if (!d || e->param >= d->type->n_params) {
    return NULL;
  }
  if (dev) {
    *dev = d;
  }
  return &d->type->params[e->param];
}
