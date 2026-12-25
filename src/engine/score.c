#include "score.h"

#include "automation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* an event's lane's number: a program's is its own number, its lane 0 */
static uint16_t lane_number(const DAW_CTL_EVENT *event) {
  return event->kind == DAW_EV_PROGRAM ? 0 : event->number;
}

/* the order at a frame: controllers, offs, ons, then the notes'
 * expressions (their voices there first) */
static int order_of(const DAW_EVENT *event) {
  return event->ctl ? (event->c.kind == DAW_EV_EXPR ? 3 : 0)
                    : (event->ev.on ? 2 : 1);
}

static int event_cmp(const void *a, const void *b) {
  const DAW_EVENT *x = a;
  const DAW_EVENT *y = b;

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

static int push(DAW_SCORE *score, size_t *cap, int64_t frame, uint32_t track,
                DAW_NOTE_EVENT event) {
  if (score->n_events == *cap) {
    size_t new_cap = *cap ? *cap * 2 : 256;
    DAW_EVENT *grown = realloc(score->events, new_cap * sizeof(*grown));

    if (!grown) {
      return 0;
    }

    score->events = grown;
    *cap = new_cap;
  }

  score->events[score->n_events] = (DAW_EVENT){.frame = frame,
                                               .track = track,
                                               .seq = (uint32_t)score->n_events,
                                               .ev = event};
  score->n_events++;
  return 1;
}

static int push_ctl(DAW_SCORE *score, size_t *cap, int64_t frame,
                    uint32_t track, const DAW_CTL_EVENT *event) {
  if (!push(score, cap, frame, track, (DAW_NOTE_EVENT){0})) {
    return 0;
  }

  DAW_EVENT *incoming = &score->events[score->n_events - 1];
  incoming->ctl = 1;
  incoming->c = *event;

  return 1;
}

/* a lane's `count` points (ticks from its clip's start, at `start` on the
 * timeline) as events, up to `end` (ticks from the clip's start) */
static int lane(DAW_SCORE *score, size_t *cap, const DAW_PROJECT *project,
                uint32_t track, int64_t start, const DAW_CLIP_CTL *pts,
                size_t count, int64_t end) {
  const uint8_t kind = pts[0].kind;
  const uint16_t number = pts[0].number;
  int64_t last = -1;
  size_t idx = 0; /* the first point after tick */

  for (int64_t tick = 0; tick < end;) {
    while (idx < count && pts[idx].tick <= tick) {
      idx++;
    }

    DAW_CTL_EVENT event;
    const int64_t q = daw_clip_ctl_event(
        kind, number, daw_clip_ctl_at(pts, count, tick), &event);

    if (q != last &&
        !push_ctl(score, cap,
                  daw_tempo_map_frame(&project->tempo, start + tick), track,
                  &event)) {
      return 0;
    }

    last = q;
    if (idx >= count) {
      break; /* held from the last point on */
    }

    /* the next tick a change could come: the next point, or the grid's
     * next inside a segment that moves */
    const int moves = idx > 0 && kind != DAW_EV_PROGRAM &&
                      pts[idx - 1].shape != DAW_AUTO_HOLD &&
                      (pts[idx - 1].value != pts[idx].value ||
                       pts[idx - 1].shape >= DAW_AUTO_PULSE);
    const int64_t grid = (tick / DAW_SCORE_CTL_GRID + 1) * DAW_SCORE_CTL_GRID;

    tick = moves && grid < pts[idx].tick ? grid : pts[idx].tick;
  }

  return 1;
}

/* note's expressions (its id, on at `on` on the timeline, ending at off)
 * as events, a dimension at a time as lane() walks a lane */
static int expr_of(DAW_SCORE *score, size_t *cap, const DAW_PROJECT *project,
                   uint32_t track, const DAW_CLIP *clip, const DAW_NOTE *note,
                   uint32_t id, int64_t on, int64_t off) {
  for (int dim = 0; dim < DAW_EXPRS; dim++) {
    size_t first;
    const size_t count = daw_note_ex_lane(clip, note->ex, (uint8_t)dim, &first);
    const DAW_NOTE_EXPR *pts = clip->ex + first;
    float last = 0.0f;
    size_t idx = 0;

    for (int64_t tick = 0; count && on + tick < off;) {
      while (idx < count && pts[idx].tick <= tick) {
        idx++;
      }

      const float value = (float)daw_note_ex_at(pts, count, tick);
      if (tick == 0 || value != last) {
        const DAW_CTL_EVENT event = {.kind = DAW_EV_EXPR,
                                     .number = (uint16_t)dim,
                                     .id = id,
                                     .value = value};
        if (!push_ctl(score, cap,
                      daw_tempo_map_frame(&project->tempo, on + tick), track,
                      &event)) {
          return 0;
        }
      }

      last = value;
      if (idx >= count) {
        break; /* held from the last point on */
      }

      const int moves = idx > 0 && pts[idx - 1].shape != DAW_AUTO_HOLD &&
                        (pts[idx - 1].value != pts[idx].value ||
                         pts[idx - 1].shape >= DAW_AUTO_PULSE);
      const int64_t grid = (tick / DAW_SCORE_CTL_GRID + 1) * DAW_SCORE_CTL_GRID;

      tick = moves && grid < pts[idx].tick ? grid : pts[idx].tick;
    }
  }

  return 1;
}

/* a clip's controller lanes, cut at end (ticks from its start) */
static int lanes_of(DAW_SCORE *score, size_t *cap, const DAW_PROJECT *project,
                    uint32_t track, const DAW_CLIP *clip, int64_t end) {
  for (size_t i = 0; i < clip->n_ctls;) {
    size_t count = 1;
    while (i + count < clip->n_ctls &&
           clip->ctls[i + count].kind == clip->ctls[i].kind &&
           clip->ctls[i + count].number == clip->ctls[i].number) {
      count++;
    }

    if (daw_clip_ctl_lane_ok(clip->ctls[i].kind, clip->ctls[i].number) &&
        !lane(score, cap, project, track, clip->start, clip->ctls + i, count,
              end)) {
      return 0;
    }

    i += count;
  }

  return 1;
}

/* a clip's SysEx before end (ticks from its start) as events, their
 * bytes copied into the score's pool at *used */
static int sysex_of(DAW_SCORE *score, size_t *cap, const DAW_PROJECT *project,
                    uint32_t track, const DAW_CLIP *clip, int64_t end,
                    size_t *used) {
  for (size_t i = 0; i < clip->n_sysex; i++) {
    const DAW_CLIP_SYSEX *sysex = &clip->sysex[i];
    if (sysex->tick < 0 || sysex->tick >= end) {
      continue;
    }

    memcpy(score->sysex + *used, clip->sx_data + sysex->at, sysex->len);
    const DAW_CTL_EVENT event = {
        .kind = DAW_EV_SYSEX, .len = sysex->len, .data = score->sysex + *used};

    *used += sysex->len;
    if (!push_ctl(
            score, cap,
            daw_tempo_map_frame(&project->tempo, clip->start + sysex->tick),
            track, &event)) {
      return 0;
    }
  }

  return 1;
}

/* the SysEx pool: every played clip's bytes; 0 out of memory */
static int sysex_pool(DAW_SCORE *score, const DAW_PROJECT *project) {
  size_t len = 0;
  for (size_t track_index = 0; track_index < project->n_tracks; track_index++) {
    for (size_t c = 0; c < project->tracks[track_index]->n_clips; c++) {
      const DAW_CLIP *clip = project->tracks[track_index]->clips[c];
      len += clip->muted ? 0 : clip->n_sx_data;
    }
  }

  score->n_sysex = len;
  return !len || (score->sysex = malloc(len)) != NULL;
}

/* every note of every clip, cut at its clip's end and the song's */
static int collect(DAW_SCORE *score, const DAW_PROJECT *project) {
  size_t cap = 0;
  size_t used = 0;
  uint32_t id = 0;

  if (!sysex_pool(score, project)) {
    return 0;
  }

  for (size_t track_index = 0; track_index < project->n_tracks; track_index++) {
    const DAW_TRACK *track = project->tracks[track_index];
    for (size_t c = 0; c < track->n_clips; c++) {
      const DAW_CLIP *clip = track->clips[c];
      if (clip->muted) {
        continue;
      }

      int64_t clip_end = clip->start + clip->length;
      clip_end = clip_end < project->length ? clip_end : project->length;

      if (!lanes_of(score, &cap, project, (uint32_t)track_index, clip,
                    clip_end - clip->start) ||
          !sysex_of(score, &cap, project, (uint32_t)track_index, clip,
                    clip_end - clip->start, &used)) {
        return 0;
      }

      for (size_t count = 0; count < clip->n_notes; count++) {
        const DAW_NOTE *note = &clip->notes[count];
        int64_t on = clip->start + note->start;
        int64_t off = on + note->length;

        off = off < clip_end ? off : clip_end;
        if (note->start < 0 || on >= off) {
          continue;
        }

        DAW_NOTE_EVENT event = {1, note->pitch, note->velocity, ++id};
        if (!push(score, &cap, daw_tempo_map_frame(&project->tempo, on),
                  (uint32_t)track_index, event) ||
            (note->ex && !expr_of(score, &cap, project, (uint32_t)track_index,
                                  clip, note, id, on, off))) {
          return 0;
        }

        event.on = 0;
        if (!push(score, &cap, daw_tempo_map_frame(&project->tempo, off),
                  (uint32_t)track_index, event)) {
          return 0;
        }
      }
    }
  }

  if (score->n_events) {
    qsort(score->events, score->n_events, sizeof(DAW_EVENT), event_cmp);
  }

  return 1;
}

/* the note ons sounding, by their events' index */
struct DAW_SCORE_HELD {
  uint32_t n;
  uint32_t on[DAW_SCORE_CHASE];
};

/* `event_idx`, the next event, on what's sounding: an on added (past the
 * room, the oldest goes), an off takes out its note */
static void held_step(const DAW_SCORE *score, struct DAW_SCORE_HELD *h,
                      size_t event_idx) {
  const DAW_EVENT *event = &score->events[event_idx];
  if (event->ctl) {
    return;
  }

  if (event->ev.on == 1) {
    if (h->n == DAW_SCORE_CHASE) {
      memmove(h->on, h->on + 1, (DAW_SCORE_CHASE - 1) * sizeof *h->on);
      h->n--;
    }

    h->on[h->n++] = (uint32_t)event_idx;
    return;
  }

  for (uint32_t i = 0; i < h->n; i++) {
    const DAW_EVENT *incoming = &score->events[h->on[i]];
    if (incoming->track == event->track && !incoming->ctl &&
        incoming->ev.pitch == event->ev.pitch) {
      memmove(&h->on[i], &h->on[i + 1], (h->n - i - 1) * sizeof *h->on);
      h->n--;
      return;
    }
  }
}

static int marks(DAW_SCORE *score) {
  const size_t len = score->n_events / DAW_SCORE_EVERY + 1;
  score->held = calloc(len, sizeof *score->held);

  if (!score->held) {
    return 0;
  }

  struct DAW_SCORE_HELD h = {0};
  for (size_t event_idx = 0; event_idx < score->n_events; event_idx++) {
    if (event_idx % DAW_SCORE_EVERY == 0) {
      score->held[event_idx / DAW_SCORE_EVERY] = h;
    }

    held_step(score, &h, event_idx);
  }

  if (score->n_events % DAW_SCORE_EVERY == 0) {
    score->held[len - 1] = h;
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
  const BY_LANE *x = a;
  const BY_LANE *y = b;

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
static int is_lane(const DAW_EVENT *event) {
  return event->ctl && event->c.kind != DAW_EV_SYSEX &&
         event->c.kind != DAW_EV_EXPR;
}

/* --- the expressions' index ------------------------------------------- */

typedef struct {
  uint32_t id, dim, at;
} BY_NOTE;

static int by_note(const void *a, const void *b) {
  const BY_NOTE *x = a;
  const BY_NOTE *y = b;

  if (x->id != y->id) {
    return x->id < y->id ? -1 : 1;
  }

  if (x->dim != y->dim) {
    return x->dim < y->dim ? -1 : 1;
  }

  return x->at < y->at ? -1 : (x->at > y->at); /* by frame: the events' */
}

static int expr_index(DAW_SCORE *score) {
  size_t len = 0;
  for (size_t event_idx = 0; event_idx < score->n_events; event_idx++) {
    len += score->events[event_idx].ctl &&
           score->events[event_idx].c.kind == DAW_EV_EXPR;
  }

  if (!len) {
    return 1;
  }

  BY_NOTE *the_by_note = malloc(len * sizeof *the_by_note);
  score->ex_at = malloc(len * sizeof *score->ex_at);

  if (!the_by_note || !score->ex_at) {
    free(the_by_note);
    return 0;
  }

  for (size_t event_idx = 0; event_idx < score->n_events; event_idx++) {
    const DAW_EVENT *event = &score->events[event_idx];
    if (event->ctl && event->c.kind == DAW_EV_EXPR) {
      the_by_note[score->n_ex++] =
          (BY_NOTE){event->c.id, event->c.number, (uint32_t)event_idx};
    }
  }

  qsort(the_by_note, score->n_ex, sizeof *the_by_note, by_note);
  for (size_t i = 0; i < score->n_ex; i++) {
    score->ex_at[i] = the_by_note[i].at;
  }

  free(the_by_note);
  return 1;
}

size_t daw_score_expr(const DAW_SCORE *score, int64_t frame,
                      const DAW_NOTE_EVENT *held, const uint32_t *tracks,
                      size_t count, DAW_CTL_EVENT *out, uint32_t *out_tracks,
                      size_t max) {
  size_t total = 0;
  for (size_t h = 0; h < count && score->n_ex; h++) {
    const uint32_t id = held[h].id;
    /* the note's first */
    size_t lo = 0;
    size_t hi = score->n_ex;

    while (lo < hi) {
      const size_t mid = (lo + hi) / 2;
      if (score->events[score->ex_at[mid]].c.id < id) {
        lo = mid + 1;
      }

      else {
        hi = mid;
      }
    }

    /* each dimension's last before frame */
    for (size_t i = lo; i < score->n_ex && total < max; i++) {
      const DAW_EVENT *event = &score->events[score->ex_at[i]];
      if (event->c.id != id) {
        break;
      }

      const DAW_EVENT *nx =
          i + 1 < score->n_ex ? &score->events[score->ex_at[i + 1]] : NULL;
      const int last_of_dim = !nx || nx->c.id != id ||
                              nx->c.number != event->c.number ||
                              nx->frame >= frame;

      if (event->frame < frame && last_of_dim) {
        out_tracks[total] = tracks[h];
        out[total++] = event->c;
      }
    }
  }

  return total;
}

/* the controllers' events grouped by lane, each lane's by frame */
static int lanes_index(DAW_SCORE *score) {
  size_t len = 0;
  for (size_t event_idx = 0; event_idx < score->n_events; event_idx++) {
    len += is_lane(&score->events[event_idx]);
  }

  if (!len) {
    return 1;
  }

  BY_LANE *the_by_lane = malloc(len * sizeof *the_by_lane);
  score->lane_at = malloc(len * sizeof *score->lane_at);
  score->lanes = malloc(len * sizeof *score->lanes); /* at most one an event */

  if (!the_by_lane || !score->lane_at || !score->lanes) {
    free(the_by_lane);
    return 0;
  }

  size_t count = 0;
  for (size_t event_idx = 0; event_idx < score->n_events; event_idx++) {
    const DAW_EVENT *event = &score->events[event_idx];
    if (is_lane(event)) {
      the_by_lane[count++] = (BY_LANE){event->track, (uint32_t)event_idx,
                                       event->c.kind, lane_number(&event->c)};
    }
  }

  qsort(the_by_lane, len, sizeof *the_by_lane, by_lane);
  score->n_lanes = 0;

  for (size_t i = 0; i < len; i++) {
    score->lane_at[i] = the_by_lane[i].at;
    struct DAW_SCORE_LANE *score_lane =
        score->n_lanes ? &score->lanes[score->n_lanes - 1] : NULL;

    if (!score_lane || score_lane->track != the_by_lane[i].track ||
        score_lane->kind != the_by_lane[i].kind ||
        score_lane->number != the_by_lane[i].number) {
      score->lanes[score->n_lanes++] =
          (struct DAW_SCORE_LANE){the_by_lane[i].track, the_by_lane[i].kind,
                                  the_by_lane[i].number, i, 0};
      score_lane = &score->lanes[score->n_lanes - 1];
    }

    score_lane->n++;
  }

  free(the_by_lane);
  return 1;
}

DAW_SCORE *daw_score_build(const DAW_PROJECT *project, char *err,
                           size_t errlen) {
  if (project->tempo.n == 0 || project->tempo.segs[0].rate.num == 0) {
    snprintf(err, errlen, "the project has no tempo");
    return NULL;
  }

  DAW_SCORE *score = calloc(1, sizeof(*score));
  if (!score || !daw_tempo_map_copy(&score->tempo, &project->tempo) ||
      !collect(score, project) ||
      !(score->track_ids = calloc(project->n_tracks ? project->n_tracks : 1,
                                  sizeof(*score->track_ids)))) {
    snprintf(err, errlen, "out of memory");
    daw_score_free(score);
    return NULL;
  }

  for (size_t track_index = 0; track_index < project->n_tracks; track_index++) {
    score->track_ids[track_index] = project->tracks[track_index]->id;
  }

  score->n_tracks = project->n_tracks;
  score->end = daw_tempo_map_frame(&project->tempo, project->length);

  if (!marks(score) || !lanes_index(score) || !expr_index(score)) {
    snprintf(err, errlen, "out of memory");
    daw_score_free(score);
    return NULL;
  }

  return score;
}

void daw_score_free(DAW_SCORE *score) {
  if (!score) {
    return;
  }

  free(score->events);
  free(score->held);
  free(score->sysex);
  free(score->lanes);
  free(score->lane_at);
  free(score->ex_at);
  free(score->track_ids);
  daw_tempo_map_fini(&score->tempo);
  free(score);
}

size_t daw_score_find(const DAW_SCORE *score, int64_t frame) {
  size_t lo = 0;
  size_t hi = score->n_events;

  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (score->events[mid].frame < frame) {
      lo = mid + 1;
    }

    else {
      hi = mid;
    }
  }

  return lo;
}

size_t daw_score_held(const DAW_SCORE *score, int64_t frame,
                      DAW_NOTE_EVENT *out, uint32_t *tracks) {
  const size_t to = daw_score_find(score, frame);
  const size_t idx = to / DAW_SCORE_EVERY;
  struct DAW_SCORE_HELD h = score->held[idx];

  for (size_t event_idx = idx * DAW_SCORE_EVERY; event_idx < to; event_idx++) {
    held_step(score, &h, event_idx);
  }

  size_t count = 0;
  for (uint32_t i = 0; i < h.n; i++) {
    const DAW_EVENT *event = &score->events[h.on[i]];
    /* one ending on the frame has had its off in `to`'s future: done */
    int ends = 0;

    for (size_t event_idx = to;
         event_idx < score->n_events && score->events[event_idx].frame == frame;
         event_idx++) {
      ends |= score->events[event_idx].track == event->track &&
              !score->events[event_idx].ctl &&
              !score->events[event_idx].ev.on &&
              score->events[event_idx].ev.pitch == event->ev.pitch;
    }

    if (!ends) {
      tracks[count] = event->track;
      out[count++] = event->ev;
    }
  }

  return count;
}

size_t daw_score_ctls(const DAW_SCORE *score, int64_t frame, DAW_CTL_EVENT *out,
                      uint32_t *tracks, size_t max) {
  size_t count = 0;
  for (size_t k = 0; k < score->n_lanes && count < max; k++) {
    const struct DAW_SCORE_LANE *score_lane = &score->lanes[k];
    const uint32_t *at = score->lane_at + score_lane->first;
    /* the first at or after frame */
    size_t lo = 0;
    size_t hi = score_lane->n;

    while (lo < hi) {
      const size_t mid = (lo + hi) / 2;
      if (score->events[at[mid]].frame < frame) {
        lo = mid + 1;
      }

      else {
        hi = mid;
      }
    }

    if (lo > 0) {
      tracks[count] = score_lane->track;
      out[count++] = score->events[at[lo - 1]].c;
    }
  }

  return count;
}

size_t daw_score_take(const DAW_SCORE *score, size_t next, int64_t from,
                      int64_t *frames, size_t most) {
  const size_t first = next;
  for (; next < score->n_events && score->events[next].frame < from + *frames;
       next++) {
    const int64_t at = score->events[next].frame;
    if (next - first >= most && at > from &&
        at != score->events[next - 1].frame) {
      *frames = at - from;
      break;
    }
  }

  return next;
}
