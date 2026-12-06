#include "arrange_internal.h"
#include "engine/clips.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* --- audio clips: a stretch of a sample, its offset in frames --------- */

/* the declick a cut edge gets (Ableton's fades on clip edges) */
int64_t daw_arr_declick(const DAW_PROJECT *p) {
  return (int64_t)p->rate * DAW_CLIP_FADE_MS / 1000;
}

/* to playing from's audio as it sounds at tick `at` on the timeline:
 * the same sample, gain and fades, its offset there */
void daw_arr_audio_from(const DAW_PROJECT *p, DAW_CLIP *to,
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
  to->offset = daw_clip_offset_at(from, &p->tempo, at);
  daw_arr_copy_markers(to, from, at - from->start);
}

/* to holds from's insides from tick `at` of the timeline on (from's
 * start: all of it) -- the notes from there, moved as far, or the audio
 * playing there */
static int copy_body(const DAW_PROJECT *p, DAW_CLIP *to, const DAW_CLIP *from,
                     int64_t at, int64_t shift) {
  to->muted = from->muted;
  memcpy(to->name, from->name, sizeof to->name);
  to->color = from->color;
  if (from->sample) {
    daw_arr_audio_from(p, to, from, at);
    return 1;
  }
  /* from its start: every note, the hidden ones before it too */
  return daw_arr_copy_midi(to, from,
                           at == from->start ? INT64_MIN : at - from->start,
                           INT64_MAX, shift);
}

/* the earliest start c's audio can be trimmed out to (its offset 0), and
 * the furthest end (the sample's last frame); a MIDI clip's: none */
static int64_t audio_first(const DAW_PROJECT *p, const DAW_CLIP *c) {
  if (!c->sample) {
    return INT64_MIN;
  }
  const int64_t t = daw_clip_tick_of(c, &p->tempo, 0);
  return t > 0 ? t : 0;
}

static int64_t audio_last(const DAW_PROJECT *p, const DAW_CLIP *c) {
  if (!c->sample || !c->sample->total) {
    return INT64_MAX;
  }
  return daw_clip_tick_of(c, &p->tempo, (int64_t)c->sample->total);
}

/* c keeps the notes and SysEx starting before `before` and its lanes up to it
 * (touched first; out of memory, its lanes whole: what's past its end is
 * never played) */
static void keep_before(DAW_HISTORY *h, DAW_CLIP *c, int64_t before) {
  daw_arr_touch_clip(h, c);
  daw_clip_ctl_keep_before(c, before);
  daw_clip_sysex_keep_before(c, before);
  size_t k = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    if (c->notes[i].start < before) {
      c->notes[k++] = c->notes[i];
    }
  }
  c->n_notes = k;
}

/* c's start to tick, its notes (its audio) where they were on the
 * timeline */
static void shift_start(DAW_HISTORY *h, const DAW_PROJECT *p, DAW_CLIP *c,
                        int64_t tick) {
  daw_arr_touch_clip(h, c);
  const int64_t d = tick - c->start, end = daw_clip_end(c);
  for (size_t i = 0; i < c->n_notes; i++) {
    c->notes[i].start -= d;
  }
  for (size_t i = 0; i < c->n_ctls; i++) {
    c->ctls[i].tick -= d;
  }
  for (size_t i = 0; i < c->n_sysex; i++) {
    c->sysex[i].tick -= d;
  }
  if (c->sample) {
    c->offset = daw_clip_offset_at(c, &p->tempo, tick);
    for (size_t i = 0; i < c->n_markers; i++) {
      c->markers[i].tick -= d; /* where they were on the timeline */
    }
  }
  c->start = tick;
  c->length = end - tick;
}

