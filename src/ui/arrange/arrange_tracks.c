#include "arrange_internal.h"
#include "engine/clips.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* --- a time selection's clipboard ---------------------------------------- */

void daw_arr_range_free(DAW_CLIP **clips, size_t count) {
  for (size_t i = 0; i < count; i++) {
    daw_clip_free(clips[i]);
  }

  free(clips);
}

int daw_arr_range_copy(const DAW_PROJECT *project, const DAW_TRACK *track,
                       int64_t a, int64_t b, DAW_CLIP ***out, size_t *count) {
  *out = NULL;
  *count = 0;

  if (b <= a || !track->n_clips) {
    return 1;
  }

  DAW_CLIP **got = calloc(track->n_clips, sizeof *got);
  if (!got) {
    return 0;
  }

  size_t idx = 0;
  for (size_t i = 0; i < track->n_clips; i++) {
    const DAW_CLIP *clip = track->clips[i];
    const int64_t start = clip->start;
    const int64_t end = daw_clip_end(clip);
    const int64_t x = a > start ? a : start;
    const int64_t y = b < end ? b : end;

    if (y <= x) {
      continue;
    }

    /* comp's stretch, starting from a */
    DAW_CLIP *other_clip = calloc(1, sizeof *other_clip);
    got[idx] = other_clip;

    if (!other_clip) {
      daw_arr_range_free(got, idx);
      return 0;
    }

    idx++;
    other_clip->start = x - a;
    other_clip->length = y - x;
    other_clip->muted = clip->muted;
    memcpy(other_clip->name, clip->name, sizeof other_clip->name);
    other_clip->color = clip->color;

    if (clip->sample) {
      daw_arr_audio_from(project, other_clip, clip, x);
      other_clip->fade_in =
          x > start ? daw_arr_declick(project) : other_clip->fade_in;
      other_clip->fade_out =
          y < end ? daw_arr_declick(project) : other_clip->fade_out;
      other_clip->curve_in = x > start ? 0.0f : other_clip->curve_in;
      other_clip->curve_out = y < end ? 0.0f : other_clip->curve_out;
    }

    else if (!daw_arr_copy_midi(other_clip, clip,
                                x == start ? INT64_MIN : x - start,
                                y == end ? INT64_MAX : y - start, x - start)) {
      daw_arr_range_free(got, idx);
      return 0;
    }
  }

  if (!idx) {
    free(got);
    return 1;
  }

  *out = got;
  *count = idx;
  return 1;
}

int daw_arr_range_paste(DAW_HISTORY *history, DAW_PROJECT *project,
                        DAW_TRACK *track, DAW_CLIP *const *clips, size_t count,
                        int64_t length, int64_t at) {
  at = at < 0 ? 0 : at;
  if (!daw_arr_clear(history, project, track, at, at + length, NULL)) {
    return 0;
  }

  for (size_t i = 0; i < count; i++) {
    if (daw_arr_fits(track, clips[i]) &&
        !daw_arr_paste(history, project, track, clips[i],
                       at + clips[i]->start)) {
      return 0;
    }
  }

  daw_arr_fit(history, project);
  return 1;
}

/* whether `note` (of a clip starting at at) sounds at tick */
static int sounds(const DAW_NOTE *note, int64_t at, int64_t tick) {
  return at + note->start <= tick && tick < at + note->start + note->length;
}

/* whether every note of a (at a0) sounding at tick has its double in b
 * (at b0), the same start on the timeline, length and pitch */
static int notes_in(const DAW_CLIP *a, int64_t a0, const DAW_CLIP *b,
                    int64_t b0, int64_t tick) {
  for (size_t i = 0; i < a->n_notes; i++) {
    const DAW_NOTE *note = &a->notes[i];
    if (!sounds(note, a0, tick)) {
      continue;
    }

    int found = 0;
    for (size_t j = 0; b && j < b->n_notes && !found; j++) {
      const DAW_NOTE *this_note = &b->notes[j];
      found = b0 + this_note->start == a0 + note->start &&
              this_note->length == note->length &&
              this_note->pitch == note->pitch;
    }

    if (!found) {
      return 0;
    }
  }

  return 1;
}

