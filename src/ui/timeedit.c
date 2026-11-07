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
static double left_of(const DAW_ENVELOPE *e, int64_t tick) {
  const DAW_AUTO_POINT *p = e->points;
  const size_t n = e->n_points;
  size_t i = 0;
  while (i < n && p[i].tick < tick) {
    i++;
  }
  if (i == 0) {
    return p[0].value;
  }
  if (i == n) {
    return p[n - 1].value;
  }
  const double len = (double)(p[i].tick - p[i - 1].tick);
  const double s = daw_env_seg((double)(tick - p[i - 1].tick) / len,
                               p[i - 1].curve, p[i - 1].shape);
  return p[i - 1].value + (p[i].value - p[i - 1].value) * s;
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
  const double s0 = daw_env_shape(u0, curve), s1 = daw_env_shape(u1, curve);
  if (s1 - s0 < 1e-12) {
    return 0.0f;
  }
  const double m = (daw_env_shape((u0 + u1) / 2.0, curve) - s0) / (s1 - s0);
  /* daw_env_shape's at the middle: 0.5^k up, 1 - 0.5^k down, k 1..4 */
  double c = 0.0;
  if (m > 0.0 && m < 0.5) {
    c = (log(m) / log(0.5) - 1.0) / 3.0;
  } else if (m > 0.5 && m < 1.0) {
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

static BEND bend_of(const DAW_AUTO_POINT *p) {
  return (BEND){p->curve, p->shape};
}

/* the bend the line goes on with from x0 to x1 (x1 past the segment x0
 * is in: to its end) -- a curve's fitted to the piece (another shape goes
 * on as it was: a hold exactly, steps and cycles over what's left); straight
 * past the last point, or before the first */
static BEND piece(const DAW_ENVELOPE *e, int64_t x0, int64_t x1) {
  size_t i = e->n_points;
  while (i > 0 && e->points[i - 1].tick > x0) {
    i--;
  }
  if (i == 0 || i >= e->n_points) {
    return STRAIGHT;
  }
  const DAW_AUTO_POINT *a = &e->points[i - 1], *b = &e->points[i];
  const double len = (double)(b->tick - a->tick);
  if (a->shape != DAW_AUTO_CURVE || len <= 0.0) {
    return bend_of(a);
  }
  return (BEND){daw_time_sub_curve(a->curve, (double)(x0 - a->tick) / len,
                                   (double)(x1 - a->tick) / len),
                DAW_AUTO_CURVE};
}

/* the bend the line goes on with from tick to the next point */
static BEND curve_at(const DAW_ENVELOPE *e, int64_t tick) {
  return piece(e, tick, INT64_MAX);
}

/* whether a point lies in [a, b] */
static int any_in(const DAW_ENVELOPE *e, int64_t a, int64_t b) {
  for (size_t i = 0; i < e->n_points; i++) {
    if (e->points[i].tick >= a && e->points[i].tick <= b) {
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
    DAW_AUTO_POINT *p = realloc(q->p, cap * sizeof *p);
    if (!p) {
      q->oom = 1;
      return;
    }
    q->p = p;
    q->cap = cap;
  }
  q->p[q->n++] = (DAW_AUTO_POINT){tick, (float)value, bend.curve, bend.shape};
}

/* the last point pushed (e's point i - 1) ending at x now: its segment's
 * bend fitted to the piece up to x, when x cuts it */
static void cut_last(POINTS *q, const DAW_ENVELOPE *e, size_t i, int64_t x) {
  if (q->n && i > 0 && i < e->n_points && e->points[i].tick > x) {
    const BEND b = piece(e, e->points[i - 1].tick, x);
    q->p[q->n - 1].curve = b.curve;
    q->p[q->n - 1].shape = b.shape;
  }
}

/* the last point pushed bent to curve (it goes on as the segment after
 * an edge did) */
static void bend_last(POINTS *q, BEND b) {
  if (q->n) {
    q->p[q->n - 1].curve = b.curve;
    q->p[q->n - 1].shape = b.shape;
  }
}

/* e's points q's, touched first; 0 out of memory (e as it was) */
static int put(DAW_HISTORY *h, DAW_ENVELOPE *e, POINTS *q) {
  if (q->oom) {
    free(q->p);
    return 0;
  }
  if (q->n > e->cap_points) {
    DAW_AUTO_POINT *p = realloc(e->points, q->n * sizeof *p);
    if (!p) {
      free(q->p);
      return 0;
    }
    e->points = p;
    e->cap_points = q->n;
  }
  daw_edit_touch_array(h, &e->points, &e->n_points, &e->cap_points,
                       sizeof *e->points);
  if (q->n) {
    memcpy(e->points, q->p, q->n * sizeof *q->p);
  }
  e->n_points = q->n;
  free(q->p);
  return 1;
}

/* e's points in [from, to] made mid's (ticks from from, rising, inside
 * [0, to - from]), the line outside kept: before from as it went up to
 * it (old: its value there when e has no points), from to on as it went
 * on -- a point at each edge with the old value, unless mid's end there
 * already has it */
static int splice(DAW_HISTORY *h, DAW_ENVELOPE *e, int64_t from, int64_t to,
                  const DAW_AUTO_POINT *mid, size_t n_mid, double old) {
  const int had = e->n_points != 0;
  const double l = had ? left_of(e, from) : old;
  const double r = had ? daw_env_at(e, to) : old;
  const BEND c = had ? curve_at(e, to) : STRAIGHT;
  POINTS q = {0};
  size_t i = 0;
  for (; i < e->n_points && e->points[i].tick < from; i++) {
    push(&q, e->points[i].tick, e->points[i].value, bend_of(&e->points[i]));
  }
  cut_last(&q, e, i, from);
  if (!n_mid || mid[0].tick != 0 || (float)l != mid[0].value) {
    push(&q, from, l, STRAIGHT);
  }
  for (size_t k = 0; k < n_mid; k++) {
    push(&q, from + mid[k].tick, mid[k].value, bend_of(&mid[k]));
  }
  if (n_mid && mid[n_mid - 1].tick == to - from &&
      mid[n_mid - 1].value == (float)r) {
    bend_last(&q, c);
  } else {
    push(&q, to, r, c);
  }
  while (i < e->n_points && e->points[i].tick <= to) {
    i++;
  }
  for (; i < e->n_points; i++) {
    push(&q, e->points[i].tick, e->points[i].value, bend_of(&e->points[i]));
  }
  return put(h, e, &q);
}

/* --- the clipboard's automation ---------------------------------------- */

void daw_time_env_free(DAW_TIME_ENV *e, size_t n) {
  for (size_t i = 0; i < n; i++) {
    free(e[i].points);
  }
  free(e);
}

int daw_time_env_copy(const DAW_TRACK *t, int64_t a, int64_t b,
                      DAW_TIME_ENV **out, size_t *n) {
  *out = NULL;
  *n = 0;
  size_t want = 0;
  for (size_t i = 0; i < t->n_envs; i++) {
    want += t->envs[i]->n_points != 0;
  }
  if (b <= a || !want) {
    return 1;
  }
  DAW_TIME_ENV *got = calloc(want, sizeof *got);
  if (!got) {
    return 0;
  }
  size_t k = 0;
  for (size_t i = 0; i < t->n_envs; i++) {
    const DAW_ENVELOPE *e = t->envs[i];
    if (!e->n_points) {
      continue;
    }
    POINTS q = {0};
    push(&q, 0, daw_env_at(e, a), piece(e, a, b));
    size_t j = 0;
    for (; j < e->n_points && e->points[j].tick < b; j++) {
      const DAW_AUTO_POINT *pt = &e->points[j];
      if (pt->tick > a) {
        push(&q, pt->tick - a, pt->value, bend_of(pt));
      }
    }
    if (j > 0 && e->points[j - 1].tick > a) {
      cut_last(&q, e, j, b);
    }
    push(&q, b - a, left_of(e, b), STRAIGHT);
    if (q.oom) {
      free(q.p);
      daw_time_env_free(got, k);
      return 0;
    }
    got[k++] = (DAW_TIME_ENV){e->kind, e->device, e->param, q.p, q.n, e->by_id};
  }
  *out = got;
  *n = k;
  return 1;
}

/* whether device id is on t (in its chain, a rack's inside too) */
static int on_track(const DAW_TRACK *t, uint32_t id) {
  /* a project of t alone (no master's devices) to look it up in */
  DAW_TRACK *one = (DAW_TRACK *)t;
  DAW_PROJECT only = {0};
  only.tracks = &one;
  only.n_tracks = 1;
  return daw_project_device(&only, id) != NULL;
}

int daw_time_env_paste(DAW_HISTORY *h, const DAW_PROJECT *p, DAW_TRACK *t,
                       const DAW_TIME_ENV *e, size_t n, int64_t length,
                       int64_t at) {
  for (size_t i = 0; i < n; i++) {
    if (e[i].kind == DAW_AUTO_DEVICE && !on_track(t, e[i].device)) {
      continue; /* another track's device: nothing of it here */
    }
    DAW_ENVELOPE *to = daw_env_get(t, e[i].kind, e[i].device, e[i].param);
    if (!to) {
      return 0;
    }
    to->by_id = to->n_points ? to->by_id : e[i].by_id; /* made now */
    const double old = daw_ui_env_value(p, t, to, at);
    if (!splice(h, to, at, at + length, e[i].points, e[i].n, old)) {
      return 0;
    }
  }
  return 1;
}

int daw_time_env_clear(DAW_HISTORY *h, DAW_TRACK *t, int64_t a, int64_t b) {
  for (size_t i = 0; i < t->n_envs; i++) {
    DAW_ENVELOPE *e = t->envs[i];
    if (!e->n_points || !any_in(e, a, b)) {
      continue;
    }
    const DAW_AUTO_POINT line[2] = {
        {.tick = 0, .value = (float)left_of(e, a)},
        {.tick = b - a, .value = (float)left_of(e, b)}};
    if (!splice(h, e, a, b, line, 2, 0.0)) {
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

static void tpush(TEMPOS *q, DAW_TEMPO_SEG g) {
  if (q->oom) {
    return;
  }
  if (q->n == q->cap) {
    const size_t cap = q->cap ? q->cap * 2 : 8;
    DAW_TEMPO_SEG *p = realloc(q->p, cap * sizeof *p);
    if (!p) {
      q->oom = 1;
      return;
    }
    q->p = p;
    q->cap = cap;
  }
  g.frame = 0;
  g.step = 0;
  q->p[q->n++] = g;
}

/* whether edge point g would change nothing after last: the same tempo
 * and meter, neither ramping, last's bars falling where those of the
 * point g came from fall now (origin: its tick, moved as what follows
 * it moved) */
static int same_as(const DAW_TEMPO_SEG *last, const DAW_TEMPO_SEG *g,
                   int64_t origin) {
  const int64_t d = last->tick - origin;
  return last->rate.num == g->rate.num && last->rate.den == g->rate.den &&
         last->beats_per_bar == g->beats_per_bar &&
         last->beat_unit == g->beat_unit && !last->ramp && !g->ramp &&
         d % daw_tempo_seg_bar(last) == 0;
}

/* a point made for an edge, left out where it'd change nothing */
static void tpush_edge(TEMPOS *q, DAW_TEMPO_SEG g, int64_t origin) {
  if (!q->n || !same_as(&q->p[q->n - 1], &g, origin)) {
    tpush(q, g);
  }
}

/* the map's points (no steps) */
static int points_of(const DAW_TEMPO_MAP *m, TEMPOS *q) {
  for (const DAW_TEMPO_SEG *g = m->segs; g; g = daw_tempo_map_next(m, g)) {
    tpush(q, *g);
  }
  return !q->oom;
}

/* the point in effect at tick, as a point there: a ramp's tempo at tick,
 * ramping on */
static DAW_TEMPO_SEG point_at(const DAW_PROJECT *p, int64_t tick) {
  DAW_TEMPO_SEG g = *daw_tempo_map_point(&p->tempo, tick);
  if (g.ramp && g.tick != tick) {
    g.rate = daw_tempo_bpm(daw_ui_tempo_bpm_at(p, tick), p->rate);
  }
  g.tick = tick;
  return g;
}

/* the map made q's points (the first at 0), touched first */
static int rebuild(DAW_HISTORY *h, DAW_PROJECT *p, TEMPOS *q) {
  DAW_TEMPO_MAP *m = &p->tempo;
  int ok = !q->oom && q->n && q->p[0].tick == 0;
  if (ok) {
    daw_edit_touch_array(h, &m->segs, &m->n, &m->cap, sizeof *m->segs);
    while (m->n > 1) {
      size_t last = m->n - 1;
      while (last > 0 && m->segs[last].step) {
        last--;
      }
      if (!last || !daw_tempo_map_remove(m, last)) {
        break;
      }
    }
    for (size_t i = 0; ok && i < q->n; i++) {
      const DAW_TEMPO_SEG *g = &q->p[i];
      ok = daw_tempo_map_set_meter(m, g->tick, g->rate, g->beats_per_bar,
                                   g->beat_unit) &&
           daw_tempo_map_set_ramp(m, g->tick, (int)g->ramp);
    }
  }
  free(q->p);
  return ok;
}

/* --- the clipboard's tempo --------------------------------------------- */

void daw_time_tempo_free(DAW_TIME_TEMPO *t) {
  free(t->points);
  t->points = NULL;
  t->n = 0;
}

int daw_time_tempo_copy(const DAW_PROJECT *p, int64_t a, int64_t b,
                        DAW_TIME_TEMPO *out) {
  out->points = NULL;
  out->n = 0;
  TEMPOS q = {0};
  DAW_TEMPO_SEG g = point_at(p, a);
  g.tick = 0;
  tpush(&q, g);
  const DAW_TEMPO_MAP *m = &p->tempo;
  for (const DAW_TEMPO_SEG *s = m->segs; s; s = daw_tempo_map_next(m, s)) {
    if (s->tick > a && s->tick < b) {
      g = *s;
      g.tick -= a;
      tpush(&q, g);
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
static DAW_TEMPO_SEG copied_at(const DAW_PROJECT *p, const DAW_TIME_TEMPO *t,
                               int64_t tick) {
  size_t i = 0;
  while (i + 1 < t->n && t->points[i + 1].tick <= tick) {
    i++;
  }
  DAW_TEMPO_SEG g = t->points[i];
  if (g.ramp && g.tick != tick && i + 1 < t->n) {
    const DAW_TEMPO_SEG *b = &t->points[i + 1];
    const double x = (double)(tick - g.tick) / (double)(b->tick - g.tick);
    const double b0 = daw_tempo_bpm_milli(g.rate, p->rate);
    const double b1 = daw_tempo_bpm_milli(b->rate, p->rate);
    g.rate = daw_tempo_bpm((uint32_t)(b0 + (b1 - b0) * x + 0.5), p->rate);
  }
  g.tick = tick;
  return g;
}

/* copied point k at at, with the meter there (the map's, before it
 * changes); the first left out where it'd change nothing */
static void push_copied(TEMPOS *q, const DAW_PROJECT *p,
                        const DAW_TIME_TEMPO *t, size_t k, int64_t at) {
  DAW_TEMPO_SEG g = t->points[k];
  const DAW_TEMPO_SEG *in = daw_tempo_map_point(&p->tempo, at + g.tick);
  g.tick += at;
  g.beats_per_bar = in->beats_per_bar;
  g.beat_unit = in->beat_unit;
  if (k) {
    tpush(q, g);
  } else {
    tpush_edge(q, g, g.tick);
  }
}

int daw_time_tempo_paste(DAW_HISTORY *h, DAW_PROJECT *p,
                         const DAW_TIME_TEMPO *t, int64_t length, int64_t at) {
  if (!t->n || length <= 0) {
    return 1;
  }
  at = at < 0 ? 0 : at;
  const int64_t end = at + length;
  TEMPOS old = {0}, q = {0};
  if (!points_of(&p->tempo, &old)) {
    free(old.p);
    return 0;
  }
  /* the tempo after the stretch as it was (before the map changes) */
  const DAW_TEMPO_SEG after = point_at(p, end);
  const int64_t after_from = daw_tempo_map_point(&p->tempo, end)->tick;
  size_t i = 0;
  for (; i < old.n && old.p[i].tick < at; i++) {
    tpush(&q, old.p[i]);
  }
  /* the copied points with the meters there, and the points there
   * changing the meter kept with the copied tempo */
  size_t k = 0;
  for (; i < old.n && old.p[i].tick < end; i++) {
    const DAW_TEMPO_SEG *o = &old.p[i];
    for (; k < t->n && at + t->points[k].tick < o->tick; k++) {
      push_copied(&q, p, t, k, at);
    }
    const DAW_TEMPO_SEG *was = i ? &old.p[i - 1] : NULL;
    if (was && was->beats_per_bar == o->beats_per_bar &&
        was->beat_unit == o->beat_unit) {
      continue; /* a tempo change only: the copied tempo's place */
    }
    DAW_TEMPO_SEG g = copied_at(p, t, o->tick - at);
    g.tick = o->tick;
    g.beats_per_bar = o->beats_per_bar;
    g.beat_unit = o->beat_unit;
    k += k < t->n && at + t->points[k].tick == o->tick;
    tpush(&q, g);
  }
  for (; k < t->n; k++) {
    push_copied(&q, p, t, k, at);
  }
  if (i >= old.n || old.p[i].tick != end) {
    tpush_edge(&q, after, after_from);
  }
  for (; i < old.n; i++) {
    tpush(&q, old.p[i]);
  }
  free(old.p);
  return rebuild(h, p, &q);
}

/* --- time ---------------------------------------------------------------- */

/* t's clips starting at or after from moved by d */
static void shift_clips(DAW_HISTORY *h, DAW_TRACK *t, int64_t from, int64_t d) {
  for (size_t i = 0; i < t->n_clips; i++) {
    DAW_CLIP *c = t->clips[i];
    if (c->start >= from) {
      daw_edit_touch(h, &c->start, sizeof c->start);
      c->start += d;
    }
  }
}

/* a lane with [a, b) taken out: the line before a, then from b on */
static int env_delete(DAW_HISTORY *h, DAW_ENVELOPE *e, int64_t a, int64_t b) {
  if (!e->n_points || e->points[e->n_points - 1].tick < a) {
    return 1; /* nothing moves */
  }
  const int before = e->points[0].tick < a;
  const double l = left_of(e, a), r = daw_env_at(e, b);
  const BEND c = curve_at(e, b);
  POINTS q = {0};
  size_t i = 0;
  for (; i < e->n_points && e->points[i].tick < a; i++) {
    push(&q, e->points[i].tick, e->points[i].value, bend_of(&e->points[i]));
  }
  cut_last(&q, e, i, a);
  if (before) {
    push(&q, a, l, c);
  }
  if (before && (float)r != (float)l) {
    push(&q, a, r, c);
  } else if (!before && (i < e->n_points && e->points[i].tick <= b)) {
    push(&q, a, r, c); /* its first point was in the stretch */
  }
  for (; i < e->n_points; i++) {
    if (e->points[i].tick > b) {
      push(&q, e->points[i].tick - (b - a), e->points[i].value,
           bend_of(&e->points[i]));
    }
  }
  return put(h, e, &q);
}

/* a lane with length ticks put in at at: held at its value there */
static int env_insert(DAW_HISTORY *h, DAW_ENVELOPE *e, int64_t at,
                      int64_t length) {
  if (!e->n_points || e->points[e->n_points - 1].tick < at) {
    return 1;
  }
  const int before = e->points[0].tick < at;
  const double l = left_of(e, at), r = daw_env_at(e, at);
  const BEND c = curve_at(e, at);
  POINTS q = {0};
  size_t i = 0;
  for (; i < e->n_points && e->points[i].tick < at; i++) {
    push(&q, e->points[i].tick, e->points[i].value, bend_of(&e->points[i]));
  }
  cut_last(&q, e, i, at);
  if (before) {
    push(&q, at, l, STRAIGHT);
    push(&q, at + length, l, c);
    if ((float)r != (float)l) {
      push(&q, at + length, r, c);
    }
    while (i < e->n_points && e->points[i].tick == at) {
      i++; /* those at at: their values the edge's */
    }
  }
  for (; i < e->n_points; i++) {
    push(&q, e->points[i].tick + length, e->points[i].value,
         bend_of(&e->points[i]));
  }
  return put(h, e, &q);
}

/* the tempo with [a, b) taken out: from a on as it was from b */
static int tempo_delete(DAW_HISTORY *h, DAW_PROJECT *p, int64_t a, int64_t b) {
  TEMPOS old = {0}, q = {0};
  if (!points_of(&p->tempo, &old)) {
    free(old.p);
    return 0;
  }
  DAW_TEMPO_SEG from = point_at(p, b);
  const int64_t origin = daw_tempo_map_point(&p->tempo, b)->tick - (b - a);
  from.tick = a;
  size_t i = 0;
  for (; i < old.n && old.p[i].tick < a; i++) {
    tpush(&q, old.p[i]);
  }
  tpush_edge(&q, from, origin);
  for (; i < old.n; i++) {
    if (old.p[i].tick > b) {
      DAW_TEMPO_SEG g = old.p[i];
      g.tick -= b - a;
      tpush(&q, g);
    }
  }
  free(old.p);
  return rebuild(h, p, &q);
}

/* the tempo with length ticks put in at at: held at its tempo there */
static int tempo_insert(DAW_HISTORY *h, DAW_PROJECT *p, int64_t at,
                        int64_t length) {
  TEMPOS old = {0}, q = {0};
  if (!points_of(&p->tempo, &old)) {
    free(old.p);
    return 0;
  }
  const DAW_TEMPO_SEG was = point_at(p, at);
  const int64_t origin = daw_tempo_map_point(&p->tempo, at)->tick;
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
    DAW_TEMPO_SEG g = old.p[i];
    g.tick += length;
    if (old.p[i].tick == at) {
      tpush_edge(&q, g, g.tick); /* the one at at: after the hold */
    } else {
      tpush(&q, g);
    }
  }
  free(old.p);
  return rebuild(h, p, &q);
}

/* the song's markers with [a, b) taken out (d < 0: those in it to a,
 * their names kept) or d put in at a */
static void shift_markers(DAW_HISTORY *h, DAW_PROJECT *p, int64_t a, int64_t b,
                          int64_t d) {
  daw_edit_touch_array(h, &p->markers, &p->n_markers, &p->cap_markers,
                       sizeof *p->markers);
  for (size_t i = 0; i < p->n_markers; i++) {
    DAW_MARKER *m = &p->markers[i];
    if (d < 0 && m->tick >= a && m->tick < b) {
      m->tick = a;
    } else if (m->tick >= (d < 0 ? b : a)) {
      m->tick += d;
    }
  }
}

/* the loop brace the same way, its ends each (one in [a, b) to a); a loop
 * taken out whole is off */
static void shift_loop(DAW_HISTORY *h, DAW_PROJECT *p, int64_t a, int64_t b,
                       int64_t d) {
  daw_edit_touch(h, p->loop, sizeof p->loop);
  daw_edit_touch(h, &p->looping, sizeof p->looping);
  for (int k = 0; k < 2; k++) {
    if (d < 0 && p->loop[k] >= a && p->loop[k] < b) {
      p->loop[k] = a;
    } else if (p->loop[k] >= b) {
      p->loop[k] += d;
    }
  }
  if (p->loop[1] <= p->loop[0]) {
    p->looping = 0;
  }
}

/* every lane of t (a take's has none) */
static int envs_each(DAW_HISTORY *h, DAW_TRACK *t, int64_t a, int64_t b,
                     int del) {
  for (size_t i = 0; i < t->n_envs; i++) {
    if (!(del ? env_delete(h, t->envs[i], a, b)
              : env_insert(h, t->envs[i], a, b - a))) {
      return 0;
    }
  }
  return 1;
}

int daw_time_delete(DAW_HISTORY *h, DAW_PROJECT *p, int64_t a, int64_t b) {
  if (b <= a) {
    return 1;
  }
  a = a < 0 ? 0 : a;
  for (size_t i = 0; i < p->n_tracks; i++) {
    DAW_TRACK *t = p->tracks[i];
    for (size_t k = 0; k <= t->n_takes; k++) {
      DAW_TRACK *lane = k ? t->takes[k - 1] : t;
      if (!daw_arr_clear(h, p, lane, a, b, NULL)) {
        return 0;
      }
      shift_clips(h, lane, b, a - b);
    }
    if (!envs_each(h, t, a, b, 1)) {
      return 0;
    }
  }
  if (!tempo_delete(h, p, a, b)) {
    return 0;
  }
  shift_markers(h, p, a, b, a - b);
  shift_loop(h, p, a, b, a - b);
  if (p->length > a) {
    daw_edit_touch(h, &p->length, sizeof p->length);
    p->length -= (p->length < b ? p->length : b) - a;
  }
  return 1;
}

int daw_time_insert(DAW_HISTORY *h, DAW_PROJECT *p, int64_t at,
                    int64_t length) {
  if (length <= 0) {
    return 1;
  }
  at = at < 0 ? 0 : at;
  for (size_t i = 0; i < p->n_tracks; i++) {
    DAW_TRACK *t = p->tracks[i];
    for (size_t k = 0; k <= t->n_takes; k++) {
      DAW_TRACK *lane = k ? t->takes[k - 1] : t;
      const size_t n = lane->n_clips;
      for (size_t c = 0; c < n; c++) {
        DAW_CLIP *cl = lane->clips[c];
        if (cl->start < at && daw_clip_end(cl) > at &&
            !daw_arr_split(h, p, lane, cl, at)) {
          return 0;
        }
      }
      shift_clips(h, lane, at, length);
    }
    if (!envs_each(h, t, at, at + length, 0)) {
      return 0;
    }
  }
  if (!tempo_insert(h, p, at, length)) {
    return 0;
  }
  shift_markers(h, p, at, at, length);
  shift_loop(h, p, at, at, length);
  if (p->length > at) {
    daw_edit_touch(h, &p->length, sizeof p->length);
    p->length += length;
  }
  return 1;
}
