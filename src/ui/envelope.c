#include "envelope.h"

#include "layout.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

DAW_ENVELOPE *daw_ui_env_shown(DAW_TRACK *t) {
  for (size_t i = 0; i < t->n_envs; i++) {
    if (t->envs[i]->shown) {
      return t->envs[i];
    }
  }
  /* none picked: the first that moves something (an import's), else the
   * volume */
  for (size_t i = 0; i < t->n_envs; i++) {
    if (t->envs[i]->n_points) {
      t->envs[i]->shown = 1;
      return t->envs[i];
    }
  }
  DAW_ENVELOPE *e = daw_env_get(t, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  if (e) {
    e->shown = 1;
  }
  return e;
}

void daw_ui_env_show(DAW_TRACK *t, DAW_ENVELOPE *e) {
  for (size_t i = 0; i < t->n_envs; i++) {
    t->envs[i]->shown = t->envs[i] == e;
  }
}

/* the order cycled through: the mixer's volume, its pan, then the rest
 * with points as they were made */
static int listed(const DAW_ENVELOPE *e) {
  return e->n_points ||
         (e->kind == DAW_AUTO_MIXER && e->param <= DAW_MIXER_PAN);
}

DAW_ENVELOPE *daw_ui_env_cycle(const DAW_PROJECT *p, DAW_TRACK *t, int dir) {
  (void)p;
  /* the volume's and the pan's lanes are always there to pick */
  if (!daw_env_get(t, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME) ||
      !daw_env_get(t, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN)) {
    return NULL;
  }
  DAW_ENVELOPE *cur = daw_ui_env_shown(t);
  DAW_ENVELOPE *order[256];
  size_t n = 0, at = 0;
  order[n++] = daw_env_find(t, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  order[n++] = daw_env_find(t, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN);
  for (size_t i = 0; i < t->n_envs && n < 256; i++) {
    DAW_ENVELOPE *e = t->envs[i];
    if (e != order[0] && e != order[1] && (listed(e) || e == cur) &&
        daw_env_info(p, t, e, NULL)) {
      order[n++] = e;
    }
  }
  for (size_t i = 0; i < n; i++) {
    if (order[i] == cur) {
      at = i;
    }
  }
  DAW_ENVELOPE *next = order[(at + n + (size_t)(dir < 0 ? -1 : 1)) % n];
  daw_ui_env_show(t, next);
  return next;
}

static void target(DAW_UI_ENV_TARGET *out, size_t cap, size_t *n, DAW_TRACK *t,
                   uint8_t kind, uint32_t device, uint32_t param,
                   uint32_t group) {
  if (*n < cap) {
    out[*n] = (DAW_UI_ENV_TARGET){kind, device, param, group,
                                  daw_env_find(t, kind, device, param)};
  }
  (*n)++;
}

static void chain_targets(DAW_CHAIN *c, DAW_TRACK *t, DAW_UI_ENV_TARGET *out,
                          size_t cap, size_t *n, uint32_t *group) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    const uint32_t g = ++*group;
    for (uint32_t k = 0; k < d->type->n_params; k++) {
      const unsigned f = d->type->params[k].flags;
      const DAW_ENVELOPE *e = daw_env_find(t, DAW_AUTO_DEVICE, d->id, k);
      if ((e && e->n_points) ||
          ((f & DAW_PARAM_AUTOMATE) &&
           !(f & (DAW_PARAM_HIDDEN | DAW_PARAM_REBUILD)))) {
        target(out, cap, n, t, DAW_AUTO_DEVICE, d->id, k, g);
      }
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      chain_targets(daw_rack_inner(d, k), t, out, cap, n, group);
    }
  }
}

/* whether the device with id is in c, at any depth */
static int chain_holds(const DAW_CHAIN *c, uint32_t id) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->id == id) {
      return 1;
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      if (chain_holds(daw_rack_inner(d, k), id)) {
        return 1;
      }
    }
  }
  return 0;
}

