#include "timeedit.h"

#include "envelope.h"
#include "tempolane.h"
#include "ui/arrange/arrange.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* --- a lane's line ------------------------------------------------------- */

/* the line's value just before tick (a jump there: its first point's);
 * the first point's before them all */
static double left_of(const DAW_ENVELOPE *env, int64_t tick) {
  const DAW_AUTO_POINT *point = env->points;
  const size_t n_points = env->n_points;
  size_t i = 0;

  while (i < n_points && point[i].tick < tick) {
    i++;
  }

  if (i == 0) {
    return point[0].value;
  }

  if (i == n_points) {
    return point[n_points - 1].value;
  }

  const double len = (double)(point[i].tick - point[i - 1].tick);
  const double s = daw_env_seg((double)(tick - point[i - 1].tick) / len,
                               point[i - 1].curve, point[i - 1].shape);
  return point[i - 1].value + (point[i].value - point[i - 1].value) * s;
}

/* the curve whose bend over a whole segment is curve's over [u0, u1] of
 * it: curve itself where the power's self-similar (a bend up from the
 * start, a bend down to the end), else the one through the piece's
 * middle (its ends are the points') -- what a cut leaves of a segment */
float daw_time_sub_curve(float curve, double u0, double u1) {
  u0 = u0 < 0.0 ? 0.0 : u0;
  u1 = u1 > 1.0 ? 1.0 : u1;

  if (curve == 0.0f || u1 <= u0 || (curve > 0.0f && u0 == 0.0) ||
      (curve < 0.0f && u1 == 1.0)) {
    return curve;
  }

  const double s0 = daw_env_shape(u0, curve);
  const double s1 = daw_env_shape(u1, curve);

  if (s1 - s0 < 1e-12) {
    return 0.0f;
  }

  const double m = (daw_env_shape((u0 + u1) / 2.0, curve) - s0) / (s1 - s0);
  /* daw_env_shape's at the middle: 0.5^k up, 1 - 0.5^k down, k 1..4 */
  double c = 0.0;

  if (m > 0.0 && m < 0.5) {
    c = (log(m) / log(0.5) - 1.0) / 3.0;
  }

  else if (m > 0.5 && m < 1.0) {
    c = -(log(1.0 - m) / log(0.5) - 1.0) / 3.0;
  }

  return (float)(c < -1.0 ? -1.0 : c > 1.0 ? 1.0 : c);
}

/* a segment's tension and shape */
typedef struct {
  float curve;
  uint8_t shape;
} BEND;
static const BEND STRAIGHT = {0.0f, DAW_AUTO_CURVE};

static BEND bend_of(const DAW_AUTO_POINT *point) {
  return (BEND){point->curve, point->shape};
}

/* the bend the line goes on with from x0 to x1 (x1 past the segment x0
 * is in: to its end) -- a curve's fitted to the piece (another shape goes
 * on as it was: a hold exactly, steps and cycles over what's left); straight
 * past the last point, or before the first */
static BEND piece(const DAW_ENVELOPE *env, int64_t x0, int64_t x1) {
  size_t i = env->n_points;
  while (i > 0 && env->points[i - 1].tick > x0) {
    i--;
  }

  if (i == 0 || i >= env->n_points) {
    return STRAIGHT;
  }

  const DAW_AUTO_POINT *a = &env->points[i - 1];
  const DAW_AUTO_POINT *b = &env->points[i];
  const double len = (double)(b->tick - a->tick);

  if (a->shape != DAW_AUTO_CURVE || len <= 0.0) {
    return bend_of(a);
  }

  return (BEND){daw_time_sub_curve(a->curve, (double)(x0 - a->tick) / len,
                                   (double)(x1 - a->tick) / len),
                DAW_AUTO_CURVE};
}

/* the bend the line goes on with from tick to the next point */
static BEND curve_at(const DAW_ENVELOPE *env, int64_t tick) {
  return piece(env, tick, INT64_MAX);
}

/* whether a point lies in [a, b] */
static int any_in(const DAW_ENVELOPE *env, int64_t a, int64_t b) {
  for (size_t i = 0; i < env->n_points; i++) {
    if (env->points[i].tick >= a && env->points[i].tick <= b) {
      return 1;
    }
  }

  return 0;
}

/* a lane's points being made anew (then put in: put) */
typedef struct {
  DAW_AUTO_POINT *p;
  size_t n, cap;
  int oom;
} POINTS;

