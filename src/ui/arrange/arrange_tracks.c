#include "arrange_internal.h"
#include "engine/clips.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* --- a time selection's clipboard ---------------------------------------- */

void daw_arr_range_free(DAW_CLIP **clips, size_t n) {
  for (size_t i = 0; i < n; i++) {
    daw_clip_free(clips[i]);
  }
  free(clips);
}

int daw_arr_range_copy(const DAW_PROJECT *p, const DAW_TRACK *t, int64_t a,
                       int64_t b, DAW_CLIP ***out, size_t *n) {
  *out = NULL;
  *n = 0;
  if (b <= a || !t->n_clips) {
    return 1;
  }
  DAW_CLIP **got = calloc(t->n_clips, sizeof *got);
  if (!got) {
    return 0;
  }
  size_t k = 0;
  for (size_t i = 0; i < t->n_clips; i++) {
    const DAW_CLIP *c = t->clips[i];
    const int64_t cs = c->start, ce = daw_clip_end(c);
    const int64_t x = a > cs ? a : cs, y = b < ce ? b : ce;
    if (y <= x) {
      continue;
    }
    /* comp's stretch, starting from a */
    DAW_CLIP *d = calloc(1, sizeof *d);
    got[k] = d;
    if (!d) {
      daw_arr_range_free(got, k);
      return 0;
    }
    k++;
    d->start = x - a;
    d->length = y - x;
    d->muted = c->muted;
    memcpy(d->name, c->name, sizeof d->name);
    d->color = c->color;
    if (c->sample) {
      daw_arr_audio_from(p, d, c, x);
      d->fade_in = x > cs ? daw_arr_declick(p) : d->fade_in;
      d->fade_out = y < ce ? daw_arr_declick(p) : d->fade_out;
      d->curve_in = x > cs ? 0.0f : d->curve_in;
      d->curve_out = y < ce ? 0.0f : d->curve_out;
    } else if (!daw_arr_copy_midi(d, c, x == cs ? INT64_MIN : x - cs,
                                  y == ce ? INT64_MAX : y - cs, x - cs)) {
      daw_arr_range_free(got, k);
      return 0;
    }
  }
  if (!k) {
    free(got);
    return 1;
  }
  *out = got;
  *n = k;
  return 1;
}

int daw_arr_range_paste(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                        DAW_CLIP *const *clips, size_t n, int64_t length,
                        int64_t at) {
  at = at < 0 ? 0 : at;
  if (!daw_arr_clear(h, p, t, at, at + length, NULL)) {
    return 0;
  }
  for (size_t i = 0; i < n; i++) {
    if (daw_arr_fits(t, clips[i]) &&
        !daw_arr_paste(h, p, t, clips[i], at + clips[i]->start)) {
      return 0;
    }
  }
  daw_arr_fit(h, p);
  return 1;
}

/* whether n (of a clip starting at at) sounds at tick */
static int sounds(const DAW_NOTE *n, int64_t at, int64_t tick) {
  return at + n->start <= tick && tick < at + n->start + n->length;
}

/* whether every note of a (at a0) sounding at tick has its double in b
 * (at b0), the same start on the timeline, length and pitch */
static int notes_in(const DAW_CLIP *a, int64_t a0, const DAW_CLIP *b,
                    int64_t b0, int64_t tick) {
  for (size_t i = 0; i < a->n_notes; i++) {
    const DAW_NOTE *n = &a->notes[i];
    if (!sounds(n, a0, tick)) {
      continue;
    }
    int found = 0;
    for (size_t j = 0; b && j < b->n_notes && !found; j++) {
      const DAW_NOTE *m = &b->notes[j];
      found = b0 + m->start == a0 + n->start && m->length == n->length &&
              m->pitch == n->pitch;
    }
    if (!found) {
      return 0;
    }
  }
  return 1;
}

