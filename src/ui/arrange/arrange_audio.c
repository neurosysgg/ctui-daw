#include "arrange_internal.h"
#include "engine/clips.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* --- audio clips: a stretch of a sample, its offset in frames --------- */

/* the declick a cut edge gets (Ableton's fades on clip edges) */
int64_t daw_arr_declick(const DAW_PROJECT *project) {
  return (int64_t)project->rate * DAW_CLIP_FADE_MS / 1000;
}

/* to playing from's audio as it sounds at tick `at` on the timeline:
 * the same sample, gain and fades, its offset there */
void daw_arr_audio_from(const DAW_PROJECT *project, DAW_CLIP *to,
                        const DAW_CLIP *from, int64_t at) {
  to->sample = from->sample;
  to->gain = from->gain;
  to->fade_in = from->fade_in;
  to->fade_out = from->fade_out;
  to->curve_in = from->curve_in;
  to->curve_out = from->curve_out;
  to->warp = from->warp;
  to->tonal = from->tonal;
  to->transpose = from->transpose;
  to->formants = from->formants;
  to->fx = from->fx;
  to->bpm_milli = from->bpm_milli;
  to->offset = daw_clip_offset_at(from, &project->tempo, at);
  daw_arr_copy_markers(to, from, at - from->start);
}

/* to holds from's insides from tick `at` of the timeline on (from's
 * start: all of it) -- the notes from there, moved as far, or the audio
 * playing there */
static int copy_body(const DAW_PROJECT *project, DAW_CLIP *to,
                     const DAW_CLIP *from, int64_t at, int64_t shift) {
  to->muted = from->muted;
  memcpy(to->name, from->name, sizeof to->name);
  to->color = from->color;

  if (from->sample) {
    daw_arr_audio_from(project, to, from, at);
    return 1;
  }

  /* from its start: every note, the hidden ones before it too */
  return daw_arr_copy_midi(to, from,
                           at == from->start ? INT64_MIN : at - from->start,
                           INT64_MAX, shift);
}

/* the earliest start `clip`'s audio can be trimmed out to (its offset 0), and
 * the furthest end (the sample's last frame); a MIDI clip's: none */
static int64_t audio_first(const DAW_PROJECT *project, const DAW_CLIP *clip) {
  if (!clip->sample) {
    return INT64_MIN;
  }

  const int64_t tick = daw_clip_tick_of(clip, &project->tempo, 0);
  return tick > 0 ? tick : 0;
}

static int64_t audio_last(const DAW_PROJECT *project, const DAW_CLIP *clip) {
  if (!clip->sample || !clip->sample->total) {
    return INT64_MAX;
  }

  return daw_clip_tick_of(clip, &project->tempo, (int64_t)clip->sample->total);
}

/* `clip` keeps the notes and SysEx starting before `before` and its lanes up
 * to it (touched first; out of memory, its lanes whole: what's past its end
 * is never played) */
static void keep_before(DAW_HISTORY *history, DAW_CLIP *clip, int64_t before) {
  daw_arr_touch_clip(history, clip);
  daw_clip_ctl_keep_before(clip, before);
  daw_clip_sysex_keep_before(clip, before);
  size_t count = 0;

  for (size_t i = 0; i < clip->n_notes; i++) {
    if (clip->notes[i].start < before) {
      clip->notes[count++] = clip->notes[i];
    }
  }

  clip->n_notes = count;
}

/* `clip`'s start to tick, its notes (its audio) where they were on the
 * timeline */
static void shift_start(DAW_HISTORY *history, const DAW_PROJECT *project,
                        DAW_CLIP *clip, int64_t tick) {
  daw_arr_touch_clip(history, clip);
  const int64_t delta = tick - clip->start;
  const int64_t end = daw_clip_end(clip);

  for (size_t i = 0; i < clip->n_notes; i++) {
    clip->notes[i].start -= delta;
  }

  for (size_t i = 0; i < clip->n_ctls; i++) {
    clip->ctls[i].tick -= delta;
  }

  for (size_t i = 0; i < clip->n_sysex; i++) {
    clip->sysex[i].tick -= delta;
  }

  if (clip->sample) {
    clip->offset = daw_clip_offset_at(clip, &project->tempo, tick);
    for (size_t i = 0; i < clip->n_markers; i++) {
      clip->markers[i].tick -= delta; /* where they were on the timeline */
    }
  }

  clip->start = tick;
  clip->length = end - tick;
}

