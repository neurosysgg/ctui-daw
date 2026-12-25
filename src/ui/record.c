#define _POSIX_C_SOURCE 200809L

#include "record.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "engine/automation.h"
#include "roll.h"
#include "ui/arrange/arrange.h"

DAW_CAPTURE *daw_ui_capture(const DAW_PROJECT *project,
                            const int64_t latency[DAW_CAPTURE_LANES],
                            uint32_t tail, const uint32_t *midi, size_t n_midi,
                            int64_t midi_latency, uint32_t *armed) {
  const DAW_TRACK *on[DAW_CAPTURE_LANES];
  uint32_t count = 0;

  *armed = 0;
  for (size_t i = 0; i < project->n_tracks; i++) {
    const DAW_TRACK *track = project->tracks[i];
    if (track->kind == DAW_TRACK_AUDIO && track->arm && track->input.source &&
        track->slot[0] >= 0) {
      if (count < DAW_CAPTURE_LANES) {
        on[count++] = track;
      }

      (*armed)++;
    }
  }

  n_midi = n_midi < DAW_CAPTURE_MIDI ? n_midi : DAW_CAPTURE_MIDI;
  DAW_CAPTURE *capture =
      count || n_midi ? daw_capture_new(count, n_midi != 0) : NULL;

  for (uint32_t k = 0; capture && k < count; k++) {
    DAW_CAPTURE_LANE *lane = &capture->lane[k];
    lane->track_id = on[k]->id;
    lane->slot[0] = on[k]->slot[0];
    lane->slot[1] = on[k]->input.channels == 2 ? on[k]->slot[1] : -1;
    lane->channels = lane->slot[1] >= 0 ? 2 : 1;
    lane->latency =
        lane->slot[0] < DAW_CAPTURE_LANES ? latency[lane->slot[0]] : 0;
  }

  if (capture) {
    capture->tail = tail;
    for (size_t k = 0; k < n_midi; k++) {
      capture->midi_track[k] = midi[k];
    }

    capture->n_midi = (uint32_t)n_midi;
    capture->midi_latency = midi_latency;
  }

  return capture;
}

int daw_ui_take_path(const char *dir, const char *name, char *buf, size_t cap) {
  char clean[256];
  snprintf(clean, sizeof clean, "%s", name && name[0] ? name : "Take");

  for (char *c = clean; *c; c++) {
    *c = *c == '/' ? '-' : *c;
  }

  for (int count = 1; count < 100000; count++) {
    int len = snprintf(buf, cap, "%s/%s %d.wav", dir, clean, count);
    if (len < 0 || (size_t)len >= cap) {
      return 0;
    }

    struct stat file_info;
    if (stat(buf, &file_info) != 0) {
      return 1;
    }
  }

  return 0;
}

/* the ticks a segment covers -- the first at or after its start, the
 * last whose frame isn't past its end -- inside punch (NULL none); 0 if
 * none */
static int seg_ticks(const DAW_TEMPO_MAP *tempo_map,
                     const DAW_CAPTURE_SEGMENT *seg, const int64_t *punch,
                     int64_t *a, int64_t *bits) {
  const int64_t end = seg->pos + seg->length;
  *a = daw_tempo_map_tick(tempo_map, seg->pos);
  *bits = daw_tempo_map_tick(tempo_map, end);

  if (daw_tempo_map_frame(tempo_map, *bits) > end) {
    (*bits)--;
  }

  if (punch) {
    *a = *a > punch[0] ? *a : punch[0];
    *bits = *bits < punch[1] ? *bits : punch[1];
  }

  return *bits > *a;
}

/* a segment's stretch [a, b) as a clip of `sample` on `track` */
static int place_seg(DAW_HISTORY *history, DAW_PROJECT *project,
                     DAW_TRACK *track, const DAW_SAMPLE *sample,
                     const DAW_CAPTURE_SEGMENT *seg, int64_t a, int64_t b) {
  const int64_t offset =
      seg->offset + daw_tempo_map_frame(&project->tempo, a) - seg->pos;
  return daw_arr_new_audio_part(history, project, track, a, b - a, sample,
                                offset) != NULL;
}