int daw_arr_take_used(const DAW_PROJECT *p, const DAW_TRACK *t,
                      const DAW_CLIP *c, int64_t tick) {
  if (tick < c->start || tick >= daw_clip_end(c)) {
    return 0;
  }
  const int at = daw_arr_clip_at(t, tick);
  const DAW_CLIP *m = at >= 0 ? t->clips[at] : NULL;
  if (c->sample) {
    return m && m->sample == c->sample && m->warp == c->warp &&
           ((m->fx ^ c->fx) & DAW_CLIP_REVERSE) == 0 &&
           m->bpm_milli == c->bpm_milli &&
           daw_clip_tick_of(m, &p->tempo, 0) ==
               daw_clip_tick_of(c, &p->tempo, 0);
  }
  return m && notes_in(c, c->start, m, m->start, tick) &&
         notes_in(m, m->start, c, c->start, tick);
}

/* --- the tracks' edits --------------------------------------------------- */

/* whether track k is inside track g (at any depth) */
static int inside(const DAW_PROJECT *p, int k, int g) {
  for (int a = p->tracks[k]->parent, n = 0; a >= 0 && n < 64;
       a = p->tracks[a]->parent, n++) {
    if (a == g) {
      return 1;
    }
  }
  return 0;
}

int daw_arr_subtree_end(const DAW_PROJECT *p, int i) {
  int j = i;
  while (j + 1 < (int)p->n_tracks && inside(p, j + 1, i)) {
    j++;
  }
  return j;
}

/* a track just made (daw_track_add's place) moved to index at; 0 if it
 * couldn't be */
static int place(DAW_PROJECT *p, DAW_TRACK *t, size_t at) {
  const size_t from = (size_t)daw_track_index(p, t);
  if (at == from) {
    return 1;
  }
  daw_track_detach(p, from);
  if (!daw_track_attach(p, at, t)) {
    daw_track_free(t);
    return 0;
  }
  return 1;
}

int daw_arr_track_new(DAW_HISTORY *h, DAW_PROJECT *p, int after,
                      DAW_TRACK_KIND kind) {
  const int n = (int)p->n_tracks;
  after = after >= n ? n - 1 : after;
  /* after a return: after the last other track */
  const int first = (int)daw_project_first_return(p);
  after = after >= first ? first - 1 : after;
  const int parent = after >= 0 ? p->tracks[after]->parent : -1;
  const int at = after >= 0 ? daw_arr_subtree_end(p, after) + 1 : 0;
  char name[32];
  snprintf(name, sizeof name, "%d %s", at + 1,
           kind == DAW_TRACK_AUDIO ? "Audio" : "MIDI");
  DAW_TRACK *t = daw_track_add(
      p, name, kind == DAW_TRACK_AUDIO ? DAW_TRACK_AUDIO : DAW_TRACK_MIDI,
      parent);
  if (!t || !place(p, t, (size_t)at) || !daw_edit_track_added(h, (size_t)at)) {
    return -1;
  }
  return at;
}

int daw_arr_group(DAW_HISTORY *h, DAW_PROJECT *p, int first, int last) {
  if (first > last) {
    int x = first;
    first = last;
    last = x;
  }
  if (first < 0 || last >= (int)daw_project_first_return(p)) {
    return -1; /* returns aren't grouped */
  }
  const int parent = p->tracks[first]->parent;
  int end = daw_arr_subtree_end(p, last);
  for (int k = first; k <= end; k++) {
    const int pk = p->tracks[k]->parent;
    if (pk != parent && pk < first) {
      return -1; /* not one group's tracks */
    }
    const int e = daw_arr_subtree_end(p, k);
    end = e > end ? e : end;
  }
  DAW_TRACK *g = daw_track_add(p, "Group", DAW_TRACK_GROUP, parent);
  if (!g || !place(p, g, (size_t)first) ||
      !daw_edit_track_added(h, (size_t)first)) {
    return -1;
  }
  for (int k = first + 1; k <= end + 1; k++) {
    int *pk = &p->tracks[k]->parent;
    if (*pk == parent) {
      daw_edit_touch(h, pk, sizeof *pk);
      *pk = first;
    }
  }
  return first;
}

