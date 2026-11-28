#include "score.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int event_cmp(const void *a, const void *b) {
  const DAW_EVENT *x = a, *y = b;
  if (x->frame != y->frame) {
    return x->frame < y->frame ? -1 : 1;
  }
  if (x->ctl != y->ctl) {
    return x->ctl ? -1 : 1;
  }
  if (!x->ctl && x->ev.on != y->ev.on) {
    return x->ev.on ? 1 : -1;
  }
  if (x->track != y->track) {
    return x->track < y->track ? -1 : 1;
  }
  return 0;
}

static int push(DAW_SCORE *s, size_t *cap, int64_t frame, uint32_t track,
                DAW_NOTE_EVENT ev) {
  if (s->n_events == *cap) {
    size_t c = *cap ? *cap * 2 : 256;
    DAW_EVENT *e = realloc(s->events, c * sizeof(*e));
    if (!e) {
      return 0;
    }
    s->events = e;
    *cap = c;
  }
  s->events[s->n_events++] =
      (DAW_EVENT){.frame = frame, .track = track, .ev = ev};
  return 1;
}

/* every note of every clip, cut at its clip's end and the song's */
static int collect(DAW_SCORE *s, const DAW_PROJECT *p) {
  size_t cap = 0;
  uint32_t id = 0;
  for (size_t t = 0; t < p->n_tracks; t++) {
    const DAW_TRACK *tr = p->tracks[t];
    for (size_t c = 0; c < tr->n_clips; c++) {
      const DAW_CLIP *clip = tr->clips[c];
      if (clip->muted) {
        continue;
      }
      int64_t clip_end = clip->start + clip->length;
      clip_end = clip_end < p->length ? clip_end : p->length;
      for (size_t n = 0; n < clip->n_notes; n++) {
        const DAW_NOTE *note = &clip->notes[n];
        int64_t on = clip->start + note->start;
        int64_t off = on + note->length;
        off = off < clip_end ? off : clip_end;
        if (note->start < 0 || on >= off) {
          continue;
        }
        DAW_NOTE_EVENT ev = {1, note->pitch, note->velocity, ++id};
        if (!push(s, &cap, daw_tempo_map_frame(&p->tempo, on), (uint32_t)t,
                  ev)) {
          return 0;
        }
        ev.on = 0;
        if (!push(s, &cap, daw_tempo_map_frame(&p->tempo, off), (uint32_t)t,
                  ev)) {
          return 0;
        }
      }
    }
  }
  if (s->n_events) {
    qsort(s->events, s->n_events, sizeof(DAW_EVENT), event_cmp);
  }
  return 1;
}

/* the note ons sounding, by their events' index */
struct DAW_SCORE_HELD {
  uint32_t n;
  uint32_t on[DAW_SCORE_CHASE];
};

/* e, the next event, on what's sounding: an on added (past the room, the
 * oldest goes), an off takes out its note */
static void held_step(const DAW_SCORE *s, struct DAW_SCORE_HELD *h, size_t e) {
  const DAW_EVENT *ev = &s->events[e];
  if (ev->ctl) {
    return;
  }
  if (ev->ev.on == 1) {
    if (h->n == DAW_SCORE_CHASE) {
      memmove(h->on, h->on + 1, (DAW_SCORE_CHASE - 1) * sizeof *h->on);
      h->n--;
    }
    h->on[h->n++] = (uint32_t)e;
    return;
  }
  for (uint32_t i = 0; i < h->n; i++) {
    const DAW_EVENT *o = &s->events[h->on[i]];
    if (o->track == ev->track && !o->ctl && o->ev.pitch == ev->ev.pitch) {
      memmove(&h->on[i], &h->on[i + 1], (h->n - i - 1) * sizeof *h->on);
      h->n--;
      return;
    }
  }
}

static int marks(DAW_SCORE *s) {
  const size_t n = s->n_events / DAW_SCORE_EVERY + 1;
  s->held = calloc(n, sizeof *s->held);
  if (!s->held) {
    return 0;
  }
  struct DAW_SCORE_HELD h = {0};
  for (size_t e = 0; e < s->n_events; e++) {
    if (e % DAW_SCORE_EVERY == 0) {
      s->held[e / DAW_SCORE_EVERY] = h;
    }
    held_step(s, &h, e);
  }
  if (s->n_events % DAW_SCORE_EVERY == 0) {
    s->held[n - 1] = h;
  }
  return 1;
}

DAW_SCORE *daw_score_build(const DAW_PROJECT *p, char *err, size_t errlen) {
  if (p->tempo.n == 0 || p->tempo.segs[0].rate.num == 0) {
    snprintf(err, errlen, "the project has no tempo");
    return NULL;
  }
  DAW_SCORE *s = calloc(1, sizeof(*s));
  if (!s || !daw_tempo_map_copy(&s->tempo, &p->tempo) || !collect(s, p) ||
      !(s->track_ids =
            calloc(p->n_tracks ? p->n_tracks : 1, sizeof(*s->track_ids)))) {
    snprintf(err, errlen, "out of memory");
    daw_score_free(s);
    return NULL;
  }
  for (size_t t = 0; t < p->n_tracks; t++) {
    s->track_ids[t] = p->tracks[t]->id;
  }
  s->n_tracks = p->n_tracks;
  s->end = daw_tempo_map_frame(&p->tempo, p->length);
  if (!marks(s)) {
    snprintf(err, errlen, "out of memory");
    daw_score_free(s);
    return NULL;
  }
  return s;
}

void daw_score_free(DAW_SCORE *s) {
  if (!s) {
    return;
  }
  free(s->events);
  free(s->held);
  free(s->sysex);
  free(s->track_ids);
  daw_tempo_map_fini(&s->tempo);
  free(s);
}

size_t daw_score_find(const DAW_SCORE *s, int64_t frame) {
  size_t lo = 0, hi = s->n_events;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (s->events[mid].frame < frame) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

size_t daw_score_held(const DAW_SCORE *s, int64_t frame, DAW_NOTE_EVENT *out,
                      uint32_t *tracks) {
  const size_t to = daw_score_find(s, frame);
  const size_t k = to / DAW_SCORE_EVERY;
  struct DAW_SCORE_HELD h = s->held[k];
  for (size_t e = k * DAW_SCORE_EVERY; e < to; e++) {
    held_step(s, &h, e);
  }
  size_t n = 0;
  for (uint32_t i = 0; i < h.n; i++) {
    const DAW_EVENT *o = &s->events[h.on[i]];
    /* one ending on the frame has had its off in `to`'s future: done */
    int ends = 0;
    for (size_t e = to; e < s->n_events && s->events[e].frame == frame; e++) {
      ends |= s->events[e].track == o->track && !s->events[e].ctl &&
              !s->events[e].ev.on && s->events[e].ev.pitch == o->ev.pitch;
    }
    if (!ends) {
      tracks[n] = o->track;
      out[n++] = o->ev;
    }
  }
  return n;
}

size_t daw_score_take(const DAW_SCORE *s, size_t next, int64_t from,
                      int64_t *frames, size_t most) {
  const size_t first = next;
  for (; next < s->n_events && s->events[next].frame < from + *frames; next++) {
    const int64_t at = s->events[next].frame;
    if (next - first >= most && at > from && at != s->events[next - 1].frame) {
      *frames = at - from;
      break;
    }
  }
  return next;
}
