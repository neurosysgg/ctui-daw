#include "roll.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- the view ------------------------------------------------------------ */

void daw_roll_view_init(DAW_ROLL_VIEW *v, const DAW_CLIP *c, int rows,
                        int cols) {
  daw_arr_view_init(&v->time);
  /* the zoom that fits the clip: a power of two of the default */
  int64_t z = DAW_ARR_ZOOM_DEF;
  const int64_t len = c->length > 0 ? c->length : DAW_PPQN * 4;
  if (cols > 0) {
    while (z / 2 >= DAW_ARR_ZOOM_MIN && len / (z / 2) < cols) {
      z /= 2;
    }
    while (z * 2 <= DAW_ARR_ZOOM_MAX && len / z >= cols) {
      z *= 2;
    }
  }
  v->time.zoom = z;
  v->time.left = 0;
  int lo = 0, hi = 0;
  if (!daw_arr_pitches(c, &lo, &hi)) {
    lo = 60;
    hi = 71; /* C3's octave */
  }
  const int mid = (lo + hi + 1) / 2;
  v->top = mid + rows / 2;
  v->top = v->top > 127 ? 127 : v->top;
  v->top = v->top < rows - 1 ? (rows - 1 < 127 ? rows - 1 : 127) : v->top;
}

int daw_roll_row_pitch(const DAW_ROLL_VIEW *v, int row) { return v->top - row; }

int daw_roll_pitch_row(const DAW_ROLL_VIEW *v, int pitch) {
  return v->top - pitch;
}

void daw_roll_reveal(DAW_ROLL_VIEW *v, int pitch, int64_t tick, int rows,
                     int cols) {
  if (rows > 0) {
    const int m = rows > 4 ? 1 : 0;
    int r = daw_roll_pitch_row(v, pitch);
    if (r < m) {
      v->top = pitch + m;
    } else if (r > rows - 1 - m) {
      v->top = pitch + rows - 1 - m;
    }
    v->top = v->top > 127 ? 127 : v->top;
    v->top = v->top < rows - 1 && rows - 1 <= 127 ? rows - 1 : v->top;
  }
  daw_arr_reveal(&v->time, tick, cols, 2);
}

void daw_roll_name(int pitch, char *buf, size_t len) {
  static const char *const N[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                  "F#", "G",  "G#", "A",  "A#", "B"};
  snprintf(buf, len, "%s%d", N[pitch % 12], pitch / 12 - 2);
}

int daw_roll_black(int pitch) {
  static const int B[] = {0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0};
  return B[pitch % 12];
}

/* --- the selection ------------------------------------------------------- */

int daw_roll_sel_fit(DAW_ROLL_SEL *s, size_t n) {
  if (n > s->cap) {
    size_t cap = s->cap ? s->cap : 64;
    while (cap < n) {
      cap *= 2;
    }
    uint8_t *on = realloc(s->on, cap);
    if (!on) {
      return 0;
    }
    s->on = on;
    s->cap = cap;
  }
  if (n > s->n) {
    memset(s->on + s->n, 0, n - s->n);
  }
  s->n = n;
  return 1;
}

void daw_roll_sel_clear(DAW_ROLL_SEL *s) {
  if (s->n) {
    memset(s->on, 0, s->n);
  }
}

void daw_roll_sel_free(DAW_ROLL_SEL *s) {
  free(s->on);
  memset(s, 0, sizeof(*s));
}

size_t daw_roll_sel_count(const DAW_ROLL_SEL *s) {
  size_t k = 0;
  for (size_t i = 0; i < s->n; i++) {
    k += s->on[i] != 0;
  }
  return k;
}

/* --- hits ---------------------------------------------------------------- */

int daw_roll_note_at(const DAW_CLIP *c, int pitch, int64_t tick) {
  int best = -1;
  for (size_t i = 0; i < c->n_notes; i++) {
    const DAW_NOTE *n = &c->notes[i];
    if (n->pitch == pitch && n->start <= tick && tick < n->start + n->length &&
        (best < 0 || n->start > c->notes[best].start)) {
      best = (int)i;
    }
  }
  return best;
}