int daw_arr_clear(DAW_HISTORY *history, DAW_PROJECT *project, DAW_TRACK *track,
                  int64_t a, int64_t b, const DAW_CLIP *keep) {
  if (b <= a) {
    return 1;
  }

  /* from the end: a clip taken out moves only the ones after it, a tail
   * split off goes after them all */
  for (size_t k = track->n_clips; k-- > 0;) {
    DAW_CLIP *clip = track->clips[k];
    const int64_t start = clip->start;
    const int64_t end = daw_clip_end(clip);

    if (clip == keep || end <= a || start >= b) {
      continue;
    }

    if (start >= a && end <= b) {
      if (!daw_edit_clip_remove(history, track, k)) {
        return 0;
      }
    }

    else if (start < a && end > b) {
      DAW_CLIP *tail = daw_arr_add_clip(history, track, b, end - b);
      if (!tail || !copy_body(project, tail, clip, b, b - start)) {
        return 0;
      }

      keep_before(history, clip, a - start);
      clip->length = a - start;

      if (clip->sample) {
        clip->fade_out = tail->fade_in = daw_arr_declick(project);
        clip->curve_out = tail->curve_in = 0.0f; /* a declick's: linear */
      }
    }

    else if (start < a) {
      daw_arr_touch_clip(history, clip);
      clip->length = a - start;
      clip->fade_out = clip->sample ? daw_arr_declick(project) : clip->fade_out;
      clip->curve_out = clip->sample ? 0.0f : clip->curve_out;
    }

    else {
      shift_start(history, project, clip, b);
      clip->fade_in = clip->sample ? daw_arr_declick(project) : clip->fade_in;
      clip->curve_in = clip->sample ? 0.0f : clip->curve_in;
    }
  }

  return 1;
}

void daw_arr_fit(DAW_HISTORY *history, DAW_PROJECT *project) {
  int64_t end = project->length;
  for (size_t i = 0; i < project->n_tracks; i++) {
    const DAW_TRACK *track = project->tracks[i];
    for (size_t k = 0; k < track->n_clips; k++) {
      const int64_t end_at = daw_clip_end(track->clips[k]);
      end = end_at > end ? end_at : end;
    }
  }

  if (end != project->length) {
    daw_edit_touch(history, &project->length, sizeof project->length);
    project->length = end;
  }
}

DAW_CLIP *daw_arr_move(DAW_HISTORY *history, DAW_PROJECT *project,
                       DAW_TRACK *from, DAW_CLIP *clip, DAW_TRACK *to,
                       int64_t start) {
  const int at = daw_arr_clip_index(from, clip);
  if (!daw_arr_fits(to, clip) || at < 0) {
    return NULL;
  }

  start = start < 0 ? 0 : start;
  DAW_CLIP *now = clip;

  if (to == from) {
    daw_arr_touch_clip(history, clip);
    clip->start = start;
  }

  else {
    now = daw_arr_add_clip(history, to, start, clip->length);
    if (!now || !copy_body(project, now, clip, clip->start, 0) ||
        !daw_edit_clip_remove(history, from, (size_t)at)) {
      return NULL;
    }
  }

  if (!daw_arr_clear(history, project, to, start, start + now->length, now)) {
    return NULL;
  }

  daw_arr_fit(history, project);
  return now;
}

