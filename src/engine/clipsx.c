/* A MIDI clip's SysEx messages (model.h's DAW_CLIP_SYSEX, the MIDI
 * update's m5c): kept by tick, their bytes in the clip's sx_data in the
 * same order, so an edit's undo is the two arrays' (daw_edit_touch_array)
 * and nothing points outside the clip. */

#include "midi.h"
#include "model.h"

#include <stdlib.h>
#include <string.h>

static int grow(void *arr, size_t *cap, size_t need, size_t elem) {
  if (need <= *cap) {
    return 1;
  }
  size_t c = *cap ? *cap : 4;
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

/* where a message at tick goes: after every one at or before it */
static size_t slot(const DAW_CLIP *c, int64_t tick) {
  size_t lo = 0, hi = c->n_sysex;
  while (lo < hi) {
    const size_t mid = (lo + hi) / 2;
    if (c->sysex[mid].tick <= tick) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

int daw_clip_sysex_add(DAW_CLIP *c, int64_t tick, const uint8_t *b,
                       uint32_t len) {
  if (!b || !daw_midi_sysex_ok(b, len) ||
      !grow(&c->sysex, &c->cap_sysex, c->n_sysex + 1, sizeof *c->sysex) ||
      !grow(&c->sx_data, &c->cap_sx_data, c->n_sx_data + len, 1)) {
    return -1;
  }
  const size_t i = slot(c, tick);
  const uint32_t at = i < c->n_sysex ? c->sysex[i].at : (uint32_t)c->n_sx_data;
  memmove(c->sx_data + at + len, c->sx_data + at, c->n_sx_data - at);
  memcpy(c->sx_data + at, b, len);
  c->n_sx_data += len;
  memmove(c->sysex + i + 1, c->sysex + i, (c->n_sysex - i) * sizeof *c->sysex);
  c->sysex[i] = (DAW_CLIP_SYSEX){tick, at, len};
  c->n_sysex++;
  for (size_t k = i + 1; k < c->n_sysex; k++) {
    c->sysex[k].at += len;
  }
  return (int)i;
}

void daw_clip_sysex_remove(DAW_CLIP *c, size_t i) {
  if (i >= c->n_sysex) {
    return;
  }
  const DAW_CLIP_SYSEX m = c->sysex[i];
  memmove(c->sx_data + m.at, c->sx_data + m.at + m.len,
          c->n_sx_data - m.at - m.len);
  c->n_sx_data -= m.len;
  memmove(c->sysex + i, c->sysex + i + 1,
          (c->n_sysex - i - 1) * sizeof *c->sysex);
  c->n_sysex--;
  for (size_t k = i; k < c->n_sysex; k++) {
    c->sysex[k].at -= m.len;
  }
}

static void reverse(uint8_t *b, size_t n) {
  for (size_t a = 0; n > 1 && a < n / 2; a++) {
    const uint8_t t = b[a];
    b[a] = b[n - 1 - a];
    b[n - 1 - a] = t;
  }
}

/* message i's place in the order moved from i to j, its bytes with it */
static void reorder(DAW_CLIP *c, size_t i, size_t j) {
  if (i == j) {
    return;
  }
  const DAW_CLIP_SYSEX m = c->sysex[i];
  /* the bytes from the first of the two to the last's end, rotated left
   * so m's come where it goes: its own length to the end, the rest's to
   * the front */
  const size_t lo = i < j ? m.at : c->sysex[j].at;
  const size_t hi = i < j ? c->sysex[j].at + c->sysex[j].len : m.at + m.len;
  uint8_t *b = c->sx_data + lo;
  const size_t n = hi - lo, k = i < j ? m.len : n - m.len;
  reverse(b, k);
  reverse(b + k, n - k);
  reverse(b, n);
  if (i < j) {
    memmove(c->sysex + i, c->sysex + i + 1, (j - i) * sizeof *c->sysex);
  } else {
    memmove(c->sysex + j + 1, c->sysex + j, (i - j) * sizeof *c->sysex);
  }
  c->sysex[j] = m;
  uint32_t at = (uint32_t)lo;
  for (size_t q = i < j ? i : j; q <= (i < j ? j : i); q++) {
    c->sysex[q].at = at;
    at += c->sysex[q].len;
  }
}

size_t daw_clip_sysex_move(DAW_CLIP *c, size_t i, int64_t tick) {
  if (i >= c->n_sysex) {
    return i;
  }
  c->sysex[i].tick = tick;
  /* its place among the others: after every one at or before tick */
  size_t j = i;
  while (j > 0 && c->sysex[j - 1].tick > tick) {
    j--;
  }
  if (j == i) { /* not back: on past each after it at or before tick */
    while (j + 1 < c->n_sysex && c->sysex[j + 1].tick <= tick) {
      j++;
    }
  }
  reorder(c, i, j);
  return j;
}

const uint8_t *daw_clip_sysex_bytes(const DAW_CLIP *c, size_t i) {
  return c->sx_data + c->sysex[i].at;
}

int daw_clip_sysex_at(const DAW_CLIP *c, int64_t tick, int64_t near) {
  int best = -1;
  int64_t d = near + 1;
  for (size_t i = 0; i < c->n_sysex; i++) {
    const int64_t e = c->sysex[i].tick > tick ? c->sysex[i].tick - tick
                                              : tick - c->sysex[i].tick;
    if (e < d) {
      d = e;
      best = (int)i;
    }
  }
  return best;
}

int daw_clip_sysex_copy(DAW_CLIP *to, const DAW_CLIP *from, int64_t lo,
                        int64_t hi, int64_t shift) {
  for (size_t i = 0; i < from->n_sysex; i++) {
    const DAW_CLIP_SYSEX *m = &from->sysex[i];
    if (m->tick >= lo && m->tick < hi &&
        daw_clip_sysex_add(to, m->tick - shift, from->sx_data + m->at, m->len) <
            0) {
      return 0;
    }
  }
  return 1;
}

void daw_clip_sysex_keep_before(DAW_CLIP *c, int64_t tick) {
  const size_t k = slot(c, tick - 1);
  if (k < c->n_sysex) {
    c->n_sx_data = c->sysex[k].at;
    c->n_sysex = k;
  }
}
