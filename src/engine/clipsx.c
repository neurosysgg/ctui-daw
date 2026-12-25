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

  size_t new_cap = *cap ? *cap : 4;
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

/* where a message at tick goes: after every one at or before it */
static size_t slot(const DAW_CLIP *clip, int64_t tick) {
  size_t lo = 0;
  size_t hi = clip->n_sysex;

  while (lo < hi) {
    const size_t mid = (lo + hi) / 2;
    if (clip->sysex[mid].tick <= tick) {
      lo = mid + 1;
    }

    else {
      hi = mid;
    }
  }

  return lo;
}

int daw_clip_sysex_add(DAW_CLIP *clip, int64_t tick, const uint8_t *bytes,
                       uint32_t len) {
  if (!bytes || !daw_midi_sysex_ok(bytes, len) ||
      !grow(&clip->sysex, &clip->cap_sysex, clip->n_sysex + 1,
            sizeof *clip->sysex) ||
      !grow(&clip->sx_data, &clip->cap_sx_data, clip->n_sx_data + len, 1)) {
    return -1;
  }

  const size_t i = slot(clip, tick);
  const uint32_t at =
      i < clip->n_sysex ? clip->sysex[i].at : (uint32_t)clip->n_sx_data;

  memmove(clip->sx_data + at + len, clip->sx_data + at, clip->n_sx_data - at);
  memcpy(clip->sx_data + at, bytes, len);
  clip->n_sx_data += len;
  memmove(clip->sysex + i + 1, clip->sysex + i,
          (clip->n_sysex - i) * sizeof *clip->sysex);
  clip->sysex[i] = (DAW_CLIP_SYSEX){tick, at, len};
  clip->n_sysex++;

  for (size_t k = i + 1; k < clip->n_sysex; k++) {
    clip->sysex[k].at += len;
  }

  return (int)i;
}

void daw_clip_sysex_remove(DAW_CLIP *clip, size_t i) {
  if (i >= clip->n_sysex) {
    return;
  }

  const DAW_CLIP_SYSEX sysex = clip->sysex[i];
  memmove(clip->sx_data + sysex.at, clip->sx_data + sysex.at + sysex.len,
          clip->n_sx_data - sysex.at - sysex.len);
  clip->n_sx_data -= sysex.len;
  memmove(clip->sysex + i, clip->sysex + i + 1,
          (clip->n_sysex - i - 1) * sizeof *clip->sysex);
  clip->n_sysex--;

  for (size_t k = i; k < clip->n_sysex; k++) {
    clip->sysex[k].at -= sysex.len;
  }
}

static void reverse(uint8_t *bytes, size_t len) {
  for (size_t at = 0; len > 1 && at < len / 2; at++) {
    const uint8_t swapped = bytes[at];
    bytes[at] = bytes[len - 1 - at];
    bytes[len - 1 - at] = swapped;
  }
}

/* message i's place in the order moved from i to j, its bytes with it */
static void reorder(DAW_CLIP *clip, size_t i, size_t j) {
  if (i == j) {
    return;
  }

  const DAW_CLIP_SYSEX sysex = clip->sysex[i];
  /* the bytes from the first of the two to the last's end, rotated left
   * so `sysex`'s come where it goes: its own length to the end, the rest's to
   * the front */
  const size_t lo = i < j ? sysex.at : clip->sysex[j].at;
  const size_t hi =
      i < j ? clip->sysex[j].at + clip->sysex[j].len : sysex.at + sysex.len;
  uint8_t *bytes = clip->sx_data + lo;
  const size_t len = hi - lo;
  const size_t part = i < j ? sysex.len : len - sysex.len;

  reverse(bytes, part);
  reverse(bytes + part, len - part);
  reverse(bytes, len);

  if (i < j) {
    memmove(clip->sysex + i, clip->sysex + i + 1,
            (j - i) * sizeof *clip->sysex);
  }

  else {
    memmove(clip->sysex + j + 1, clip->sysex + j,
            (i - j) * sizeof *clip->sysex);
  }

  clip->sysex[j] = sysex;
  uint32_t at = (uint32_t)lo;

  for (size_t q = i < j ? i : j; q <= (i < j ? j : i); q++) {
    clip->sysex[q].at = at;
    at += clip->sysex[q].len;
  }
}

size_t daw_clip_sysex_move(DAW_CLIP *clip, size_t i, int64_t tick) {
  if (i >= clip->n_sysex) {
    return i;
  }

  clip->sysex[i].tick = tick;
  /* its place among the others: after every one at or before tick */
  size_t j = i;

  while (j > 0 && clip->sysex[j - 1].tick > tick) {
    j--;
  }

  if (j == i) {
    /* not back: on past each after it at or before tick */
    while (j + 1 < clip->n_sysex && clip->sysex[j + 1].tick <= tick) {
      j++;
    }
  }

  reorder(clip, i, j);
  return j;
}

const uint8_t *daw_clip_sysex_bytes(const DAW_CLIP *clip, size_t i) {
  return clip->sx_data + clip->sysex[i].at;
}

int daw_clip_sysex_at(const DAW_CLIP *clip, int64_t tick, int64_t near) {
  int best = -1;
  int64_t delta = near + 1;

  for (size_t i = 0; i < clip->n_sysex; i++) {
    const int64_t end = clip->sysex[i].tick > tick ? clip->sysex[i].tick - tick
                                                   : tick - clip->sysex[i].tick;
    if (end < delta) {
      delta = end;
      best = (int)i;
    }
  }

  return best;
}

int daw_clip_sysex_copy(DAW_CLIP *to, const DAW_CLIP *from, int64_t lo,
                        int64_t hi, int64_t shift) {
  for (size_t i = 0; i < from->n_sysex; i++) {
    const DAW_CLIP_SYSEX *sysex = &from->sysex[i];
    if (sysex->tick >= lo && sysex->tick < hi &&
        daw_clip_sysex_add(to, sysex->tick - shift, from->sx_data + sysex->at,
                           sysex->len) < 0) {
      return 0;
    }
  }

  return 1;
}

void daw_clip_sysex_keep_before(DAW_CLIP *clip, int64_t tick) {
  const size_t slot_at = slot(clip, tick - 1);
  if (slot_at < clip->n_sysex) {
    clip->n_sx_data = clip->sysex[slot_at].at;
    clip->n_sysex = slot_at;
  }
}