static void push(POINTS *q, int64_t tick, double value, BEND bend) {
  if (q->oom) {
    return;
  }

  if (q->n == q->cap) {
    const size_t cap = q->cap ? q->cap * 2 : 8;
    DAW_AUTO_POINT *grown = realloc(q->p, cap * sizeof *grown);

    if (!grown) {
      q->oom = 1;
      return;
    }

    q->p = grown;
    q->cap = cap;
  }

  q->p[q->n++] = (DAW_AUTO_POINT){tick, (float)value, bend.curve, bend.shape};
}

/* the last point pushed (`env`'s point i - 1) ending at x now: its segment's
 * bend fitted to the piece up to x, when x cuts it */
static void cut_last(POINTS *q, const DAW_ENVELOPE *env, size_t i, int64_t x) {
  if (q->n && i > 0 && i < env->n_points && env->points[i].tick > x) {
    const BEND bend = piece(env, env->points[i - 1].tick, x);
    q->p[q->n - 1].curve = bend.curve;
    q->p[q->n - 1].shape = bend.shape;
  }
}

/* the last point pushed bent to curve (it goes on as the segment after
 * an edge did) */
static void bend_last(POINTS *q, BEND bend) {
  if (q->n) {
    q->p[q->n - 1].curve = bend.curve;
    q->p[q->n - 1].shape = bend.shape;
  }
}

/* `env`'s points q's, touched first; 0 out of memory (`env` as it was) */
static int put(DAW_HISTORY *history, DAW_ENVELOPE *env, POINTS *q) {
  if (q->oom) {
    free(q->p);
    return 0;
  }

  if (q->n > env->cap_points) {
    DAW_AUTO_POINT *grown = realloc(env->points, q->n * sizeof *grown);
    if (!grown) {
      free(q->p);
      return 0;
    }

    env->points = grown;
    env->cap_points = q->n;
  }

  daw_edit_touch_array(history, &env->points, &env->n_points, &env->cap_points,
                       sizeof *env->points);
  if (q->n) {
    memcpy(env->points, q->p, q->n * sizeof *q->p);
  }

  env->n_points = q->n;
  free(q->p);
  return 1;
}

/* `env`'s points in [from, to] made mid's (ticks from from, rising, inside
 * [0, to - from]), the line outside kept: before from as it went up to
 * it (old: its value there when `env` has no points), from to on as it went
 * on -- a point at each edge with the old value, unless mid's end there
 * already has it */
static int splice(DAW_HISTORY *history, DAW_ENVELOPE *env, int64_t from,
                  int64_t to, const DAW_AUTO_POINT *mid, size_t n_mid,
                  double old) {
  const int had = env->n_points != 0;
  const double l = had ? left_of(env, from) : old;
  const double r = had ? daw_env_at(env, to) : old;
  const BEND bend = had ? curve_at(env, to) : STRAIGHT;
  POINTS q = {0};
  size_t i = 0;

  for (; i < env->n_points && env->points[i].tick < from; i++) {
    push(&q, env->points[i].tick, env->points[i].value,
         bend_of(&env->points[i]));
  }

  cut_last(&q, env, i, from);
  if (!n_mid || mid[0].tick != 0 || (float)l != mid[0].value) {
    push(&q, from, l, STRAIGHT);
  }

  for (size_t k = 0; k < n_mid; k++) {
    push(&q, from + mid[k].tick, mid[k].value, bend_of(&mid[k]));
  }

  if (n_mid && mid[n_mid - 1].tick == to - from &&
      mid[n_mid - 1].value == (float)r) {
    bend_last(&q, bend);
  }

  else {
    push(&q, to, r, bend);
  }

  while (i < env->n_points && env->points[i].tick <= to) {
    i++;
  }

  for (; i < env->n_points; i++) {
    push(&q, env->points[i].tick, env->points[i].value,
         bend_of(&env->points[i]));
  }

  return put(history, env, &q);
}

/* --- the clipboard's automation ---------------------------------------- */

void daw_time_env_free(DAW_TIME_ENV *env, size_t count) {
  for (size_t i = 0; i < count; i++) {
    free(env[i].points);
  }

  free(env);
}

