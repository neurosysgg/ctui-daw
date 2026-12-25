#include "envelope.h"

#include "layout.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

DAW_ENVELOPE *daw_ui_env_shown(DAW_TRACK *track) {
  for (size_t i = 0; i < track->n_envs; i++) {
    if (track->envs[i]->shown) {
      return track->envs[i];
    }
  }

  /* none picked: the first that moves something (an import's), else the
   * volume */
  for (size_t i = 0; i < track->n_envs; i++) {
    if (track->envs[i]->n_points) {
      track->envs[i]->shown = 1;
      return track->envs[i];
    }
  }

  DAW_ENVELOPE *env = daw_env_get(track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  if (env) {
    env->shown = 1;
  }

  return env;
}

void daw_ui_env_show(DAW_TRACK *track, DAW_ENVELOPE *env) {
  for (size_t i = 0; i < track->n_envs; i++) {
    track->envs[i]->shown = track->envs[i] == env;
  }
}

/* the order cycled through: the mixer's volume, its pan, then the rest
 * with points as they were made */
static int listed(const DAW_ENVELOPE *env) {
  return env->n_points ||
         (env->kind == DAW_AUTO_MIXER && env->param <= DAW_MIXER_PAN);
}

DAW_ENVELOPE *daw_ui_env_cycle(const DAW_PROJECT *project, DAW_TRACK *track,
                               int dir) {
  (void)project;
  /* the volume's and the pan's lanes are always there to pick */
  if (!daw_env_get(track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME) ||
      !daw_env_get(track, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN)) {
    return NULL;
  }

  DAW_ENVELOPE *cur = daw_ui_env_shown(track);
  DAW_ENVELOPE *order[256];
  size_t count = 0;
  size_t at = 0;

  order[count++] = daw_env_find(track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  order[count++] = daw_env_find(track, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN);

  for (size_t i = 0; i < track->n_envs && count < 256; i++) {
    DAW_ENVELOPE *env = track->envs[i];
    if (env != order[0] && env != order[1] && (listed(env) || env == cur) &&
        daw_env_info(project, track, env, NULL)) {
      order[count++] = env;
    }
  }

  for (size_t i = 0; i < count; i++) {
    if (order[i] == cur) {
      at = i;
    }
  }

  DAW_ENVELOPE *next = order[(at + count + (size_t)(dir < 0 ? -1 : 1)) % count];
  daw_ui_env_show(track, next);
  return next;
}

static void target(DAW_UI_ENV_TARGET *out, size_t cap, size_t *len,
                   DAW_TRACK *track, uint8_t kind, uint32_t device,
                   uint32_t param, uint32_t group) {
  if (*len < cap) {
    out[*len] = (DAW_UI_ENV_TARGET){kind, device, param, group,
                                    daw_env_find(track, kind, device, param)};
  }

  (*len)++;
}

static void chain_targets(DAW_CHAIN *chain, DAW_TRACK *track,
                          DAW_UI_ENV_TARGET *out, size_t cap, size_t *len,
                          uint32_t *group) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    const uint32_t g = ++*group;

    for (uint32_t k = 0; k < device->type->n_params; k++) {
      const unsigned flags = device->type->params[k].flags;
      const DAW_ENVELOPE *env =
          daw_env_find(track, DAW_AUTO_DEVICE, device->id, k);

      if ((env && env->n_points) ||
          ((flags & DAW_PARAM_AUTOMATE) &&
           !(flags & (DAW_PARAM_HIDDEN | DAW_PARAM_REBUILD)))) {
        target(out, cap, len, track, DAW_AUTO_DEVICE, device->id, k, g);
      }
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      chain_targets(daw_rack_inner(device, k), track, out, cap, len, group);
    }
  }
}

/* whether the device with id is in `chain`, at any depth */
static int chain_holds(const DAW_CHAIN *chain, uint32_t id) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    if (device->id == id) {
      return 1;
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      if (chain_holds(daw_rack_inner(device, k), id)) {
        return 1;
      }
    }
  }

  return 0;
}