DAW_ROLL_HIT daw_roll_hit(const DAW_CLIP *c, const DAW_ROLL_VIEW *v, int row,
                          int col) {
  DAW_ROLL_HIT h = {DAW_ROLL_HIT_NONE, -1, daw_roll_row_pitch(v, row),
                    daw_arr_col_tick(&v->time, col)};
  if (row < 0 || col < 0 || h.pitch < 0 || h.pitch > 127) {
    return h;
  }
  h.kind = DAW_ROLL_HIT_EMPTY;
  for (size_t i = 0; i < c->n_notes; i++) {
    const DAW_NOTE *n = &c->notes[i];
    if (n->pitch != h.pitch) {
      continue;
    }
    const int first = daw_arr_tick_col(&v->time, n->start);
    const int last = daw_arr_tick_col(&v->time, n->start + n->length - 1);
    if (col < first || col > last ||
        (h.note >= 0 && n->start < c->notes[h.note].start)) {
      continue;
    }
    const int w = last - first + 1;
    h.note = (int)i;
    h.kind = w >= 3 && col == first  ? DAW_ROLL_HIT_NOTE_START
             : w >= 2 && col == last ? DAW_ROLL_HIT_NOTE_END
                                     : DAW_ROLL_HIT_NOTE;
  }
  return h;
}

/* --- edits --------------------------------------------------------------- */

static void touch(DAW_HISTORY *h, DAW_CLIP *c) {
  daw_edit_touch_array(h, &c->notes, &c->n_notes, &c->cap_notes,
                       sizeof(*c->notes));
  daw_edit_touch_array(h, &c->ex, &c->n_ex, &c->cap_ex, sizeof(*c->ex));
}

/* the notes flagged in gone[] out, the selection in step */
static void compact(DAW_CLIP *c, DAW_ROLL_SEL *sel, const uint8_t *gone) {
  size_t k = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    if (!gone[i]) {
      c->notes[k] = c->notes[i];
      if (i < sel->n) {
        sel->on[k] = sel->on[i];
      }
      k++;
    }
  }
  c->n_notes = k;
  sel->n = k < sel->n ? k : sel->n;
  daw_note_ex_prune(c); /* the gone ones' curves */
}

/* Ableton's rule for the notes selected: another of the same pitch
 * overlapping one is shortened (it starts before it) or taken out (it
 * starts inside it) */
static int resolve(DAW_CLIP *c, DAW_ROLL_SEL *sel) {
  if (!c->n_notes || !daw_roll_sel_fit(sel, c->n_notes)) {
    return c->n_notes == 0;
  }
  uint8_t *gone = calloc(c->n_notes, 1);
  if (!gone) {
    return 0;
  }
  int any = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    if (!sel->on[i]) {
      continue;
    }
    const DAW_NOTE *s = &c->notes[i];
    for (size_t j = 0; j < c->n_notes; j++) {
      DAW_NOTE *u = &c->notes[j];
      if (sel->on[j] || gone[j] || u->pitch != s->pitch ||
          u->start >= s->start + s->length ||
          s->start >= u->start + u->length) {
        continue;
      }
      if (u->start < s->start) {
        u->length = s->start - u->start;
      } else {
        gone[j] = 1;
        any = 1;
      }
    }
  }
  if (any) {
    compact(c, sel, gone);
  }
  free(gone);
  return 1;
}

int daw_roll_add(DAW_HISTORY *h, DAW_CLIP *c, DAW_ROLL_SEL *sel, int64_t start,
                 int64_t length, int pitch, float velocity, int select) {
  if (length < 1 || pitch < 0 || pitch > 127) {
    return -1;
  }
  touch(h, c);
  velocity = velocity < 0.0f ? 0.0f : (velocity > 1.0f ? 1.0f : velocity);
  if (!daw_clip_note(c, start, length, (uint8_t)pitch, velocity) ||
      !daw_roll_sel_fit(sel, c->n_notes)) {
    return -1;
  }
  /* the new one alone for the rule: what it lands on gives way */
  daw_roll_sel_clear(sel);
  sel->on[c->n_notes - 1] = 1;
  if (!resolve(c, sel)) {
    return -1;
  }
  int at = -1;
  for (size_t i = 0; i < c->n_notes; i++) {
    if (sel->on[i]) {
      at = (int)i;
    }
  }
  if (!select) {
    daw_roll_sel_clear(sel);
  }
  return at;
}

int daw_roll_remove(DAW_HISTORY *h, DAW_CLIP *c, DAW_ROLL_SEL *sel) {
  if (!daw_roll_sel_fit(sel, c->n_notes) || !daw_roll_sel_count(sel)) {
    return 0;
  }
  touch(h, c);
  compact(c, sel, sel->on);
  daw_roll_sel_clear(sel);
  return 1;
}