int daw_arr_trim_start(DAW_HISTORY *history, DAW_PROJECT *project,
                       DAW_TRACK *track, DAW_CLIP *clip, int64_t tick) {
  const int64_t was = clip->start;
  const int64_t end = daw_clip_end(clip);
  const int64_t first = audio_first(project, clip);

  tick = tick >= end ? end - 1 : tick;
  tick = tick < first ? first : tick; /* not before the sample's start */
  tick = tick < 0 ? 0 : tick;

  if (tick == was) {
    return 0;
  }

  shift_start(history, project, clip, tick);
  return tick > was || daw_arr_clear(history, project, track, tick, was, clip);
}

int daw_arr_trim_end(DAW_HISTORY *history, DAW_PROJECT *project,
                     DAW_TRACK *track, DAW_CLIP *clip, int64_t tick) {
  const int64_t was = daw_clip_end(clip);
  const int64_t last = audio_last(project, clip);

  tick = tick > last ? last : tick; /* not past the sample's end */
  tick = tick <= clip->start ? clip->start + 1 : tick;

  if (tick == was) {
    return 0;
  }

  daw_arr_touch_clip(history, clip);
  clip->length = tick - clip->start;

  if (tick > was && !daw_arr_clear(history, project, track, was, tick, clip)) {
    return 0;
  }

  daw_arr_fit(history, project);
  return 1;
}

DAW_CLIP *daw_arr_split(DAW_HISTORY *history, DAW_PROJECT *project,
                        DAW_TRACK *track, DAW_CLIP *clip, int64_t tick) {
  const int64_t end = daw_clip_end(clip);
  const int64_t rel = tick - clip->start;

  if (tick <= clip->start || tick >= end) {
    return NULL;
  }

  DAW_CLIP *tail = daw_arr_add_clip(history, track, tick, end - tick);
  if (!tail || !copy_body(project, tail, clip, tick, rel)) {
    return NULL;
  }

  keep_before(history, clip, rel);
  clip->length = rel;

  if (clip->sample) {
    clip->fade_out = tail->fade_in = daw_arr_declick(project);
    clip->curve_out = tail->curve_in = 0.0f; /* a declick's: linear */
  }

  return tail;
}

DAW_CLIP *daw_arr_paste(DAW_HISTORY *history, DAW_PROJECT *project,
                        DAW_TRACK *track, const DAW_CLIP *src, int64_t start) {
  if (!daw_arr_fits(track, src)) {
    return NULL;
  }

  start = start < 0 ? 0 : start;
  DAW_CLIP *clip = daw_arr_add_clip(history, track, start, src->length);

  if (!clip || !copy_body(project, clip, src, src->start, 0) ||
      !daw_arr_clear(history, project, track, start, start + src->length,
                     clip)) {
    return NULL;
  }

  daw_arr_fit(history, project);
  return clip;
}

DAW_CLIP *daw_arr_duplicate(DAW_HISTORY *history, DAW_PROJECT *project,
                            DAW_TRACK *track, DAW_CLIP *clip) {
  return daw_arr_paste(history, project, track, clip, daw_clip_end(clip));
}

DAW_CLIP *daw_arr_clip_copy(const DAW_CLIP *clip) {
  DAW_CLIP *other_clip = calloc(1, sizeof(*other_clip));
  if (!other_clip) {
    return NULL;
  }

  other_clip->start = clip->start;
  other_clip->length = clip->length;
  other_clip->sample = clip->sample;
  other_clip->offset = clip->offset;
  other_clip->gain = clip->gain;
  other_clip->fade_in = clip->fade_in;
  other_clip->fade_out = clip->fade_out;
  other_clip->curve_in = clip->curve_in;
  other_clip->curve_out = clip->curve_out;
  other_clip->warp = clip->warp;
  other_clip->tonal = clip->tonal;
  other_clip->transpose = clip->transpose;
  other_clip->formants = clip->formants;
  other_clip->fx = clip->fx;
  other_clip->bpm_milli = clip->bpm_milli;
  other_clip->muted = clip->muted;
  memcpy(other_clip->name, clip->name, sizeof other_clip->name);
  other_clip->color = clip->color;

  if (!daw_arr_copy_midi(other_clip, clip, INT64_MIN, INT64_MAX, 0) ||
      !daw_arr_copy_markers(other_clip, clip, 0)) {
    daw_clip_free(other_clip);
    return NULL;
  }

  return other_clip;
}

