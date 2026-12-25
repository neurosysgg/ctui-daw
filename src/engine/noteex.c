/* A MIDI clip's notes' expressions (model.h's DAW_NOTE_EXPR, the MIDI
 * update's m7 e1): one array by note key, dimension and tick, the key a
 * note's DAW_NOTE.ex, so an edit's undo is the arrays'
 * (daw_edit_touch_array) and a note's curves go wherever its key does. */

#include "automation.h"
#include "model.h"

#include <stdlib.h>
#include <string.h>

static int grow(void *arr, size_t *cap, size_t need, size_t elem) {
  if (need <= *cap) {
    return 1;
  }

  size_t new_cap = *cap ? *cap : 8;
  while (new_cap < need) {
    new_cap *= 2;
  }

  void *ptr = realloc(*(void **)arr, new_cap * elem);
  if (!ptr) {
    return 0;
  }

  *(void **)arr = ptr;
  *cap = new_cap;
  return 1;
}

static const char *const IDS[DAW_EXPRS] = {"pitch", "pressure", "timbre"};

const char *daw_expr_id(uint8_t dim) {
  return dim < DAW_EXPRS ? IDS[dim] : NULL;
}

int daw_expr_of(const char *id) {
  for (int d = 0; id && d < DAW_EXPRS; d++) {
    if (!strcmp(id, IDS[d])) {
      return d;
    }
  }

  return -1;
}

float daw_expr_clamp(uint8_t dim, float value) {
  const float lo = dim == DAW_EXPR_PITCH ? -DAW_EXPR_PITCH_MAX : 0.0f;
  const float hi = dim == DAW_EXPR_PITCH ? DAW_EXPR_PITCH_MAX : 1.0f;
  return value > lo ? (value < hi ? value : hi) : lo; /* NaN: lo */
}

/* a's place against (key, dim): < 0 before, 0 it, > 0 after */
static int lane_cmp(const DAW_NOTE_EXPR *expr, uint32_t key, uint8_t dim) {
  if (expr->note != key) {
    return expr->note < key ? -1 : 1;
  }

  return (int)expr->dim - (int)dim;
}

uint32_t daw_note_ex_key(DAW_CLIP *clip, size_t i) {
  if (clip->notes[i].ex) {
    return clip->notes[i].ex;
  }

  uint32_t most = 0;
  for (size_t k = 0; k < clip->n_notes; k++) {
    most = clip->notes[k].ex > most ? clip->notes[k].ex : most;
  }

  for (size_t k = 0; k < clip->n_ex; k++) {
    most = clip->ex[k].note > most ? clip->ex[k].note : most;
  }

  return clip->notes[i].ex = most + 1;
}

size_t daw_note_ex_lane(const DAW_CLIP *clip, uint32_t key, uint8_t dim,
                        size_t *first) {
  size_t lo = 0;
  size_t hi = clip->n_ex;

  while (lo < hi) {
    const size_t mid = (lo + hi) / 2;
    if (lane_cmp(&clip->ex[mid], key, dim) < 0) {
      lo = mid + 1;
    }

    else {
      hi = mid;
    }
  }

  *first = lo;
  size_t count = 0;

  while (key && lo + count < clip->n_ex &&
         !lane_cmp(&clip->ex[lo + count], key, dim)) {
    count++;
  }

  return count;
}

int daw_note_ex_add(DAW_CLIP *clip, uint32_t key, uint8_t dim, int64_t tick,
                    float value) {
  if (!key || dim >= DAW_EXPRS) {
    return -1;
  }

  value = daw_expr_clamp(dim, value);
  size_t first;
  const size_t count = daw_note_ex_lane(clip, key, dim, &first);
  size_t j = 0;

  while (j < count && clip->ex[first + j].tick <= tick) {
    j++;
  }

  if (j >= 2 && clip->ex[first + j - 1].tick == tick &&
      clip->ex[first + j - 2].tick == tick) {
    clip->ex[first + j - 1].value = value; /* a jump's second, replaced */
    return (int)(first + j - 1);
  }

  if (!grow(&clip->ex, &clip->cap_ex, clip->n_ex + 1, sizeof *clip->ex)) {
    return -1;
  }

  const size_t at = first + j;
  memmove(clip->ex + at + 1, clip->ex + at,
          (clip->n_ex - at) * sizeof *clip->ex);
  clip->ex[at] = (DAW_NOTE_EXPR){key, dim, DAW_AUTO_CURVE, value, 0.0f, tick};
  clip->n_ex++;

  return (int)at;
}