size_t daw_ui_env_targets(const DAW_PROJECT *p, DAW_TRACK *t,
                          DAW_UI_ENV_TARGET *out, size_t cap) {
  size_t n = 0;
  uint32_t group = 0;
  target(out, cap, &n, t, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME, 0);
  target(out, cap, &n, t, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN, 0);
  const int sends = daw_project_returns(p);
  for (int k = 0; k < sends && k < DAW_SENDS; k++) {
    target(out, cap, &n, t, DAW_AUTO_MIXER, 0, DAW_MIXER_SEND + (uint32_t)k, 0);
  }
  chain_targets(&t->chain, t, out, cap, &n, &group);
  /* lanes with points on a device elsewhere (or a send past the returns):
   * a group of their own, last */
  for (size_t i = 0, g = 0; i < t->n_envs; i++) {
    DAW_ENVELOPE *e = t->envs[i];
    const int listed =
        e->kind == DAW_AUTO_MIXER
            ? e->param < DAW_MIXER_SEND +
                             (uint32_t)(sends < DAW_SENDS ? sends : DAW_SENDS)
            : chain_holds(&t->chain, e->device);
    if (!listed && e->n_points && daw_env_info(p, t, e, NULL)) {
      g = g ? g : ++group;
      target(out, cap, &n, t, e->kind, e->device, e->param, (uint32_t)g);
    }
  }
  return n;
}

DAW_ENVELOPE *daw_ui_env_pick(DAW_TRACK *t, const DAW_UI_ENV_TARGET *g) {
  DAW_ENVELOPE *e = daw_env_get(t, (DAW_AUTO_KIND)g->kind, g->device, g->param);
  if (e) {
    daw_ui_env_show(t, e);
  }
  return e;
}

int daw_ui_env_moving(const DAW_TRACK *t, const DAW_ENVELOPE *e, int *at) {
  int n = 0;
  *at = 0;
  for (size_t i = 0; i < t->n_envs; i++) {
    if (t->envs[i]->n_points) {
      n++;
      *at = t->envs[i] == e ? n : *at;
    }
  }
  return n;
}

int daw_ui_env_knobs(const DAW_PROJECT *p, DAW_TRACK *t) {
  int added = 0;
  for (size_t i = 0; i < t->n_envs; i++) {
    const DAW_ENVELOPE *e = t->envs[i];
    DAW_DEVICE *d = NULL;
    if (!e->n_points || e->kind != DAW_AUTO_DEVICE ||
        !daw_env_info(p, t, e, &d) || !d || !d->type->plugin ||
        !daw_ui_knobbable(d, e->param) || daw_device_shown(d, e->param) >= 0) {
      continue;
    }
    /* a small plugin not configured shows all its knobs already: picking
     * one would leave it alone on the panel */
    uint32_t k[DAW_UI_SLOTS];
    if (!d->configured && daw_ui_plugin_knobs(d, k, DAW_UI_SLOTS)) {
      continue;
    }
    added += daw_device_show(d, e->param, 1) > 0;
  }
  return added;
}

void daw_ui_env_label(const DAW_PROJECT *p, const DAW_TRACK *t,
                      const DAW_ENVELOPE *e, char *buf, size_t cap) {
  DAW_DEVICE *d;
  const DAW_PARAM_INFO *pi = daw_env_info(p, t, e, &d);
  if (!pi) {
    snprintf(buf, cap, "?");
  } else if (e->kind == DAW_AUTO_MIXER && e->param >= DAW_MIXER_SEND) {
    snprintf(buf, cap, "Mixer: send %c",
             (char)('A' + (e->param - DAW_MIXER_SEND)));
  } else if (e->kind == DAW_AUTO_MIXER) {
    snprintf(buf, cap, "Mixer: %s", pi->name);
  } else {
    char title[256];
    snprintf(buf, cap, "%s: %s", daw_device_title(d, title, sizeof title),
             pi->name);
  }
}