DAW_CLIP *daw_arr_new_clip(DAW_HISTORY *history, DAW_PROJECT *project,
                           DAW_TRACK *track, int64_t start, int64_t length) {
  if (track->kind != DAW_TRACK_MIDI || length <= 0) {
    return NULL;
  }

  start = start < 0 ? 0 : start;
  DAW_CLIP *clip = daw_arr_add_clip(history, track, start, length);

  if (!clip ||
      !daw_arr_clear(history, project, track, start, start + length, clip)) {
    return NULL;
  }

  daw_arr_fit(history, project);
  return clip;
}

DAW_CLIP *daw_arr_new_audio(DAW_HISTORY *history, DAW_PROJECT *project,
                            DAW_TRACK *track, int64_t start,
                            const DAW_SAMPLE *sample) {
  if (track->kind != DAW_TRACK_AUDIO || !sample->total) {
    return NULL;
  }

  start = start < 0 ? 0 : start;
  const int64_t frame =
      daw_tempo_map_frame(&project->tempo, start) + (int64_t)sample->total;
  int64_t length = daw_tempo_map_tick(&project->tempo, frame) - start;
  length = length < 1 ? 1 : length;
  DAW_CLIP *clip = daw_arr_add_clip(history, track, start, length);

  if (!clip) {
    return NULL;
  }

  clip->sample = sample;
  clip->fade_in = clip->fade_out = daw_arr_declick(project);
  /* a loop warped (d7, Ableton's default): its BPM guessed from its
   * length, which then is whole beats of the song's */
  clip->bpm_milli = daw_clip_guess_bpm(sample->total, sample->rate);

  if (clip->bpm_milli) {
    clip->warp = 1;
    clip->length =
        daw_clip_tick_of(clip, &project->tempo, (int64_t)sample->total) - start;
    clip->length = clip->length < 1 ? 1 : clip->length;
    length = clip->length;
  }

  if (!daw_arr_clear(history, project, track, start, start + length, clip)) {
    return NULL;
  }

  daw_arr_fit(history, project);
  return clip;
}

DAW_CLIP *daw_arr_new_audio_part(DAW_HISTORY *history, DAW_PROJECT *project,
                                 DAW_TRACK *track, int64_t start,
                                 int64_t length, const DAW_SAMPLE *sample,
                                 int64_t offset) {
  if (track->kind != DAW_TRACK_AUDIO || length < 1 || start < 0 || offset < 0) {
    return NULL;
  }

  DAW_CLIP *clip = daw_arr_add_clip(history, track, start, length);
  if (!clip) {
    return NULL;
  }

  clip->sample = sample;
  clip->offset = offset;
  clip->fade_in = clip->fade_out = daw_arr_declick(project);

  if (!daw_arr_clear(history, project, track, start, start + length, clip)) {
    return NULL;
  }

  daw_arr_fit(history, project);
  return clip;
}

/* --- warp markers (d7b) --------------------------------------------------- */

/* `clip`'s offset kept as what its markers play at its start */
static void marker_offset(const DAW_PROJECT *project, DAW_CLIP *clip) {
  clip->offset = daw_clip_offset_at(clip, &project->tempo, clip->start);
}

int daw_arr_marker_add(DAW_HISTORY *history, const DAW_PROJECT *project,
                       DAW_CLIP *clip, int64_t tick) {
  if (!clip->sample || !clip->warp || !clip->bpm_milli) {
    return -1;
  }

  const int64_t frame = daw_clip_offset_at(clip, &project->tempo, tick);
  daw_edit_touch_array(history, &clip->markers, &clip->n_markers,
                       &clip->cap_markers, sizeof(*clip->markers));
  return daw_clip_marker_add(clip, tick - clip->start, frame);
}