int daw_arr_take_used(const DAW_PROJECT *project, const DAW_TRACK *track,
                      const DAW_CLIP *clip, int64_t tick) {
  if (tick < clip->start || tick >= daw_clip_end(clip)) {
    return 0;
  }

  const int at = daw_arr_clip_at(track, tick);
  const DAW_CLIP *other_clip = at >= 0 ? track->clips[at] : NULL;

  if (clip->sample) {
    return other_clip && other_clip->sample == clip->sample &&
           other_clip->warp == clip->warp &&
           ((other_clip->fx ^ clip->fx) & DAW_CLIP_REVERSE) == 0 &&
           other_clip->bpm_milli == clip->bpm_milli &&
           daw_clip_tick_of(other_clip, &project->tempo, 0) ==
               daw_clip_tick_of(clip, &project->tempo, 0);
  }

  return other_clip &&
         notes_in(clip, clip->start, other_clip, other_clip->start, tick) &&
         notes_in(other_clip, other_clip->start, clip, clip->start, tick);
}

/* --- the tracks' edits --------------------------------------------------- */

/* whether track `idx` is inside track g (at any depth) */
static int inside(const DAW_PROJECT *project, int idx, int g) {
  for (int parent = project->tracks[idx]->parent, count = 0;
       parent >= 0 && count < 64;
       parent = project->tracks[parent]->parent, count++) {
    if (parent == g) {
      return 1;
    }
  }

  return 0;
}

int daw_arr_subtree_end(const DAW_PROJECT *project, int i) {
  int j = i;
  while (j + 1 < (int)project->n_tracks && inside(project, j + 1, i)) {
    j++;
  }

  return j;
}

/* a track just made (daw_track_add's place) moved to index at; 0 if it
 * couldn't be */
static int place(DAW_PROJECT *project, DAW_TRACK *track, size_t at) {
  const size_t from = (size_t)daw_track_index(project, track);
  if (at == from) {
    return 1;
  }

  daw_track_detach(project, from);
  if (!daw_track_attach(project, at, track)) {
    daw_track_free(track);
    return 0;
  }

  return 1;
}

int daw_arr_track_new(DAW_HISTORY *history, DAW_PROJECT *project, int after,
                      DAW_TRACK_KIND kind) {
  const int n_tracks = (int)project->n_tracks;
  after = after >= n_tracks ? n_tracks - 1 : after;
  /* after a return: after the last other track */
  const int first = (int)daw_project_first_return(project);
  after = after >= first ? first - 1 : after;
  const int parent = after >= 0 ? project->tracks[after]->parent : -1;
  const int at = after >= 0 ? daw_arr_subtree_end(project, after) + 1 : 0;
  char name[32];
  snprintf(name, sizeof name, "%d %s", at + 1,
           kind == DAW_TRACK_AUDIO ? "Audio" : "MIDI");
  DAW_TRACK *track = daw_track_add(
      project, name, kind == DAW_TRACK_AUDIO ? DAW_TRACK_AUDIO : DAW_TRACK_MIDI,
      parent);

  if (!track || !place(project, track, (size_t)at) ||
      !daw_edit_track_added(history, (size_t)at)) {
    return -1;
  }

  return at;
}

int daw_arr_group(DAW_HISTORY *history, DAW_PROJECT *project, int first,
                  int last) {
  if (first > last) {
    int x = first;
    first = last;
    last = x;
  }

  if (first < 0 || last >= (int)daw_project_first_return(project)) {
    return -1; /* returns aren't grouped */
  }

  const int parent = project->tracks[first]->parent;
  int end = daw_arr_subtree_end(project, last);

  for (int k = first; k <= end; k++) {
    const int peak = project->tracks[k]->parent;
    if (peak != parent && peak < first) {
      return -1; /* not one group's tracks */
    }

    const int end_at = daw_arr_subtree_end(project, k);
    end = end_at > end ? end_at : end;
  }

  DAW_TRACK *group_track =
      daw_track_add(project, "Group", DAW_TRACK_GROUP, parent);
  if (!group_track || !place(project, group_track, (size_t)first) ||
      !daw_edit_track_added(history, (size_t)first)) {
    return -1;
  }

  for (int k = first + 1; k <= end + 1; k++) {
    int *pk = &project->tracks[k]->parent;
    if (*pk == parent) {
      daw_edit_touch(history, pk, sizeof *pk);
      *pk = first;
    }
  }

  return first;
}

