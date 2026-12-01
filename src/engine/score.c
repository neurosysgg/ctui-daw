#include "score.h"

#include "automation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* an event's lane's number: a program's is its own number, its lane 0 */
static uint16_t lane_number(const DAW_CTL_EVENT *c) {
  return c->kind == DAW_EV_PROGRAM ? 0 : c->number;
}

/* the order at a frame: controllers, offs, ons, then the notes'
 * expressions (their voices there first) */
static int order_of(const DAW_EVENT *e) {
  return e->ctl ? (e->c.kind == DAW_EV_EXPR ? 3 : 0) : (e->ev.on ? 2 : 1);
}

static int event_cmp(const void *a, const void *b) {
  const DAW_EVENT *x = a, *y = b;
  if (x->frame != y->frame) {
    return x->frame < y->frame ? -1 : 1;
  }
  if (order_of(x) != order_of(y)) {
    return order_of(x) - order_of(y);
  }
  if (x->track != y->track) {
    return x->track < y->track ? -1 : 1;
  }
  if (x->ctl &&
      (x->c.kind != y->c.kind || lane_number(&x->c) != lane_number(&y->c))) {
    return x->c.kind != y->c.kind
               ? (int)x->c.kind - (int)y->c.kind
               : (int)lane_number(&x->c) - (int)lane_number(&y->c);
  }
  return x->seq < y->seq ? -1 : (x->seq > y->seq);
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
  s->events[s->n_events] = (DAW_EVENT){
      .frame = frame, .track = track, .seq = (uint32_t)s->n_events, .ev = ev};
  s->n_events++;
  return 1;
}

static int push_ctl(DAW_SCORE *s, size_t *cap, int64_t frame, uint32_t track,
                    const DAW_CTL_EVENT *c) {
  if (!push(s, cap, frame, track, (DAW_NOTE_EVENT){0})) {
    return 0;
  }
  DAW_EVENT *e = &s->events[s->n_events - 1];
  e->ctl = 1;
  e->c = *c;
  return 1;
}

/* a lane's n points (ticks from its clip's start, at `start` on the
 * timeline) as events, up to `end` (ticks from the clip's start) */
static int lane(DAW_SCORE *s, size_t *cap, const DAW_PROJECT *p, uint32_t track,
                int64_t start, const DAW_CLIP_CTL *pts, size_t n, int64_t end) {
  const uint8_t kind = pts[0].kind;
  const uint16_t number = pts[0].number;
  int64_t last = -1;
  size_t k = 0; /* the first point after tick */
  for (int64_t tick = 0; tick < end;) {
    while (k < n && pts[k].tick <= tick) {
      k++;
    }
    DAW_CTL_EVENT ev;
    const int64_t q =
        daw_clip_ctl_event(kind, number, daw_clip_ctl_at(pts, n, tick), &ev);
    if (q != last &&
        !push_ctl(s, cap, daw_tempo_map_frame(&p->tempo, start + tick), track,
                  &ev)) {
      return 0;
    }
    last = q;
    if (k >= n) {
      break; /* held from the last point on */
    }
    /* the next tick a change could come: the next point, or the grid's
     * next inside a segment that moves */
    const int moves = k > 0 && kind != DAW_EV_PROGRAM &&
                      pts[k - 1].shape != DAW_AUTO_HOLD &&
                      (pts[k - 1].value != pts[k].value ||
                       pts[k - 1].shape >= DAW_AUTO_PULSE);
    const int64_t grid = (tick / DAW_SCORE_CTL_GRID + 1) * DAW_SCORE_CTL_GRID;
    tick = moves && grid < pts[k].tick ? grid : pts[k].tick;
  }
  return 1;
}

/* note's expressions (its id, on at `on` on the timeline, ending at off)
 * as events, a dimension at a time as lane() walks a lane */
static int expr_of(DAW_SCORE *s, size_t *cap, const DAW_PROJECT *p,
                   uint32_t track, const DAW_CLIP *clip, const DAW_NOTE *note,
                   uint32_t id, int64_t on, int64_t off) {
  for (int d = 0; d < DAW_EXPRS; d++) {
    size_t first;
    const size_t n = daw_note_ex_lane(clip, note->ex, (uint8_t)d, &first);
    const DAW_NOTE_EXPR *pts = clip->ex + first;
    float last = 0.0f;
    size_t k = 0;
    for (int64_t tick = 0; n && on + tick < off;) {
      while (k < n && pts[k].tick <= tick) {
        k++;
      }
      const float v = (float)daw_note_ex_at(pts, n, tick);
      if (tick == 0 || v != last) {
        const DAW_CTL_EVENT ev = {
            .kind = DAW_EV_EXPR, .number = (uint16_t)d, .id = id, .value = v};
        if (!push_ctl(s, cap, daw_tempo_map_frame(&p->tempo, on + tick), track,
                      &ev)) {
          return 0;
        }
      }
      last = v;
      if (k >= n) {
        break; /* held from the last point on */
      }
      const int moves = k > 0 && pts[k - 1].shape != DAW_AUTO_HOLD &&
                        (pts[k - 1].value != pts[k].value ||
                         pts[k - 1].shape >= DAW_AUTO_PULSE);
      const int64_t grid = (tick / DAW_SCORE_CTL_GRID + 1) * DAW_SCORE_CTL_GRID;
      tick = moves && grid < pts[k].tick ? grid : pts[k].tick;
    }
  }
  return 1;
}