size_t daw_ui_env_targets(const DAW_PROJECT *project, DAW_TRACK *track,
                          DAW_UI_ENV_TARGET *out, size_t cap) {
  size_t len = 0;
  uint32_t group = 0;

  target(out, cap, &len, track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME, 0);
  target(out, cap, &len, track, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN, 0);
  const int sends = daw_project_returns(project);

  for (int k = 0; k < sends && k < DAW_SENDS; k++) {
    target(out, cap, &len, track, DAW_AUTO_MIXER, 0,
           DAW_MIXER_SEND + (uint32_t)k, 0);
  }

  chain_targets(&track->chain, track, out, cap, &len, &group);
  /* lanes with points on a device elsewhere (or a send past the returns):
   * a group of their own, last */
  for (size_t i = 0, g = 0; i < track->n_envs; i++) {
    DAW_ENVELOPE *env = track->envs[i];
    const int listed =
        env->kind == DAW_AUTO_MIXER
            ? env->param < DAW_MIXER_SEND +
                               (uint32_t)(sends < DAW_SENDS ? sends : DAW_SENDS)
            : chain_holds(&track->chain, env->device);

    if (!listed && env->n_points && daw_env_info(project, track, env, NULL)) {
      g = g ? g : ++group;
      target(out, cap, &len, track, env->kind, env->device, env->param,
             (uint32_t)g);
    }
  }

  return len;
}

DAW_ENVELOPE *daw_ui_env_pick(DAW_TRACK *track,
                              const DAW_UI_ENV_TARGET *target) {
  DAW_ENVELOPE *env = daw_env_get(track, (DAW_AUTO_KIND)target->kind,
                                  target->device, target->param);
  if (env) {
    daw_ui_env_show(track, env);
  }

  return env;
}

int daw_ui_env_moving(const DAW_TRACK *track, const DAW_ENVELOPE *env,
                      int *at) {
  int count = 0;
  *at = 0;

  for (size_t i = 0; i < track->n_envs; i++) {
    if (track->envs[i]->n_points) {
      count++;
      *at = track->envs[i] == env ? count : *at;
    }
  }

  return count;
}

int daw_ui_env_knobs(const DAW_PROJECT *project, DAW_TRACK *track) {
  int added = 0;
  for (size_t i = 0; i < track->n_envs; i++) {
    const DAW_ENVELOPE *env = track->envs[i];
    DAW_DEVICE *device = NULL;

    if (!env->n_points || env->kind != DAW_AUTO_DEVICE ||
        !daw_env_info(project, track, env, &device) || !device ||
        !device->type->plugin || !daw_ui_knobbable(device, env->param) ||
        daw_device_shown(device, env->param) >= 0) {
      continue;
    }

    /* a small plugin not configured shows all its knobs already: picking
     * one would leave it alone on the panel */
    uint32_t idx[DAW_UI_SLOTS];
    if (!device->configured && daw_ui_plugin_knobs(device, idx, DAW_UI_SLOTS)) {
      continue;
    }

    added += daw_device_show(device, env->param, 1) > 0;
  }

  return added;
}

void daw_ui_env_label(const DAW_PROJECT *project, const DAW_TRACK *track,
                      const DAW_ENVELOPE *env, char *buf, size_t cap) {
  DAW_DEVICE *device;
  const DAW_PARAM_INFO *info = daw_env_info(project, track, env, &device);

  if (!info) {
    snprintf(buf, cap, "?");
  }

  else if (env->kind == DAW_AUTO_MIXER && env->param >= DAW_MIXER_SEND) {
    snprintf(buf, cap, "Mixer: send %c",
             (char)('A' + (env->param - DAW_MIXER_SEND)));
  }

  else if (env->kind == DAW_AUTO_MIXER) {
    snprintf(buf, cap, "Mixer: %s", info->name);
  }

  else {
    char title[256];
    snprintf(buf, cap, "%s: %s", daw_device_title(device, title, sizeof title),
             info->name);
  }
}

/* the knob's value (0..1) the lane stands for */
static double knob(const DAW_PROJECT *project, const DAW_TRACK *track,
                   const DAW_ENVELOPE *env) {
  DAW_DEVICE *device;
  const DAW_PARAM_INFO *info = daw_env_info(project, track, env, &device);

  if (!info) {
    return 0.0;
  }

  const DAW_MIXER *mixer = &track->chain.mixer;
  const float value =
      device                           ? device->params[env->param]
      : env->param == DAW_MIXER_VOLUME ? daw_mixer_gain_db(mixer->volume)
      : env->param == DAW_MIXER_PAN    ? mixer->pan
      : env->param - DAW_MIXER_SEND < DAW_SENDS
          ? daw_mixer_gain_db(mixer->send[env->param - DAW_MIXER_SEND])
          : info->def;
  return daw_param_to_norm(info, value);
}