int daw_time_env_copy(const DAW_TRACK *track, int64_t a, int64_t b,
                      DAW_TIME_ENV **out, size_t *count) {
  *out = NULL;
  *count = 0;
  size_t want = 0;

  for (size_t i = 0; i < track->n_envs; i++) {
    want += track->envs[i]->n_points != 0;
  }

  if (b <= a || !want) {
    return 1;
  }

  DAW_TIME_ENV *got = calloc(want, sizeof *got);
  if (!got) {
    return 0;
  }

  size_t total = 0;
  for (size_t i = 0; i < track->n_envs; i++) {
    const DAW_ENVELOPE *env = track->envs[i];
    if (!env->n_points) {
      continue;
    }

    POINTS q = {0};
    push(&q, 0, daw_env_at(env, a), piece(env, a, b));
    size_t j = 0;

    for (; j < env->n_points && env->points[j].tick < b; j++) {
      const DAW_AUTO_POINT *point = &env->points[j];
      if (point->tick > a) {
        push(&q, point->tick - a, point->value, bend_of(point));
      }
    }

    if (j > 0 && env->points[j - 1].tick > a) {
      cut_last(&q, env, j, b);
    }

    push(&q, b - a, left_of(env, b), STRAIGHT);
    if (q.oom) {
      free(q.p);
      daw_time_env_free(got, total);
      return 0;
    }

    got[total++] = (DAW_TIME_ENV){env->kind, env->device, env->param,
                                  q.p,       q.n,         env->by_id};
  }

  *out = got;
  *count = total;
  return 1;
}

/* whether device id is on `track` (in its chain, a rack's inside too) */
static int on_track(const DAW_TRACK *track, uint32_t id) {
  /* a project of `track` alone (no master's devices) to look it up in */
  DAW_TRACK *one = (DAW_TRACK *)track;
  DAW_PROJECT only = {0};

  only.tracks = &one;
  only.n_tracks = 1;
  return daw_project_device(&only, id) != NULL;
}

int daw_time_env_paste(DAW_HISTORY *history, const DAW_PROJECT *project,
                       DAW_TRACK *track, const DAW_TIME_ENV *env, size_t count,
                       int64_t length, int64_t at) {
  for (size_t i = 0; i < count; i++) {
    if (env[i].kind == DAW_AUTO_DEVICE && !on_track(track, env[i].device)) {
      continue; /* another track's device: nothing of it here */
    }

    DAW_ENVELOPE *to =
        daw_env_get(track, env[i].kind, env[i].device, env[i].param);
    if (!to) {
      return 0;
    }

    to->by_id = to->n_points ? to->by_id : env[i].by_id; /* made now */
    const double old = daw_ui_env_value(project, track, to, at);

    if (!splice(history, to, at, at + length, env[i].points, env[i].n, old)) {
      return 0;
    }
  }

  return 1;
}

int daw_time_env_clear(DAW_HISTORY *history, DAW_TRACK *track, int64_t a,
                       int64_t b) {
  for (size_t i = 0; i < track->n_envs; i++) {
    DAW_ENVELOPE *env = track->envs[i];
    if (!env->n_points || !any_in(env, a, b)) {
      continue;
    }

    const DAW_AUTO_POINT line[2] = {
        {.tick = 0, .value = (float)left_of(env, a)},
        {.tick = b - a, .value = (float)left_of(env, b)}};
    if (!splice(history, env, a, b, line, 2, 0.0)) {
      return 0;
    }
  }

  return 1;
}

/* --- the tempo's points -------------------------------------------------- */

typedef struct {
  DAW_TEMPO_SEG *p;
  size_t n, cap;
  int oom;
} TEMPOS;

static void tpush(TEMPOS *q, DAW_TEMPO_SEG seg) {
  if (q->oom) {
    return;
  }

  if (q->n == q->cap) {
    const size_t cap = q->cap ? q->cap * 2 : 8;
    DAW_TEMPO_SEG *grown = realloc(q->p, cap * sizeof *grown);

    if (!grown) {
      q->oom = 1;
      return;
    }

    q->p = grown;
    q->cap = cap;
  }

  seg.frame = 0;
  seg.step = 0;
  q->p[q->n++] = seg;
}

/* whether edge point `seg` would change nothing after last: the same tempo
 * and meter, neither ramping, last's bars falling where those of the
 * point `seg` came from fall now (origin: its tick, moved as what follows
 * it moved) */