int daw_ui_take_place(DAW_HISTORY *history, DAW_PROJECT *project,
                      DAW_TRACK *track, const DAW_SAMPLE *sample,
                      const DAW_CAPTURE_SEGMENT *seg, size_t count,
                      const int64_t *punch, int64_t span[2]) {
  int made = 0;
  for (size_t i = 0; i < count; i++) {
    int64_t a;
    int64_t b;

    if (!seg_ticks(&project->tempo, &seg[i], punch, &a, &b)) {
      continue;
    }

    if (!place_seg(history, project, track, sample, &seg[i], a, b)) {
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
  uint16_t pass;
  float velocity;
} TAKE_NOTE;

/* MIDI lane `lane`'s ons and offs paired into notes; how many, -1 out
 * of memory */
static long pair_notes(const DAW_CAPTURE *capture, int lane, TAKE_NOTE **out) {
  const uint32_t count =
      atomic_load_explicit(&capture->n_notes, memory_order_acquire);
  TAKE_NOTE *note = malloc(((size_t)count / 2 + 129) * sizeof(*note));

  if (!note) {
    return -1;
  }

  long got = 0;
  int open[128];
  int64_t last = 0;

  for (int k = 0; k < 128; k++) {
    open[k] = -1;
  }

  for (uint32_t i = 0; i < count; i++) {
    const DAW_CAPTURE_NOTE *this_note = &capture->notes[i];
    if (this_note->lane != lane) {
      continue;
    }

    const uint8_t param_at = this_note->pitch & 0x7f;
    last = this_note->tick > last ? this_note->tick : last;

    if (open[param_at] >= 0) {
      /* its off, or struck again without one */
      note[open[param_at]].end = this_note->tick;
      open[param_at] = -1;
    }

    if (this_note->on && got < (long)count / 2 + 128) {
      open[param_at] = (int)got;
      note[got++] = (TAKE_NOTE){this_note->tick, this_note->tick, param_at,
                                this_note->pass, this_note->velocity};
    }
  }

  for (int k = 0; k < 128; k++) {
    if (open[k] >= 0) {
      note[open[k]].end = last;
    }
  }

  *out = note;
  return got;
}

static int by_start(const void *a, const void *b) {
  const int64_t x = *(const int64_t *)a;
  const int64_t y = *(const int64_t *)b;
  return (x > y) - (x < y);
}

/* the stretches the take played, in ticks, sorted and merged ([a, b)
 * pairs); how many */
static size_t played(const DAW_PROJECT *project, const DAW_CAPTURE *capture,
                     const int64_t *punch, int64_t (*out)[2]) {
  static DAW_CAPTURE_SEGMENT segs[DAW_CAPTURE_MARKS];
  const size_t count = daw_capture_spans(capture, segs, DAW_CAPTURE_MARKS);
  size_t idx = 0;

  for (size_t i = 0; i < count; i++) {
    int64_t a = daw_tempo_map_tick(&project->tempo, segs[i].pos);
    int64_t b =
        daw_tempo_map_tick(&project->tempo, segs[i].pos + segs[i].length);

    if (punch) {
      a = a > punch[0] ? a : punch[0];
      b = b < punch[1] ? b : punch[1];
    }

    if (b > a) {
      out[idx][0] = a;
      out[idx][1] = b;
      idx++;
    }
  }

  qsort(out, idx, sizeof(*out), by_start);
  size_t total = 0;

  for (size_t i = 0; i < idx; i++) {
    if (total && out[i][0] <= out[total - 1][1]) {
      out[total - 1][1] =
          out[i][1] > out[total - 1][1] ? out[i][1] : out[total - 1][1];
    }

    else {
      out[total][0] = out[i][0];
      out[total][1] = out[i][1];
      total++;
    }
  }

  return total;
}

/* the clip of `track` under tick, or the one ending on it (a note struck on the
 * take's last frame); -1 none */
static int clip_under(const DAW_TRACK *track, int64_t tick) {
  const int at = daw_arr_clip_at(track, tick);
  return at >= 0 || tick <= 0 ? at : daw_arr_clip_at(track, tick - 1);
}

/* --- the controllers (m2) ------------------------------------------------ */

typedef struct {
  DAW_CAPTURE_CTL ev;
  int clip; /* t's index, or the pass's clip */
} TAKE_CTL;

static int by_lane(const void *a, const void *b) {
  const TAKE_CTL *x = a;
  const TAKE_CTL *y = b;

  if (x->clip != y->clip) {
    return x->clip - y->clip;
  }

  if (x->ev.kind != y->ev.kind || x->ev.number != y->ev.number) {
    return x->ev.kind != y->ev.kind ? x->ev.kind - y->ev.kind
                                    : x->ev.number - y->ev.number;
  }

  return (x->ev.tick > y->ev.tick) - (x->ev.tick < y->ev.tick);
}

/* `count` events (one clip's, by lane then tick) into `clip` as its lanes' held
 * points: what a lane had over the stretch recorded (its first event to
 * its last) replaced; 0 out of memory */
static int put_ctls(DAW_HISTORY *history, DAW_CLIP *clip, const TAKE_CTL *ctl,
                    size_t count) {
  daw_edit_touch_array(history, &clip->ctls, &clip->n_ctls, &clip->cap_ctls,
                       sizeof(*clip->ctls));
  for (size_t i = 0; i < count;) {
    size_t idx = 1;
    while (i + idx < count && ctl[i + idx].ev.kind == ctl[i].ev.kind &&
           ctl[i + idx].ev.number == ctl[i].ev.number) {
      idx++;
    }

    const int64_t a = ctl[i].ev.tick - clip->start;
    const int64_t b = ctl[i + idx - 1].ev.tick - clip->start;
    size_t first;
    size_t len =
        daw_clip_ctl_lane(clip, ctl[i].ev.kind, ctl[i].ev.number, &first);

    for (size_t j = first + len; j-- > first;) {
      if (clip->ctls[j].tick >= a && clip->ctls[j].tick <= b) {
        daw_clip_ctl_remove(clip, j);
      }
    }

    for (size_t j = i; j < i + idx; j++) {
      const int at =
          daw_clip_ctl_add(clip, ctl[j].ev.kind, ctl[j].ev.number,
                           ctl[j].ev.tick - clip->start, ctl[j].ev.value);
      if (at < 0) {
        return 0;
      }

      clip->ctls[at].shape = DAW_AUTO_HOLD; /* the steps as they were sent */
    }

    i += idx;
  }

  return 1;
}

/* MIDI lane `lane`'s controllers (pass < 0: every pass's) with ticks in
 * [a, b) -- punch's too -- each into the clip `clip` gives it (-1 none);
 * out (`count` of them) by clip, lane and tick; how many, -1 out of memory */
static long take_ctls(const DAW_CAPTURE *capture, int lane, int pass, int64_t a,
                      int64_t b, const int64_t *punch,
                      int (*clip)(const void *user, int64_t tick),
                      const void *user, TAKE_CTL **out) {
  const uint32_t count =
      capture->ctls
          ? atomic_load_explicit(&capture->n_ctls, memory_order_acquire)
          : 0;
  TAKE_CTL *ctl = malloc(((size_t)count + 1) * sizeof(*ctl));

  if (!ctl) {
    return -1;
  }

  long got = 0;
  for (uint32_t i = 0; i < count; i++) {
    const DAW_CAPTURE_CTL *other_ctl = &capture->ctls[i];
    if (other_ctl->lane != lane || (pass >= 0 && other_ctl->pass != pass) ||
        other_ctl->tick < a || other_ctl->tick >= b ||
        (punch &&
         (other_ctl->tick < punch[0] || other_ctl->tick >= punch[1])) ||
        other_ctl->kind == DAW_EV_EXPR) {
      /* a note's: put_exprs' */
      continue;
    }

    const int idx = clip(user, other_ctl->tick);
    if (idx >= 0) {
      ctl[got++] = (TAKE_CTL){*other_ctl, idx};
    }
  }

  qsort(ctl, (size_t)got, sizeof(*ctl), by_lane);
  *out = ctl;
  return got;
}

static int clip_of_track(const void *user, int64_t tick) {
  return clip_under(user, tick);
}

static int the_clip(const void *user, int64_t tick) {
  (void)user, (void)tick;
  return 0;
}

/* `track`'s clips given their events (take_ctls' order); 0 out of memory */
static int put_take_ctls(DAW_HISTORY *history, DAW_TRACK *track,
                         const TAKE_CTL *ctl, long count) {
  for (long i = 0; i < count;) {
    long idx = 1;
    while (i + idx < count && ctl[i + idx].clip == ctl[i].clip) {
      idx++;
    }

    if (!put_ctls(history, track->clips[ctl[i].clip], ctl + i, (size_t)idx)) {
      return 0;
    }

    i += idx;
  }

  return 1;
}

/* --- a note's expressions (m7 e5a) ------------------------------------- */

/* the note of pitch in `clip` sounding at tick (from its start; its end's
 * tick too: an off and a last value together), the latest started; -1 */
static int note_under(const DAW_CLIP *clip, uint8_t pitch, int64_t tick) {
  int best = -1;
  for (size_t i = 0; i < clip->n_notes; i++) {
    const DAW_NOTE *note = &clip->notes[i];
    if (note->pitch == pitch && note->start <= tick &&
        tick <= note->start + note->length &&
        (best < 0 || note->start >= clip->notes[best].start)) {
      best = (int)i;
    }
  }

  return best;
}

/* the thinning's tolerance in a dimension's units: a twentieth of a
 * semitone, half a percent (recorded automation's) */
static float tolerance(uint8_t dim) {
  return dim == DAW_EXPR_PITCH ? 0.05f : 0.005f;
}

/* key's curve of dim in `clip` thinned (daw_env_thin) -- none left when it
 * never left its rest; 0 out of memory */
static int thin_curve(DAW_CLIP *clip, uint32_t key, uint8_t dim) {
  size_t first;
  const size_t count = daw_note_ex_lane(clip, key, dim, &first);

  if (count < 2) {
    return 1;
  }

  DAW_ENVELOPE env = {0};
  env.points = malloc(count * sizeof *env.points);

  if (!env.points) {
    return 0;
  }

  const float tol = tolerance(dim);
  int moved = 0;

  for (size_t i = 0; i < count; i++) {
    const DAW_NOTE_EXPR *expr = &clip->ex[first + i];
    /* scaled so the tolerance is the envelope's 0.005 */
    env.points[i] = (DAW_AUTO_POINT){expr->tick, expr->value * (0.005f / tol),
                                     expr->curve, expr->shape};
    moved |= expr->value > tol || expr->value < -tol;
  }

  env.n_points = env.cap_points = count;
  daw_env_thin(&env, 0.005f);
  /* those left kept as they were (both by tick, a jump's two in order) */
  size_t total = 0;
  size_t j = 0;

  for (size_t i = 0; i < count; i++) {
    if (moved && j < env.n_points &&
        env.points[j].tick == clip->ex[first + i].tick) {
      clip->ex[first + total++] = clip->ex[first + i];
      j++;
    }
  }

  memmove(clip->ex + first + total, clip->ex + first + count,
          (clip->n_ex - first - count) * sizeof *clip->ex);
  clip->n_ex -= count - total;
  free(env.points);

  return 1;
}

/* MIDI lane `lane`'s expressions (pass < 0: every pass's) with ticks in
 * [a, b) -- punch's too -- onto the notes they came with: in `only`, else
 * `track`'s clip under each, the note of their pitch sounding there; the curves
 * they made thinned. How many points, -1 out of memory. */
static long put_exprs(DAW_HISTORY *history, DAW_TRACK *track, DAW_CLIP *only,
                      const DAW_CAPTURE *capture, int lane, int pass, int64_t a,
                      int64_t b, const int64_t *punch) {
  const uint32_t count =
      capture->ctls
          ? atomic_load_explicit(&capture->n_ctls, memory_order_acquire)
          : 0;
  /* the curves made: their clip, key and dimension */
  typedef struct {
    DAW_CLIP *cl;
    uint32_t key;
    uint8_t dim;
  } MADE;
  MADE *made = NULL;
  size_t n_made = 0;
  long got = 0;

  for (uint32_t i = 0; i < count && got >= 0; i++) {
    const DAW_CAPTURE_CTL *ctl = &capture->ctls[i];
    if (ctl->kind != DAW_EV_EXPR || ctl->number >= DAW_EXPRS ||
        ctl->lane != lane || (pass >= 0 && ctl->pass != pass) ||
        ctl->tick < a || ctl->tick >= b ||
        (punch && (ctl->tick < punch[0] || ctl->tick >= punch[1]))) {
      continue;
    }

    const int at = only ? 0 : clip_under(track, ctl->tick);
    DAW_CLIP *clip = only ? only : (at >= 0 ? track->clips[at] : NULL);
    const int idx =
        clip ? note_under(clip, ctl->pitch, ctl->tick - clip->start) : -1;

    if (idx < 0) {
      continue;
    }

    daw_edit_touch_array(history, &clip->notes, &clip->n_notes,
                         &clip->cap_notes, sizeof(*clip->notes));
    daw_edit_touch_array(history, &clip->ex, &clip->n_ex, &clip->cap_ex,
                         sizeof(*clip->ex));
    const uint32_t key = daw_note_ex_key(clip, (size_t)idx);
    size_t total = 0;

    while (total < n_made &&
           (made[total].cl != clip || made[total].key != key ||
            made[total].dim != ctl->number)) {
      total++;
    }

    if (total == n_made) {
      MADE *grown = realloc(made, (n_made + 1) * sizeof *grown);
      if (!grown) {
        got = -1;
        break;
      }

      made = grown;
      made[n_made++] = (MADE){clip, key, ctl->number};
      /* what the curve had before is the take's to replace */
      size_t first;
      const size_t old = daw_note_ex_lane(clip, key, ctl->number, &first);

      if (old) {
        memmove(clip->ex + first, clip->ex + first + old,
                (clip->n_ex - first - old) * sizeof *clip->ex);
        clip->n_ex -= old;
      }
    }

    if (daw_note_ex_add(clip, key, ctl->number,
                        ctl->tick - clip->start - clip->notes[idx].start,
                        ctl->value) < 0) {
      got = -1;
      break;
    }

    got++;
  }

  for (size_t total = 0; total < n_made && got >= 0; total++) {
    if (!thin_curve(made[total].cl, made[total].key, made[total].dim)) {
      got = -1;
    }
  }

  free(made);
  return got;
}

/* --- SysEx (m5c) -------------------------------------------------------- */

/* MIDI lane `lane`'s SysEx (pass < 0: every pass's) with ticks in [a, b)
 * -- punch's too -- into `only`, else `track`'s clip under each (none: not
 * kept), `span` grown by those clips; how many, -1 out of memory */
static long put_sysex(DAW_HISTORY *history, DAW_TRACK *track, DAW_CLIP *only,
                      const DAW_CAPTURE *capture, int lane, int pass, int64_t a,
                      int64_t b, const int64_t *punch, int64_t *span) {
  const uint32_t count =
      capture->sx ? atomic_load_explicit(&capture->n_sx, memory_order_acquire)
                  : 0;
  long got = 0;

  for (uint32_t i = 0; i < count; i++) {
    const DAW_CAPTURE_SYSEX *sysex = &capture->sx[i];
    if (sysex->lane != lane || (pass >= 0 && sysex->pass != pass) ||
        sysex->tick < a || sysex->tick >= b ||
        (punch && (sysex->tick < punch[0] || sysex->tick >= punch[1]))) {
      continue;
    }

    const int at = only ? 0 : clip_under(track, sysex->tick);
    DAW_CLIP *clip = only ? only : (at >= 0 ? track->clips[at] : NULL);

    if (!clip) {
      continue;
    }

    daw_edit_touch_array(history, &clip->sysex, &clip->n_sysex,
                         &clip->cap_sysex, sizeof(*clip->sysex));
    daw_edit_touch_array(history, &clip->sx_data, &clip->n_sx_data,
                         &clip->cap_sx_data, 1);

    if (daw_clip_sysex_add(clip, sysex->tick - clip->start,
                           capture->sx_bytes + sysex->at, sysex->len) < 0) {
      return -1;
    }

    got++;
    if (span) {
      span[0] = clip->start < span[0] ? clip->start : span[0];
      span[1] = daw_clip_end(clip) > span[1] ? daw_clip_end(clip) : span[1];
    }
  }

  return got;
}

/* whether MIDI lane `lane` took a controller (not a note's expression) or
 * a SysEx with its tick in [a, b), inside punch if there's one: what a
 * clip is made for as a note is */
static int kept_in(const DAW_CAPTURE *capture, int lane, int64_t a, int64_t b,
                   const int64_t *punch) {
  if (punch) {
    a = a > punch[0] ? a : punch[0];
    b = b < punch[1] ? b : punch[1];
  }

  const uint32_t nc = capture->ctls ? atomic_load_explicit(&capture->n_ctls,
                                                           memory_order_acquire)
                                    : 0;
  for (uint32_t i = 0; i < nc; i++) {
    const DAW_CAPTURE_CTL *ctl = &capture->ctls[i];
    if (ctl->lane == lane && ctl->kind != DAW_EV_EXPR && ctl->tick >= a &&
        ctl->tick < b) {
      return 1;
    }
  }

  const uint32_t ns =
      capture->sx ? atomic_load_explicit(&capture->n_sx, memory_order_acquire)
                  : 0;
  for (uint32_t i = 0; i < ns; i++) {
    if (capture->sx[i].lane == lane && capture->sx[i].tick >= a &&
        capture->sx[i].tick < b) {
      return 1;
    }
  }

  return 0;
}

int daw_ui_take_notes(DAW_HISTORY *history, DAW_PROJECT *project,
                      DAW_TRACK *track, const DAW_CAPTURE *capture,
                      const int64_t *punch, int64_t span[2]) {
  const int lane = daw_capture_midi_lane(capture, track->id);
  if (!capture->notes || track->kind != DAW_TRACK_MIDI || lane < 0) {
    return 0;
  }

  static int64_t run[DAW_CAPTURE_MARKS][2];
  TAKE_NOTE *note;
  const long count = pair_notes(capture, lane, &note);

  if (count < 0) {
    return -1;
  }

  const size_t row_count = played(project, capture, punch, run);
  int placed = 0;
  DAW_ROLL_SEL sel = {0};

  /* a clip made where the take played over none, across the gap, if a
   * note starts inside it, or a controller or SysEx came there */
  for (size_t r = 0; r < row_count && placed >= 0; r++) {
    int64_t a = run[r][0];
    while (a < run[r][1]) {
      const int at = daw_arr_clip_at(track, a);
      if (at >= 0) {
        a = daw_clip_end(track->clips[at]);
        continue;
      }

      const int64_t next = daw_arr_clip_edge(track, a, 1);
      const int64_t b = next > a && next < run[r][1] ? next : run[r][1];
      int want = kept_in(capture, lane, a, b, punch);

      for (long i = 0; i < count && !want; i++) {
        want = note[i].start >= a && note[i].start < b;
      }

      if (want && !daw_arr_new_clip(history, project, track, a, b - a)) {
        placed = -1;
      }

      a = b;
    }
  }

  for (long i = 0; i < count && placed >= 0; i++) {
    TAKE_NOTE *this_note = &note[i];
    if (punch) {
      if (this_note->start < punch[0] || this_note->start >= punch[1]) {
        continue;
      }

      this_note->end = this_note->end < punch[1] ? this_note->end : punch[1];
    }

    const int at = clip_under(track, this_note->start);
    if (at < 0) {
      continue; /* outside what was played: nothing to put it in */
    }

    DAW_CLIP *clip = track->clips[at];
    const int64_t len = this_note->end > this_note->start
                            ? this_note->end - this_note->start
                            : 1;

    if (daw_roll_add(history, clip, &sel, this_note->start - clip->start, len,
                     this_note->pitch, this_note->velocity, 0) < 0) {
      placed = -1;
      break;
    }

    placed++;
    if (span) {
      span[0] = clip->start < span[0] ? clip->start : span[0];
      span[1] = daw_clip_end(clip) > span[1] ? daw_clip_end(clip) : span[1];
    }
  }

  daw_roll_sel_free(&sel);
  free(note);
  /* the controllers into the clips they fell in (made above) */
  TAKE_CTL *cv = NULL;
  const long clip_count =
      placed < 0 ? 0
                 : take_ctls(capture, lane, -1, INT64_MIN, INT64_MAX, punch,
                             clip_of_track, track, &cv);

  if (clip_count < 0 ||
      (clip_count > 0 && !put_take_ctls(history, track, cv, clip_count))) {
    placed = -1;
  }

  for (long i = 0; i < clip_count && span; i++) {
    const DAW_CLIP *clip = track->clips[cv[i].clip];
    span[0] = clip->start < span[0] ? clip->start : span[0];
    span[1] = daw_clip_end(clip) > span[1] ? daw_clip_end(clip) : span[1];
  }

  free(cv);
  /* the SysEx the same way */
  const long ns = placed < 0 ? 0
                             : put_sysex(history, track, NULL, capture, lane,
                                         -1, INT64_MIN, INT64_MAX, punch, span);

  if (ns < 0) {
    placed = -1;
  }

  /* the notes' own expressions (MPE's) onto them */
  if (placed >= 0 && put_exprs(history, track, NULL, capture, lane, -1,
                               INT64_MIN, INT64_MAX, punch) < 0) {
    placed = -1;
  }

  return placed < 0 ? -1
                    : placed + (int)(clip_count > 0 ? clip_count : 0) +
                          (int)(ns > 0 ? ns : 0);
}

/* --- take lanes (d4d) ---------------------------------------------------- */

/* whether a clip of `track` lies over [a, b) */
static int covered(const DAW_TRACK *track, int64_t a, int64_t b) {
  for (size_t i = 0; i < track->n_clips; i++) {
    if (daw_clip_end(track->clips[i]) > a && track->clips[i]->start < b) {
      return 1;
    }
  }

  return 0;
}

/* `track`'s clips over [a, b) kept on a take lane of their own before a take
 * goes over them -- while `track` has no take lanes yet (once it has, its
 * clips are comps of them); 0 out of memory */
static int keep_old(DAW_HISTORY *history, DAW_TRACK *track, int64_t a,
                    int64_t b) {
  if (track->n_takes || !covered(track, a, b)) {
    return 1;
  }

  DAW_TRACK *lane = daw_arr_take_new(history, track);
  for (size_t i = 0; lane && i < track->n_clips; i++) {
    const DAW_CLIP *clip = track->clips[i];
    if (daw_clip_end(clip) <= a || clip->start >= b) {
      continue;
    }

    DAW_CLIP *other_clip = daw_arr_clip_copy(clip);
    if (!other_clip || !daw_clip_attach(lane, lane->n_clips, other_clip)) {
      daw_clip_free(other_clip);
      return 0;
    }

    if (!daw_edit_clip_added(history, lane, lane->n_clips - 1)) {
      return 0;
    }
  }

  return lane != NULL;
}

int daw_ui_take_lanes(DAW_HISTORY *history, DAW_PROJECT *project,
                      DAW_TRACK *track, const DAW_SAMPLE *sample,
                      const DAW_CAPTURE_SEGMENT *seg, size_t count,
                      const int64_t *punch) {
  int64_t lo = INT64_MAX;
  int64_t hi = INT64_MIN;
  size_t passes = 0;

  for (size_t i = 0; i < count; i++) {
    int64_t a;
    int64_t b;

    if (seg_ticks(&project->tempo, &seg[i], punch, &a, &b)) {
      passes++;
      lo = a < lo ? a : lo;
      hi = b > hi ? b : hi;
    }
  }

  if (!passes || (passes < 2 && !covered(track, lo, hi))) {
    return 0;
  }

  if (!keep_old(history, track, lo, hi)) {
    return -1;
  }

  int made = 0;
  for (size_t i = 0; i < count; i++) {
    int64_t a;
    int64_t b;

    if (!seg_ticks(&project->tempo, &seg[i], punch, &a, &b)) {
      continue;
    }

    DAW_TRACK *lane = daw_arr_take_new(history, track);
    if (!lane || !place_seg(history, project, lane, sample, &seg[i], a, b)) {
      return -1;
    }

    made++;
  }

  track->takes_shown = 1;
  return made;
}

int daw_ui_take_note_lanes(DAW_HISTORY *history, DAW_PROJECT *project,
                           DAW_TRACK *track, const DAW_CAPTURE *capture,
                           const int64_t *punch) {
  const int ml = daw_capture_midi_lane(capture, track->id);
  if (!capture->notes || track->kind != DAW_TRACK_MIDI || ml < 0) {
    return 0;
  }

  /* each mark's stretch in ticks */
  static int64_t run[DAW_CAPTURE_MARKS][2];
  const uint32_t nm =
      atomic_load_explicit(&capture->n_marks, memory_order_acquire);
  const int64_t played =
      (int64_t)atomic_load_explicit(&capture->played, memory_order_acquire);
  int64_t lo = INT64_MAX;
  int64_t hi = INT64_MIN;
  size_t passes = 0;

  for (uint32_t count = 0; count < nm; count++) {
    const int64_t f0 = (int64_t)capture->mark[count].file;
    const int64_t file =
        count + 1 < nm ? (int64_t)capture->mark[count + 1].file : played;
    const DAW_CAPTURE_SEGMENT seg = {capture->mark[count].pos, 0, file - f0};

    if (file > f0 && seg_ticks(&project->tempo, &seg, punch, &run[count][0],
                               &run[count][1])) {
      passes++;
      lo = run[count][0] < lo ? run[count][0] : lo;
      hi = run[count][1] > hi ? run[count][1] : hi;
    }

    else {
      run[count][0] = run[count][1] = 0;
    }
  }

  if (passes < 2) {
    return 0;
  }

  TAKE_NOTE *note;
  const long count = pair_notes(capture, ml, &note);

  if (count < 0 || !keep_old(history, track, lo, hi)) {
    free(count < 0 ? NULL : note);
    return -1;
  }

  int made = 0;
  for (uint32_t total = 0; total < nm && made >= 0; total++) {
    const int64_t a = run[total][0];
    const int64_t b = run[total][1];

    if (b <= a) {
      continue;
    }

    DAW_TRACK *lane = daw_arr_take_new(history, track);
    DAW_CLIP *clip =
        lane ? daw_arr_new_clip(history, project, lane, a, b - a) : NULL;

    for (long i = 0; clip && i < count; i++) {
      const TAKE_NOTE *this_note = &note[i];
      if (this_note->pass != total || this_note->start < a ||
          this_note->start >= b) {
        continue;
      }

      const int64_t end = punch && this_note->end > b ? b : this_note->end;
      if (!daw_clip_note(clip, this_note->start - a,
                         end > this_note->start ? end - this_note->start : 1,
                         this_note->pitch, this_note->velocity)) {
        clip = NULL;
      }
    }

    TAKE_CTL *cv = NULL;
    const long clip_count = clip ? take_ctls(capture, ml, (int)total, a, b,
                                             punch, the_clip, NULL, &cv)
                                 : 0;

    if (clip_count < 0 ||
        (clip_count > 0 && !put_ctls(history, clip, cv, (size_t)clip_count))) {
      clip = NULL;
    }

    free(cv);
    if (clip && put_sysex(history, track, clip, capture, ml, (int)total, a, b,
                          punch, NULL) < 0) {
      clip = NULL;
    }

    if (clip && put_exprs(history, track, clip, capture, ml, (int)total, a, b,
                          punch) < 0) {
      clip = NULL;
    }

    made = clip ? made + 1 : -1;
  }

  free(note);
  track->takes_shown = made > 0 ? 1 : track->takes_shown;
  return made;
}

int daw_ui_step_input(DAW_UI_STEP *step, int on, uint8_t pitch) {
  const uint8_t p = pitch & 0x7f;
  const uint64_t bit = 1ull << (p & 63);

  if (on) {
    step->held[p >> 6] |= bit;
    step->added = 1;
    return 0;
  }

  if (!(step->held[p >> 6] & bit)) {
    return 0;
  }

  step->held[p >> 6] &= ~bit;
  if (step->held[0] | step->held[1] || !step->added) {
    return 0;
  }

  step->added = 0;
  return 1;
}