double daw_ui_env_value(const DAW_PROJECT *project, const DAW_TRACK *track,
                        const DAW_ENVELOPE *env, int64_t tick) {
  const double value = daw_env_at(env, tick);
  return value < 0.0 ? knob(project, track, env) : value;
}

void daw_ui_env_text(const DAW_PROJECT *project, const DAW_TRACK *track,
                     const DAW_ENVELOPE *env, double value, char *buf,
                     size_t cap) {
  const DAW_PARAM_INFO *info = daw_env_info(project, track, env, NULL);
  if (!info) {
    snprintf(buf, cap, "?");
    return;
  }

  const float level = daw_param_from_norm(info, value);
  if (!strcmp(info->unit, "dB") && level <= info->min && info->min <= -60.0f) {
    snprintf(buf, cap, "-inf dB");
  }

  else {
    daw_param_text(info, level, buf, cap);
  }
}

int daw_ui_env_dot(double value, int h) {
  const int dots = h * 4;
  int y = (int)lround((1.0 - value) * (dots - 1));
  return y < 0 ? 0 : (y >= dots ? dots - 1 : y);
}

double daw_ui_env_dot_value(int y, int h) {
  const int dots = h * 4;
  const double value = dots > 1 ? 1.0 - (double)y / (dots - 1) : 0.5;
  return value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
}

int daw_ui_env_point_at(const DAW_ENVELOPE *env, int64_t tick, int64_t zoom) {
  int best = -1;
  int64_t best_d = 0;
  const int64_t mid = tick + zoom / 2;

  for (size_t i = 0; i < env->n_points; i++) {
    const int64_t when = env->points[i].tick;
    if (when < tick || when >= tick + (zoom > 0 ? zoom : 1)) {
      continue;
    }

    const int64_t delta = when > mid ? when - mid : mid - when;
    if (best < 0 || delta < best_d) {
      best = (int)i;
      best_d = delta;
    }
  }

  return best;
}

/* `history` NULL: no history (a clip's lane edited as an envelope, rollctl.c:
 * the clip's points are what's touched) */
static void touch(DAW_HISTORY *history, DAW_ENVELOPE *env) {
  if (history) {
    daw_edit_touch_array(history, &env->points, &env->n_points,
                         &env->cap_points, sizeof(*env->points));
  }
}

int daw_ui_env_add(DAW_HISTORY *history, DAW_ENVELOPE *env, int64_t tick,
                   float value) {
  touch(history, env);
  return daw_env_insert(env, tick < 0 ? 0 : tick, value);
}

int daw_ui_env_toggle(DAW_HISTORY *history, DAW_ENVELOPE *env, int64_t tick,
                      float value) {
  for (size_t i = 0; i < env->n_points; i++) {
    if (env->points[i].tick == tick) {
      daw_ui_env_remove(history, env, i);
      return 0;
    }
  }

  const double at = daw_env_at(env, tick);
  return daw_ui_env_add(history, env, tick, at < 0.0 ? value : (float)at) < 0
             ? -1
             : 1;
}

void daw_ui_env_remove(DAW_HISTORY *history, DAW_ENVELOPE *env, size_t at) {
  touch(history, env);
  daw_env_remove(env, at);
}

int daw_ui_env_move(DAW_HISTORY *history, DAW_ENVELOPE *env, size_t at,
                    int64_t tick, float value) {
  if (at >= env->n_points) {
    return -1;
  }

  touch(history, env);
  const int64_t lo = at > 0 ? env->points[at - 1].tick : 0;
  const int64_t hi =
      at + 1 < env->n_points ? env->points[at + 1].tick : INT64_MAX;
  DAW_AUTO_POINT *point = &env->points[at];

  point->tick = tick < lo ? lo : (tick > hi ? hi : tick);
  point->value = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
  return (int)at;
}

void daw_ui_env_curve(DAW_HISTORY *history, DAW_ENVELOPE *env, size_t at,
                      float curve) {
  if (at + 1 >= env->n_points) {
    return; /* the last point has no segment after it */
  }

  touch(history, env);
  env->points[at].curve = curve < -1.0f ? -1.0f : (curve > 1.0f ? 1.0f : curve);
}