/* a clip's controller lanes, cut at end (ticks from its start) */
static int lanes_of(DAW_SCORE *s, size_t *cap, const DAW_PROJECT *p,
                    uint32_t track, const DAW_CLIP *clip, int64_t end) {
  for (size_t i = 0; i < clip->n_ctls;) {
    size_t n = 1;
    while (i + n < clip->n_ctls &&
           clip->ctls[i + n].kind == clip->ctls[i].kind &&
           clip->ctls[i + n].number == clip->ctls[i].number) {
      n++;
    }
    if (daw_clip_ctl_lane_ok(clip->ctls[i].kind, clip->ctls[i].number) &&
        !lane(s, cap, p, track, clip->start, clip->ctls + i, n, end)) {
      return 0;
    }
    i += n;
  }
  return 1;
}

/* a clip's SysEx before end (ticks from its start) as events, their
 * bytes copied into the score's pool at *used */
static int sysex_of(DAW_SCORE *s, size_t *cap, const DAW_PROJECT *p,
                    uint32_t track, const DAW_CLIP *clip, int64_t end,
                    size_t *used) {
  for (size_t i = 0; i < clip->n_sysex; i++) {
    const DAW_CLIP_SYSEX *m = &clip->sysex[i];
    if (m->tick < 0 || m->tick >= end) {
      continue;
    }
    memcpy(s->sysex + *used, clip->sx_data + m->at, m->len);
    const DAW_CTL_EVENT ev = {
        .kind = DAW_EV_SYSEX, .len = m->len, .data = s->sysex + *used};
    *used += m->len;
    if (!push_ctl(s, cap, daw_tempo_map_frame(&p->tempo, clip->start + m->tick),
                  track, &ev)) {
      return 0;
    }
  }
  return 1;
}

/* the SysEx pool: every played clip's bytes; 0 out of memory */
static int sysex_pool(DAW_SCORE *s, const DAW_PROJECT *p) {
  size_t n = 0;
  for (size_t t = 0; t < p->n_tracks; t++) {
    for (size_t c = 0; c < p->tracks[t]->n_clips; c++) {
      const DAW_CLIP *clip = p->tracks[t]->clips[c];
      n += clip->muted ? 0 : clip->n_sx_data;
    }
  }
  s->n_sysex = n;
  return !n || (s->sysex = malloc(n)) != NULL;
}