int daw_roll_move(DAW_HISTORY *h, DAW_CLIP *c, DAW_ROLL_SEL *sel, int64_t dt,
                  int dp) {
  if (!daw_roll_sel_fit(sel, c->n_notes) || !daw_roll_sel_count(sel)) {
    return 0;
  }
  int lo = 127, hi = 0;
  int64_t first = INT64_MAX;
  for (size_t i = 0; i < c->n_notes; i++) {
    if (sel->on[i]) {
      const DAW_NOTE *n = &c->notes[i];
      lo = n->pitch < lo ? n->pitch : lo;
      hi = n->pitch > hi ? n->pitch : hi;
      first = n->start < first ? n->start : first;
    }
  }
  dp = lo + dp < 0 ? -lo : (hi + dp > 127 ? 127 - hi : dp);
  /* not before the clip's start (a note already before it: no further) */
  const int64_t floor = first < 0 ? first : 0;
  dt = first + dt < floor ? floor - first : dt;
  if (!dt && !dp) {
    return 0;
  }
  touch(h, c);
  for (size_t i = 0; i < c->n_notes; i++) {
    if (sel->on[i]) {
      c->notes[i].start += dt;
      c->notes[i].pitch = (uint8_t)(c->notes[i].pitch + dp);
    }
  }
  return resolve(c, sel);
}

int daw_roll_move_key(DAW_HISTORY *h, DAW_CLIP *c, DAW_ROLL_SEL *sel,
                      int64_t dt, int steps, int root, int scale) {
  if (!steps) {
    return daw_roll_move(h, c, sel, dt, 0);
  }
  if (!daw_roll_sel_fit(sel, c->n_notes) || !daw_roll_sel_count(sel)) {
    return 0;
  }
  int64_t first = INT64_MAX;
  for (size_t i = 0; i < c->n_notes; i++) {
    if (sel->on[i]) {
      first = c->notes[i].start < first ? c->notes[i].start : first;
      if (daw_scale_step(root, scale, c->notes[i].pitch, steps) < 0) {
        steps = 0; /* one would leave 0..127: the block stays */
      }
    }
  }
  const int64_t floor = first < 0 ? first : 0;
  dt = first + dt < floor ? floor - first : dt;
  if (!dt && !steps) {
    return 0;
  }
  touch(h, c);
  for (size_t i = 0; i < c->n_notes; i++) {
    if (sel->on[i]) {
      DAW_NOTE *n = &c->notes[i];
      n->start += dt;
      if (steps) {
        n->pitch = (uint8_t)daw_scale_step(root, scale, n->pitch, steps);
      }
    }
  }
  return resolve(c, sel);
}

int daw_roll_fit_key(DAW_HISTORY *h, DAW_CLIP *c, DAW_ROLL_SEL *sel, int root,
                     int scale) {
  if (!daw_roll_sel_fit(sel, c->n_notes)) {
    return 0;
  }
  int moved = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    const int p = c->notes[i].pitch;
    if (sel->on[i] && !daw_scale_in(root, scale, p)) {
      if (!moved) {
        touch(h, c);
      }
      const int to = daw_scale_snap(root, scale, p, 0);
      c->notes[i].pitch = (uint8_t)(to >= 0 ? to : p);
      moved++;
    }
  }
  if (moved) {
    resolve(c, sel);
  }
  return moved;
}

int daw_roll_resize(DAW_HISTORY *h, DAW_CLIP *c, DAW_ROLL_SEL *sel, int64_t d,
                    int64_t min) {
  min = min < 1 ? 1 : min;
  if (!d || !daw_roll_sel_fit(sel, c->n_notes) || !daw_roll_sel_count(sel)) {
    return 0;
  }
  touch(h, c);
  int changed = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    DAW_NOTE *n = &c->notes[i];
    if (sel->on[i]) {
      int64_t l = n->length + d;
      l = l < min ? (n->length < min ? n->length : min) : l;
      changed |= l != n->length;
      n->length = l;
    }
  }
  return changed && resolve(c, sel);
}

int daw_roll_trim(DAW_HISTORY *h, DAW_CLIP *c, DAW_ROLL_SEL *sel, int64_t d,
                  int64_t min) {
  min = min < 1 ? 1 : min;
  if (!d || !daw_roll_sel_fit(sel, c->n_notes) || !daw_roll_sel_count(sel)) {
    return 0;
  }
  touch(h, c);
  int changed = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    DAW_NOTE *n = &c->notes[i];
    if (sel->on[i]) {
      int64_t dd = d;
      if (n->length - dd < min) {
        dd = n->length > min ? n->length - min : 0;
      }
      n->start += dd;
      n->length -= dd;
      changed |= dd != 0;
    }
  }
  return changed && resolve(c, sel);
}

int daw_roll_velocity(DAW_HISTORY *h, DAW_CLIP *c, const DAW_ROLL_SEL *sel,
                      float v, int relative) {
  int changed = 0;
  for (size_t i = 0; i < c->n_notes && i < sel->n; i++) {
    if (!sel->on[i]) {
      continue;
    }
    float now = relative ? c->notes[i].velocity + v : v;
    now = now < 1.0f / 127.0f ? 1.0f / 127.0f : (now > 1.0f ? 1.0f : now);
    if (now != c->notes[i].velocity) {
      if (!changed) {
        touch(h, c);
      }
      c->notes[i].velocity = now;
      changed = 1;
    }
  }
  return changed;
}