int daw_arr_clear(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t, int64_t a,
                  int64_t b, const DAW_CLIP *keep) {
  if (b <= a) {
    return 1;
  }
  /* from the end: a clip taken out moves only the ones after it, a tail
   * split off goes after them all */
  for (size_t k = t->n_clips; k-- > 0;) {
    DAW_CLIP *c = t->clips[k];
    const int64_t cs = c->start, ce = daw_clip_end(c);
    if (c == keep || ce <= a || cs >= b) {
      continue;
    }
    if (cs >= a && ce <= b) {
      if (!daw_edit_clip_remove(h, t, k)) {
        return 0;
      }
    } else if (cs < a && ce > b) {
      DAW_CLIP *tail = daw_arr_add_clip(h, t, b, ce - b);
      if (!tail || !copy_body(p, tail, c, b, b - cs)) {
        return 0;
      }
      keep_before(h, c, a - cs);
      c->length = a - cs;
      if (c->sample) {
        c->fade_out = tail->fade_in = daw_arr_declick(p);
        c->curve_out = tail->curve_in = 0.0f; /* a declick's: linear */
      }
    } else if (cs < a) {
      daw_arr_touch_clip(h, c);
      c->length = a - cs;
      c->fade_out = c->sample ? daw_arr_declick(p) : c->fade_out;
      c->curve_out = c->sample ? 0.0f : c->curve_out;
    } else {
      shift_start(h, p, c, b);
      c->fade_in = c->sample ? daw_arr_declick(p) : c->fade_in;
      c->curve_in = c->sample ? 0.0f : c->curve_in;
    }
  }
  return 1;
}

void daw_arr_fit(DAW_HISTORY *h, DAW_PROJECT *p) {
  int64_t end = p->length;
  for (size_t i = 0; i < p->n_tracks; i++) {
    const DAW_TRACK *t = p->tracks[i];
    for (size_t k = 0; k < t->n_clips; k++) {
      const int64_t e = daw_clip_end(t->clips[k]);
      end = e > end ? e : end;
    }
  }
  if (end != p->length) {
    daw_edit_touch(h, &p->length, sizeof p->length);
    p->length = end;
  }
}

DAW_CLIP *daw_arr_move(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *from,
                       DAW_CLIP *c, DAW_TRACK *to, int64_t start) {
  const int at = daw_arr_clip_index(from, c);
  if (!daw_arr_fits(to, c) || at < 0) {
    return NULL;
  }
  start = start < 0 ? 0 : start;
  DAW_CLIP *now = c;
  if (to == from) {
    daw_arr_touch_clip(h, c);
    c->start = start;
  } else {
    now = daw_arr_add_clip(h, to, start, c->length);
    if (!now || !copy_body(p, now, c, c->start, 0) ||
        !daw_edit_clip_remove(h, from, (size_t)at)) {
      return NULL;
    }
  }
  if (!daw_arr_clear(h, p, to, start, start + now->length, now)) {
    return NULL;
  }
  daw_arr_fit(h, p);
  return now;
}

int daw_arr_trim_start(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                       DAW_CLIP *c, int64_t tick) {
  const int64_t was = c->start, end = daw_clip_end(c);
  const int64_t first = audio_first(p, c);
  tick = tick >= end ? end - 1 : tick;
  tick = tick < first ? first : tick; /* not before the sample's start */
  tick = tick < 0 ? 0 : tick;
  if (tick == was) {
    return 0;
  }
  shift_start(h, p, c, tick);
  return tick > was || daw_arr_clear(h, p, t, tick, was, c);
}

int daw_arr_trim_end(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t, DAW_CLIP *c,
                     int64_t tick) {
  const int64_t was = daw_clip_end(c), last = audio_last(p, c);
  tick = tick > last ? last : tick; /* not past the sample's end */
  tick = tick <= c->start ? c->start + 1 : tick;
  if (tick == was) {
    return 0;
  }
  daw_arr_touch_clip(h, c);
  c->length = tick - c->start;
  if (tick > was && !daw_arr_clear(h, p, t, was, tick, c)) {
    return 0;
  }
  daw_arr_fit(h, p);
  return 1;
}

DAW_CLIP *daw_arr_split(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                        DAW_CLIP *c, int64_t tick) {
  const int64_t end = daw_clip_end(c), rel = tick - c->start;
  if (tick <= c->start || tick >= end) {
    return NULL;
  }
  DAW_CLIP *tail = daw_arr_add_clip(h, t, tick, end - tick);
  if (!tail || !copy_body(p, tail, c, tick, rel)) {
    return NULL;
  }
  keep_before(h, c, rel);
  c->length = rel;
  if (c->sample) {
    c->fade_out = tail->fade_in = daw_arr_declick(p);
    c->curve_out = tail->curve_in = 0.0f; /* a declick's: linear */
  }
  return tail;
}