static int same_as(const DAW_TEMPO_SEG *last, const DAW_TEMPO_SEG *seg,
                   int64_t origin) {
  const int64_t delta = last->tick - origin;
  return last->rate.num == seg->rate.num && last->rate.den == seg->rate.den &&
         last->beats_per_bar == seg->beats_per_bar &&
         last->beat_unit == seg->beat_unit && !last->ramp && !seg->ramp &&
         delta % daw_tempo_seg_bar(last) == 0;
}

/* a point made for an edge, left out where it'd change nothing */
static void tpush_edge(TEMPOS *q, DAW_TEMPO_SEG seg, int64_t origin) {
  if (!q->n || !same_as(&q->p[q->n - 1], &seg, origin)) {
    tpush(q, seg);
  }
}

/* the map's points (no steps) */
static int points_of(const DAW_TEMPO_MAP *tempo_map, TEMPOS *q) {
  for (const DAW_TEMPO_SEG *seg = tempo_map->segs; seg;
       seg = daw_tempo_map_next(tempo_map, seg)) {
    tpush(q, *seg);
  }

  return !q->oom;
}

/* the point in effect at tick, as a point there: a ramp's tempo at tick,
 * ramping on */
static DAW_TEMPO_SEG point_at(const DAW_PROJECT *project, int64_t tick) {
  DAW_TEMPO_SEG seg = *daw_tempo_map_point(&project->tempo, tick);
  if (seg.ramp && seg.tick != tick) {
    seg.rate = daw_tempo_bpm(daw_ui_tempo_bpm_at(project, tick), project->rate);
  }

  seg.tick = tick;
  return seg;
}

/* the map made q's points (the first at 0), touched first */
static int rebuild(DAW_HISTORY *history, DAW_PROJECT *project, TEMPOS *q) {
  DAW_TEMPO_MAP *tempo_map = &project->tempo;
  int ok = !q->oom && q->n && q->p[0].tick == 0;

  if (ok) {
    daw_edit_touch_array(history, &tempo_map->segs, &tempo_map->n,
                         &tempo_map->cap, sizeof *tempo_map->segs);
    while (tempo_map->n > 1) {
      size_t last = tempo_map->n - 1;
      while (last > 0 && tempo_map->segs[last].step) {
        last--;
      }

      if (!last || !daw_tempo_map_remove(tempo_map, last)) {
        break;
      }
    }

    for (size_t i = 0; ok && i < q->n; i++) {
      const DAW_TEMPO_SEG *seg = &q->p[i];
      ok = daw_tempo_map_set_meter(tempo_map, seg->tick, seg->rate,
                                   seg->beats_per_bar, seg->beat_unit) &&
           daw_tempo_map_set_ramp(tempo_map, seg->tick, (int)seg->ramp);
    }
  }

  free(q->p);
  return ok;
}

/* --- the clipboard's tempo --------------------------------------------- */

void daw_time_tempo_free(DAW_TIME_TEMPO *tempo) {
  free(tempo->points);
  tempo->points = NULL;
  tempo->n = 0;
}

int daw_time_tempo_copy(const DAW_PROJECT *project, int64_t a, int64_t b,
                        DAW_TIME_TEMPO *out) {
  out->points = NULL;
  out->n = 0;
  TEMPOS q = {0};
  DAW_TEMPO_SEG seg = point_at(project, a);

  seg.tick = 0;
  tpush(&q, seg);
  const DAW_TEMPO_MAP *tempo_map = &project->tempo;

  for (const DAW_TEMPO_SEG *segs = tempo_map->segs; segs;
       segs = daw_tempo_map_next(tempo_map, segs)) {
    if (segs->tick > a && segs->tick < b) {
      seg = *segs;
      seg.tick -= a;
      tpush(&q, seg);
    }
  }

  if (q.oom) {
    free(q.p);
    return 0;
  }

  out->points = q.p;
  out->n = q.n;
  return 1;
}

/* the copied tempo at tick (from its start): its point there, a ramp's
 * value between two */
