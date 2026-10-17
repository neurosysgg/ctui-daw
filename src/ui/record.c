#define _POSIX_C_SOURCE 200809L

#include "record.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "arrange.h"
#include "roll.h"

DAW_CAPTURE *daw_ui_capture(const DAW_PROJECT *p,
                            const int64_t latency[DAW_CAPTURE_LANES],
                            uint32_t tail, uint32_t midi, int64_t midi_latency,
                            uint32_t *armed) {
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
  DAW_CAPTURE *c = n || midi ? daw_capture_new(n, midi != 0) : NULL;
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
    c->midi_track = midi;
    c->midi_latency = midi_latency;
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

typedef struct {
  int64_t start, end;
  uint8_t pitch;
  float velocity;
} TAKE_NOTE;

/* the ons and offs paired into notes; how many, -1 out of memory */
static long pair_notes(const DAW_CAPTURE *c, TAKE_NOTE **out) {
  const uint32_t n = atomic_load_explicit(&c->n_notes, memory_order_acquire);
  TAKE_NOTE *v = malloc(((size_t)n / 2 + 129) * sizeof(*v));
  if (!v) {
    return -1;
  }
  long got = 0;
  int open[128];
  int64_t last = 0;
  for (int k = 0; k < 128; k++) {
    open[k] = -1;
  }
  for (uint32_t i = 0; i < n; i++) {
    const DAW_CAPTURE_NOTE *e = &c->notes[i];
    const uint8_t pi = e->pitch & 0x7f;
    last = e->tick > last ? e->tick : last;
    if (open[pi] >= 0) { /* its off, or struck again without one */
      v[open[pi]].end = e->tick;
      open[pi] = -1;
    }
    if (e->on && got < (long)n / 2 + 128) {
      open[pi] = (int)got;
      v[got++] = (TAKE_NOTE){e->tick, e->tick, pi, e->velocity};
    }
  }
  for (int k = 0; k < 128; k++) {
    if (open[k] >= 0) {
      v[open[k]].end = last;
    }
  }
  *out = v;
  return got;
}

static int by_start(const void *a, const void *b) {
  const int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
  return (x > y) - (x < y);
}

/* the stretches the take played, in ticks, sorted and merged ([a, b)
 * pairs); how many */
static size_t played(const DAW_PROJECT *p, const DAW_CAPTURE *c,
                     const int64_t *punch, int64_t (*out)[2]) {
  static DAW_CAPTURE_SEGMENT seg[DAW_CAPTURE_MARKS];
  const size_t n = daw_capture_spans(c, seg, DAW_CAPTURE_MARKS);
  size_t k = 0;
  for (size_t i = 0; i < n; i++) {
    int64_t a = daw_tempo_map_tick(&p->tempo, seg[i].pos);
    int64_t b = daw_tempo_map_tick(&p->tempo, seg[i].pos + seg[i].length);
    if (punch) {
      a = a > punch[0] ? a : punch[0];
      b = b < punch[1] ? b : punch[1];
    }
    if (b > a) {
      out[k][0] = a;
      out[k][1] = b;
      k++;
    }
  }
  qsort(out, k, sizeof(*out), by_start);
  size_t m = 0;
  for (size_t i = 0; i < k; i++) {
    if (m && out[i][0] <= out[m - 1][1]) {
      out[m - 1][1] = out[i][1] > out[m - 1][1] ? out[i][1] : out[m - 1][1];
    } else {
      out[m][0] = out[i][0];
      out[m][1] = out[i][1];
      m++;
    }
  }
  return m;
}

/* the clip of t under tick, or the one ending on it (a note struck on the
 * take's last frame); -1 none */
static int clip_under(const DAW_TRACK *t, int64_t tick) {
  const int at = daw_arr_clip_at(t, tick);
  return at >= 0 || tick <= 0 ? at : daw_arr_clip_at(t, tick - 1);
}

int daw_ui_take_notes(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                      const DAW_CAPTURE *c, const int64_t *punch,
                      int64_t span[2]) {
  if (!c->notes || t->kind != DAW_TRACK_MIDI) {
    return 0;
  }
  static int64_t run[DAW_CAPTURE_MARKS][2];
  TAKE_NOTE *v;
  const long n = pair_notes(c, &v);
  if (n < 0) {
    return -1;
  }
  const size_t nr = played(p, c, punch, run);
  int placed = 0;
  DAW_ROLL_SEL sel = {0};
  /* a clip made where the take played over none, across the gap, if a
   * note starts inside it */
  for (size_t r = 0; r < nr && placed >= 0; r++) {
    int64_t a = run[r][0];
    while (a < run[r][1]) {
      const int at = daw_arr_clip_at(t, a);
      if (at >= 0) {
        a = daw_clip_end(t->clips[at]);
        continue;
      }
      const int64_t next = daw_arr_clip_edge(t, a, 1);
      const int64_t b = next > a && next < run[r][1] ? next : run[r][1];
      for (long i = 0; i < n; i++) {
        if (v[i].start >= a && v[i].start < b) {
          if (!daw_arr_new_clip(h, p, t, a, b - a)) {
            placed = -1;
          }
          break;
        }
      }
      a = b;
    }
  }
  for (long i = 0; i < n && placed >= 0; i++) {
    TAKE_NOTE *e = &v[i];
    if (punch) {
      if (e->start < punch[0] || e->start >= punch[1]) {
        continue;
      }
      e->end = e->end < punch[1] ? e->end : punch[1];
    }
    const int at = clip_under(t, e->start);
    if (at < 0) {
      continue; /* outside what was played: nothing to put it in */
    }
    DAW_CLIP *cl = t->clips[at];
    const int64_t len = e->end > e->start ? e->end - e->start : 1;
    if (daw_roll_add(h, cl, &sel, e->start - cl->start, len, e->pitch,
                     e->velocity, 0) < 0) {
      placed = -1;
      break;
    }
    placed++;
    if (span) {
      span[0] = cl->start < span[0] ? cl->start : span[0];
      span[1] = daw_clip_end(cl) > span[1] ? daw_clip_end(cl) : span[1];
    }
  }
  daw_roll_sel_free(&sel);
  free(v);
  return placed;
}

int daw_ui_step_input(DAW_UI_STEP *st, int on, uint8_t pitch) {
  const uint8_t p = pitch & 0x7f;
  const uint64_t b = 1ull << (p & 63);
  if (on) {
    st->held[p >> 6] |= b;
    st->added = 1;
    return 0;
  }
  if (!(st->held[p >> 6] & b)) {
    return 0;
  }
  st->held[p >> 6] &= ~b;
  if (st->held[0] | st->held[1] || !st->added) {
    return 0;
  }
  st->added = 0;
  return 1;
}
