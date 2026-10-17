#define _POSIX_C_SOURCE 200809L

#include "record.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "arrange.h"

DAW_CAPTURE *daw_ui_capture(const DAW_PROJECT *p,
                            const int64_t latency[DAW_CAPTURE_LANES],
                            uint32_t tail, uint32_t *armed) {
  const DAW_TRACK *on[DAW_CAPTURE_LANES];
  uint32_t n = 0;
  *armed = 0;
  for (size_t i = 0; i < p->n_tracks; i++) {
    const DAW_TRACK *t = p->tracks[i];
    if (t->kind == DAW_TRACK_AUDIO && t->arm && t->input.source &&
        t->slot[0] >= 0) {
      if (n < DAW_CAPTURE_LANES) {
        on[n++] = t;
      }
      (*armed)++;
    }
  }
  DAW_CAPTURE *c = n ? daw_capture_new(n) : NULL;
  for (uint32_t k = 0; c && k < n; k++) {
    DAW_CAPTURE_LANE *l = &c->lane[k];
    l->track_id = on[k]->id;
    l->slot[0] = on[k]->slot[0];
    l->slot[1] = on[k]->input.channels == 2 ? on[k]->slot[1] : -1;
    l->channels = l->slot[1] >= 0 ? 2 : 1;
    l->latency = l->slot[0] < DAW_CAPTURE_LANES ? latency[l->slot[0]] : 0;
  }
  if (c) {
    c->tail = tail;
  }
  return c;
}

int daw_ui_take_path(const char *dir, const char *name, char *buf, size_t cap) {
  char clean[256];
  snprintf(clean, sizeof clean, "%s", name && name[0] ? name : "Take");
  for (char *c = clean; *c; c++) {
    *c = *c == '/' ? '-' : *c;
  }
  for (int n = 1; n < 100000; n++) {
    int len = snprintf(buf, cap, "%s/%s %d.wav", dir, clean, n);
    if (len < 0 || (size_t)len >= cap) {
      return 0;
    }
    struct stat st;
    if (stat(buf, &st) != 0) {
      return 1;
    }
  }
  return 0;
}

int daw_ui_take_place(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                      const DAW_SAMPLE *s, const DAW_CAPTURE_SEGMENT *seg,
                      size_t n, const int64_t *punch, int64_t span[2]) {
  const DAW_TEMPO_MAP *m = &p->tempo;
  int made = 0;
  for (size_t i = 0; i < n; i++) {
    const int64_t end = seg[i].pos + seg[i].length;
    /* the ticks inside the segment: the first at or after its start, the
     * last whose frame isn't past its end */
    int64_t a = daw_tempo_map_tick(m, seg[i].pos);
    int64_t b = daw_tempo_map_tick(m, end);
    if (daw_tempo_map_frame(m, b) > end) {
      b--;
    }
    if (punch) {
      a = a > punch[0] ? a : punch[0];
      b = b < punch[1] ? b : punch[1];
    }
    if (b <= a) {
      continue;
    }
    const int64_t offset =
        seg[i].offset + daw_tempo_map_frame(m, a) - seg[i].pos;
    if (!daw_arr_new_audio_part(h, p, t, a, b - a, s, offset)) {
      return -1;
    }
    made++;
    if (span) {
      span[0] = a < span[0] ? a : span[0];
      span[1] = b > span[1] ? b : span[1];
    }
  }
  return made;
}