int64_t daw_arr_marker_move(DAW_HISTORY *history, const DAW_PROJECT *project,
                            DAW_CLIP *clip, size_t i, int64_t tick) {
  if (i >= clip->n_markers) {
    return INT64_MIN;
  }

  int64_t u = tick - clip->start;
  /* between its neighbours, a tick off each */
  if (i > 0 && u <= clip->markers[i - 1].tick) {
    u = clip->markers[i - 1].tick + 1;
  }

  if (i + 1 < clip->n_markers && u >= clip->markers[i + 1].tick) {
    u = clip->markers[i + 1].tick - 1;
  }

  if (u != clip->markers[i].tick) {
    daw_edit_touch_array(history, &clip->markers, &clip->n_markers,
                         &clip->cap_markers, sizeof(*clip->markers));
    daw_edit_touch(history, &clip->offset, sizeof clip->offset);
    clip->markers[i].tick = u;
    marker_offset(project, clip);
  }

  return clip->start + clip->markers[i].tick;
}

int daw_arr_marker_delete(DAW_HISTORY *history, const DAW_PROJECT *project,
                          DAW_CLIP *clip, size_t i) {
  if (i >= clip->n_markers) {
    return 0;
  }

  daw_edit_touch_array(history, &clip->markers, &clip->n_markers,
                       &clip->cap_markers, sizeof(*clip->markers));
  daw_edit_touch(history, &clip->offset, sizeof clip->offset);
  daw_clip_marker_remove(clip, i);
  marker_offset(project, clip);

  return 1;
}

/* --- reversing ---------------------------------------------------------- */

int daw_arr_clip_reverse(DAW_HISTORY *history, const DAW_PROJECT *project,
                         DAW_CLIP *clip) {
  if (!clip->sample || !clip->sample->total) {
    return 0;
  }

  const int64_t total = (int64_t)clip->sample->total;
  int64_t last = daw_clip_offset_at(clip, &project->tempo, daw_clip_end(clip));

  last = last > total ? total : last;
  daw_arr_touch_clip(history, clip);

  /* the mirror's frames, the same stretch end to end */
  for (size_t a = 0, b = clip->n_markers; a < b; a++) {
    const size_t end = --b;
    const DAW_WARP_MARKER x = clip->markers[a];
    const DAW_WARP_MARKER y = clip->markers[end];

    clip->markers[a] =
        (DAW_WARP_MARKER){clip->length - y.tick, total - y.frame};
    clip->markers[end] =
        (DAW_WARP_MARKER){clip->length - x.tick, total - x.frame};
  }

  clip->fx ^= DAW_CLIP_REVERSE;
  clip->offset = total - last;

  if (clip->n_markers) {
    marker_offset(project, clip);
  }

  return 1;
}

void daw_arr_clip_span(const DAW_PROJECT *project, const DAW_CLIP *clip,
                       int64_t *first, int64_t *last) {
  const int64_t total = clip->sample && clip->sample->total
                            ? (int64_t)clip->sample->total
                            : INT64_MAX;
  int64_t at = daw_clip_offset_at(clip, &project->tempo, daw_clip_end(clip));

  at = at > total ? total : at;
  *first = clip->offset;
  *last = at > *first ? at : *first + 1;
}

int daw_arr_clip_start(DAW_HISTORY *history, DAW_PROJECT *project,
                       DAW_TRACK *track, DAW_CLIP *clip, int64_t frame) {
  if (!clip->sample) {
    return 0;
  }

  int64_t first;
  int64_t last;
  daw_arr_clip_span(project, clip, &first, &last);
  frame = frame >= last ? last - 1 : frame;
  /* not before the file's first frame -- or, a warped clip that starts
   * before it already (silence first), before where it starts now */
  const int64_t low = first < 0 ? first : 0;

  frame = frame < low ? low : frame;
  if (frame == first) {
    return 0;
  }

  const DAW_TEMPO_MAP *tempo_map = &project->tempo;
  const int64_t end = daw_clip_end(clip);

  daw_arr_touch_clip(history, clip);
  if (clip->warp && clip->n_markers) {
    /* its audio slid along under it: the markers by the ticks that
     * bring frame to its start */
    const int64_t delta =
        daw_clip_tick_of(clip, tempo_map, frame) - clip->start;
    for (size_t i = 0; i < clip->n_markers; i++) {
      clip->markers[i].tick -= delta;
    }

    marker_offset(project, clip);
  }

  else {
    clip->offset = frame;
  }

  int64_t stop = daw_clip_tick_of(clip, tempo_map, last);
  stop = stop <= clip->start ? clip->start + 1 : stop;
  clip->length = stop - clip->start;

  if (stop > end && !daw_arr_clear(history, project, track, end, stop, clip)) {
    return 0;
  }

  daw_arr_fit(history, project);
  return 1;
}