DAW_CLIP *daw_arr_paste(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                        const DAW_CLIP *src, int64_t start) {
  if (!daw_arr_fits(t, src)) {
    return NULL;
  }
  start = start < 0 ? 0 : start;
  DAW_CLIP *d = daw_arr_add_clip(h, t, start, src->length);
  if (!d || !copy_body(p, d, src, src->start, 0) ||
      !daw_arr_clear(h, p, t, start, start + src->length, d)) {
    return NULL;
  }
  daw_arr_fit(h, p);
  return d;
}

DAW_CLIP *daw_arr_duplicate(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                            DAW_CLIP *c) {
  return daw_arr_paste(h, p, t, c, daw_clip_end(c));
}

DAW_CLIP *daw_arr_clip_copy(const DAW_CLIP *c) {
  DAW_CLIP *d = calloc(1, sizeof(*d));
  if (!d) {
    return NULL;
  }
  d->start = c->start;
  d->length = c->length;
  d->sample = c->sample;
  d->offset = c->offset;
  d->gain = c->gain;
  d->fade_in = c->fade_in;
  d->fade_out = c->fade_out;
  d->curve_in = c->curve_in;
  d->curve_out = c->curve_out;
  d->warp = c->warp;
  d->tonal = c->tonal;
  d->transpose = c->transpose;
  d->formants = c->formants;
  d->fx = c->fx;
  d->bpm_milli = c->bpm_milli;
  d->muted = c->muted;
  memcpy(d->name, c->name, sizeof d->name);
  d->color = c->color;
  if (!daw_arr_copy_midi(d, c, INT64_MIN, INT64_MAX, 0) ||
      !daw_arr_copy_markers(d, c, 0)) {
    daw_clip_free(d);
    return NULL;
  }
  return d;
}

DAW_CLIP *daw_arr_new_clip(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                           int64_t start, int64_t length) {
  if (t->kind != DAW_TRACK_MIDI || length <= 0) {
    return NULL;
  }
  start = start < 0 ? 0 : start;
  DAW_CLIP *c = daw_arr_add_clip(h, t, start, length);
  if (!c || !daw_arr_clear(h, p, t, start, start + length, c)) {
    return NULL;
  }
  daw_arr_fit(h, p);
  return c;
}

DAW_CLIP *daw_arr_new_audio(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                            int64_t start, const DAW_SAMPLE *s) {
  if (t->kind != DAW_TRACK_AUDIO || !s->total) {
    return NULL;
  }
  start = start < 0 ? 0 : start;
  const int64_t f = daw_tempo_map_frame(&p->tempo, start) + (int64_t)s->total;
  int64_t length = daw_tempo_map_tick(&p->tempo, f) - start;
  length = length < 1 ? 1 : length;
  DAW_CLIP *c = daw_arr_add_clip(h, t, start, length);
  if (!c) {
    return NULL;
  }
  c->sample = s;
  c->fade_in = c->fade_out = daw_arr_declick(p);
  /* a loop warped (d7, Ableton's default): its BPM guessed from its
   * length, which then is whole beats of the song's */
  c->bpm_milli = daw_clip_guess_bpm(s->total, s->rate);
  if (c->bpm_milli) {
    c->warp = 1;
    c->length = daw_clip_tick_of(c, &p->tempo, (int64_t)s->total) - start;
    c->length = c->length < 1 ? 1 : c->length;
    length = c->length;
  }
  if (!daw_arr_clear(h, p, t, start, start + length, c)) {
    return NULL;
  }
  daw_arr_fit(h, p);
  return c;
}

DAW_CLIP *daw_arr_new_audio_part(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                                 int64_t start, int64_t length,
                                 const DAW_SAMPLE *s, int64_t offset) {
  if (t->kind != DAW_TRACK_AUDIO || length < 1 || start < 0 || offset < 0) {
    return NULL;
  }
  DAW_CLIP *c = daw_arr_add_clip(h, t, start, length);
  if (!c) {
    return NULL;
  }
  c->sample = s;
  c->offset = offset;
  c->fade_in = c->fade_out = daw_arr_declick(p);
  if (!daw_arr_clear(h, p, t, start, start + length, c)) {
    return NULL;
  }
  daw_arr_fit(h, p);
  return c;
}

/* --- warp markers (d7b) --------------------------------------------------- */

/* c's offset kept as what its markers play at its start */
static void marker_offset(const DAW_PROJECT *p, DAW_CLIP *c) {
  c->offset = daw_clip_offset_at(c, &p->tempo, c->start);
}

