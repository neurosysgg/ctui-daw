#include "roll.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- the view ------------------------------------------------------------ */

void daw_roll_view_init(DAW_ROLL_VIEW *view, const DAW_CLIP *clip, int rows,
                        int cols) {
  daw_arr_view_init(&view->time);
  /* the zoom that fits the clip: a power of two of the default */
  int64_t zoom = DAW_ARR_ZOOM_DEF;
  const int64_t len = clip->length > 0 ? clip->length : DAW_PPQN * 4;

  if (cols > 0) {
    while (zoom / 2 >= DAW_ARR_ZOOM_MIN && len / (zoom / 2) < cols) {
      zoom /= 2;
    }

    while (zoom * 2 <= DAW_ARR_ZOOM_MAX && len / zoom >= cols) {
      zoom *= 2;
    }
  }

  view->time.zoom = zoom;
  view->time.left = 0;
  int lo = 0;
  int hi = 0;

  if (!daw_arr_pitches(clip, &lo, &hi)) {
    lo = 60;
    hi = 71; /* C3's octave */
  }

  const int mid = (lo + hi + 1) / 2;
  view->top = mid + rows / 2;
  view->top = view->top > 127 ? 127 : view->top;
  view->top =
      view->top < rows - 1 ? (rows - 1 < 127 ? rows - 1 : 127) : view->top;
}

int daw_roll_row_pitch(const DAW_ROLL_VIEW *view, int row) {
  return view->top - row;
}

int daw_roll_pitch_row(const DAW_ROLL_VIEW *view, int pitch) {
  return view->top - pitch;
}