/* first..last's whole extent when they're one group's tracks, else -1 */
static int block_end(const DAW_PROJECT *p, int first, int last) {
  if (first < 0 || last >= (int)daw_project_first_return(p)) {
    return -1;
  }
  const int parent = p->tracks[first]->parent;
  int end = daw_arr_subtree_end(p, last);
  for (int k = first; k <= end; k++) {
    const int pk = p->tracks[k]->parent;
    if (pk != parent && pk < first) {
      return -1;
    }
    const int e = daw_arr_subtree_end(p, k);
    end = e > end ? e : end;
  }
  return end;
}

int daw_arr_tracks_move(DAW_HISTORY *h, DAW_PROJECT *p, int first, int last,
                        int to, int parent) {
  if (first > last) {
    const int x = first;
    first = last;
    last = x;
  }
  const int end = block_end(p, first, last);
  const int n_all = (int)daw_project_first_return(p);
  if (end < 0 || to < 0 || to > n_all || (to > first && to <= end) ||
      (parent >= first && parent <= end) || parent >= n_all) {
    return -1;
  }
  /* a place of that group's: before a child of its own, or past its last */
  const int stop = parent < 0 ? n_all : daw_arr_subtree_end(p, parent) + 1;
  if (to > stop || to <= parent ||
      (to < stop && p->tracks[to]->parent != parent)) {
    return -1;
  }
  const int parent0 = p->tracks[first]->parent;
  if ((to == first || to == end + 1) && parent == parent0) {
    return first;
  }
  const int n = (int)p->n_tracks;
  DAW_TRACK **order = malloc((size_t)n * sizeof *order);
  int *at = malloc((size_t)n * sizeof *at);
  if (!order || !at) {
    free(order);
    free(at);
    return -1;
  }
  int k = 0, placed = -1;
  for (int i = 0; i <= n; i++) {
    if (i == to) {
      placed = k;
      for (int b = first; b <= end; b++) {
        at[b] = k;
        order[k++] = p->tracks[b];
      }
    }
    if (i < n && (i < first || i > end)) {
      at[i] = k;
      order[k++] = p->tracks[i];
    }
  }
  daw_edit_touch_array(h, &p->tracks, &p->n_tracks, NULL, sizeof *p->tracks);
  for (int i = 0; i < n; i++) {
    DAW_TRACK *t = p->tracks[i];
    const int was = t->parent;
    const int now = i >= first && was == parent0 && i <= end ? parent : was;
    const int to_parent = now >= 0 ? at[now] : -1;
    if (to_parent != was) {
      daw_edit_touch(h, &t->parent, sizeof t->parent);
      t->parent = to_parent;
    }
  }
  memcpy(p->tracks, order, (size_t)n * sizeof *order);
  free(order);
  free(at);
  return placed;
}

/* inside a group that's also in which (ascending): it goes along */
static int goes_along(const DAW_PROJECT *p, const int *which, size_t n, int i) {
  for (size_t k = 0; k < n && which[k] < i; k++) {
    if (daw_arr_subtree_end(p, which[k]) >= i) {
      return 1;
    }
  }
  return 0;
}

int daw_arr_tracks_siblings(const DAW_PROJECT *p, const int *which, size_t n) {
  int have = 0, parent = -1;
  for (size_t k = 0; k < n; k++) {
    if (goes_along(p, which, n, which[k])) {
      continue;
    }
    if (which[k] >= (int)daw_project_first_return(p)) {
      return 0; /* returns stay where they are */
    }
    const int pk = p->tracks[which[k]]->parent;
    if (have && pk != parent) {
      return 0;
    }
    have = 1;
    parent = pk;
  }
  return have;
}

/* those of which no selected group takes along, as pointers (a move changes
 * the indices after it), malloc'd; their count in *m */
static DAW_TRACK **roots_of(const DAW_PROJECT *p, const int *which, size_t n,
                            size_t *m) {
  DAW_TRACK **roots = malloc(n * sizeof(*roots));
  *m = 0;
  for (size_t k = 0; roots && k < n; k++) {
    if (!goes_along(p, which, n, which[k])) {
      roots[(*m)++] = p->tracks[which[k]];
    }
  }
  return roots;
}