double daw_note_ex_at(const DAW_NOTE_EXPR *expr, size_t count, int64_t tick) {
  if (!count) {
    return 0.0;
  }

  if (tick < expr[0].tick) {
    return expr[0].value;
  }

  /* the last at or before tick */
  size_t lo = 0;
  size_t hi = count;

  while (hi - lo > 1) {
    const size_t mid = (lo + hi) / 2;
    if (expr[mid].tick <= tick) {
      lo = mid;
    }

    else {
      hi = mid;
    }
  }

  if (lo + 1 >= count) {
    return expr[lo].value;
  }

  const double len = (double)(expr[lo + 1].tick - expr[lo].tick);
  const double s = daw_env_seg((double)(tick - expr[lo].tick) / len,
                               expr[lo].curve, expr[lo].shape);
  return expr[lo].value + (expr[lo + 1].value - expr[lo].value) * s;
}

double daw_note_ex_value(const DAW_CLIP *clip, const DAW_NOTE *note,
                         uint8_t dim, int64_t tick) {
  size_t first;
  const size_t len = daw_note_ex_lane(clip, note->ex, dim, &first);
  return len ? daw_note_ex_at(clip->ex + first, len, tick) : 0.0;
}

int daw_note_ex_has(const DAW_CLIP *clip, const DAW_NOTE *note) {
  for (uint8_t d = 0; note->ex && d < DAW_EXPRS; d++) {
    size_t first;
    if (daw_note_ex_lane(clip, note->ex, d, &first)) {
      return 1;
    }
  }

  return 0;
}

int daw_clip_note_copy(DAW_CLIP *to, const DAW_CLIP *from, DAW_NOTE note,
                       int64_t start) {
  if (!daw_clip_note(to, start, note.length, note.pitch, note.velocity)) {
    return 0;
  }

  if (!daw_note_ex_has(from, &note)) {
    return 1;
  }

  const uint32_t key = daw_note_ex_key(to, to->n_notes - 1);
  /* from may be to: its points read by index, each copy put in after
   * them (the new key the highest) */
  size_t first;
  daw_note_ex_lane(from, note.ex, 0, &first);

  for (size_t i = first; i < from->n_ex && from->ex[i].note == note.ex; i++) {
    const DAW_NOTE_EXPR expr = from->ex[i];
    const int at = daw_note_ex_add(to, key, expr.dim, expr.tick, expr.value);

    if (at < 0) {
      return 0;
    }

    to->ex[at].shape = expr.shape;
    to->ex[at].curve = expr.curve;
  }

  return 1;
}

static int by_key(const void *a, const void *b) {
  const uint32_t x = *(const uint32_t *)a;
  const uint32_t y = *(const uint32_t *)b;
  return x < y ? -1 : (x > y);
}

size_t daw_note_ex_prune(DAW_CLIP *clip) {
  if (!clip->n_ex) {
    return 0;
  }

  uint32_t *keys = malloc((clip->n_notes ? clip->n_notes : 1) * sizeof *keys);
  if (!keys) {
    return 0; /* kept: they do no harm */
  }

  size_t key_count = 0;
  for (size_t i = 0; i < clip->n_notes; i++) {
    if (clip->notes[i].ex) {
      keys[key_count++] = clip->notes[i].ex;
    }
  }

  qsort(keys, key_count, sizeof *keys, by_key);
  size_t count = 0;

  for (size_t i = 0; i < clip->n_ex; i++) {
    if (bsearch(&clip->ex[i].note, keys, key_count, sizeof *keys, by_key)) {
      clip->ex[count++] = clip->ex[i];
    }
  }

  free(keys);
  const size_t gone = clip->n_ex - count;

  clip->n_ex = count;
  return gone;
}