void daw_roll_reveal(DAW_ROLL_VIEW *view, int pitch, int64_t tick, int rows,
                     int cols) {
  if (rows > 0) {
    const int count = rows > 4 ? 1 : 0;
    int row = daw_roll_pitch_row(view, pitch);

    if (row < count) {
      view->top = pitch + count;
    }

    else if (row > rows - 1 - count) {
      view->top = pitch + rows - 1 - count;
    }

    view->top = view->top > 127 ? 127 : view->top;
    view->top = view->top < rows - 1 && rows - 1 <= 127 ? rows - 1 : view->top;
  }

  daw_arr_reveal(&view->time, tick, cols, 2);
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

int daw_roll_sel_fit(DAW_ROLL_SEL *sel, size_t count) {
  if (count > sel->cap) {
    size_t cap = sel->cap ? sel->cap : 64;
    while (cap < count) {
      cap *= 2;
    }

    uint8_t *on = realloc(sel->on, cap);
    if (!on) {
      return 0;
    }

    sel->on = on;
    sel->cap = cap;
  }

  if (count > sel->n) {
    memset(sel->on + sel->n, 0, count - sel->n);
  }

  sel->n = count;
  return 1;
}

void daw_roll_sel_clear(DAW_ROLL_SEL *sel) {
  if (sel->n) {
    memset(sel->on, 0, sel->n);
  }
}

void daw_roll_sel_free(DAW_ROLL_SEL *sel) {
  free(sel->on);
  memset(sel, 0, sizeof(*sel));
}

size_t daw_roll_sel_count(const DAW_ROLL_SEL *sel) {
  size_t idx = 0;
  for (size_t i = 0; i < sel->n; i++) {
    idx += sel->on[i] != 0;
  }

  return idx;
}

/* --- hits ---------------------------------------------------------------- */

int daw_roll_note_at(const DAW_CLIP *clip, int pitch, int64_t tick) {
  int best = -1;
  for (size_t i = 0; i < clip->n_notes; i++) {
    const DAW_NOTE *note = &clip->notes[i];
    if (note->pitch == pitch && note->start <= tick &&
        tick < note->start + note->length &&
        (best < 0 || note->start > clip->notes[best].start)) {
      best = (int)i;
    }
  }

  return best;
}

DAW_ROLL_HIT daw_roll_hit(const DAW_CLIP *clip, const DAW_ROLL_VIEW *view,
                          int row, int col) {
  DAW_ROLL_HIT hit = {DAW_ROLL_HIT_NONE, -1, daw_roll_row_pitch(view, row),
                      daw_arr_col_tick(&view->time, col)};
  if (row < 0 || col < 0 || hit.pitch < 0 || hit.pitch > 127) {
    return hit;
  }

  hit.kind = DAW_ROLL_HIT_EMPTY;
  for (size_t i = 0; i < clip->n_notes; i++) {
    const DAW_NOTE *note = &clip->notes[i];
    if (note->pitch != hit.pitch) {
      continue;
    }

    const int first = daw_arr_tick_col(&view->time, note->start);
    const int last =
        daw_arr_tick_col(&view->time, note->start + note->length - 1);

    if (col < first || col > last ||
        (hit.note >= 0 && note->start < clip->notes[hit.note].start)) {
      continue;
    }

    const int w = last - first + 1;
    hit.note = (int)i;
    hit.kind = w >= 3 && col == first  ? DAW_ROLL_HIT_NOTE_START
               : w >= 2 && col == last ? DAW_ROLL_HIT_NOTE_END
                                       : DAW_ROLL_HIT_NOTE;
  }

  return hit;
}

/* --- edits --------------------------------------------------------------- */

static void touch(DAW_HISTORY *history, DAW_CLIP *clip) {
  daw_edit_touch_array(history, &clip->notes, &clip->n_notes, &clip->cap_notes,
                       sizeof(*clip->notes));
  daw_edit_touch_array(history, &clip->ex, &clip->n_ex, &clip->cap_ex,
                       sizeof(*clip->ex));
}

/* the notes flagged in gone[] out, the selection in step */
static void compact(DAW_CLIP *clip, DAW_ROLL_SEL *sel, const uint8_t *gone) {
  size_t idx = 0;
  for (size_t i = 0; i < clip->n_notes; i++) {
    if (!gone[i]) {
      clip->notes[idx] = clip->notes[i];
      if (i < sel->n) {
        sel->on[idx] = sel->on[i];
      }

      idx++;
    }
  }

  clip->n_notes = idx;
  sel->n = idx < sel->n ? idx : sel->n;
  daw_note_ex_prune(clip); /* the gone ones' curves */
}

/* Ableton's rule for the notes selected: another of the same pitch
 * overlapping one is shortened (it starts before it) or taken out (it
 * starts inside it) */
static int resolve(DAW_CLIP *clip, DAW_ROLL_SEL *sel) {
  if (!clip->n_notes || !daw_roll_sel_fit(sel, clip->n_notes)) {
    return clip->n_notes == 0;
  }

  uint8_t *gone = calloc(clip->n_notes, 1);
  if (!gone) {
    return 0;
  }

  int any = 0;
  for (size_t i = 0; i < clip->n_notes; i++) {
    if (!sel->on[i]) {
      continue;
    }

    const DAW_NOTE *note = &clip->notes[i];
    for (size_t j = 0; j < clip->n_notes; j++) {
      DAW_NOTE *this_note = &clip->notes[j];
      if (sel->on[j] || gone[j] || this_note->pitch != note->pitch ||
          this_note->start >= note->start + note->length ||
          note->start >= this_note->start + this_note->length) {
        continue;
      }

      if (this_note->start < note->start) {
        this_note->length = note->start - this_note->start;
      }

      else {
        gone[j] = 1;
        any = 1;
      }
    }
  }

  if (any) {
    compact(clip, sel, gone);
  }

  free(gone);
  return 1;
}

int daw_roll_add(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                 int64_t start, int64_t length, int pitch, float velocity,
                 int select) {
  if (length < 1 || pitch < 0 || pitch > 127) {
    return -1;
  }

  touch(history, clip);
  velocity = velocity < 0.0f ? 0.0f : (velocity > 1.0f ? 1.0f : velocity);

  if (!daw_clip_note(clip, start, length, (uint8_t)pitch, velocity) ||
      !daw_roll_sel_fit(sel, clip->n_notes)) {
    return -1;
  }

  /* the new one alone for the rule: what it lands on gives way */
  daw_roll_sel_clear(sel);
  sel->on[clip->n_notes - 1] = 1;

  if (!resolve(clip, sel)) {
    return -1;
  }

  int at = -1;
  for (size_t i = 0; i < clip->n_notes; i++) {
    if (sel->on[i]) {
      at = (int)i;
    }
  }

  if (!select) {
    daw_roll_sel_clear(sel);
  }

  return at;
}

int daw_roll_remove(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel) {
  if (!daw_roll_sel_fit(sel, clip->n_notes) || !daw_roll_sel_count(sel)) {
    return 0;
  }

  touch(history, clip);
  compact(clip, sel, sel->on);
  daw_roll_sel_clear(sel);

  return 1;
}

int daw_roll_move(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                  int64_t dt, int pitch_delta) {
  if (!daw_roll_sel_fit(sel, clip->n_notes) || !daw_roll_sel_count(sel)) {
    return 0;
  }

  int lo = 127;
  int hi = 0;
  int64_t first = INT64_MAX;

  for (size_t i = 0; i < clip->n_notes; i++) {
    if (sel->on[i]) {
      const DAW_NOTE *note = &clip->notes[i];
      lo = note->pitch < lo ? note->pitch : lo;
      hi = note->pitch > hi ? note->pitch : hi;
      first = note->start < first ? note->start : first;
    }
  }

  pitch_delta = lo + pitch_delta < 0
                    ? -lo
                    : (hi + pitch_delta > 127 ? 127 - hi : pitch_delta);
  /* not before the clip's start (a note already before it: no further) */
  const int64_t floor = first < 0 ? first : 0;

  dt = first + dt < floor ? floor - first : dt;
  if (!dt && !pitch_delta) {
    return 0;
  }

  touch(history, clip);
  for (size_t i = 0; i < clip->n_notes; i++) {
    if (sel->on[i]) {
      clip->notes[i].start += dt;
      clip->notes[i].pitch = (uint8_t)(clip->notes[i].pitch + pitch_delta);
    }
  }

  return resolve(clip, sel);
}

int daw_roll_move_key(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                      int64_t dt, int steps, int root, int scale) {
  if (!steps) {
    return daw_roll_move(history, clip, sel, dt, 0);
  }

  if (!daw_roll_sel_fit(sel, clip->n_notes) || !daw_roll_sel_count(sel)) {
    return 0;
  }

  int64_t first = INT64_MAX;
  for (size_t i = 0; i < clip->n_notes; i++) {
    if (sel->on[i]) {
      first = clip->notes[i].start < first ? clip->notes[i].start : first;
      if (daw_scale_step(root, scale, clip->notes[i].pitch, steps) < 0) {
        steps = 0; /* one would leave 0..127: the block stays */
      }
    }
  }

  const int64_t floor = first < 0 ? first : 0;
  dt = first + dt < floor ? floor - first : dt;

  if (!dt && !steps) {
    return 0;
  }

  touch(history, clip);
  for (size_t i = 0; i < clip->n_notes; i++) {
    if (sel->on[i]) {
      DAW_NOTE *note = &clip->notes[i];
      note->start += dt;

      if (steps) {
        note->pitch = (uint8_t)daw_scale_step(root, scale, note->pitch, steps);
      }
    }
  }

  return resolve(clip, sel);
}

int daw_roll_fit_key(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                     int root, int scale) {
  if (!daw_roll_sel_fit(sel, clip->n_notes)) {
    return 0;
  }

  int moved = 0;
  for (size_t i = 0; i < clip->n_notes; i++) {
    const int pitch = clip->notes[i].pitch;
    if (sel->on[i] && !daw_scale_in(root, scale, pitch)) {
      if (!moved) {
        touch(history, clip);
      }

      const int to = daw_scale_snap(root, scale, pitch, 0);
      clip->notes[i].pitch = (uint8_t)(to >= 0 ? to : pitch);
      moved++;
    }
  }

  if (moved) {
    resolve(clip, sel);
  }

  return moved;
}

int daw_roll_resize(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                    int64_t delta, int64_t min) {
  min = min < 1 ? 1 : min;
  if (!delta || !daw_roll_sel_fit(sel, clip->n_notes) ||
      !daw_roll_sel_count(sel)) {
    return 0;
  }

  touch(history, clip);
  int changed = 0;

  for (size_t i = 0; i < clip->n_notes; i++) {
    DAW_NOTE *note = &clip->notes[i];
    if (sel->on[i]) {
      int64_t latency = note->length + delta;
      latency =
          latency < min ? (note->length < min ? note->length : min) : latency;
      changed |= latency != note->length;
      note->length = latency;
    }
  }

  return changed && resolve(clip, sel);
}

int daw_roll_trim(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                  int64_t delta, int64_t min) {
  min = min < 1 ? 1 : min;
  if (!delta || !daw_roll_sel_fit(sel, clip->n_notes) ||
      !daw_roll_sel_count(sel)) {
    return 0;
  }

  touch(history, clip);
  int changed = 0;

  for (size_t i = 0; i < clip->n_notes; i++) {
    DAW_NOTE *note = &clip->notes[i];
    if (sel->on[i]) {
      int64_t dd = delta;
      if (note->length - dd < min) {
        dd = note->length > min ? note->length - min : 0;
      }

      note->start += dd;
      note->length -= dd;
      changed |= dd != 0;
    }
  }

  return changed && resolve(clip, sel);
}

int daw_roll_velocity(DAW_HISTORY *history, DAW_CLIP *clip,
                      const DAW_ROLL_SEL *sel, float value, int relative) {
  int changed = 0;
  for (size_t i = 0; i < clip->n_notes && i < sel->n; i++) {
    if (!sel->on[i]) {
      continue;
    }

    float now = relative ? clip->notes[i].velocity + value : value;
    now = now < 1.0f / 127.0f ? 1.0f / 127.0f : (now > 1.0f ? 1.0f : now);

    if (now != clip->notes[i].velocity) {
      if (!changed) {
        touch(history, clip);
      }

      clip->notes[i].velocity = now;
      changed = 1;
    }
  }

  return changed;
}

int daw_roll_duplicate(DAW_HISTORY *history, DAW_CLIP *clip,
                       DAW_ROLL_SEL *sel) {
  if (!daw_roll_sel_fit(sel, clip->n_notes) || !daw_roll_sel_count(sel)) {
    return 0;
  }

  int64_t a = INT64_MAX;
  int64_t b = INT64_MIN;
  const size_t n_notes = clip->n_notes;

  for (size_t i = 0; i < n_notes; i++) {
    if (sel->on[i]) {
      const DAW_NOTE *note = &clip->notes[i];
      a = note->start < a ? note->start : a;
      b = note->start + note->length > b ? note->start + note->length : b;
    }
  }

  touch(history, clip);
  for (size_t i = 0; i < n_notes; i++) {
    if (sel->on[i]) {
      const DAW_NOTE note = clip->notes[i];
      if (!daw_clip_note_copy(clip, clip, note, note.start + (b - a))) {
        return 0;
      }
    }
  }

  if (!daw_roll_sel_fit(sel, clip->n_notes)) {
    return 0;
  }

  for (size_t i = 0; i < clip->n_notes; i++) {
    sel->on[i] = i >= n_notes;
  }

  return resolve(clip, sel);
}

size_t daw_roll_band(const DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                     const DAW_ROLL_SEL *base, int64_t t0, int64_t t1, int p0,
                     int p1) {
  if (!daw_roll_sel_fit(sel, clip->n_notes)) {
    return 0;
  }

  const int lo = p0 < p1 ? p0 : p1;
  const int hi = p0 < p1 ? p1 : p0;

  for (size_t i = 0; i < clip->n_notes; i++) {
    const DAW_NOTE *note = &clip->notes[i];
    sel->on[i] = (base && i < base->n && base->on[i]) ||
                 (note->pitch >= lo && note->pitch <= hi && note->start < t1 &&
                  note->start + note->length > t0);
  }

  return daw_roll_sel_count(sel);
}

DAW_CLIP *daw_roll_copy(const DAW_CLIP *clip, const DAW_ROLL_SEL *sel) {
  int64_t first = INT64_MAX;
  for (size_t i = 0; i < clip->n_notes && i < sel->n; i++) {
    if (sel->on[i]) {
      first = clip->notes[i].start < first ? clip->notes[i].start : first;
    }
  }

  DAW_CLIP *out = first < INT64_MAX ? calloc(1, sizeof *out) : NULL;
  if (!out) {
    return NULL;
  }

  for (size_t i = 0; i < clip->n_notes && i < sel->n; i++) {
    if (sel->on[i] && !daw_clip_note_copy(out, clip, clip->notes[i],
                                          clip->notes[i].start - first)) {
      daw_clip_free(out);
      return NULL;
    }
  }

  return out;
}

int daw_roll_paste(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                   const DAW_CLIP *board, int64_t at) {
  if (!board || !board->n_notes) {
    return 0;
  }

  touch(history, clip);
  const size_t had = clip->n_notes;

  for (size_t i = 0; i < board->n_notes; i++) {
    const DAW_NOTE note = board->notes[i];
    if (!daw_clip_note_copy(clip, board, note, at + note.start)) {
      return 0;
    }
  }

  if (!daw_roll_sel_fit(sel, clip->n_notes)) {
    return 0;
  }

  for (size_t i = 0; i < clip->n_notes; i++) {
    sel->on[i] = i >= had;
  }

  return resolve(clip, sel);
}

int daw_roll_quantize(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                      int64_t step) {
  if (step < 1 || !daw_roll_sel_fit(sel, clip->n_notes)) {
    return 0;
  }

  int changed = 0;
  for (size_t i = 0; i < clip->n_notes; i++) {
    if (!sel->on[i]) {
      continue;
    }

    DAW_NOTE *note = &clip->notes[i];
    /* the song's grid: from the song's start, not the clip's */
    const int64_t at = clip->start + note->start;
    const int64_t lo = (at >= 0 ? at / step : (at - step + 1) / step) * step;
    const int64_t q = (at - lo) * 2 >= step ? lo + step : lo;

    if (q - clip->start != note->start) {
      if (!changed) {
        touch(history, clip);
      }

      note->start = q - clip->start;
      changed = 1;
    }
  }

  return changed && resolve(clip, sel);
}