/* first..last's whole extent when they're one group's tracks, else -1 */
static int block_end(const DAW_PROJECT *project, int first, int last) {
  if (first < 0 || last >= (int)daw_project_first_return(project)) {
    return -1;
  }

  const int parent = project->tracks[first]->parent;
  int end = daw_arr_subtree_end(project, last);

  for (int k = first; k <= end; k++) {
    const int peak = project->tracks[k]->parent;
    if (peak != parent && peak < first) {
      return -1;
    }

    const int end_at = daw_arr_subtree_end(project, k);
    end = end_at > end ? end_at : end;
  }

  return end;
}

int daw_arr_tracks_move(DAW_HISTORY *history, DAW_PROJECT *project, int first,
                        int last, int to, int parent) {
  if (first > last) {
    const int x = first;
    first = last;
    last = x;
  }

  const int end = block_end(project, first, last);
  const int n_all = (int)daw_project_first_return(project);

  if (end < 0 || to < 0 || to > n_all || (to > first && to <= end) ||
      (parent >= first && parent <= end) || parent >= n_all) {
    return -1;
  }

  /* a place of that group's: before a child of its own, or past its last */
  const int stop =
      parent < 0 ? n_all : daw_arr_subtree_end(project, parent) + 1;
  if (to > stop || to <= parent ||
      (to < stop && project->tracks[to]->parent != parent)) {
    return -1;
  }

  const int parent0 = project->tracks[first]->parent;
  if ((to == first || to == end + 1) && parent == parent0) {
    return first;
  }

  const int n_tracks = (int)project->n_tracks;
  DAW_TRACK **order = malloc((size_t)n_tracks * sizeof *order);
  int *at = malloc((size_t)n_tracks * sizeof *at);

  if (!order || !at) {
    free(order);
    free(at);
    return -1;
  }

  int count = 0;
  int placed = -1;

  for (int i = 0; i <= n_tracks; i++) {
    if (i == to) {
      placed = count;
      for (int b = first; b <= end; b++) {
        at[b] = count;
        order[count++] = project->tracks[b];
      }
    }

    if (i < n_tracks && (i < first || i > end)) {
      at[i] = count;
      order[count++] = project->tracks[i];
    }
  }

  daw_edit_touch_array(history, &project->tracks, &project->n_tracks, NULL,
                       sizeof *project->tracks);
  for (int i = 0; i < n_tracks; i++) {
    DAW_TRACK *track = project->tracks[i];
    const int was = track->parent;
    const int now = i >= first && was == parent0 && i <= end ? parent : was;
    const int to_parent = now >= 0 ? at[now] : -1;

    if (to_parent != was) {
      daw_edit_touch(history, &track->parent, sizeof track->parent);
      track->parent = to_parent;
    }
  }

  memcpy(project->tracks, order, (size_t)n_tracks * sizeof *order);
  free(order);
  free(at);

  return placed;
}

/* inside a group that's also in which (ascending): it goes along */
static int goes_along(const DAW_PROJECT *project, const int *which,
                      size_t count, int i) {
  for (size_t k = 0; k < count && which[k] < i; k++) {
    if (daw_arr_subtree_end(project, which[k]) >= i) {
      return 1;
    }
  }

  return 0;
}

int daw_arr_tracks_siblings(const DAW_PROJECT *project, const int *which,
                            size_t count) {
  int have = 0;
  int parent = -1;

  for (size_t k = 0; k < count; k++) {
    if (goes_along(project, which, count, which[k])) {
      continue;
    }

    if (which[k] >= (int)daw_project_first_return(project)) {
      return 0; /* returns stay where they are */
    }

    const int peak = project->tracks[which[k]]->parent;
    if (have && peak != parent) {
      return 0;
    }

    have = 1;
    parent = peak;
  }

  return have;
}

/* those of which no selected group takes along, as pointers (a move changes
 * the indices after it), malloc'd; their count in *total */
static DAW_TRACK **roots_of(const DAW_PROJECT *project, const int *which,
                            size_t count, size_t *total) {
  DAW_TRACK **roots = malloc(count * sizeof(*roots));
  *total = 0;

  for (size_t k = 0; roots && k < count; k++) {
    if (!goes_along(project, which, count, which[k])) {
      roots[(*total)++] = project->tracks[which[k]];
    }
  }

  return roots;
}