static int index_of(const DAW_PROJECT *p, const DAW_TRACK *t) {
  for (int i = 0; i < (int)p->n_tracks; i++) {
    if (p->tracks[i] == t) {
      return i;
    }
  }
  return -1;
}

int daw_arr_tracks_gather(DAW_HISTORY *h, DAW_PROJECT *p, const int *which,
                          size_t n, int *first, int *last) {
  size_t m = 0;
  DAW_TRACK **roots =
      daw_arr_tracks_siblings(p, which, n) ? roots_of(p, which, n, &m) : NULL;
  if (!roots) {
    return 0;
  }
  const int parent = roots[0]->parent;
  int ok = 1, at = -1, prev = -1;
  for (size_t k = 0; ok && k < m; k++) {
    at = index_of(p, roots[k]);
    if (k == 0) {
      *first = at;
    } else if (at != prev + 1) {
      at = daw_arr_tracks_move(h, p, at, at, prev + 1, parent);
      ok = at >= 0;
    }
    prev = ok ? daw_arr_subtree_end(p, at) : prev;
    *last = at;
  }
  free(roots);
  return ok;
}

/* the group first, the first track in it, the others moved in after: a track
 * added after the track list's touched would come back twice on a redo */
int daw_arr_tracks_group(DAW_HISTORY *h, DAW_PROJECT *p, const int *which,
                         size_t n) {
  size_t m = 0;
  DAW_TRACK **roots =
      daw_arr_tracks_siblings(p, which, n) ? roots_of(p, which, n, &m) : NULL;
  if (!roots) {
    return -1;
  }
  const int at =
      daw_arr_group(h, p, index_of(p, roots[0]), index_of(p, roots[0]));
  int ok = at >= 0;
  for (size_t k = 1; ok && k < m; k++) {
    const int i = index_of(p, roots[k]);
    ok = daw_arr_tracks_move(h, p, i, i, daw_arr_subtree_end(p, at) + 1, at) >=
         0;
  }
  free(roots);
  return ok ? at : -1;
}

int daw_arr_tracks_step(DAW_HISTORY *h, DAW_PROJECT *p, int first, int last,
                        int dir) {
  if (first > last) {
    const int x = first;
    first = last;
    last = x;
  }
  const int end = block_end(p, first, last);
  if (end < 0) {
    return -1;
  }
  const int parent = p->tracks[first]->parent;
  if (dir < 0) {
    int prev = first - 1;
    while (prev >= 0 && prev != parent && p->tracks[prev]->parent != parent) {
      prev--; /* up out of the sibling above's insides */
    }
    if (prev < 0) {
      return first;
    }
    return prev == parent
               ? daw_arr_tracks_move(h, p, first, last, parent,
                                     p->tracks[parent]->parent)
               : daw_arr_tracks_move(h, p, first, last, prev, parent);
  }
  const int stop = parent < 0 ? (int)daw_project_first_return(p)
                              : daw_arr_subtree_end(p, parent) + 1;
  if (end + 1 >= stop) {
    return parent < 0 ? first
                      : daw_arr_tracks_move(h, p, first, last, stop,
                                            p->tracks[parent]->parent);
  }
  return daw_arr_tracks_move(h, p, first, last,
                             daw_arr_subtree_end(p, end + 1) + 1, parent);
}

int daw_arr_track_delete(DAW_HISTORY *h, DAW_PROJECT *p, int first, int last) {
  if (first > last) {
    int x = first;
    first = last;
    last = x;
  }
  if (first < 0 || last >= (int)p->n_tracks) {
    return 0;
  }
  int end = last;
  for (int k = first; k <= end; k++) {
    const int e = daw_arr_subtree_end(p, k);
    end = e > end ? e : end;
  }
  int gone = 0;
  for (int k = end; k >= first; k--) {
    const int r = daw_return_order(p, k);
    if (r >= 0) {
      /* every send after it one return down, its own gone */
      for (size_t i = 0; i < p->n_tracks; i++) {
        float *send = p->tracks[i]->chain.mixer.send;
        daw_edit_touch(h, send, sizeof(float) * DAW_SENDS);
        memmove(&send[r], &send[r + 1],
                sizeof(float) * (size_t)(DAW_SENDS - 1 - r));
        send[DAW_SENDS - 1] = 0.0f;
      }
    }
    gone += daw_edit_track_remove(h, (size_t)k);
  }
  return gone;
}