int daw_arr_marker_add(DAW_HISTORY *h, const DAW_PROJECT *p, DAW_CLIP *c,
                       int64_t tick) {
  if (!c->sample || !c->warp || !c->bpm_milli) {
    return -1;
  }
  const int64_t frame = daw_clip_offset_at(c, &p->tempo, tick);
  daw_edit_touch_array(h, &c->markers, &c->n_markers, &c->cap_markers,
                       sizeof(*c->markers));
  return daw_clip_marker_add(c, tick - c->start, frame);
}

int64_t daw_arr_marker_move(DAW_HISTORY *h, const DAW_PROJECT *p, DAW_CLIP *c,
                            size_t i, int64_t tick) {
  if (i >= c->n_markers) {
    return INT64_MIN;
  }
  int64_t u = tick - c->start;
  /* between its neighbours, a tick off each */
  if (i > 0 && u <= c->markers[i - 1].tick) {
    u = c->markers[i - 1].tick + 1;
  }
  if (i + 1 < c->n_markers && u >= c->markers[i + 1].tick) {
    u = c->markers[i + 1].tick - 1;
  }
  if (u != c->markers[i].tick) {
    daw_edit_touch_array(h, &c->markers, &c->n_markers, &c->cap_markers,
                         sizeof(*c->markers));
    daw_edit_touch(h, &c->offset, sizeof c->offset);
    c->markers[i].tick = u;
    marker_offset(p, c);
  }
  return c->start + c->markers[i].tick;
}

int daw_arr_marker_delete(DAW_HISTORY *h, const DAW_PROJECT *p, DAW_CLIP *c,
                          size_t i) {
  if (i >= c->n_markers) {
    return 0;
  }
  daw_edit_touch_array(h, &c->markers, &c->n_markers, &c->cap_markers,
                       sizeof(*c->markers));
  daw_edit_touch(h, &c->offset, sizeof c->offset);
  daw_clip_marker_remove(c, i);
  marker_offset(p, c);
  return 1;
}

/* --- reversing ---------------------------------------------------------- */

int daw_arr_clip_reverse(DAW_HISTORY *h, const DAW_PROJECT *p, DAW_CLIP *c) {
  if (!c->sample || !c->sample->total) {
    return 0;
  }
  const int64_t total = (int64_t)c->sample->total;
  int64_t last = daw_clip_offset_at(c, &p->tempo, daw_clip_end(c));
  last = last > total ? total : last;
  daw_arr_touch_clip(h, c);
  /* the mirror's frames, the same stretch end to end */
  for (size_t a = 0, b = c->n_markers; a < b; a++) {
    const size_t e = --b;
    const DAW_WARP_MARKER x = c->markers[a], y = c->markers[e];
    c->markers[a] = (DAW_WARP_MARKER){c->length - y.tick, total - y.frame};
    c->markers[e] = (DAW_WARP_MARKER){c->length - x.tick, total - x.frame};
  }
  c->fx ^= DAW_CLIP_REVERSE;
  c->offset = total - last;
  if (c->n_markers) {
    marker_offset(p, c);
  }
  return 1;
}

void daw_arr_clip_span(const DAW_PROJECT *p, const DAW_CLIP *c, int64_t *first,
                       int64_t *last) {
  const int64_t total =
      c->sample && c->sample->total ? (int64_t)c->sample->total : INT64_MAX;
  int64_t e = daw_clip_offset_at(c, &p->tempo, daw_clip_end(c));
  e = e > total ? total : e;
  *first = c->offset;
  *last = e > *first ? e : *first + 1;
}

int daw_arr_clip_start(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                       DAW_CLIP *c, int64_t frame) {
  if (!c->sample) {
    return 0;
  }
  int64_t first, last;
  daw_arr_clip_span(p, c, &first, &last);
  frame = frame >= last ? last - 1 : frame;
  /* not before the file's first frame -- or, a warped clip that starts
   * before it already (silence first), before where it starts now */
  const int64_t low = first < 0 ? first : 0;
  frame = frame < low ? low : frame;
  if (frame == first) {
    return 0;
  }
  const DAW_TEMPO_MAP *m = &p->tempo;
  const int64_t end = daw_clip_end(c);
  daw_arr_touch_clip(h, c);
  if (c->warp && c->n_markers) {
    /* its audio slid along under it: the markers by the ticks that
     * bring frame to its start */
    const int64_t d = daw_clip_tick_of(c, m, frame) - c->start;
    for (size_t i = 0; i < c->n_markers; i++) {
      c->markers[i].tick -= d;
    }
    marker_offset(p, c);
  } else {
    c->offset = frame;
  }
  int64_t stop = daw_clip_tick_of(c, m, last);
  stop = stop <= c->start ? c->start + 1 : stop;
  c->length = stop - c->start;
  if (stop > end && !daw_arr_clear(h, p, t, end, stop, c)) {
    return 0;
  }
  daw_arr_fit(h, p);
  return 1;
}

