#include "render.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int event_cmp(const void *a, const void *b) {
  const DAW_EVENT *x = a, *y = b;
  if (x->frame != y->frame) {
    return x->frame < y->frame ? -1 : 1;
  }
  if (x->ev.on != y->ev.on) {
    return x->ev.on ? 1 : -1;
  }
  if (x->track != y->track) {
    return x->track < y->track ? -1 : 1;
  }
  return 0;
}

static int push(DAW_RENDER *r, size_t *cap, int64_t frame, uint32_t track,
                DAW_NOTE_EVENT ev) {
  if (r->n_events == *cap) {
    size_t c = *cap ? *cap * 2 : 256;
    DAW_EVENT *e = realloc(r->events, c * sizeof(*e));
    if (!e) {
      return 0;
    }
    r->events = e;
    *cap = c;
  }
  r->events[r->n_events++] = (DAW_EVENT){frame, track, ev};
  return 1;
}

/* every note of every clip, cut at its clip's end and the song's */
static int collect(DAW_RENDER *r, const DAW_PROJECT *p) {
  size_t cap = 0;
  for (size_t t = 0; t < p->n_tracks; t++) {
    const DAW_TRACK *tr = p->tracks[t];
    for (size_t c = 0; c < tr->n_clips; c++) {
      const DAW_CLIP *clip = tr->clips[c];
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
        DAW_NOTE_EVENT ev = {1, note->pitch, note->velocity};
        if (!push(r, &cap, daw_tempo_frame(p->tempo, on), (uint32_t)t, ev)) {
          return 0;
        }
        ev.on = 0;
        if (!push(r, &cap, daw_tempo_frame(p->tempo, off), (uint32_t)t, ev)) {
          return 0;
        }
      }
    }
  }
  if (r->n_events) {
    qsort(r->events, r->n_events, sizeof(DAW_EVENT), event_cmp);
  }
  return 1;
}

int daw_render_open(DAW_RENDER *r, const DAW_PROJECT *p, uint32_t tail_ms,
                    char *err, size_t errlen) {
  memset(r, 0, sizeof(*r));
  if (p->tempo.num == 0) {
    snprintf(err, errlen, "the project has no tempo");
    return 0;
  }
  r->plan = daw_plan_build(p, err, errlen);
  if (!r->plan) {
    return 0;
  }
  if (!collect(r, p)) {
    snprintf(err, errlen, "out of memory");
    daw_render_close(r);
    return 0;
  }
  r->song_end = daw_tempo_frame(p->tempo, p->length);
  r->end = r->song_end + (int64_t)tail_ms * p->rate / 1000;
  return 1;
}

void daw_render_close(DAW_RENDER *r) {
  daw_plan_free(r->plan);
  free(r->events);
  memset(r, 0, sizeof(*r));
}

size_t daw_render_next(DAW_RENDER *r, float *out, size_t max) {
  size_t done = 0;
  while (done < max && r->pos < r->end) {
    while (r->next < r->n_events && r->events[r->next].frame <= r->pos) {
      const DAW_EVENT *e = &r->events[r->next++];
      daw_plan_note(r->plan, e->track, &e->ev);
    }
    int64_t seg = r->end - r->pos;
    if (r->next < r->n_events && r->events[r->next].frame - r->pos < seg) {
      seg = r->events[r->next].frame - r->pos;
    }
    if ((int64_t)(max - done) < seg) {
      seg = (int64_t)(max - done);
    }
    if (seg > DAW_MAX_BLOCK) {
      seg = DAW_MAX_BLOCK;
    }
    daw_plan_process(r->plan, out + done * 2, (uint32_t)seg);
    done += (size_t)seg;
    r->pos += seg;
  }
  return done;
}