int daw_arr_return_new(DAW_HISTORY *h, DAW_PROJECT *p) {
  DAW_TRACK *t = daw_track_add(p, "Return", DAW_TRACK_RETURN, -1);
  if (!t) {
    return -1;
  }
  const size_t at = p->n_tracks - 1;
  return daw_edit_track_added(h, at) ? (int)at : -1;
}

/* --- flatten and bounce (d9f) --------------------------------------------- */

#define PART_QUIET 1e-5f
#define PARTS_MAX 4096

typedef struct {
  int64_t a, b; /* ticks */
} SPAN;

static int span_cmp(const void *x, const void *y) {
  const SPAN *a = x, *b = y;
  return a->a < b->a ? -1 : a->a > b->a;
}

/* the frame past the last loud one in [from, to) by s's peaks (to when
 * it has none: kept whole), from when it's all quiet */
static int64_t last_loud(const DAW_SAMPLE *s, int64_t from, int64_t to) {
  if (!s->peaks || !s->peaks->v[0]) {
    return to;
  }
  const float *v = s->peaks->v[0];
  const int64_t n = (int64_t)s->peaks->n[0];
  int64_t k = (to + DAW_PEAK_BASE - 1) / DAW_PEAK_BASE;
  const int64_t k0 = from / DAW_PEAK_BASE;
  k = k > n ? n : k;
  while (k > k0) {
    k--;
    if (v[2 * k] <= -PART_QUIET || v[2 * k + 1] >= PART_QUIET) {
      const int64_t end = (k + 1) * DAW_PEAK_BASE;
      return end < to ? end : to;
    }
  }
  return from;
}

/* the first tick at or after frame f */
static int64_t tick_up(const DAW_TEMPO_MAP *m, int64_t f) {
  int64_t t = daw_tempo_map_tick(m, f);
  while (daw_tempo_map_frame(m, t) < f) {
    t++;
  }
  return t;
}

size_t daw_arr_render_parts(const DAW_PROJECT *p, int i, const DAW_SAMPLE *s,
                            int64_t frames, DAW_ARR_PART *out, size_t cap) {
  const DAW_TEMPO_MAP *m = &p->tempo;
  const int last = daw_arr_subtree_end(p, i);
  size_t n = 0, room = 16;
  SPAN *sp = malloc(room * sizeof *sp);
  for (int k = i; sp && k <= last; k++) {
    const DAW_TRACK *t = p->tracks[k];
    for (size_t c = 0; sp && c < t->n_clips; c++) {
      if (n == room) {
        SPAN *g = realloc(sp, (room *= 2) * sizeof *sp);
        if (!g) {
          free(sp);
          sp = NULL;
          break;
        }
        sp = g;
      }
      sp[n++] = (SPAN){t->clips[c]->start, daw_clip_end(t->clips[c])};
    }
  }
  if (!sp) {
    return 0;
  }
  qsort(sp, n, sizeof *sp, span_cmp);
  size_t runs = 0;
  for (size_t k = 0; k < n; k++) { /* runs: overlapping or touching */
    if (runs && sp[k].a <= sp[runs - 1].b) {
      sp[runs - 1].b = sp[k].b > sp[runs - 1].b ? sp[k].b : sp[runs - 1].b;
    } else {
      sp[runs++] = sp[k];
    }
  }
  if (!runs) { /* nothing played: what's loud in it, from the start */
    const int64_t e = last_loud(s, 0, frames);
    if (e > 0 && cap) {
      out[0] = (DAW_ARR_PART){0, tick_up(m, e), 0};
      free(sp);
      return 1;
    }
  }
  size_t got = 0;
  for (size_t k = 0; k < runs && got < cap; k++) {
    const int64_t a = sp[k].a < 0 ? 0 : sp[k].a;
    const int64_t fa = daw_tempo_map_frame(m, a);
    const int64_t fb = daw_tempo_map_frame(m, sp[k].b);
    if (fa >= frames) {
      break;
    }
    const int64_t limit =
        k + 1 < runs ? daw_tempo_map_frame(m, sp[k + 1].a) : frames;
    int64_t fe = last_loud(s, fb < limit ? fb : limit, limit);
    fe = fe > fb ? fe : fb;
    fe = fe < frames ? fe : frames;
    int64_t te = tick_up(m, fe);
    if (k + 1 < runs && te > sp[k + 1].a) {
      te = sp[k + 1].a;
    }
    if (te > a) {
      out[got++] = (DAW_ARR_PART){a, te - a, fa};
    }
  }
  free(sp);
  return got;
}