int daw_arr_clip_stop(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t, DAW_CLIP *c,
                      int64_t frame) {
  if (!c->sample) {
    return 0;
  }
  return daw_arr_trim_end(h, p, t, c, daw_clip_tick_of(c, &p->tempo, frame));
}

int daw_arr_clip_crop(DAW_HISTORY *h, const DAW_PROJECT *p, DAW_CLIP *c,
                      const DAW_SAMPLE *to, int64_t first) {
  if (!c->sample || !to || !to->total) {
    return 0;
  }
  (void)p;
  /* normalized: to the old file's loudest, the gain makes up the change */
  const float was = c->sample->peak, now = to->peak;
  daw_arr_touch_clip(h, c);
  /* the pointer itself */
  daw_edit_touch(h, &c->sample, sizeof(const DAW_SAMPLE *));
  if ((c->fx & DAW_CLIP_NORMALIZE) && was > 1e-5f && now > 1e-5f) {
    c->gain += 20.0f * log10f(now / was);
  }
  c->sample = to;
  c->offset -= first;
  for (size_t i = 0; i < c->n_markers; i++) {
    c->markers[i].frame -= first;
  }
  return 1;
}

int daw_arr_delete(DAW_HISTORY *h, DAW_TRACK *t, DAW_CLIP *c) {
  const int at = daw_arr_clip_index(t, c);
  return at >= 0 && daw_edit_clip_remove(h, t, (size_t)at);
}

/* --- take lanes ----------------------------------------------------------- */

DAW_TRACK *daw_arr_take_new(DAW_HISTORY *h, DAW_TRACK *t) {
  int most = 0;
  for (size_t k = 0; k < t->n_takes; k++) {
    int n;
    if (sscanf(t->takes[k]->name, "Take %d", &n) == 1 && n > most) {
      most = n;
    }
  }
  char name[32];
  snprintf(name, sizeof name, "Take %d", most + 1);
  DAW_TRACK *l = daw_take_add(t, name);
  return l && daw_edit_take_added(h, t, t->n_takes - 1) ? l : NULL;
}

int daw_arr_take_delete(DAW_HISTORY *h, DAW_TRACK *t, size_t k) {
  return daw_edit_take_remove(h, t, k);
}

int daw_arr_comp(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                 const DAW_TRACK *lane, int64_t a, int64_t b) {
  if (b <= a) {
    return 1;
  }
  if (!daw_arr_clear(h, p, t, a, b, NULL)) {
    return 0;
  }
  for (size_t i = 0; i < lane->n_clips; i++) {
    const DAW_CLIP *c = lane->clips[i];
    const int64_t cs = c->start, ce = daw_clip_end(c);
    const int64_t x = a > cs ? a : cs, y = b < ce ? b : ce;
    if (y <= x) {
      continue;
    }
    DAW_CLIP *d = daw_arr_add_clip(h, t, x, y - x);
    if (!d) {
      return 0;
    }
    d->muted = c->muted;
    memcpy(d->name, c->name, sizeof d->name);
    d->color = c->color;
    if (c->sample) {
      daw_arr_audio_from(p, d, c, x);
      d->fade_in = x > cs ? daw_arr_declick(p) : d->fade_in;
      d->fade_out = y < ce ? daw_arr_declick(p) : d->fade_out;
      d->curve_in = x > cs ? 0.0f : d->curve_in;
      d->curve_out = y < ce ? 0.0f : d->curve_out;
    } else if (!daw_arr_copy_midi(d, c, x == cs ? INT64_MIN : x - cs,
                                  y == ce ? INT64_MAX : y - cs, x - cs)) {
      return 0;
    }
  }
  daw_arr_fit(h, p);
  return 1;
}