/* the knob's value (0..1) the lane stands for */
static double knob(const DAW_PROJECT *p, const DAW_TRACK *t,
                   const DAW_ENVELOPE *e) {
  DAW_DEVICE *d;
  const DAW_PARAM_INFO *pi = daw_env_info(p, t, e, &d);
  if (!pi) {
    return 0.0;
  }
  const DAW_MIXER *m = &t->chain.mixer;
  const float v = d                              ? d->params[e->param]
                  : e->param == DAW_MIXER_VOLUME ? daw_mixer_gain_db(m->volume)
                  : e->param == DAW_MIXER_PAN    ? m->pan
                  : e->param - DAW_MIXER_SEND < DAW_SENDS
                      ? daw_mixer_gain_db(m->send[e->param - DAW_MIXER_SEND])
                      : pi->def;
  return daw_param_to_norm(pi, v);
}

double daw_ui_env_value(const DAW_PROJECT *p, const DAW_TRACK *t,
                        const DAW_ENVELOPE *e, int64_t tick) {
  const double v = daw_env_at(e, tick);
  return v < 0.0 ? knob(p, t, e) : v;
}

void daw_ui_env_text(const DAW_PROJECT *p, const DAW_TRACK *t,
                     const DAW_ENVELOPE *e, double value, char *buf,
                     size_t cap) {
  const DAW_PARAM_INFO *pi = daw_env_info(p, t, e, NULL);
  if (!pi) {
    snprintf(buf, cap, "?");
    return;
  }
  const float v = daw_param_from_norm(pi, value);
  if (!strcmp(pi->unit, "dB") && v <= pi->min && pi->min <= -60.0f) {
    snprintf(buf, cap, "-inf dB");
  } else {
    daw_param_text(pi, v, buf, cap);
  }
}

int daw_ui_env_dot(double value, int h) {
  const int dots = h * 4;
  int y = (int)lround((1.0 - value) * (dots - 1));
  return y < 0 ? 0 : (y >= dots ? dots - 1 : y);
}