static int index_of(const DAW_PROJECT *project, const DAW_TRACK *track) {
  for (int i = 0; i < (int)project->n_tracks; i++) {
    if (project->tracks[i] == track) {
      return i;
    }
  }

  return -1;
}

int daw_arr_tracks_gather(DAW_HISTORY *history, DAW_PROJECT *project,
                          const int *which, size_t count, int *first,
                          int *last) {
  size_t len = 0;
  DAW_TRACK **roots = daw_arr_tracks_siblings(project, which, count)
                          ? roots_of(project, which, count, &len)
                          : NULL;

  if (!roots) {
    return 0;
  }

  const int parent = roots[0]->parent;
  int ok = 1;
  int at = -1;
  int prev = -1;

  for (size_t k = 0; ok && k < len; k++) {
    at = index_of(project, roots[k]);
    if (k == 0) {
      *first = at;
    }

    else if (at != prev + 1) {
      at = daw_arr_tracks_move(history, project, at, at, prev + 1, parent);
      ok = at >= 0;
    }

    prev = ok ? daw_arr_subtree_end(project, at) : prev;
    *last = at;
  }

  free(roots);
  return ok;
}

/* the group first, the first track in it, the others moved in after: a track
 * added after the track list's touched would come back twice on a redo */
int daw_arr_tracks_group(DAW_HISTORY *history, DAW_PROJECT *project,
                         const int *which, size_t count) {
  size_t len = 0;
  DAW_TRACK **roots = daw_arr_tracks_siblings(project, which, count)
                          ? roots_of(project, which, count, &len)
                          : NULL;

  if (!roots) {
    return -1;
  }

  const int at = daw_arr_group(history, project, index_of(project, roots[0]),
                               index_of(project, roots[0]));
  int ok = at >= 0;

  for (size_t k = 1; ok && k < len; k++) {
    const int i = index_of(project, roots[k]);
    ok = daw_arr_tracks_move(history, project, i, i,
                             daw_arr_subtree_end(project, at) + 1, at) >= 0;
  }

  free(roots);
  return ok ? at : -1;
}

int daw_arr_tracks_step(DAW_HISTORY *history, DAW_PROJECT *project, int first,
                        int last, int dir) {
  if (first > last) {
    const int x = first;
    first = last;
    last = x;
  }

  const int end = block_end(project, first, last);
  if (end < 0) {
    return -1;
  }

  const int parent = project->tracks[first]->parent;
  if (dir < 0) {
    int prev = first - 1;
    while (prev >= 0 && prev != parent &&
           project->tracks[prev]->parent != parent) {
      prev--; /* up out of the sibling above's insides */
    }

    if (prev < 0) {
      return first;
    }

    return prev == parent
               ? daw_arr_tracks_move(history, project, first, last, parent,
                                     project->tracks[parent]->parent)
               : daw_arr_tracks_move(history, project, first, last, prev,
                                     parent);
  }

  const int stop = parent < 0 ? (int)daw_project_first_return(project)
                              : daw_arr_subtree_end(project, parent) + 1;
  if (end + 1 >= stop) {
    return parent < 0 ? first
                      : daw_arr_tracks_move(history, project, first, last, stop,
                                            project->tracks[parent]->parent);
  }

  return daw_arr_tracks_move(history, project, first, last,
                             daw_arr_subtree_end(project, end + 1) + 1, parent);
}

int daw_arr_track_delete(DAW_HISTORY *history, DAW_PROJECT *project, int first,
                         int last) {
  if (first > last) {
    int x = first;
    first = last;
    last = x;
  }

  if (first < 0 || last >= (int)project->n_tracks) {
    return 0;
  }

  int end = last;
  for (int k = first; k <= end; k++) {
    const int end_at = daw_arr_subtree_end(project, k);
    end = end_at > end ? end_at : end;
  }

  int gone = 0;
  for (int k = end; k >= first; k--) {
    const int ret = daw_return_order(project, k);
    if (ret >= 0) {
      /* every send after it one return down, its own gone */
      for (size_t i = 0; i < project->n_tracks; i++) {
        float *send = project->tracks[i]->chain.mixer.send;
        daw_edit_touch(history, send, sizeof(float) * DAW_SENDS);
        memmove(&send[ret], &send[ret + 1],
                sizeof(float) * (size_t)(DAW_SENDS - 1 - ret));
        send[DAW_SENDS - 1] = 0.0f;
      }
    }

    gone += daw_edit_track_remove(history, (size_t)k);
  }

  return gone;
}

