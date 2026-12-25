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

DAW_ENVELOPE *daw_env_find(const DAW_TRACK *track, DAW_AUTO_KIND kind,
                           uint32_t device, uint32_t param) {
  for (size_t i = 0; i < track->n_envs; i++) {
    DAW_ENVELOPE *env = track->envs[i];
    if (env->kind == kind && env->param == param &&
        (kind == DAW_AUTO_MIXER || env->device == device)) {
      return env;
    }
  }

  return NULL;
}

DAW_ENVELOPE *daw_env_get(DAW_TRACK *track, DAW_AUTO_KIND kind, uint32_t device,
                          uint32_t param) {
  DAW_ENVELOPE *env = daw_env_find(track, kind, device, param);
  if (env) {
    return env;
  }

  DAW_ENVELOPE **grown =
      realloc(track->envs, (track->n_envs + 1) * sizeof(*grown));
  env = calloc(1, sizeof(*env));

  if (!grown || !env) {
    if (grown) {
      track->envs = grown;
    }

    free(env);
    return NULL;
  }

  track->envs = grown;
  env->kind = (uint8_t)kind;
  env->device = kind == DAW_AUTO_MIXER ? 0 : device;
  env->param = param;
  track->envs[track->n_envs++] = env;

  return env;
}

double daw_env_shape(double t, float curve) {
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  if (curve == 0.0f) {
    return t;
  }

  /* a power bend, its exponent up to 4 (or 1/4) at the ends */
  const double bend_factor = 1.0 + 3.0 * fabs((double)curve);
  return curve > 0.0f ? pow(t, bend_factor) : 1.0 - pow(1.0 - t, bend_factor);
}