void daw_ui_env_set_shape(DAW_HISTORY *history, DAW_ENVELOPE *env, size_t at,
                          uint8_t shape) {
  if (at + 1 >= env->n_points || shape >= DAW_AUTO_SHAPES) {
    return;
  }

  touch(history, env);
  env->points[at].shape = shape;
}

int daw_ui_env_handle(const DAW_ENVELOPE *env, size_t at, double *along,
                      double *value) {
  if (at + 1 >= env->n_points) {
    return 0;
  }

  const DAW_AUTO_POINT *a = &env->points[at];
  const DAW_AUTO_POINT *b = &env->points[at + 1];
  double u = 0.5;
  double s = 0.5;

  switch (a->shape) {
  case DAW_AUTO_CURVE:
  case DAW_AUTO_EXP:
    s = daw_env_seg(u, a->curve, a->shape);
    break;
  case DAW_AUTO_SCURVE:
    u = 0.25;
    s = daw_env_seg(u, a->curve, a->shape);
    break;
  case DAW_AUTO_HOLD:
    s = 0.0;
    break;
  default:
    break;
  }

  *along = u;
  *value = a->value + (b->value - a->value) * s;
  return 1;
}

int daw_ui_env_handle_dir(const DAW_ENVELOPE *env, size_t at) {
  if (at + 1 >= env->n_points) {
    return 0;
  }

  const DAW_AUTO_POINT *a = &env->points[at];
  const DAW_AUTO_POINT *b = &env->points[at + 1];

  switch (a->shape) {
  case DAW_AUTO_HOLD:
    return 0;
  case DAW_AUTO_STAIRS:
  case DAW_AUTO_SMOOTH_STAIRS:
  case DAW_AUTO_PULSE:
  case DAW_AUTO_WAVE:
    return 1; /* up: more of them */
  default:
    /* a bend later (> 0) keeps it near the first value longer: under a
     * rise's line, over a fall's */
    return b->value > a->value ? -1 : (b->value < a->value ? 1 : 0);
  }
}

int daw_ui_env_segment(const DAW_ENVELOPE *env, int64_t tick) {
  int at = -1;
  for (size_t i = 0; i < env->n_points && env->points[i].tick <= tick; i++) {
    at = (int)i;
  }

  return at >= 0 && (size_t)at + 1 < env->n_points ? at : -1;
}

void daw_ui_env_clear(DAW_HISTORY *history, DAW_ENVELOPE *env, int64_t from,
                      int64_t to) {
  touch(history, env);
  daw_env_clear(env, from, to);
}

size_t daw_ui_env_thin(DAW_HISTORY *history, DAW_ENVELOPE *env) {
  touch(history, env);
  return daw_env_thin(env, 0.01f);
}

/* the old line's value at tick (the snapshot's) */
static double old_at(const DAW_UI_ENV_REC *rec, int64_t tick) {
  const DAW_ENVELOPE env = {.points = rec->old, .n_points = rec->n_old};
  return daw_env_at(&env, tick);
}

int daw_ui_env_rec_write(DAW_HISTORY *history, DAW_UI_ENV_REC *rec,
                         DAW_ENVELOPE *env, int64_t tick, float value) {
  tick = tick < 0 ? 0 : tick;
  if (rec->e != env || tick < rec->last) {
    /* another lane, or the playhead back (a loop): a new stretch */
    daw_ui_env_rec_end(rec);
    *rec = (DAW_UI_ENV_REC){.e = env,
                            .had = env->n_points > 0,
                            .was_off = env->off,
                            .from = tick,
                            .last = tick - 1};

    if (rec->had) {
      rec->old = malloc(env->n_points * sizeof(*rec->old));
      if (!rec->old) {
        rec->e = NULL;
        return 0;
      }

      memcpy(rec->old, env->points, env->n_points * sizeof(*rec->old));
      rec->n_old = env->n_points;

      /* the old line kept up to the stretch */
      if (tick > 0 && daw_ui_env_add(history, env, tick - 1,
                                     (float)old_at(rec, tick - 1)) < 0) {
        return 0;
      }
    }

    env->off = 1; /* played as the hand moves it meanwhile */
  }

  /* what's there up to tick replaced -- the last write's way back too;
   * the same tick again: its value */
  daw_ui_env_clear(history, env, tick == rec->last ? tick : rec->last + 1,
                   tick + 2);
  rec->last = tick;

  if (daw_ui_env_add(history, env, tick, value) < 0 ||
      (rec->had && daw_ui_env_add(history, env, tick + 1,
                                  (float)old_at(rec, tick + 1)) < 0)) {
    return 0;
  }

  /* the stretch thinned as it goes (its last points kept) */
  daw_env_thin_range(env, rec->from, tick, 0.005f);
  return 1;
}