int daw_arr_return_new(DAW_HISTORY *history, DAW_PROJECT *project) {
  DAW_TRACK *return_track =
      daw_track_add(project, "Return", DAW_TRACK_RETURN, -1);
  if (!return_track) {
    return -1;
  }

  const size_t at = project->n_tracks - 1;
  return daw_edit_track_added(history, at) ? (int)at : -1;
}

/* --- flatten and bounce (d9f) --------------------------------------------- */

#define PART_QUIET 1e-5f
#define PARTS_MAX 4096

typedef struct {
  int64_t a, b; /* ticks */
} SPAN;

static int span_cmp(const void *x, const void *y) {
  const SPAN *a = x;
  const SPAN *b = y;
  return a->a < b->a ? -1 : a->a > b->a;
}

/* the frame past the last loud one in [from, to) by `sample`'s peaks (to when
 * it has none: kept whole), from when it's all quiet */
static int64_t last_loud(const DAW_SAMPLE *sample, int64_t from, int64_t to) {
  if (!sample->peaks || !sample->peaks->v[0]) {
    return to;
  }

  const float *values = sample->peaks->v[0];
  const int64_t count = (int64_t)sample->peaks->n[0];
  int64_t part = (to + DAW_PEAK_BASE - 1) / DAW_PEAK_BASE;
  const int64_t k0 = from / DAW_PEAK_BASE;

  part = part > count ? count : part;
  while (part > k0) {
    part--;
    if (values[2 * part] <= -PART_QUIET || values[2 * part + 1] >= PART_QUIET) {
      const int64_t end = (part + 1) * DAW_PEAK_BASE;
      return end < to ? end : to;
    }
  }

  return from;
}

/* the first tick at or after `frame` */
static int64_t tick_up(const DAW_TEMPO_MAP *tempo_map, int64_t frame) {
  int64_t tick = daw_tempo_map_tick(tempo_map, frame);
  while (daw_tempo_map_frame(tempo_map, tick) < frame) {
    tick++;
  }

  return tick;
}

size_t daw_arr_render_parts(const DAW_PROJECT *project, int i,
                            const DAW_SAMPLE *sample, int64_t frames,
                            DAW_ARR_PART *out, size_t cap) {
  const DAW_TEMPO_MAP *tempo_map = &project->tempo;
  const int last = daw_arr_subtree_end(project, i);
  size_t count = 0;
  size_t room = 16;
  SPAN *span = malloc(room * sizeof *span);

  for (int k = i; span && k <= last; k++) {
    const DAW_TRACK *track = project->tracks[k];
    for (size_t c = 0; span && c < track->n_clips; c++) {
      if (count == room) {
        SPAN *grown = realloc(span, (room *= 2) * sizeof *span);
        if (!grown) {
          free(span);
          span = NULL;
          break;
        }

        span = grown;
      }

      span[count++] =
          (SPAN){track->clips[c]->start, daw_clip_end(track->clips[c])};
    }
  }

  if (!span) {
    return 0;
  }

  qsort(span, count, sizeof *span, span_cmp);
  size_t runs = 0;

  for (size_t k = 0; k < count; k++) {
    /* runs: overlapping or touching */
    if (runs && span[k].a <= span[runs - 1].b) {
      span[runs - 1].b =
          span[k].b > span[runs - 1].b ? span[k].b : span[runs - 1].b;
    }

    else {
      span[runs++] = span[k];
    }
  }

  if (!runs) {
    /* nothing played: what's loud in it, from the start */
    const int64_t end = last_loud(sample, 0, frames);
    if (end > 0 && cap) {
      out[0] = (DAW_ARR_PART){0, tick_up(tempo_map, end), 0};
      free(span);
      return 1;
    }
  }

  size_t got = 0;
  for (size_t k = 0; k < runs && got < cap; k++) {
    const int64_t a = span[k].a < 0 ? 0 : span[k].a;
    const int64_t frame = daw_tempo_map_frame(tempo_map, a);
    const int64_t frame_at = daw_tempo_map_frame(tempo_map, span[k].b);

    if (frame >= frames) {
      break;
    }

    const int64_t limit =
        k + 1 < runs ? daw_tempo_map_frame(tempo_map, span[k + 1].a) : frames;
    int64_t frame_end =
        last_loud(sample, frame_at < limit ? frame_at : limit, limit);

    frame_end = frame_end > frame_at ? frame_end : frame_at;
    frame_end = frame_end < frames ? frame_end : frames;
    int64_t tick_end = tick_up(tempo_map, frame_end);

    if (k + 1 < runs && tick_end > span[k + 1].a) {
      tick_end = span[k + 1].a;
    }

    if (tick_end > a) {
      out[got++] = (DAW_ARR_PART){a, tick_end - a, frame};
    }
  }

  free(span);
  return got;
}

