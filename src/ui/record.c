#define _POSIX_C_SOURCE 200809L

#include "record.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "engine/automation.h"
#include "roll.h"
#include "ui/arrange/arrange.h"

DAW_CAPTURE *daw_ui_capture(const DAW_PROJECT *p,
                            const int64_t latency[DAW_CAPTURE_LANES],
                            uint32_t tail, const uint32_t *midi, size_t n_midi,
                            int64_t midi_latency, uint32_t *armed) {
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
  n_midi = n_midi < DAW_CAPTURE_MIDI ? n_midi : DAW_CAPTURE_MIDI;
  DAW_CAPTURE *c = n || n_midi ? daw_capture_new(n, n_midi != 0) : NULL;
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
    for (size_t k = 0; k < n_midi; k++) {
      c->midi_track[k] = midi[k];
    }
    c->n_midi = (uint32_t)n_midi;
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

/* the ticks a segment covers -- the first at or after its start, the
 * last whose frame isn't past its end -- inside punch (NULL none); 0 if
 * none */
static int seg_ticks(const DAW_TEMPO_MAP *m, const DAW_CAPTURE_SEGMENT *seg,
                     const int64_t *punch, int64_t *a, int64_t *b) {
  const int64_t end = seg->pos + seg->length;
  *a = daw_tempo_map_tick(m, seg->pos);
  *b = daw_tempo_map_tick(m, end);
  if (daw_tempo_map_frame(m, *b) > end) {
    (*b)--;
  }
  if (punch) {
    *a = *a > punch[0] ? *a : punch[0];
    *b = *b < punch[1] ? *b : punch[1];
  }
  return *b > *a;
}

/* a segment's stretch [a, b) as a clip of sample s on t */
static int place_seg(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                     const DAW_SAMPLE *s, const DAW_CAPTURE_SEGMENT *seg,
                     int64_t a, int64_t b) {
  const int64_t offset =
      seg->offset + daw_tempo_map_frame(&p->tempo, a) - seg->pos;
  return daw_arr_new_audio_part(h, p, t, a, b - a, s, offset) != NULL;
}

int daw_ui_take_place(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                      const DAW_SAMPLE *s, const DAW_CAPTURE_SEGMENT *seg,
                      size_t n, const int64_t *punch, int64_t span[2]) {
  int made = 0;
  for (size_t i = 0; i < n; i++) {
    int64_t a, b;
    if (!seg_ticks(&p->tempo, &seg[i], punch, &a, &b)) {
      continue;
    }
    if (!place_seg(h, p, t, s, &seg[i], a, b)) {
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
static long pair_notes(const DAW_CAPTURE *c, int lane, TAKE_NOTE **out) {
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
    if (e->lane != lane) {
      continue;
    }
    const uint8_t pi = e->pitch & 0x7f;
    last = e->tick > last ? e->tick : last;
    if (open[pi] >= 0) { /* its off, or struck again without one */
      v[open[pi]].end = e->tick;
      open[pi] = -1;
    }
    if (e->on && got < (long)n / 2 + 128) {
      open[pi] = (int)got;
      v[got++] = (TAKE_NOTE){e->tick, e->tick, pi, e->pass, e->velocity};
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

/* --- the controllers (m2) ------------------------------------------------ */

typedef struct {
  DAW_CAPTURE_CTL ev;
  int clip; /* t's index, or the pass's clip */
} TAKE_CTL;

static int by_lane(const void *a, const void *b) {
  const TAKE_CTL *x = a, *y = b;
  if (x->clip != y->clip) {
    return x->clip - y->clip;
  }
  if (x->ev.kind != y->ev.kind || x->ev.number != y->ev.number) {
    return x->ev.kind != y->ev.kind ? x->ev.kind - y->ev.kind
                                    : x->ev.number - y->ev.number;
  }
  return (x->ev.tick > y->ev.tick) - (x->ev.tick < y->ev.tick);
}

/* n events (one clip's, by lane then tick) into cl as its lanes' held
 * points: what a lane had over the stretch recorded (its first event to
 * its last) replaced; 0 out of memory */
static int put_ctls(DAW_HISTORY *h, DAW_CLIP *cl, const TAKE_CTL *v, size_t n) {
  daw_edit_touch_array(h, &cl->ctls, &cl->n_ctls, &cl->cap_ctls,
                       sizeof(*cl->ctls));
  for (size_t i = 0; i < n;) {
    size_t k = 1;
    while (i + k < n && v[i + k].ev.kind == v[i].ev.kind &&
           v[i + k].ev.number == v[i].ev.number) {
      k++;
    }
    const int64_t a = v[i].ev.tick - cl->start,
                  b = v[i + k - 1].ev.tick - cl->start;
    size_t first;
    size_t m = daw_clip_ctl_lane(cl, v[i].ev.kind, v[i].ev.number, &first);
    for (size_t j = first + m; j-- > first;) {
      if (cl->ctls[j].tick >= a && cl->ctls[j].tick <= b) {
        daw_clip_ctl_remove(cl, j);
      }
    }
    for (size_t j = i; j < i + k; j++) {
      const int at = daw_clip_ctl_add(cl, v[j].ev.kind, v[j].ev.number,
                                      v[j].ev.tick - cl->start, v[j].ev.value);
      if (at < 0) {
        return 0;
      }
      cl->ctls[at].shape = DAW_AUTO_HOLD; /* the steps as they were sent */
    }
    i += k;
  }
  return 1;
}

/* MIDI lane `lane`'s controllers (pass < 0: every pass's) with ticks in
 * [a, b) -- punch's too -- each into the clip `clip` gives it (-1 none);
 * out (n of them) by clip, lane and tick; how many, -1 out of memory */
static long take_ctls(const DAW_CAPTURE *c, int lane, int pass, int64_t a,
                      int64_t b, const int64_t *punch,
                      int (*clip)(const void *u, int64_t tick), const void *u,
                      TAKE_CTL **out) {
  const uint32_t n =
      c->ctls ? atomic_load_explicit(&c->n_ctls, memory_order_acquire) : 0;
  TAKE_CTL *v = malloc(((size_t)n + 1) * sizeof(*v));
  if (!v) {
    return -1;
  }
  long got = 0;
  for (uint32_t i = 0; i < n; i++) {
    const DAW_CAPTURE_CTL *e = &c->ctls[i];
    if (e->lane != lane || (pass >= 0 && e->pass != pass) || e->tick < a ||
        e->tick >= b ||
        (punch && (e->tick < punch[0] || e->tick >= punch[1])) ||
        e->kind == DAW_EV_EXPR) { /* a note's: put_exprs' */
      continue;
    }
    const int k = clip(u, e->tick);
    if (k >= 0) {
      v[got++] = (TAKE_CTL){*e, k};
    }
  }
  qsort(v, (size_t)got, sizeof(*v), by_lane);
  *out = v;
  return got;
}

static int clip_of_track(const void *u, int64_t tick) {
  return clip_under(u, tick);
}

static int the_clip(const void *u, int64_t tick) {
  (void)u, (void)tick;
  return 0;
}

/* t's clips given their events (take_ctls' order); 0 out of memory */
static int put_take_ctls(DAW_HISTORY *h, DAW_TRACK *t, const TAKE_CTL *v,
                         long n) {
  for (long i = 0; i < n;) {
    long k = 1;
    while (i + k < n && v[i + k].clip == v[i].clip) {
      k++;
    }
    if (!put_ctls(h, t->clips[v[i].clip], v + i, (size_t)k)) {
      return 0;
    }
    i += k;
  }
  return 1;
}

/* --- a note's expressions (m7 e5a) ------------------------------------- */

/* the note of pitch in cl sounding at tick (from its start; its end's
 * tick too: an off and a last value together), the latest started; -1 */
static int note_under(const DAW_CLIP *cl, uint8_t pitch, int64_t tick) {
  int best = -1;
  for (size_t i = 0; i < cl->n_notes; i++) {
    const DAW_NOTE *n = &cl->notes[i];
    if (n->pitch == pitch && n->start <= tick && tick <= n->start + n->length &&
        (best < 0 || n->start >= cl->notes[best].start)) {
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

/* key's curve of dim in cl thinned (daw_env_thin) -- none left when it
 * never left its rest; 0 out of memory */
static int thin_curve(DAW_CLIP *cl, uint32_t key, uint8_t dim) {
  size_t first;
  const size_t n = daw_note_ex_lane(cl, key, dim, &first);
  if (n < 2) {
    return 1;
  }
  DAW_ENVELOPE e = {0};
  e.points = malloc(n * sizeof *e.points);
  if (!e.points) {
    return 0;
  }
  const float tol = tolerance(dim);
  int moved = 0;
  for (size_t i = 0; i < n; i++) {
    const DAW_NOTE_EXPR *x = &cl->ex[first + i];
    /* scaled so the tolerance is the envelope's 0.005 */
    e.points[i] = (DAW_AUTO_POINT){x->tick, x->value * (0.005f / tol), x->curve,
                                   x->shape};
    moved |= x->value > tol || x->value < -tol;
  }
  e.n_points = e.cap_points = n;
  daw_env_thin(&e, 0.005f);
  /* those left kept as they were (both by tick, a jump's two in order) */
  size_t k = 0, j = 0;
  for (size_t i = 0; i < n; i++) {
    if (moved && j < e.n_points && e.points[j].tick == cl->ex[first + i].tick) {
      cl->ex[first + k++] = cl->ex[first + i];
      j++;
    }
  }
  memmove(cl->ex + first + k, cl->ex + first + n,
          (cl->n_ex - first - n) * sizeof *cl->ex);
  cl->n_ex -= n - k;
  free(e.points);
  return 1;
}

/* MIDI lane `lane`'s expressions (pass < 0: every pass's) with ticks in
 * [a, b) -- punch's too -- onto the notes they came with: in `only`, else
 * t's clip under each, the note of their pitch sounding there; the curves
 * they made thinned. How many points, -1 out of memory. */
static long put_exprs(DAW_HISTORY *h, DAW_TRACK *t, DAW_CLIP *only,
                      const DAW_CAPTURE *c, int lane, int pass, int64_t a,
                      int64_t b, const int64_t *punch) {
  const uint32_t n =
      c->ctls ? atomic_load_explicit(&c->n_ctls, memory_order_acquire) : 0;
  /* the curves made: their clip, key and dimension */
  typedef struct {
    DAW_CLIP *cl;
    uint32_t key;
    uint8_t dim;
  } MADE;
  MADE *made = NULL;
  size_t n_made = 0;
  long got = 0;
  for (uint32_t i = 0; i < n && got >= 0; i++) {
    const DAW_CAPTURE_CTL *e = &c->ctls[i];
    if (e->kind != DAW_EV_EXPR || e->number >= DAW_EXPRS || e->lane != lane ||
        (pass >= 0 && e->pass != pass) || e->tick < a || e->tick >= b ||
        (punch && (e->tick < punch[0] || e->tick >= punch[1]))) {
      continue;
    }
    const int at = only ? 0 : clip_under(t, e->tick);
    DAW_CLIP *cl = only ? only : (at >= 0 ? t->clips[at] : NULL);
    const int k = cl ? note_under(cl, e->pitch, e->tick - cl->start) : -1;
    if (k < 0) {
      continue;
    }
    daw_edit_touch_array(h, &cl->notes, &cl->n_notes, &cl->cap_notes,
                         sizeof(*cl->notes));
    daw_edit_touch_array(h, &cl->ex, &cl->n_ex, &cl->cap_ex, sizeof(*cl->ex));
    const uint32_t key = daw_note_ex_key(cl, (size_t)k);
    size_t m = 0;
    while (m < n_made && (made[m].cl != cl || made[m].key != key ||
                          made[m].dim != e->number)) {
      m++;
    }
    if (m == n_made) {
      MADE *v = realloc(made, (n_made + 1) * sizeof *v);
      if (!v) {
        got = -1;
        break;
      }
      made = v;
      made[n_made++] = (MADE){cl, key, e->number};
      /* what the curve had before is the take's to replace */
      size_t first;
      const size_t old = daw_note_ex_lane(cl, key, e->number, &first);
      if (old) {
        memmove(cl->ex + first, cl->ex + first + old,
                (cl->n_ex - first - old) * sizeof *cl->ex);
        cl->n_ex -= old;
      }
    }
    if (daw_note_ex_add(cl, key, e->number,
                        e->tick - cl->start - cl->notes[k].start,
                        e->value) < 0) {
      got = -1;
      break;
    }
    got++;
  }
  for (size_t m = 0; m < n_made && got >= 0; m++) {
    if (!thin_curve(made[m].cl, made[m].key, made[m].dim)) {
      got = -1;
    }
  }
  free(made);
  return got;
}

/* --- SysEx (m5c) -------------------------------------------------------- */

/* MIDI lane `lane`'s SysEx (pass < 0: every pass's) with ticks in [a, b)
 * -- punch's too -- into `only`, else t's clip under each (none: not
 * kept), `span` grown by those clips; how many, -1 out of memory */
static long put_sysex(DAW_HISTORY *h, DAW_TRACK *t, DAW_CLIP *only,
                      const DAW_CAPTURE *c, int lane, int pass, int64_t a,
                      int64_t b, const int64_t *punch, int64_t *span) {
  const uint32_t n =
      c->sx ? atomic_load_explicit(&c->n_sx, memory_order_acquire) : 0;
  long got = 0;
  for (uint32_t i = 0; i < n; i++) {
    const DAW_CAPTURE_SYSEX *e = &c->sx[i];
    if (e->lane != lane || (pass >= 0 && e->pass != pass) || e->tick < a ||
        e->tick >= b ||
        (punch && (e->tick < punch[0] || e->tick >= punch[1]))) {
      continue;
    }
    const int at = only ? 0 : clip_under(t, e->tick);
    DAW_CLIP *cl = only ? only : (at >= 0 ? t->clips[at] : NULL);
    if (!cl) {
      continue;
    }
    daw_edit_touch_array(h, &cl->sysex, &cl->n_sysex, &cl->cap_sysex,
                         sizeof(*cl->sysex));
    daw_edit_touch_array(h, &cl->sx_data, &cl->n_sx_data, &cl->cap_sx_data, 1);
    if (daw_clip_sysex_add(cl, e->tick - cl->start, c->sx_bytes + e->at,
                           e->len) < 0) {
      return -1;
    }
    got++;
    if (span) {
      span[0] = cl->start < span[0] ? cl->start : span[0];
      span[1] = daw_clip_end(cl) > span[1] ? daw_clip_end(cl) : span[1];
    }
  }
  return got;
}

/* whether MIDI lane `lane` took a controller (not a note's expression) or
 * a SysEx with its tick in [a, b), inside punch if there's one: what a
 * clip is made for as a note is */
static int kept_in(const DAW_CAPTURE *c, int lane, int64_t a, int64_t b,
                   const int64_t *punch) {
  if (punch) {
    a = a > punch[0] ? a : punch[0];
    b = b < punch[1] ? b : punch[1];
  }
  const uint32_t nc =
      c->ctls ? atomic_load_explicit(&c->n_ctls, memory_order_acquire) : 0;
  for (uint32_t i = 0; i < nc; i++) {
    const DAW_CAPTURE_CTL *e = &c->ctls[i];
    if (e->lane == lane && e->kind != DAW_EV_EXPR && e->tick >= a &&
        e->tick < b) {
      return 1;
    }
  }
  const uint32_t ns =
      c->sx ? atomic_load_explicit(&c->n_sx, memory_order_acquire) : 0;
  for (uint32_t i = 0; i < ns; i++) {
    if (c->sx[i].lane == lane && c->sx[i].tick >= a && c->sx[i].tick < b) {
      return 1;
    }
  }
  return 0;
}

int daw_ui_take_notes(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                      const DAW_CAPTURE *c, const int64_t *punch,
                      int64_t span[2]) {
  const int lane = daw_capture_midi_lane(c, t->id);
  if (!c->notes || t->kind != DAW_TRACK_MIDI || lane < 0) {
    return 0;
  }
  static int64_t run[DAW_CAPTURE_MARKS][2];
  TAKE_NOTE *v;
  const long n = pair_notes(c, lane, &v);
  if (n < 0) {
    return -1;
  }
  const size_t nr = played(p, c, punch, run);
  int placed = 0;
  DAW_ROLL_SEL sel = {0};
  /* a clip made where the take played over none, across the gap, if a
   * note starts inside it, or a controller or SysEx came there */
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
      int want = kept_in(c, lane, a, b, punch);
      for (long i = 0; i < n && !want; i++) {
        want = v[i].start >= a && v[i].start < b;
      }
      if (want && !daw_arr_new_clip(h, p, t, a, b - a)) {
        placed = -1;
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
  /* the controllers into the clips they fell in (made above) */
  TAKE_CTL *cv = NULL;
  const long nc = placed < 0 ? 0
                             : take_ctls(c, lane, -1, INT64_MIN, INT64_MAX,
                                         punch, clip_of_track, t, &cv);
  if (nc < 0 || (nc > 0 && !put_take_ctls(h, t, cv, nc))) {
    placed = -1;
  }
  for (long i = 0; i < nc && span; i++) {
    const DAW_CLIP *cl = t->clips[cv[i].clip];
    span[0] = cl->start < span[0] ? cl->start : span[0];
    span[1] = daw_clip_end(cl) > span[1] ? daw_clip_end(cl) : span[1];
  }
  free(cv);
  /* the SysEx the same way */
  const long ns = placed < 0 ? 0
                             : put_sysex(h, t, NULL, c, lane, -1, INT64_MIN,
                                         INT64_MAX, punch, span);
  if (ns < 0) {
    placed = -1;
  }
  /* the notes' own expressions (MPE's) onto them */
  if (placed >= 0 &&
      put_exprs(h, t, NULL, c, lane, -1, INT64_MIN, INT64_MAX, punch) < 0) {
    placed = -1;
  }
  return placed < 0 ? -1
                    : placed + (int)(nc > 0 ? nc : 0) + (int)(ns > 0 ? ns : 0);
}

/* --- take lanes (d4d) ---------------------------------------------------- */

/* whether a clip of t lies over [a, b) */
static int covered(const DAW_TRACK *t, int64_t a, int64_t b) {
  for (size_t i = 0; i < t->n_clips; i++) {
    if (daw_clip_end(t->clips[i]) > a && t->clips[i]->start < b) {
      return 1;
    }
  }
  return 0;
}

/* t's clips over [a, b) kept on a take lane of their own before a take
 * goes over them -- while t has no take lanes yet (once it has, its
 * clips are comps of them); 0 out of memory */
static int keep_old(DAW_HISTORY *h, DAW_TRACK *t, int64_t a, int64_t b) {
  if (t->n_takes || !covered(t, a, b)) {
    return 1;
  }
  DAW_TRACK *lane = daw_arr_take_new(h, t);
  for (size_t i = 0; lane && i < t->n_clips; i++) {
    const DAW_CLIP *c = t->clips[i];
    if (daw_clip_end(c) <= a || c->start >= b) {
      continue;
    }
    DAW_CLIP *d = daw_arr_clip_copy(c);
    if (!d || !daw_clip_attach(lane, lane->n_clips, d)) {
      daw_clip_free(d);
      return 0;
    }
    if (!daw_edit_clip_added(h, lane, lane->n_clips - 1)) {
      return 0;
    }
  }
  return lane != NULL;
}

int daw_ui_take_lanes(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                      const DAW_SAMPLE *s, const DAW_CAPTURE_SEGMENT *seg,
                      size_t n, const int64_t *punch) {
  int64_t lo = INT64_MAX, hi = INT64_MIN;
  size_t passes = 0;
  for (size_t i = 0; i < n; i++) {
    int64_t a, b;
    if (seg_ticks(&p->tempo, &seg[i], punch, &a, &b)) {
      passes++;
      lo = a < lo ? a : lo;
      hi = b > hi ? b : hi;
    }
  }
  if (!passes || (passes < 2 && !covered(t, lo, hi))) {
    return 0;
  }
  if (!keep_old(h, t, lo, hi)) {
    return -1;
  }
  int made = 0;
  for (size_t i = 0; i < n; i++) {
    int64_t a, b;
    if (!seg_ticks(&p->tempo, &seg[i], punch, &a, &b)) {
      continue;
    }
    DAW_TRACK *lane = daw_arr_take_new(h, t);
    if (!lane || !place_seg(h, p, lane, s, &seg[i], a, b)) {
      return -1;
    }
    made++;
  }
  t->takes_shown = 1;
  return made;
}

int daw_ui_take_note_lanes(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                           const DAW_CAPTURE *c, const int64_t *punch) {
  const int ml = daw_capture_midi_lane(c, t->id);
  if (!c->notes || t->kind != DAW_TRACK_MIDI || ml < 0) {
    return 0;
  }
  /* each mark's stretch in ticks */
  static int64_t run[DAW_CAPTURE_MARKS][2];
  const uint32_t nm = atomic_load_explicit(&c->n_marks, memory_order_acquire);
  const int64_t played =
      (int64_t)atomic_load_explicit(&c->played, memory_order_acquire);
  int64_t lo = INT64_MAX, hi = INT64_MIN;
  size_t passes = 0;
  for (uint32_t m = 0; m < nm; m++) {
    const int64_t f0 = (int64_t)c->mark[m].file;
    const int64_t f1 = m + 1 < nm ? (int64_t)c->mark[m + 1].file : played;
    const DAW_CAPTURE_SEGMENT seg = {c->mark[m].pos, 0, f1 - f0};
    if (f1 > f0 && seg_ticks(&p->tempo, &seg, punch, &run[m][0], &run[m][1])) {
      passes++;
      lo = run[m][0] < lo ? run[m][0] : lo;
      hi = run[m][1] > hi ? run[m][1] : hi;
    } else {
      run[m][0] = run[m][1] = 0;
    }
  }
  if (passes < 2) {
    return 0;
  }
  TAKE_NOTE *v;
  const long n = pair_notes(c, ml, &v);
  if (n < 0 || !keep_old(h, t, lo, hi)) {
    free(n < 0 ? NULL : v);
    return -1;
  }
  int made = 0;
  for (uint32_t m = 0; m < nm && made >= 0; m++) {
    const int64_t a = run[m][0], b = run[m][1];
    if (b <= a) {
      continue;
    }
    DAW_TRACK *lane = daw_arr_take_new(h, t);
    DAW_CLIP *cl = lane ? daw_arr_new_clip(h, p, lane, a, b - a) : NULL;
    for (long i = 0; cl && i < n; i++) {
      const TAKE_NOTE *e = &v[i];
      if (e->pass != m || e->start < a || e->start >= b) {
        continue;
      }
      const int64_t end = punch && e->end > b ? b : e->end;
      if (!daw_clip_note(cl, e->start - a, end > e->start ? end - e->start : 1,
                         e->pitch, e->velocity)) {
        cl = NULL;
      }
    }
    TAKE_CTL *cv = NULL;
    const long nc =
        cl ? take_ctls(c, ml, (int)m, a, b, punch, the_clip, NULL, &cv) : 0;
    if (nc < 0 || (nc > 0 && !put_ctls(h, cl, cv, (size_t)nc))) {
      cl = NULL;
    }
    free(cv);
    if (cl && put_sysex(h, t, cl, c, ml, (int)m, a, b, punch, NULL) < 0) {
      cl = NULL;
    }
    if (cl && put_exprs(h, t, cl, c, ml, (int)m, a, b, punch) < 0) {
      cl = NULL;
    }
    made = cl ? made + 1 : -1;
  }
  free(v);
  t->takes_shown = made > 0 ? 1 : t->takes_shown;
  return made;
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