void daw_ui_env_rec_end(DAW_UI_ENV_REC *rec) {
  if (rec->e) {
    rec->e->off = rec->was_off;
  }

  free(rec->old);
  *rec = (DAW_UI_ENV_REC){0};
}

/* --- a stretch ------------------------------------------------------------ */

/* [a, b) of `env` replaced by in[`count`] (ticks inside [a, b], by tick;
 * `count` 0: the line straight across). The line outside stays: what it was
 * just before a and at b are points there, so the inside may jump at either
 * end. */
static int replace(DAW_HISTORY *history, const DAW_PROJECT *project,
                   const DAW_TRACK *track, DAW_ENVELOPE *env, int64_t a,
                   int64_t b, const DAW_AUTO_POINT *in, size_t count) {
  const double before =
      daw_ui_env_value(project, track, env, a > 0 ? a - 1 : 0);
  const double after = daw_ui_env_value(project, track, env, b);
  int at_b = 0;

  for (size_t i = 0; i < env->n_points; i++) {
    at_b += env->points[i].tick == b;
  }

  touch(history, env);
  /* a jump at b: only what it goes on from counts */
  while (at_b > 1) {
    size_t i = 0;
    while (env->points[i].tick != b) {
      i++;
    }

    daw_env_remove(env, i);
    at_b--;
  }

  /* those to come after what goes in at b */
  DAW_AUTO_POINT keep = {0};
  if (at_b) {
    for (size_t i = 0; i < env->n_points; i++) {
      if (env->points[i].tick == b) {
        keep = env->points[i];
        daw_env_remove(env, i);
        break;
      }
    }
  }

  daw_env_clear(env, a, b);
  if (a > 0 && daw_env_insert(env, a, (float)before) < 0) {
    return 0;
  }

  for (size_t i = 0; i < count; i++) {
    const int idx = daw_env_insert(env, in[i].tick, in[i].value);
    if (idx < 0) {
      return 0;
    }

    env->points[idx].curve = in[i].curve;
    env->points[idx].shape = in[i].shape;
  }

  const int idx = daw_env_insert(env, b, at_b ? keep.value : (float)after);
  if (idx < 0) {
    return 0;
  }

  env->points[idx].curve = keep.curve;
  env->points[idx].shape = keep.shape;
  return 1;
}

int daw_ui_env_cut(DAW_HISTORY *history, const DAW_PROJECT *project,
                   const DAW_TRACK *track, DAW_ENVELOPE *env, int64_t a,
                   int64_t b) {
  return replace(history, project, track, env, a, b, NULL, 0);
}

const char *daw_ui_shape_name(DAW_UI_SHAPE shape) {
  static const char *const NAMES[DAW_UI_SHAPES] = {
      "Ramp &up", "Ramp &down", "&Triangle", "&Sine", "Sa&w", "S&quare"};
  return NAMES[shape];
}

#define SHAPE_POINTS 33 /* a sine's, straight between them */

int daw_ui_env_shape(DAW_HISTORY *history, const DAW_PROJECT *project,
                     const DAW_TRACK *track, DAW_ENVELOPE *env, int64_t a,
                     int64_t b, DAW_UI_SHAPE shape) {
  DAW_AUTO_POINT in[SHAPE_POINTS];
  const int64_t len = b - a;
  size_t count = 0;
#define PT(at, level)                                                          \
  (in[count++] = (DAW_AUTO_POINT){.tick = a + (at), .value = (float)(level)})
  switch (shape) {
  case DAW_UI_SHAPE_RAMP_UP:
    PT(0, 0.0);
    PT(len, 1.0);
    break;
  case DAW_UI_SHAPE_RAMP_DOWN:
    PT(0, 1.0);
    PT(len, 0.0);
    break;
  case DAW_UI_SHAPE_TRIANGLE:
    PT(0, 0.0);
    PT(len / 2, 1.0);
    PT(len, 0.0);
    break;
  case DAW_UI_SHAPE_SAW:
    PT(0, 1.0);
    PT(len / 2, 0.0);
    PT(len / 2, 1.0);
    PT(len, 0.0);
    break;
  case DAW_UI_SHAPE_SQUARE:
    PT(0, 1.0);
    PT(len / 2, 1.0);
    PT(len / 2, 0.0);
    PT(len, 0.0);
    break;
  default:
    for (int i = 0; i < SHAPE_POINTS; i++) {
      const double u = (double)i / (SHAPE_POINTS - 1);
      PT((int64_t)((double)len * u),
         0.5 + 0.5 * sin(2.0 * 3.14159265358979323846 * u));
    }

    break;
  }
#undef PT
  return replace(history, project, track, env, a, b, in, count);
}