static DAW_TEMPO_SEG copied_at(const DAW_PROJECT *project,
                               const DAW_TIME_TEMPO *tempo, int64_t tick) {
  size_t i = 0;
  while (i + 1 < tempo->n && tempo->points[i + 1].tick <= tick) {
    i++;
  }

  DAW_TEMPO_SEG seg = tempo->points[i];
  if (seg.ramp && seg.tick != tick && i + 1 < tempo->n) {
    const DAW_TEMPO_SEG *point = &tempo->points[i + 1];
    const double x =
        (double)(tick - seg.tick) / (double)(point->tick - seg.tick);
    const double b0 = daw_tempo_bpm_milli(seg.rate, project->rate);
    const double b1 = daw_tempo_bpm_milli(point->rate, project->rate);

    seg.rate =
        daw_tempo_bpm((uint32_t)(b0 + (b1 - b0) * x + 0.5), project->rate);
  }

  seg.tick = tick;
  return seg;
}

/* copied point `idx` at at, with the meter there (the map's, before it
 * changes); the first left out where it'd change nothing */
static void push_copied(TEMPOS *q, const DAW_PROJECT *project,
                        const DAW_TIME_TEMPO *tempo, size_t idx, int64_t at) {
  DAW_TEMPO_SEG seg = tempo->points[idx];
  const DAW_TEMPO_SEG *in = daw_tempo_map_point(&project->tempo, at + seg.tick);

  seg.tick += at;
  seg.beats_per_bar = in->beats_per_bar;
  seg.beat_unit = in->beat_unit;

  if (idx) {
    tpush(q, seg);
  }

  else {
    tpush_edge(q, seg, seg.tick);
  }
}

int daw_time_tempo_paste(DAW_HISTORY *history, DAW_PROJECT *project,
                         const DAW_TIME_TEMPO *tempo, int64_t length,
                         int64_t at) {
  if (!tempo->n || length <= 0) {
    return 1;
  }

  at = at < 0 ? 0 : at;
  const int64_t end = at + length;
  TEMPOS old = {0};
  TEMPOS q = {0};

  if (!points_of(&project->tempo, &old)) {
    free(old.p);
    return 0;
  }

  /* the tempo after the stretch as it was (before the map changes) */
  const DAW_TEMPO_SEG after = point_at(project, end);
  const int64_t after_from = daw_tempo_map_point(&project->tempo, end)->tick;
  size_t i = 0;

  for (; i < old.n && old.p[i].tick < at; i++) {
    tpush(&q, old.p[i]);
  }

  /* the copied points with the meters there, and the points there
   * changing the meter kept with the copied tempo */
  size_t idx = 0;
  for (; i < old.n && old.p[i].tick < end; i++) {
    const DAW_TEMPO_SEG *seg = &old.p[i];
    for (; idx < tempo->n && at + tempo->points[idx].tick < seg->tick; idx++) {
      push_copied(&q, project, tempo, idx, at);
    }

    const DAW_TEMPO_SEG *was = i ? &old.p[i - 1] : NULL;
    if (was && was->beats_per_bar == seg->beats_per_bar &&
        was->beat_unit == seg->beat_unit) {
      continue; /* a tempo change only: the copied tempo's place */
    }

    DAW_TEMPO_SEG segment = copied_at(project, tempo, seg->tick - at);
    segment.tick = seg->tick;
    segment.beats_per_bar = seg->beats_per_bar;
    segment.beat_unit = seg->beat_unit;
    idx += idx < tempo->n && at + tempo->points[idx].tick == seg->tick;
    tpush(&q, segment);
  }

  for (; idx < tempo->n; idx++) {
    push_copied(&q, project, tempo, idx, at);
  }

  if (i >= old.n || old.p[i].tick != end) {
    tpush_edge(&q, after, after_from);
  }

  for (; i < old.n; i++) {
    tpush(&q, old.p[i]);
  }

  free(old.p);
  return rebuild(history, project, &q);
}

/* --- time ---------------------------------------------------------------- */

/* `track`'s clips starting at or after from moved by `delta` */
static void shift_clips(DAW_HISTORY *history, DAW_TRACK *track, int64_t from,
                        int64_t delta) {
  for (size_t i = 0; i < track->n_clips; i++) {
    DAW_CLIP *clip = track->clips[i];
    if (clip->start >= from) {
      daw_edit_touch(history, &clip->start, sizeof clip->start);
      clip->start += delta;
    }
  }
}