/* every note of every clip, cut at its clip's end and the song's */
static int collect(DAW_SCORE *s, const DAW_PROJECT *p) {
  size_t cap = 0, used = 0;
  uint32_t id = 0;
  if (!sysex_pool(s, p)) {
    return 0;
  }
  for (size_t t = 0; t < p->n_tracks; t++) {
    const DAW_TRACK *tr = p->tracks[t];
    for (size_t c = 0; c < tr->n_clips; c++) {
      const DAW_CLIP *clip = tr->clips[c];
      if (clip->muted) {
        continue;
      }
      int64_t clip_end = clip->start + clip->length;
      clip_end = clip_end < p->length ? clip_end : p->length;
      if (!lanes_of(s, &cap, p, (uint32_t)t, clip, clip_end - clip->start) ||
          !sysex_of(s, &cap, p, (uint32_t)t, clip, clip_end - clip->start,
                    &used)) {
        return 0;
      }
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
                  ev) ||
            (note->ex &&
             !expr_of(s, &cap, p, (uint32_t)t, clip, note, id, on, off))) {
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

struct DAW_SCORE_LANE {
  uint32_t track;
  uint8_t kind;
  uint16_t number;
  size_t first, n; /* into lane_at */
};

typedef struct {
  uint32_t track, at;
  uint8_t kind;
  uint16_t number;
} BY_LANE;

static int by_lane(const void *a, const void *b) {
  const BY_LANE *x = a, *y = b;
  if (x->track != y->track) {
    return x->track < y->track ? -1 : 1;
  }
  if (x->kind != y->kind || x->number != y->number) {
    return x->kind != y->kind ? (int)x->kind - (int)y->kind
                              : (int)x->number - (int)y->number;
  }
  return x->at < y->at ? -1 : (x->at > y->at);
}

/* a SysEx isn't a lane's: a chase never sends one */
static int is_lane(const DAW_EVENT *e) {
  return e->ctl && e->c.kind != DAW_EV_SYSEX && e->c.kind != DAW_EV_EXPR;
}

/* --- the expressions' index ------------------------------------------- */

typedef struct {
  uint32_t id, dim, at;
} BY_NOTE;

static int by_note(const void *a, const void *b) {
  const BY_NOTE *x = a, *y = b;
  if (x->id != y->id) {
    return x->id < y->id ? -1 : 1;
  }
  if (x->dim != y->dim) {
    return x->dim < y->dim ? -1 : 1;
  }
  return x->at < y->at ? -1 : (x->at > y->at); /* by frame: the events' */
}

static int expr_index(DAW_SCORE *s) {
  size_t n = 0;
  for (size_t e = 0; e < s->n_events; e++) {
    n += s->events[e].ctl && s->events[e].c.kind == DAW_EV_EXPR;
  }
  if (!n) {
    return 1;
  }
  BY_NOTE *b = malloc(n * sizeof *b);
  s->ex_at = malloc(n * sizeof *s->ex_at);
  if (!b || !s->ex_at) {
    free(b);
    return 0;
  }
  for (size_t e = 0; e < s->n_events; e++) {
    const DAW_EVENT *ev = &s->events[e];
    if (ev->ctl && ev->c.kind == DAW_EV_EXPR) {
      b[s->n_ex++] = (BY_NOTE){ev->c.id, ev->c.number, (uint32_t)e};
    }
  }
  qsort(b, s->n_ex, sizeof *b, by_note);
  for (size_t i = 0; i < s->n_ex; i++) {
    s->ex_at[i] = b[i].at;
  }
  free(b);
  return 1;
}

size_t daw_score_expr(const DAW_SCORE *s, int64_t frame,
                      const DAW_NOTE_EVENT *held, const uint32_t *tracks,
                      size_t n, DAW_CTL_EVENT *out, uint32_t *out_tracks,
                      size_t max) {
  size_t m = 0;
  for (size_t h = 0; h < n && s->n_ex; h++) {
    const uint32_t id = held[h].id;
    size_t lo = 0, hi = s->n_ex; /* the note's first */
    while (lo < hi) {
      const size_t mid = (lo + hi) / 2;
      if (s->events[s->ex_at[mid]].c.id < id) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    /* each dimension's last before frame */
    for (size_t i = lo; i < s->n_ex && m < max; i++) {
      const DAW_EVENT *e = &s->events[s->ex_at[i]];
      if (e->c.id != id) {
        break;
      }
      const DAW_EVENT *nx =
          i + 1 < s->n_ex ? &s->events[s->ex_at[i + 1]] : NULL;
      const int last_of_dim = !nx || nx->c.id != id ||
                              nx->c.number != e->c.number || nx->frame >= frame;
      if (e->frame < frame && last_of_dim) {
        out_tracks[m] = tracks[h];
        out[m++] = e->c;
      }
    }
  }
  return m;
}

/* the controllers' events grouped by lane, each lane's by frame */
static int lanes_index(DAW_SCORE *s) {
  size_t n = 0;
  for (size_t e = 0; e < s->n_events; e++) {
    n += is_lane(&s->events[e]);
  }
  if (!n) {
    return 1;
  }
  BY_LANE *b = malloc(n * sizeof *b);
  s->lane_at = malloc(n * sizeof *s->lane_at);
  s->lanes = malloc(n * sizeof *s->lanes); /* at most one an event */
  if (!b || !s->lane_at || !s->lanes) {
    free(b);
    return 0;
  }
  size_t k = 0;
  for (size_t e = 0; e < s->n_events; e++) {
    const DAW_EVENT *ev = &s->events[e];
    if (is_lane(ev)) {
      b[k++] =
          (BY_LANE){ev->track, (uint32_t)e, ev->c.kind, lane_number(&ev->c)};
    }
  }
  qsort(b, n, sizeof *b, by_lane);
  s->n_lanes = 0;
  for (size_t i = 0; i < n; i++) {
    s->lane_at[i] = b[i].at;
    struct DAW_SCORE_LANE *l = s->n_lanes ? &s->lanes[s->n_lanes - 1] : NULL;
    if (!l || l->track != b[i].track || l->kind != b[i].kind ||
        l->number != b[i].number) {
      s->lanes[s->n_lanes++] =
          (struct DAW_SCORE_LANE){b[i].track, b[i].kind, b[i].number, i, 0};
      l = &s->lanes[s->n_lanes - 1];
    }
    l->n++;
  }
  free(b);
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
  if (!marks(s) || !lanes_index(s) || !expr_index(s)) {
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
  free(s->lanes);
  free(s->lane_at);
  free(s->ex_at);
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

size_t daw_score_ctls(const DAW_SCORE *s, int64_t frame, DAW_CTL_EVENT *out,
                      uint32_t *tracks, size_t max) {
  size_t n = 0;
  for (size_t k = 0; k < s->n_lanes && n < max; k++) {
    const struct DAW_SCORE_LANE *l = &s->lanes[k];
    const uint32_t *at = s->lane_at + l->first;
    size_t lo = 0, hi = l->n; /* the first at or after frame */
    while (lo < hi) {
      const size_t mid = (lo + hi) / 2;
      if (s->events[at[mid]].frame < frame) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    if (lo > 0) {
      tracks[n] = l->track;
      out[n++] = s->events[at[lo - 1]].c;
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