int daw_roll_duplicate(DAW_HISTORY *h, DAW_CLIP *c, DAW_ROLL_SEL *sel) {
  if (!daw_roll_sel_fit(sel, c->n_notes) || !daw_roll_sel_count(sel)) {
    return 0;
  }
  int64_t a = INT64_MAX, b = INT64_MIN;
  const size_t n = c->n_notes;
  for (size_t i = 0; i < n; i++) {
    if (sel->on[i]) {
      const DAW_NOTE *m = &c->notes[i];
      a = m->start < a ? m->start : a;
      b = m->start + m->length > b ? m->start + m->length : b;
    }
  }
  touch(h, c);
  for (size_t i = 0; i < n; i++) {
    if (sel->on[i]) {
      const DAW_NOTE m = c->notes[i];
      if (!daw_clip_note_copy(c, c, m, m.start + (b - a))) {
        return 0;
      }
    }
  }
  if (!daw_roll_sel_fit(sel, c->n_notes)) {
    return 0;
  }
  for (size_t i = 0; i < c->n_notes; i++) {
    sel->on[i] = i >= n;
  }
  return resolve(c, sel);
}

size_t daw_roll_band(const DAW_CLIP *c, DAW_ROLL_SEL *sel,
                     const DAW_ROLL_SEL *base, int64_t t0, int64_t t1, int p0,
                     int p1) {
  if (!daw_roll_sel_fit(sel, c->n_notes)) {
    return 0;
  }
  const int lo = p0 < p1 ? p0 : p1, hi = p0 < p1 ? p1 : p0;
  for (size_t i = 0; i < c->n_notes; i++) {
    const DAW_NOTE *n = &c->notes[i];
    sel->on[i] = (base && i < base->n && base->on[i]) ||
                 (n->pitch >= lo && n->pitch <= hi && n->start < t1 &&
                  n->start + n->length > t0);
  }
  return daw_roll_sel_count(sel);
}

DAW_CLIP *daw_roll_copy(const DAW_CLIP *c, const DAW_ROLL_SEL *sel) {
  int64_t first = INT64_MAX;
  for (size_t i = 0; i < c->n_notes && i < sel->n; i++) {
    if (sel->on[i]) {
      first = c->notes[i].start < first ? c->notes[i].start : first;
    }
  }
  DAW_CLIP *out = first < INT64_MAX ? calloc(1, sizeof *out) : NULL;
  if (!out) {
    return NULL;
  }
  for (size_t i = 0; i < c->n_notes && i < sel->n; i++) {
    if (sel->on[i] &&
        !daw_clip_note_copy(out, c, c->notes[i], c->notes[i].start - first)) {
      daw_clip_free(out);
      return NULL;
    }
  }
  return out;
}

int daw_roll_paste(DAW_HISTORY *h, DAW_CLIP *c, DAW_ROLL_SEL *sel,
                   const DAW_CLIP *board, int64_t at) {
  if (!board || !board->n_notes) {
    return 0;
  }
  touch(h, c);
  const size_t had = c->n_notes;
  for (size_t i = 0; i < board->n_notes; i++) {
    const DAW_NOTE m = board->notes[i];
    if (!daw_clip_note_copy(c, board, m, at + m.start)) {
      return 0;
    }
  }
  if (!daw_roll_sel_fit(sel, c->n_notes)) {
    return 0;
  }
  for (size_t i = 0; i < c->n_notes; i++) {
    sel->on[i] = i >= had;
  }
  return resolve(c, sel);
}

int daw_roll_quantize(DAW_HISTORY *h, DAW_CLIP *c, DAW_ROLL_SEL *sel,
                      int64_t step) {
  if (step < 1 || !daw_roll_sel_fit(sel, c->n_notes)) {
    return 0;
  }
  int changed = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    if (!sel->on[i]) {
      continue;
    }
    DAW_NOTE *n = &c->notes[i];
    /* the song's grid: from the song's start, not the clip's */
    const int64_t at = c->start + n->start;
    const int64_t lo = (at >= 0 ? at / step : (at - step + 1) / step) * step;
    const int64_t q = (at - lo) * 2 >= step ? lo + step : lo;
    if (q - c->start != n->start) {
      if (!changed) {
        touch(h, c);
      }
      n->start = q - c->start;
      changed = 1;
    }
  }
  return changed && resolve(c, sel);
}