/* a lane with [a, b) taken out: the line before a, then from b on */
static int env_delete(DAW_HISTORY *history, DAW_ENVELOPE *env, int64_t a,
                      int64_t b) {
  if (!env->n_points || env->points[env->n_points - 1].tick < a) {
    return 1; /* nothing moves */
  }

  const int before = env->points[0].tick < a;
  const double l = left_of(env, a);
  const double r = daw_env_at(env, b);
  const BEND bend = curve_at(env, b);
  POINTS q = {0};
  size_t i = 0;

  for (; i < env->n_points && env->points[i].tick < a; i++) {
    push(&q, env->points[i].tick, env->points[i].value,
         bend_of(&env->points[i]));
  }

  cut_last(&q, env, i, a);
  if (before) {
    push(&q, a, l, bend);
  }

  if (before && (float)r != (float)l) {
    push(&q, a, r, bend);
  }

  else if (!before && (i < env->n_points && env->points[i].tick <= b)) {
    push(&q, a, r, bend); /* its first point was in the stretch */
  }

  for (; i < env->n_points; i++) {
    if (env->points[i].tick > b) {
      push(&q, env->points[i].tick - (b - a), env->points[i].value,
           bend_of(&env->points[i]));
    }
  }

  return put(history, env, &q);
}

/* a lane with length ticks put in at at: held at its value there */
static int env_insert(DAW_HISTORY *history, DAW_ENVELOPE *env, int64_t at,
                      int64_t length) {
  if (!env->n_points || env->points[env->n_points - 1].tick < at) {
    return 1;
  }

  const int before = env->points[0].tick < at;
  const double l = left_of(env, at);
  const double r = daw_env_at(env, at);
  const BEND bend = curve_at(env, at);
  POINTS q = {0};
  size_t i = 0;

  for (; i < env->n_points && env->points[i].tick < at; i++) {
    push(&q, env->points[i].tick, env->points[i].value,
         bend_of(&env->points[i]));
  }

  cut_last(&q, env, i, at);
  if (before) {
    push(&q, at, l, STRAIGHT);
    push(&q, at + length, l, bend);

    if ((float)r != (float)l) {
      push(&q, at + length, r, bend);
    }

    while (i < env->n_points && env->points[i].tick == at) {
      i++; /* those at at: their values the edge's */
    }
  }

  for (; i < env->n_points; i++) {
    push(&q, env->points[i].tick + length, env->points[i].value,
         bend_of(&env->points[i]));
  }

  return put(history, env, &q);
}

/* the tempo with [a, b) taken out: from a on as it was from b */
static int tempo_delete(DAW_HISTORY *history, DAW_PROJECT *project, int64_t a,
                        int64_t b) {
  TEMPOS old = {0};
  TEMPOS q = {0};

  if (!points_of(&project->tempo, &old)) {
    free(old.p);
    return 0;
  }

  DAW_TEMPO_SEG from = point_at(project, b);
  const int64_t origin =
      daw_tempo_map_point(&project->tempo, b)->tick - (b - a);
  from.tick = a;
  size_t i = 0;

  for (; i < old.n && old.p[i].tick < a; i++) {
    tpush(&q, old.p[i]);
  }

  tpush_edge(&q, from, origin);
  for (; i < old.n; i++) {
    if (old.p[i].tick > b) {
      DAW_TEMPO_SEG seg = old.p[i];
      seg.tick -= b - a;
      tpush(&q, seg);
    }
  }

  free(old.p);
  return rebuild(history, project, &q);
}

/* the tempo with length ticks put in at at: held at its tempo there */
static int tempo_insert(DAW_HISTORY *history, DAW_PROJECT *project, int64_t at,
                        int64_t length) {
  TEMPOS old = {0};
  TEMPOS q = {0};

  if (!points_of(&project->tempo, &old)) {
    free(old.p);
    return 0;
  }

  const DAW_TEMPO_SEG was = point_at(project, at);
  const int64_t origin = daw_tempo_map_point(&project->tempo, at)->tick;
  size_t i = 0;

  for (; i < old.n && old.p[i].tick < at; i++) {
    tpush(&q, old.p[i]);
  }

  DAW_TEMPO_SEG hold = was;
  hold.ramp = 0;
  tpush_edge(&q, hold, origin);

  if (i >= old.n || old.p[i].tick != at) {
    DAW_TEMPO_SEG on = was;
    on.tick = at + length;
    tpush_edge(&q, on, origin + length);
  }

  for (; i < old.n; i++) {
    DAW_TEMPO_SEG seg = old.p[i];
    seg.tick += length;

    if (old.p[i].tick == at) {
      tpush_edge(&q, seg, seg.tick); /* the one at at: after the hold */
    }

    else {
      tpush(&q, seg);
    }
  }

  free(old.p);
  return rebuild(history, project, &q);
}

