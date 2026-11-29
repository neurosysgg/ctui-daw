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
  size_t c = *cap ? *cap : 8;
  while (c < need) {
    c *= 2;
  }
  void *p = realloc(*(void **)arr, c * elem);
  if (!p) {
    return 0;
  }
  *(void **)arr = p;
  *cap = c;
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

float daw_expr_clamp(uint8_t dim, float v) {
  const float lo = dim == DAW_EXPR_PITCH ? -DAW_EXPR_PITCH_MAX : 0.0f;
  const float hi = dim == DAW_EXPR_PITCH ? DAW_EXPR_PITCH_MAX : 1.0f;
  return v > lo ? (v < hi ? v : hi) : lo; /* NaN: lo */
}

/* a's place against (key, dim): < 0 before, 0 it, > 0 after */
static int lane_cmp(const DAW_NOTE_EXPR *a, uint32_t key, uint8_t dim) {
  if (a->note != key) {
    return a->note < key ? -1 : 1;
  }
  return (int)a->dim - (int)dim;
}

uint32_t daw_note_ex_key(DAW_CLIP *c, size_t i) {
  if (c->notes[i].ex) {
    return c->notes[i].ex;
  }
  uint32_t most = 0;
  for (size_t k = 0; k < c->n_notes; k++) {
    most = c->notes[k].ex > most ? c->notes[k].ex : most;
  }
  for (size_t k = 0; k < c->n_ex; k++) {
    most = c->ex[k].note > most ? c->ex[k].note : most;
  }
  return c->notes[i].ex = most + 1;
}

size_t daw_note_ex_lane(const DAW_CLIP *c, uint32_t key, uint8_t dim,
                        size_t *first) {
  size_t lo = 0, hi = c->n_ex;
  while (lo < hi) {
    const size_t mid = (lo + hi) / 2;
    if (lane_cmp(&c->ex[mid], key, dim) < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  *first = lo;
  size_t n = 0;
  while (key && lo + n < c->n_ex && !lane_cmp(&c->ex[lo + n], key, dim)) {
    n++;
  }
  return n;
}

int daw_note_ex_add(DAW_CLIP *c, uint32_t key, uint8_t dim, int64_t tick,
                    float value) {
  if (!key || dim >= DAW_EXPRS) {
    return -1;
  }
  value = daw_expr_clamp(dim, value);
  size_t first;
  const size_t n = daw_note_ex_lane(c, key, dim, &first);
  size_t j = 0;
  while (j < n && c->ex[first + j].tick <= tick) {
    j++;
  }
  if (j >= 2 && c->ex[first + j - 1].tick == tick &&
      c->ex[first + j - 2].tick == tick) {
    c->ex[first + j - 1].value = value; /* a jump's second, replaced */
    return (int)(first + j - 1);
  }
  if (!grow(&c->ex, &c->cap_ex, c->n_ex + 1, sizeof *c->ex)) {
    return -1;
  }
  const size_t at = first + j;
  memmove(c->ex + at + 1, c->ex + at, (c->n_ex - at) * sizeof *c->ex);
  c->ex[at] = (DAW_NOTE_EXPR){key, dim, DAW_AUTO_CURVE, value, 0.0f, tick};
  c->n_ex++;
  return (int)at;
}

void daw_note_ex_remove(DAW_CLIP *c, size_t i) {
  if (i < c->n_ex) {
    memmove(c->ex + i, c->ex + i + 1, (c->n_ex - i - 1) * sizeof *c->ex);
    c->n_ex--;
  }
}

double daw_note_ex_at(const DAW_NOTE_EXPR *p, size_t n, int64_t tick) {
  if (!n) {
    return 0.0;
  }
  if (tick < p[0].tick) {
    return p[0].value;
  }
  size_t lo = 0, hi = n; /* the last at or before tick */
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

double daw_note_ex_value(const DAW_CLIP *c, const DAW_NOTE *note, uint8_t dim,
                         int64_t tick) {
  size_t first;
  const size_t n = daw_note_ex_lane(c, note->ex, dim, &first);
  return n ? daw_note_ex_at(c->ex + first, n, tick) : 0.0;
}

int daw_note_ex_has(const DAW_CLIP *c, const DAW_NOTE *note) {
  for (uint8_t d = 0; note->ex && d < DAW_EXPRS; d++) {
    size_t first;
    if (daw_note_ex_lane(c, note->ex, d, &first)) {
      return 1;
    }
  }
  return 0;
}

int daw_clip_note_copy(DAW_CLIP *to, const DAW_CLIP *from, DAW_NOTE n,
                       int64_t start) {
  if (!daw_clip_note(to, start, n.length, n.pitch, n.velocity)) {
    return 0;
  }
  if (!daw_note_ex_has(from, &n)) {
    return 1;
  }
  const uint32_t key = daw_note_ex_key(to, to->n_notes - 1);
  /* from may be to: its points read by index, each copy put in after
   * them (the new key the highest) */
  size_t first;
  daw_note_ex_lane(from, n.ex, 0, &first);
  for (size_t i = first; i < from->n_ex && from->ex[i].note == n.ex; i++) {
    const DAW_NOTE_EXPR p = from->ex[i];
    const int at = daw_note_ex_add(to, key, p.dim, p.tick, p.value);
    if (at < 0) {
      return 0;
    }
    to->ex[at].shape = p.shape;
    to->ex[at].curve = p.curve;
  }
  return 1;
}

static int by_key(const void *a, const void *b) {
  const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
  return x < y ? -1 : (x > y);
}

size_t daw_note_ex_prune(DAW_CLIP *c) {
  if (!c->n_ex) {
    return 0;
  }
  uint32_t *keys = malloc((c->n_notes ? c->n_notes : 1) * sizeof *keys);
  if (!keys) {
    return 0; /* kept: they do no harm */
  }
  size_t nk = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    if (c->notes[i].ex) {
      keys[nk++] = c->notes[i].ex;
    }
  }
  qsort(keys, nk, sizeof *keys, by_key);
  size_t k = 0;
  for (size_t i = 0; i < c->n_ex; i++) {
    if (bsearch(&c->ex[i].note, keys, nk, sizeof *keys, by_key)) {
      c->ex[k++] = c->ex[i];
    }
  }
  free(keys);
  const size_t gone = c->n_ex - k;
  c->n_ex = k;
  return gone;
}