int daw_arr_place_parts(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                        const DAW_SAMPLE *s, const DAW_ARR_PART *parts,
                        size_t n) {
  for (size_t k = 0; k < n; k++) {
    DAW_CLIP *c = daw_arr_new_audio_part(h, p, t, parts[k].start,
                                         parts[k].length, s, parts[k].offset);
    if (!c) {
      return 0;
    }
    c->fade_in = c->fade_out = 0; /* the file's frames back to back */
  }
  return 1;
}

int daw_arr_flatten(DAW_HISTORY *h, DAW_PROJECT *p, int i) {
  DAW_TRACK *t = i >= 0 && (size_t)i < p->n_tracks ? p->tracks[i] : NULL;
  if (!t || !t->frozen) {
    return 0;
  }
  DAW_ARR_PART *parts = malloc(PARTS_MAX * sizeof *parts);
  if (!parts) {
    return 0;
  }
  const DAW_SAMPLE *s = t->frozen;
  const size_t n =
      daw_arr_render_parts(p, i, s, t->frozen_frames, parts, PARTS_MAX);
  int ok = 1;
  while (ok && t->n_takes) {
    ok = daw_edit_take_remove(h, t, t->n_takes - 1);
  }
  while (ok && t->n_clips) {
    ok = daw_edit_clip_remove(h, t, t->n_clips - 1);
  }
  while (ok && t->chain.n_devices) {
    ok = daw_edit_remove(h, &t->chain, t->chain.n_devices - 1);
  }
  if (ok) {
    daw_edit_touch(h, &t->kind, sizeof t->kind);
    daw_edit_touch(h, &t->frozen, sizeof t->frozen);
    daw_edit_touch(h, &t->frozen_frames, sizeof t->frozen_frames);
    t->kind = DAW_TRACK_AUDIO;
    t->frozen = NULL;
    t->frozen_frames = 0;
    ok = daw_arr_place_parts(h, p, t, s, parts, n);
  }
  free(parts);
  return ok;
}

int daw_arr_bounce(DAW_HISTORY *h, DAW_PROJECT *p, int i, const DAW_SAMPLE *s,
                   int64_t frames) {
  if (i < 0 || (size_t)i >= p->n_tracks) {
    return -1;
  }
  DAW_ARR_PART *parts = malloc(PARTS_MAX * sizeof *parts);
  if (!parts) {
    return -1;
  }
  const size_t n = daw_arr_render_parts(p, i, s, frames, parts, PARTS_MAX);
  const DAW_TRACK *src = p->tracks[i];
  char name[300];
  snprintf(name, sizeof name, "%s bounce", src->name);
  const DAW_MIXER mix = src->chain.mixer;
  const int at = daw_arr_track_new(h, p, i, DAW_TRACK_AUDIO);
  DAW_TRACK *t = at >= 0 ? p->tracks[at] : NULL;
  int ok = t && daw_edit_name(h, &t->name, name);
  if (ok) {
    t->chain.mixer.volume = mix.volume;
    t->chain.mixer.pan = mix.pan;
    ok = daw_arr_place_parts(h, p, t, s, parts, n);
  }
  free(parts);
  return ok ? at : -1;
}