double daw_ui_env_dot_value(int y, int h) {
  const int dots = h * 4;
  const double v = dots > 1 ? 1.0 - (double)y / (dots - 1) : 0.5;
  return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

int daw_ui_env_point_at(const DAW_ENVELOPE *e, int64_t tick, int64_t zoom) {
  int best = -1;
  int64_t best_d = 0;
  const int64_t mid = tick + zoom / 2;
  for (size_t i = 0; i < e->n_points; i++) {
    const int64_t t = e->points[i].tick;
    if (t < tick || t >= tick + (zoom > 0 ? zoom : 1)) {
      continue;
    }
    const int64_t d = t > mid ? t - mid : mid - t;
    if (best < 0 || d < best_d) {
      best = (int)i;
      best_d = d;
    }
  }
  return best;
}

/* h NULL: no history (a clip's lane edited as an envelope, rollctl.c: the
 * clip's points are what's touched) */
static void touch(DAW_HISTORY *h, DAW_ENVELOPE *e) {
  if (h) {
    daw_edit_touch_array(h, &e->points, &e->n_points, &e->cap_points,
                         sizeof(*e->points));
  }
}

int daw_ui_env_add(DAW_HISTORY *h, DAW_ENVELOPE *e, int64_t tick, float value) {
  touch(h, e);
  return daw_env_insert(e, tick < 0 ? 0 : tick, value);
}

int daw_ui_env_toggle(DAW_HISTORY *h, DAW_ENVELOPE *e, int64_t tick,
                      float value) {
  for (size_t i = 0; i < e->n_points; i++) {
    if (e->points[i].tick == tick) {
      daw_ui_env_remove(h, e, i);
      return 0;
    }
  }
  const double at = daw_env_at(e, tick);
  return daw_ui_env_add(h, e, tick, at < 0.0 ? value : (float)at) < 0 ? -1 : 1;
}

void daw_ui_env_remove(DAW_HISTORY *h, DAW_ENVELOPE *e, size_t at) {
  touch(h, e);
  daw_env_remove(e, at);
}

int daw_ui_env_move(DAW_HISTORY *h, DAW_ENVELOPE *e, size_t at, int64_t tick,
                    float value) {
  if (at >= e->n_points) {
    return -1;
  }
  touch(h, e);
  const int64_t lo = at > 0 ? e->points[at - 1].tick : 0;
  const int64_t hi = at + 1 < e->n_points ? e->points[at + 1].tick : INT64_MAX;
  DAW_AUTO_POINT *pt = &e->points[at];
  pt->tick = tick < lo ? lo : (tick > hi ? hi : tick);
  pt->value = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
  return (int)at;
}

void daw_ui_env_curve(DAW_HISTORY *h, DAW_ENVELOPE *e, size_t at, float curve) {
  if (at + 1 >= e->n_points) {
    return; /* the last point has no segment after it */
  }
  touch(h, e);
  e->points[at].curve = curve < -1.0f ? -1.0f : (curve > 1.0f ? 1.0f : curve);
}

void daw_ui_env_set_shape(DAW_HISTORY *h, DAW_ENVELOPE *e, size_t at,
                          uint8_t shape) {
  if (at + 1 >= e->n_points || shape >= DAW_AUTO_SHAPES) {
    return;
  }
  touch(h, e);
  e->points[at].shape = shape;
}

int daw_ui_env_handle(const DAW_ENVELOPE *e, size_t at, double *along,
                      double *value) {
  if (at + 1 >= e->n_points) {
    return 0;
  }
  const DAW_AUTO_POINT *a = &e->points[at], *b = &e->points[at + 1];
  double u = 0.5, s = 0.5;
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

int daw_ui_env_handle_dir(const DAW_ENVELOPE *e, size_t at) {
  if (at + 1 >= e->n_points) {
    return 0;
  }
  const DAW_AUTO_POINT *a = &e->points[at], *b = &e->points[at + 1];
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

int daw_ui_env_segment(const DAW_ENVELOPE *e, int64_t tick) {
  int at = -1;
  for (size_t i = 0; i < e->n_points && e->points[i].tick <= tick; i++) {
    at = (int)i;
  }
  return at >= 0 && (size_t)at + 1 < e->n_points ? at : -1;
}

void daw_ui_env_clear(DAW_HISTORY *h, DAW_ENVELOPE *e, int64_t from,
                      int64_t to) {
  touch(h, e);
  daw_env_clear(e, from, to);
}

size_t daw_ui_env_thin(DAW_HISTORY *h, DAW_ENVELOPE *e) {
  touch(h, e);
  return daw_env_thin(e, 0.01f);
}

/* the old line's value at tick (the snapshot's) */
static double old_at(const DAW_UI_ENV_REC *r, int64_t tick) {
  const DAW_ENVELOPE e = {.points = r->old, .n_points = r->n_old};
  return daw_env_at(&e, tick);
}

int daw_ui_env_rec_write(DAW_HISTORY *h, DAW_UI_ENV_REC *r, DAW_ENVELOPE *e,
                         int64_t tick, float value) {
  tick = tick < 0 ? 0 : tick;
  if (r->e != e || tick < r->last) {
    /* another lane, or the playhead back (a loop): a new stretch */
    daw_ui_env_rec_end(r);
    *r = (DAW_UI_ENV_REC){.e = e,
                          .had = e->n_points > 0,
                          .was_off = e->off,
                          .from = tick,
                          .last = tick - 1};
    if (r->had) {
      r->old = malloc(e->n_points * sizeof(*r->old));
      if (!r->old) {
        r->e = NULL;
        return 0;
      }
      memcpy(r->old, e->points, e->n_points * sizeof(*r->old));
      r->n_old = e->n_points;
      /* the old line kept up to the stretch */
      if (tick > 0 &&
          daw_ui_env_add(h, e, tick - 1, (float)old_at(r, tick - 1)) < 0) {
        return 0;
      }
    }
    e->off = 1; /* played as the hand moves it meanwhile */
  }
  /* what's there up to tick replaced -- the last write's way back too;
   * the same tick again: its value */
  daw_ui_env_clear(h, e, tick == r->last ? tick : r->last + 1, tick + 2);
  r->last = tick;
  if (daw_ui_env_add(h, e, tick, value) < 0 ||
      (r->had &&
       daw_ui_env_add(h, e, tick + 1, (float)old_at(r, tick + 1)) < 0)) {
    return 0;
  }
  /* the stretch thinned as it goes (its last points kept) */
  daw_env_thin_range(e, r->from, tick, 0.005f);
  return 1;
}

void daw_ui_env_rec_end(DAW_UI_ENV_REC *r) {
  if (r->e) {
    r->e->off = r->was_off;
  }
  free(r->old);
  *r = (DAW_UI_ENV_REC){0};
}

/* --- a stretch ------------------------------------------------------------ */

/* [a, b) of e replaced by in[n] (ticks inside [a, b], by tick; n 0: the
 * line straight across). The line outside stays: what it was just before a
 * and at b are points there, so the inside may jump at either end. */
static int replace(DAW_HISTORY *h, const DAW_PROJECT *p, const DAW_TRACK *t,
                   DAW_ENVELOPE *e, int64_t a, int64_t b,
                   const DAW_AUTO_POINT *in, size_t n) {
  const double before = daw_ui_env_value(p, t, e, a > 0 ? a - 1 : 0);
  const double after = daw_ui_env_value(p, t, e, b);
  int at_b = 0;
  for (size_t i = 0; i < e->n_points; i++) {
    at_b += e->points[i].tick == b;
  }
  touch(h, e);
  /* a jump at b: only what it goes on from counts */
  while (at_b > 1) {
    size_t i = 0;
    while (e->points[i].tick != b) {
      i++;
    }
    daw_env_remove(e, i);
    at_b--;
  }
  /* those to come after what goes in at b */
  DAW_AUTO_POINT keep = {0};
  if (at_b) {
    for (size_t i = 0; i < e->n_points; i++) {
      if (e->points[i].tick == b) {
        keep = e->points[i];
        daw_env_remove(e, i);
        break;
      }
    }
  }
  daw_env_clear(e, a, b);
  if (a > 0 && daw_env_insert(e, a, (float)before) < 0) {
    return 0;
  }
  for (size_t i = 0; i < n; i++) {
    const int k = daw_env_insert(e, in[i].tick, in[i].value);
    if (k < 0) {
      return 0;
    }
    e->points[k].curve = in[i].curve;
    e->points[k].shape = in[i].shape;
  }
  const int k = daw_env_insert(e, b, at_b ? keep.value : (float)after);
  if (k < 0) {
    return 0;
  }
  e->points[k].curve = keep.curve;
  e->points[k].shape = keep.shape;
  return 1;
}

int daw_ui_env_cut(DAW_HISTORY *h, const DAW_PROJECT *p, const DAW_TRACK *t,
                   DAW_ENVELOPE *e, int64_t a, int64_t b) {
  return replace(h, p, t, e, a, b, NULL, 0);
}

const char *daw_ui_shape_name(DAW_UI_SHAPE k) {
  static const char *const NAMES[DAW_UI_SHAPES] = {
      "Ramp &up", "Ramp &down", "&Triangle", "&Sine", "Sa&w", "S&quare"};
  return NAMES[k];
}

#define SHAPE_POINTS 33 /* a sine's, straight between them */

int daw_ui_env_shape(DAW_HISTORY *h, const DAW_PROJECT *p, const DAW_TRACK *t,
                     DAW_ENVELOPE *e, int64_t a, int64_t b, DAW_UI_SHAPE k) {
  DAW_AUTO_POINT in[SHAPE_POINTS];
  const int64_t len = b - a;
  size_t n = 0;
#define PT(at, v)                                                              \
  (in[n++] = (DAW_AUTO_POINT){.tick = a + (at), .value = (float)(v)})
  switch (k) {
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
  return replace(h, p, t, e, a, b, in, n);
}

/* the stretch's points: the line at both ends, what lies between; the
 * caller frees them */
static DAW_AUTO_POINT *stretch(const DAW_PROJECT *p, const DAW_TRACK *t,
                               const DAW_ENVELOPE *e, int64_t a, int64_t b,
                               size_t *out) {
  DAW_AUTO_POINT *q = malloc((e->n_points + 2) * sizeof *q);
  if (!q) {
    return NULL;
  }
  size_t n = 0;
  q[n++] =
      (DAW_AUTO_POINT){.tick = a, .value = (float)daw_ui_env_value(p, t, e, a)};
  for (size_t i = 0; i < e->n_points; i++) {
    if (e->points[i].tick > a && e->points[i].tick < b) {
      q[n++] = e->points[i];
    } else if (e->points[i].tick == a) {
      q[0].curve = e->points[i].curve;
      q[0].shape = e->points[i].shape;
    } else if (e->points[i].tick < a && e->points[i].shape != DAW_AUTO_CURVE) {
      /* a held or stepped segment going through a: the same from there (a
       * curve's piece straight) */
      q[0].curve = e->points[i].curve;
      q[0].shape = e->points[i].shape;
    } else if (e->points[i].tick < a) {
      q[0].curve = 0.0f;
      q[0].shape = DAW_AUTO_CURVE;
    }
  }
  q[n++] = (DAW_AUTO_POINT){
      .tick = b, .value = (float)daw_ui_env_value(p, t, e, b > 0 ? b - 1 : 0)};
  *out = n;
  return q;
}

int daw_ui_env_trim(DAW_HISTORY *h, const DAW_PROJECT *p, const DAW_TRACK *t,
                    DAW_ENVELOPE *e, int64_t a, int64_t b, float delta) {
  size_t n;
  DAW_AUTO_POINT *q = stretch(p, t, e, a, b, &n);
  if (!q) {
    return 0;
  }
  for (size_t i = 0; i < n; i++) {
    const float v = q[i].value + delta;
    q[i].value = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
  }
  const int ok = replace(h, p, t, e, a, b, q, n);
  free(q);
  return ok;
}

void daw_ui_env_board_free(DAW_UI_ENV_BOARD *b) {
  free(b->points);
  *b = (DAW_UI_ENV_BOARD){0};
}

int daw_ui_env_copy(const DAW_PROJECT *p, const DAW_TRACK *t,
                    const DAW_ENVELOPE *e, int64_t a, int64_t b,
                    DAW_UI_ENV_BOARD *out) {
  size_t n;
  DAW_AUTO_POINT *q = stretch(p, t, e, a, b, &n);
  if (!q) {
    return 0;
  }
  for (size_t i = 0; i < n; i++) {
    q[i].tick -= a;
  }
  daw_ui_env_board_free(out);
  *out = (DAW_UI_ENV_BOARD){q, n, b - a};
  return 1;
}

int daw_ui_env_paste(DAW_HISTORY *h, const DAW_PROJECT *p, const DAW_TRACK *t,
                     DAW_ENVELOPE *e, const DAW_UI_ENV_BOARD *b, int64_t at) {
  DAW_AUTO_POINT *q = malloc(b->n * sizeof *q);
  if (!q) {
    return 0;
  }
  for (size_t i = 0; i < b->n; i++) {
    q[i] = b->points[i];
    q[i].tick += at;
  }
  const int ok = replace(h, p, t, e, at, at + b->length, q, b->n);
  free(q);
  return ok;
}