int daw_env_count(float curve) {
  /* -1 one, 0 nine, 1 thirty-two: finer at the low end, where a count
   * tells most */
  const double u = ((double)curve + 1.0) / 2.0;
  const long count =
      1 + lround(31.0 * (u < 0.0 ? 0.0 : (u > 1.0 ? 1.0 : u * u)));
  return (int)count;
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
    /* `count` levels from the first value to the second, each as long */
    const int count = daw_env_count(curve) + 1;
    const double step = floor(t * count);
    return (step >= count ? count - 1 : step) / (double)(count - 1);
  }

  case DAW_AUTO_SMOOTH_STAIRS: {
    const int count = daw_env_count(curve);
    /* each step flat for its first half, eased up over its second */
    const double x = t * count;
    const double step = floor(x);

    if (step >= count) {
      return 1.0;
    }

    const double f = 2.0 * (x - step) - 1.0;
    return (step + (f <= 0.0 ? 0.0 : (1.0 - cos(PI * f)) / 2.0)) / count;
  }

  case DAW_AUTO_PULSE: {
    /* low then high, `count` times: it ends high, where the next point is */
    const int count = 2 * daw_env_count(curve);
    const long idx = (long)floor(t * count);
    return idx >= count ? 1.0 : (double)(idx & 1);
  }

  case DAW_AUTO_WAVE: {
    /* an odd count of half cycles: it ends at the second value */
    const int count = 2 * daw_env_count(curve) - 1;
    return (1.0 - cos(PI * count * t)) / 2.0;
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

double daw_env_at(const DAW_ENVELOPE *env, int64_t tick) {
  const size_t count = env->n_points;
  if (!count) {
    return -1.0;
  }

  const DAW_AUTO_POINT *point = env->points;
  if (tick < point[0].tick) {
    return point[0].value;
  }

  /* the last point at or before tick */
  size_t lo = 0;
  size_t hi = count;

  while (hi - lo > 1) {
    const size_t mid = (lo + hi) / 2;
    if (point[mid].tick <= tick) {
      lo = mid;
    }

    else {
      hi = mid;
    }
  }

  if (lo + 1 >= count) {
    return point[lo].value;
  }

  const double len = (double)(point[lo + 1].tick - point[lo].tick);
  const double s = daw_env_seg((double)(tick - point[lo].tick) / len,
                               point[lo].curve, point[lo].shape);
  return point[lo].value + (point[lo + 1].value - point[lo].value) * s;
}

double daw_env_at_frames(const int64_t *frame, const float *value,
                         const float *curve, const uint8_t *shape, size_t count,
                         int64_t at) {
  if (!count) {
    return -1.0;
  }

  if (at < frame[0]) {
    return value[0];
  }

  size_t lo = 0;
  size_t hi = count;

  while (hi - lo > 1) {
    const size_t mid = (lo + hi) / 2;
    if (frame[mid] <= at) {
      lo = mid;
    }

    else {
      hi = mid;
    }
  }

  if (lo + 1 >= count) {
    return value[lo];
  }

  const double len = (double)(frame[lo + 1] - frame[lo]);
  const double s =
      daw_env_seg((double)(at - frame[lo]) / len, curve[lo], shape[lo]);
  return value[lo] + (value[lo + 1] - value[lo]) * s;
}

int daw_env_insert(DAW_ENVELOPE *env, int64_t tick, float value) {
  if (env->n_points == env->cap_points) {
    const size_t cap = env->cap_points ? env->cap_points * 2 : 16;
    DAW_AUTO_POINT *grown = realloc(env->points, cap * sizeof(*grown));

    if (!grown) {
      return -1;
    }

    env->points = grown;
    env->cap_points = cap;
  }

  size_t at = env->n_points;
  while (at > 0 && env->points[at - 1].tick > tick) {
    at--;
  }

  memmove(&env->points[at + 1], &env->points[at],
          (env->n_points - at) * sizeof(*env->points));
  env->points[at] = (DAW_AUTO_POINT){.tick = tick,
                                     .value = value < 0.0f   ? 0.0f
                                              : value > 1.0f ? 1.0f
                                                             : value};
  env->n_points++;

  return (int)at;
}

void daw_env_remove(DAW_ENVELOPE *env, size_t at) {
  if (at >= env->n_points) {
    return;
  }

  memmove(&env->points[at], &env->points[at + 1],
          (env->n_points - at - 1) * sizeof(*env->points));
  env->n_points--;
}

void daw_env_clear(DAW_ENVELOPE *env, int64_t from, int64_t to) {
  size_t count = 0;
  for (size_t i = 0; i < env->n_points; i++) {
    if (env->points[i].tick < from || env->points[i].tick >= to) {
      env->points[count++] = env->points[i];
    }
  }

  env->n_points = count;
}

size_t daw_env_thin(DAW_ENVELOPE *env, float tolerance) {
  return daw_env_thin_range(env, INT64_MIN, INT64_MAX, tolerance);
}

size_t daw_env_thin_range(DAW_ENVELOPE *env, int64_t from, int64_t to,
                          float tolerance) {
  size_t gone = 0;
  /* a point between two kept ones, on their straight line: dropped (the
   * next one then measured from the last kept) */
  size_t i = 1;

  while (env->n_points > 2 && i + 1 < env->n_points) {
    const DAW_AUTO_POINT *a = &env->points[i - 1];
    const DAW_AUTO_POINT *b = &env->points[i];
    const DAW_AUTO_POINT *point = &env->points[i + 1];
    const double len = (double)(point->tick - a->tick);
    const double line = len > 0.0
                            ? a->value + (point->value - a->value) *
                                             ((double)(b->tick - a->tick) / len)
                            : a->value;

    if (b->tick >= from && b->tick < to && a->curve == 0.0f &&
        b->curve == 0.0f && a->shape == DAW_AUTO_CURVE &&
        b->shape == DAW_AUTO_CURVE && b->tick != a->tick &&
        b->tick != point->tick && fabs(line - b->value) <= tolerance) {
      daw_env_remove(env, i);
      gone++;
    }

    else {
      i++;
    }
  }

  return gone;
}

const DAW_PARAM_INFO *daw_env_info(const DAW_PROJECT *project,
                                   const DAW_TRACK *track,
                                   const DAW_ENVELOPE *env,
                                   DAW_DEVICE **device) {
  (void)track;
  if (device) {
    *device = NULL;
  }

  if (env->kind == DAW_AUTO_MIXER) {
    return daw_mixer_param(env->param);
  }

  DAW_DEVICE *dev = daw_project_device((DAW_PROJECT *)project, env->device);
  if (!dev || env->param >= dev->type->n_params) {
    return NULL;
  }

  if (device) {
    *device = dev;
  }

  return &dev->type->params[env->param];
}