int daw_arr_clip_stop(DAW_HISTORY *history, DAW_PROJECT *project,
                      DAW_TRACK *track, DAW_CLIP *clip, int64_t frame) {
  if (!clip->sample) {
    return 0;
  }

  return daw_arr_trim_end(history, project, track, clip,
                          daw_clip_tick_of(clip, &project->tempo, frame));
}

int daw_arr_clip_crop(DAW_HISTORY *history, const DAW_PROJECT *project,
                      DAW_CLIP *clip, const DAW_SAMPLE *to, int64_t first) {
  if (!clip->sample || !to || !to->total) {
    return 0;
  }

  (void)project;
  /* normalized: to the old file's loudest, the gain makes up the change */
  const float was = clip->sample->peak;
  const float now = to->peak;

  daw_arr_touch_clip(history, clip);
  /* the pointer itself */
  daw_edit_touch(history, &clip->sample, sizeof(const DAW_SAMPLE *));

  if ((clip->fx & DAW_CLIP_NORMALIZE) && was > 1e-5f && now > 1e-5f) {
    clip->gain += 20.0f * log10f(now / was);
  }

  clip->sample = to;
  clip->offset -= first;

  for (size_t i = 0; i < clip->n_markers; i++) {
    clip->markers[i].frame -= first;
  }

  return 1;
}

int daw_arr_delete(DAW_HISTORY *history, DAW_TRACK *track, DAW_CLIP *clip) {
  const int at = daw_arr_clip_index(track, clip);
  return at >= 0 && daw_edit_clip_remove(history, track, (size_t)at);
}

/* --- take lanes ----------------------------------------------------------- */

DAW_TRACK *daw_arr_take_new(DAW_HISTORY *history, DAW_TRACK *track) {
  int most = 0;
  for (size_t k = 0; k < track->n_takes; k++) {
    int count;
    if (sscanf(track->takes[k]->name, "Take %d", &count) == 1 && count > most) {
      most = count;
    }
  }

  char name[32];
  snprintf(name, sizeof name, "Take %d", most + 1);
  DAW_TRACK *other_track = daw_take_add(track, name);

  return other_track && daw_edit_take_added(history, track, track->n_takes - 1)
             ? other_track
             : NULL;
}

int daw_arr_take_delete(DAW_HISTORY *history, DAW_TRACK *track, size_t idx) {
  return daw_edit_take_remove(history, track, idx);
}

int daw_arr_comp(DAW_HISTORY *history, DAW_PROJECT *project, DAW_TRACK *track,
                 const DAW_TRACK *lane, int64_t a, int64_t b) {
  if (b <= a) {
    return 1;
  }

  if (!daw_arr_clear(history, project, track, a, b, NULL)) {
    return 0;
  }

  for (size_t i = 0; i < lane->n_clips; i++) {
    const DAW_CLIP *clip = lane->clips[i];
    const int64_t start = clip->start;
    const int64_t end = daw_clip_end(clip);
    const int64_t x = a > start ? a : start;
    const int64_t y = b < end ? b : end;

    if (y <= x) {
      continue;
    }

    DAW_CLIP *other_clip = daw_arr_add_clip(history, track, x, y - x);
    if (!other_clip) {
      return 0;
    }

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
      return 0;
    }
  }

  daw_arr_fit(history, project);
  return 1;
}