/* the song's markers with [a, b) taken out (delta < 0: those in it to a,
 * their names kept) or `delta` put in at a */
static void shift_markers(DAW_HISTORY *history, DAW_PROJECT *project, int64_t a,
                          int64_t b, int64_t delta) {
  daw_edit_touch_array(history, &project->markers, &project->n_markers,
                       &project->cap_markers, sizeof *project->markers);
  for (size_t i = 0; i < project->n_markers; i++) {
    DAW_MARKER *marker = &project->markers[i];
    if (delta < 0 && marker->tick >= a && marker->tick < b) {
      marker->tick = a;
    }

    else if (marker->tick >= (delta < 0 ? b : a)) {
      marker->tick += delta;
    }
  }
}

/* the loop brace the same way, its ends each (one in [a, b) to a); a loop
 * taken out whole is off */
static void shift_loop(DAW_HISTORY *history, DAW_PROJECT *project, int64_t a,
                       int64_t b, int64_t delta) {
  daw_edit_touch(history, project->loop, sizeof project->loop);
  daw_edit_touch(history, &project->looping, sizeof project->looping);

  for (int k = 0; k < 2; k++) {
    if (delta < 0 && project->loop[k] >= a && project->loop[k] < b) {
      project->loop[k] = a;
    }

    else if (project->loop[k] >= b) {
      project->loop[k] += delta;
    }
  }

  if (project->loop[1] <= project->loop[0]) {
    project->looping = 0;
  }
}

/* every lane of `track` (a take's has none) */
static int envs_each(DAW_HISTORY *history, DAW_TRACK *track, int64_t a,
                     int64_t b, int del) {
  for (size_t i = 0; i < track->n_envs; i++) {
    if (!(del ? env_delete(history, track->envs[i], a, b)
              : env_insert(history, track->envs[i], a, b - a))) {
      return 0;
    }
  }

  return 1;
}

int daw_time_delete(DAW_HISTORY *history, DAW_PROJECT *project, int64_t a,
                    int64_t b) {
  if (b <= a) {
    return 1;
  }

  a = a < 0 ? 0 : a;
  for (size_t i = 0; i < project->n_tracks; i++) {
    DAW_TRACK *track = project->tracks[i];
    for (size_t k = 0; k <= track->n_takes; k++) {
      DAW_TRACK *lane = k ? track->takes[k - 1] : track;
      if (!daw_arr_clear(history, project, lane, a, b, NULL)) {
        return 0;
      }

      shift_clips(history, lane, b, a - b);
    }

    if (!envs_each(history, track, a, b, 1)) {
      return 0;
    }
  }

  if (!tempo_delete(history, project, a, b)) {
    return 0;
  }

  shift_markers(history, project, a, b, a - b);
  shift_loop(history, project, a, b, a - b);

  if (project->length > a) {
    daw_edit_touch(history, &project->length, sizeof project->length);
    project->length -= (project->length < b ? project->length : b) - a;
  }

  return 1;
}

int daw_time_insert(DAW_HISTORY *history, DAW_PROJECT *project, int64_t at,
                    int64_t length) {
  if (length <= 0) {
    return 1;
  }

  at = at < 0 ? 0 : at;
  for (size_t i = 0; i < project->n_tracks; i++) {
    DAW_TRACK *track = project->tracks[i];
    for (size_t k = 0; k <= track->n_takes; k++) {
      DAW_TRACK *lane = k ? track->takes[k - 1] : track;
      const size_t n_clips = lane->n_clips;

      for (size_t c = 0; c < n_clips; c++) {
        DAW_CLIP *clip = lane->clips[c];
        if (clip->start < at && daw_clip_end(clip) > at &&
            !daw_arr_split(history, project, lane, clip, at)) {
          return 0;
        }
      }

      shift_clips(history, lane, at, length);
    }

    if (!envs_each(history, track, at, at + length, 0)) {
      return 0;
    }
  }

  if (!tempo_insert(history, project, at, length)) {
    return 0;
  }

  shift_markers(history, project, at, at, length);
  shift_loop(history, project, at, at, length);

  if (project->length > at) {
    daw_edit_touch(history, &project->length, sizeof project->length);
    project->length += length;
  }

  return 1;
}