int daw_arr_place_parts(DAW_HISTORY *history, DAW_PROJECT *project,
                        DAW_TRACK *track, const DAW_SAMPLE *sample,
                        const DAW_ARR_PART *parts, size_t count) {
  for (size_t k = 0; k < count; k++) {
    DAW_CLIP *clip =
        daw_arr_new_audio_part(history, project, track, parts[k].start,
                               parts[k].length, sample, parts[k].offset);
    if (!clip) {
      return 0;
    }

    clip->fade_in = clip->fade_out = 0; /* the file's frames back to back */
  }

  return 1;
}

int daw_arr_flatten(DAW_HISTORY *history, DAW_PROJECT *project, int i) {
  DAW_TRACK *track =
      i >= 0 && (size_t)i < project->n_tracks ? project->tracks[i] : NULL;
  if (!track || !track->frozen) {
    return 0;
  }

  DAW_ARR_PART *parts = malloc(PARTS_MAX * sizeof *parts);
  if (!parts) {
    return 0;
  }

  const DAW_SAMPLE *sample = track->frozen;
  const size_t len = daw_arr_render_parts(
      project, i, sample, track->frozen_frames, parts, PARTS_MAX);
  int ok = 1;

  while (ok && track->n_takes) {
    ok = daw_edit_take_remove(history, track, track->n_takes - 1);
  }

  while (ok && track->n_clips) {
    ok = daw_edit_clip_remove(history, track, track->n_clips - 1);
  }

  while (ok && track->chain.n_devices) {
    ok = daw_edit_remove(history, &track->chain, track->chain.n_devices - 1);
  }

  if (ok) {
    daw_edit_touch(history, &track->kind, sizeof track->kind);
    daw_edit_touch(history, &track->frozen, sizeof track->frozen);
    daw_edit_touch(history, &track->frozen_frames, sizeof track->frozen_frames);
    track->kind = DAW_TRACK_AUDIO;
    track->frozen = NULL;
    track->frozen_frames = 0;
    ok = daw_arr_place_parts(history, project, track, sample, parts, len);
  }

  free(parts);
  return ok;
}

int daw_arr_bounce(DAW_HISTORY *history, DAW_PROJECT *project, int i,
                   const DAW_SAMPLE *sample, int64_t frames) {
  if (i < 0 || (size_t)i >= project->n_tracks) {
    return -1;
  }

  DAW_ARR_PART *parts = malloc(PARTS_MAX * sizeof *parts);
  if (!parts) {
    return -1;
  }

  const size_t frame_count =
      daw_arr_render_parts(project, i, sample, frames, parts, PARTS_MAX);
  const DAW_TRACK *src = project->tracks[i];
  char name[300];
  snprintf(name, sizeof name, "%s bounce", src->name);
  const DAW_MIXER mixer = src->chain.mixer;
  const int at = daw_arr_track_new(history, project, i, DAW_TRACK_AUDIO);
  DAW_TRACK *track = at >= 0 ? project->tracks[at] : NULL;
  int ok = track && daw_edit_name(history, &track->name, name);

  if (ok) {
    track->chain.mixer.volume = mixer.volume;
    track->chain.mixer.pan = mixer.pan;
    ok = daw_arr_place_parts(history, project, track, sample, parts,
                             frame_count);
  }

  free(parts);
  return ok ? at : -1;
}