/* the stretch's points: the line at both ends, what lies between; the
 * caller frees them */
static DAW_AUTO_POINT *stretch(const DAW_PROJECT *project,
                               const DAW_TRACK *track, const DAW_ENVELOPE *env,
                               int64_t a, int64_t b, size_t *out) {
  DAW_AUTO_POINT *point = malloc((env->n_points + 2) * sizeof *point);
  if (!point) {
    return NULL;
  }

  size_t count = 0;
  point[count++] = (DAW_AUTO_POINT){
      .tick = a, .value = (float)daw_ui_env_value(project, track, env, a)};

  for (size_t i = 0; i < env->n_points; i++) {
    if (env->points[i].tick > a && env->points[i].tick < b) {
      point[count++] = env->points[i];
    }

    else if (env->points[i].tick == a) {
      point[0].curve = env->points[i].curve;
      point[0].shape = env->points[i].shape;
    }

    else if (env->points[i].tick < a &&
             env->points[i].shape != DAW_AUTO_CURVE) {
      /* a held or stepped segment going through a: the same from there (a
       * curve's piece straight) */
      point[0].curve = env->points[i].curve;
      point[0].shape = env->points[i].shape;
    }

    else if (env->points[i].tick < a) {
      point[0].curve = 0.0f;
      point[0].shape = DAW_AUTO_CURVE;
    }
  }

  point[count++] = (DAW_AUTO_POINT){
      .tick = b,
      .value = (float)daw_ui_env_value(project, track, env, b > 0 ? b - 1 : 0)};
  *out = count;
  return point;
}

int daw_ui_env_trim(DAW_HISTORY *history, const DAW_PROJECT *project,
                    const DAW_TRACK *track, DAW_ENVELOPE *env, int64_t a,
                    int64_t b, float delta) {
  size_t len;
  DAW_AUTO_POINT *point = stretch(project, track, env, a, b, &len);

  if (!point) {
    return 0;
  }

  for (size_t i = 0; i < len; i++) {
    const float value = point[i].value + delta;
    point[i].value = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
  }

  const int ok = replace(history, project, track, env, a, b, point, len);
  free(point);
  return ok;
}

void daw_ui_env_board_free(DAW_UI_ENV_BOARD *board) {
  free(board->points);
  *board = (DAW_UI_ENV_BOARD){0};
}

int daw_ui_env_copy(const DAW_PROJECT *project, const DAW_TRACK *track,
                    const DAW_ENVELOPE *env, int64_t a, int64_t b,
                    DAW_UI_ENV_BOARD *out) {
  size_t len;
  DAW_AUTO_POINT *point = stretch(project, track, env, a, b, &len);

  if (!point) {
    return 0;
  }

  for (size_t i = 0; i < len; i++) {
    point[i].tick -= a;
  }

  daw_ui_env_board_free(out);
  *out = (DAW_UI_ENV_BOARD){point, len, b - a};
  return 1;
}

int daw_ui_env_paste(DAW_HISTORY *history, const DAW_PROJECT *project,
                     const DAW_TRACK *track, DAW_ENVELOPE *env,
                     const DAW_UI_ENV_BOARD *board, int64_t at) {
  DAW_AUTO_POINT *point = malloc(board->n * sizeof *point);
  if (!point) {
    return 0;
  }

  for (size_t i = 0; i < board->n; i++) {
    point[i] = board->points[i];
    point[i].tick += at;
  }

  const int ok = replace(history, project, track, env, at, at + board->length,
                         point, board->n);
  free(point);
  return ok;
}
