#include "dawproject_internal.h"
#include "engine/automation.h"
#include "engine/clips.h"
#include "json/buf.h"
#include "json/xml.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- clips -------------------------------------------------------------- */

typedef struct {
  int64_t lo, hi;            /* the window, ticks */
  int64_t fade_in, fade_out; /* frames, 0 none set */
  float gain;                /* dB */
  int depth;
} PLACE;

static const PLACE ALL = {-TICK_LIMIT, TICK_LIMIT, 0, 0, 0, 0};

int daw_dp_clip_cmp(const void *a, const void *b) {
  const DAW_CLIP *x = *(DAW_CLIP *const *)a, *y = *(DAW_CLIP *const *)b;
  return x->start < y->start ? -1 : x->start > y->start;
}

static void grow_end(CTX *c, int64_t end) {
  if (end > c->end) {
    c->end = end;
  }
}

/* an Audio's file, read; NULL (reported) when there's none */
static DAW_SAMPLE *audio_sample(CTX *c, int an, DAW_TRACK *t) {
  if (t->kind != DAW_TRACK_AUDIO) {
    daw_dp_report(c, "%s: audio on a MIDI track: dropped", t->name);
    return NULL;
  }
  int f = daw_dp_child(c, an, "File");
  char path[1024] = "";
  if (f >= 0) {
    daw_dp_attr_str(daw_dp_node(c, f), "path", path, sizeof path);
  }
  if (!path[0]) {
    daw_dp_report(c, "%s: an audio clip without a file", t->name);
    return NULL;
  }
  if (!c->files || !c->files->sample) {
    daw_dp_report(c, "audio clips: no files read");
    return NULL;
  }
  char err[512] = "";
  DAW_SAMPLE *s = c->files->sample(
      c->files->user, c->p, path,
      daw_dp_attr_bool(daw_dp_node(c, f), "external", 0), err, sizeof err);
  if (!s) {
    daw_dp_report(c, "%s: %s", path, err[0] ? err : "can't be read");
  }
  return s;
}

static int64_t sample_frames(const DAW_SAMPLE *s) {
  return (int64_t)(s->total ? s->total : s->frame_count);
}

/* clip cl's fades and gain from its place, the song grown to its end */
static void finish_audio(CTX *c, DAW_CLIP *cl, PLACE pl) {
  cl->gain = pl.gain;
  const int64_t hi = cl->start + cl->length;
  const int64_t frames = daw_dp_frame_of(c, hi) - daw_dp_frame_of(c, cl->start);
  if (pl.fade_in > 0) {
    cl->fade_in = pl.fade_in < frames ? pl.fade_in : frames;
  }
  if (pl.fade_out > 0) {
    cl->fade_out = pl.fade_out < frames ? pl.fade_out : frames;
  }
  grow_end(c, hi);
}

/* an Audio's file as a clip, its frame 0 sounding at frame origin, cut
 * to the window and the file's end */
static void audio(CTX *c, int an, DAW_TRACK *t, int64_t origin, PLACE pl) {
  DAW_SAMPLE *s = audio_sample(c, an, t);
  if (!s) {
    return;
  }
  int64_t total = sample_frames(s);
  int64_t fs = daw_dp_tick_of(c, origin),
          fe = daw_dp_tick_of(c, origin + total);
  int64_t lo = pl.lo > fs ? pl.lo : fs, hi = pl.hi;
  if (hi > fe) {
    if (hi - fe > (int64_t)DAW_PPQN * 4 * 64) {
      daw_dp_report(c, "audio clips far past their file's end: cut there");
    }
    hi = fe;
  }
  if (hi <= lo) {
    return;
  }
  int64_t offset = daw_dp_frame_of(c, lo) - origin;
  offset = offset < 0 ? 0 : offset > total ? total : offset;
  DAW_CLIP *cl = daw_clip_add_audio(t, lo, hi - lo, s, offset, c->p->rate);
  if (!cl) {
    c->failed = 1;
    return;
  }
  finish_audio(c, cl, pl);
}

/* a Warp read: its tick on the timeline, its frame of the file */
typedef struct {
  int64_t tick, frame;
} WARP;

/* whether the source's algorithm is ours: speed and pitch together */
static int repitched(const char *alg) {
  return !strcmp(alg, "repitch") || !strcmp(alg, "re-pitch") ||
         !strcmp(alg, "varispeed");
}

/* the BPM thousandths joining warps a and b (frames of a file at rate
 * over ticks), 0 out of the clip view's range (20 .. 999 BPM) or if a
 * stretch is faster than a clip plays or slower than 1/64 */
static uint32_t warp_bpm(const CTX *c, const WARP *w, size_t n, uint32_t rate) {
  for (size_t i = 0; i + 1 < n; i++) {
    const double tl = (double)(daw_dp_frame_of(c, w[i + 1].tick) -
                               daw_dp_frame_of(c, w[i].tick));
    const double speed = (double)(w[i + 1].frame - w[i].frame) / tl;
    if (!(speed <= DAW_CLIP_SPEED_MAX && speed >= 1.0 / 64)) {
      return 0;
    }
  }
  const double beats = (double)(w[n - 1].tick - w[0].tick) / DAW_PPQN;
  const double bpm =
      beats * 60.0 * rate / (double)(w[n - 1].frame - w[0].frame);
  return bpm >= 20.0 && bpm <= 999.0 ? (uint32_t)llround(bpm * 1000.0) : 0;
}

/* an Audio's file as a warped clip (d7c): two warps its BPM, more its
 * warp markers too, cut to the window and the file */
static void audio_warped(CTX *c, int an, DAW_TRACK *t, const WARP *w, size_t n,
                         PLACE pl) {
  DAW_SAMPLE *s = audio_sample(c, an, t);
  if (!s) {
    return;
  }
  uint32_t bpm = warp_bpm(c, w, n, s->rate);
  if (!bpm) {
    daw_dp_report(c, "warps too far from their file's speed: at its own speed "
                     "from their first");
    audio(c, an, t, daw_dp_frame_of(c, w[0].tick) - w[0].frame, pl);
    return;
  }
  char alg[64];
  if (!daw_dp_attr_str(daw_dp_node(c, an), "algorithm", alg, sizeof alg)) {
    daw_dp_report(c, "warped audio clips: played Re-Pitch (speed and pitch "
                     "together; the source names no algorithm)");
  } else if (!repitched(alg)) {
    daw_dp_report(c,
                  "warped audio clips: played Re-Pitch (speed and pitch "
                  "together; the source's %s kept pitch)",
                  alg);
  }
  /* within the tolerance of a steady tempo: that tempo, a copy */
  const DAW_TEMPO_SEG *g = daw_tempo_map_at(&c->p->tempo, w[0].tick);
  const DAW_TEMPO_SEG *g1 = daw_tempo_map_at(&c->p->tempo, w[n - 1].tick);
  const uint32_t steady =
      (uint32_t)llround(60000.0 * s->rate * (double)g->rate.den /
                        ((double)DAW_PPQN * (double)g->rate.num));
  if (n == 2 && g == g1 && fabs((double)bpm / steady - 1) <= WARP_TOLERANCE) {
    bpm = steady;
  }
  /* the map on a clip from tick 0 of the timeline, to find its edges:
   * two warps the first and the BPM */
  DAW_WARP_MARKER *mk = malloc(n * sizeof *mk);
  if (!mk) {
    c->failed = 1;
    return;
  }
  for (size_t i = 0; i < n; i++) {
    mk[i] = (DAW_WARP_MARKER){w[i].tick, w[i].frame};
  }
  DAW_CLIP map = {.sample = s,
                  .warp = 1,
                  .bpm_milli = bpm,
                  .markers = mk,
                  .n_markers = n > 2 ? n : 1};
  const int64_t ts = daw_clip_tick_of(&map, &c->p->tempo, 0);
  const int64_t te = daw_clip_tick_of(&map, &c->p->tempo, sample_frames(s));
  int64_t lo = pl.lo > ts ? pl.lo : ts, hi = pl.hi;
  if (hi > te) {
    if (hi - te > (int64_t)DAW_PPQN * 4 * 64) {
      daw_dp_report(c, "audio clips far past their file's end: cut there");
    }
    hi = te;
  }
  const int64_t offset =
      hi > lo ? daw_clip_offset_at(&map, &c->p->tempo, lo) : 0;
  free(mk);
  if (hi <= lo) {
    return;
  }
  DAW_CLIP *cl = daw_clip_add_audio(t, lo, hi - lo, s, offset, c->p->rate);
  if (!cl) {
    c->failed = 1;
    return;
  }
  cl->warp = 1;
  cl->bpm_milli = bpm;
  /* past two the markers: those in the clip and the one either side
   * (the speed across its edges), at most what a clip holds */
  size_t i0 = 0, i1 = n;
  while (n > 2 && i0 + 1 < n && w[i0 + 1].tick <= lo) {
    i0++;
  }
  while (n > 2 && i1 - 1 > i0 + 1 && w[i1 - 2].tick >= hi) {
    i1--;
  }
  if (n > 2 && i1 - i0 > DAW_CLIP_MARKERS_MAX) {
    daw_dp_report(c, "warps past %d in a clip: the rest at its BPM",
                  DAW_CLIP_MARKERS_MAX);
    i1 = i0 + DAW_CLIP_MARKERS_MAX;
  }
  for (size_t i = i0; n > 2 && i < i1; i++) {
    if (daw_clip_marker_add(cl, w[i].tick - lo, w[i].frame) < 0) {
      c->failed = 1; /* in order (read so): only memory */
      return;
    }
  }
  finish_audio(c, cl, pl);
}

/* a Warps: its Audio's file as a warped clip -- two warps in seconds of
 * it or more (d7c) -- else placed by its first warp; the source's
 * algorithm reported when it kept pitch (played Re-Pitch here) */
static void warps(CTX *c, int wn, DAW_TRACK *t, MAP m, PLACE pl) {
  const NODE *wnode = daw_dp_node(c, wn);
  MAP tm = daw_dp_map_unit(c, wnode, m);
  int content_seconds = daw_dp_unit(wnode, "contentTimeUnit", 1);
  size_t n = 0, bad = 0;
  FOR_CHILDREN(c, wn, i) { n += daw_dp_is(daw_dp_node(c, i), "Warp"); }
  WARP *w = n ? malloc(n * sizeof *w) : NULL;
  if (n && !w) {
    c->failed = 1;
    return;
  }
  /* the warps rising in both: one out of order dropped */
  size_t k = 0;
  FOR_CHILDREN(c, wn, i) {
    if (!daw_dp_is(daw_dp_node(c, i), "Warp")) {
      continue;
    }
    WARP v = {daw_dp_at(c, tm, daw_dp_attr_num(daw_dp_node(c, i), "time", 0)),
              content_seconds
                  ? daw_dp_secs(
                        c, daw_dp_attr_num(daw_dp_node(c, i), "contentTime", 0))
                  : 0};
    if (!k || !content_seconds ||
        (v.tick > w[k - 1].tick && v.frame > w[k - 1].frame)) {
      w[k++] = v;
    } else {
      bad++;
    }
  }
  if (!content_seconds) {
    daw_dp_report(c, "warps in beats of content: placed at their first warp");
    k = k ? 1 : 0;
  }
  if (bad) {
    daw_dp_report(c, "warps out of order: dropped");
  }
  int found = 0;
  FOR_CHILDREN(c, wn, i) {
    if (!daw_dp_is(daw_dp_node(c, i), "Audio")) {
      continue;
    }
    found = 1;
    if (k >= 2) {
      audio_warped(c, i, t, w, k, pl);
    } else {
      audio(c, i, t,
            k ? daw_dp_frame_of(c, w[0].tick) - w[0].frame
              : daw_dp_frame_of(c, daw_dp_at(c, tm, 0)),
            pl);
    }
  }
  if (!found) {
    daw_dp_report(c, "warped content other than audio: dropped");
  }
  free(w);
}

static void content(CTX *c, int parent, DAW_TRACK *t, MAP m, PLACE pl,
                    DAW_CLIP *into, int in_clip);

/* a clip in a window, onto t: a MIDI track's outermost clip is the one
 * made, the clips inside it adding their notes to it */
static void clip(CTX *c, int cn, DAW_TRACK *t, MAP m, PLACE pl,
                 DAW_CLIP *into) {
  const NODE *n = daw_dp_node(c, cn);
  if (pl.depth >= MAX_CLIP_DEPTH) {
    daw_dp_report(c, "clips nested deeper than %d: dropped", MAX_CLIP_DEPTH);
    return;
  }
  if (!daw_dp_attr_bool(n, "enable", 1)) {
    daw_dp_report(c, "disabled clips: dropped");
    return;
  }
  double time = daw_dp_attr_num(n, "time", 0);
  int64_t t0 = daw_dp_at(c, m, time);
  double dur = daw_dp_attr_num(n, "duration", -1);
  int64_t t1 = dur >= 0 ? daw_dp_at(c, m, time + dur) : pl.hi;
  PLACE in = pl;
  in.depth++;
  in.lo = t0 > pl.lo ? t0 : pl.lo;
  in.hi = t1 < pl.hi ? t1 : pl.hi;
  if (in.hi <= in.lo) {
    return;
  }
  int cs = daw_dp_unit(n, "contentTimeUnit", m.seconds);
  double ps = daw_dp_attr_num(n, "playStart", 0);
  if (ps < 0) {
    /* before the content's start (DawVert writes such): from its start */
    daw_dp_report(c,
                  "%s: clips playing from before their content: from its start",
                  t->name);
    ps = 0;
  }
  MAP cm = daw_dp_map_at(c, cs, t0, ps);
  int fs = daw_dp_unit(n, "fadeTimeUnit", m.seconds);
  double fi = daw_dp_attr_num(n, "fadeInTime", 0),
         fo = daw_dp_attr_num(n, "fadeOutTime", 0);
  if (fi > 0) {
    in.fade_in = daw_dp_span_frames(c, fs, in.lo, fi);
  }
  if (fo > 0) {
    in.fade_out = daw_dp_span_frames(c, fs, in.hi, fo);
  }
  if (t->kind == DAW_TRACK_MIDI && !into) {
    into = daw_clip_add(t, in.lo, in.hi - in.lo);
    if (!into) {
      c->failed = 1;
      return;
    }
    grow_end(c, in.hi);
  }
  double ls = daw_dp_attr_num(n, "loopStart", 0),
         le = daw_dp_attr_num(n, "loopEnd", -1);
  if (le <= ls) {
    content(c, cn, t, cm, in, into, 1);
    return;
  }
  if (t->kind != DAW_TRACK_MIDI) {
    daw_dp_report(c, "looped audio clips: played once");
    int64_t e = daw_dp_at(c, cm, le);
    in.hi = e < in.hi ? e : in.hi;
    if (in.hi > in.lo) {
      content(c, cn, t, cm, in, into, 1);
    }
    return;
  }
  if (daw_dp_at(c, cm, le) - daw_dp_at(c, cm, ls) < MIN_LOOP_TICKS) {
    daw_dp_report(c, "%s: loops shorter than a 1/64 note: played once",
                  t->name);
    content(c, cn, t, cm, in, into, 1);
    return;
  }
  /* the first pass from playStart to the loop's end, then the loop over
   * and over to the clip's end */
  for (int k = 0; k < MAX_REPEATS; k++) {
    if (++c->passes > MAX_PASSES) {
      daw_dp_report(c, "loops repeated more than %ld times in all: cut there",
                    MAX_PASSES);
      break;
    }
    if (k == MAX_REPEATS - 1) {
      daw_dp_report(c, "%s: a loop repeated more than %d times: cut there",
                    t->name, MAX_REPEATS);
    }
    double shift = k * (le - ls);
    MAP rm = cm;
    if (rm.seconds) {
      rm.frame += daw_dp_secs(c, shift);
    } else {
      rm.tick = daw_dp_clamp_tick((double)rm.tick + shift * DAW_PPQN);
    }
    int64_t lo = daw_dp_at(c, rm, k ? ls : ps), hi = daw_dp_at(c, rm, le);
    if (lo >= in.hi || hi <= lo) {
      break;
    }
    PLACE rep = in;
    rep.lo = lo > in.lo ? lo : in.lo;
    rep.hi = hi < in.hi ? hi : in.hi;
    if (rep.hi > rep.lo) {
      content(c, cn, t, rm, rep, into, 1);
    }
  }
}

/* a clip's gain from its Points on "gain" (the first value), dB */
static float gain_of(CTX *c, int pts, const char *track) {
  int first = -1, n = 0;
  FOR_CHILDREN(c, pts, i) {
    if (daw_dp_is(daw_dp_node(c, i), "RealPoint")) {
      first = first < 0 ? i : first;
      n++;
    }
  }
  if (first < 0) {
    return 0;
  }
  if (n > 1) {
    daw_dp_report(c, "%s: a clip's gain envelope: its first value", track);
  }
  double v = daw_dp_attr_num(daw_dp_node(c, first), "value", 1);
  if (daw_dp_attr_is(daw_dp_node(c, pts), "unit", "decibel")) {
    return (float)v;
  }
  return v > 0 ? (float)(20 * log10(v)) : -150.0f;
}

/* a Note's Points (pn) as note k of into's curve: its times from the
 * note's start (at tick s, `len` long; seconds: its timeline's unit), a
 * hold point a step, the rest linear; transpose in semitones, pressure
 * and timbre 0..1 (a percent's / 100). Another expression said. */
static void note_points(CTX *c, int pn, DAW_CLIP *into, size_t k, int seconds,
                        int64_t s, int64_t len) {
  int pts = 0;
  FOR_CHILDREN(c, pn, i) { pts += daw_dp_is(daw_dp_node(c, i), "RealPoint"); }
  if (!pts) {
    return;
  }
  const int tg = daw_dp_child(c, pn, "Target");
  char ex[64] = "";
  if (tg >= 0) {
    daw_dp_attr_str(daw_dp_node(c, tg), "expression", ex, sizeof ex);
  }
  const int dim = !strcmp(ex, "transpose") ? DAW_EXPR_PITCH
                  : !strcmp(ex, "pressure") || !strcmp(ex, "polyPressure")
                      ? DAW_EXPR_PRESSURE
                  : !strcmp(ex, "timbre") ? DAW_EXPR_TIMBRE
                                          : -1;
  if (dim < 0) {
    daw_dp_report(c, "per-note expressions (%s): not imported",
                  ex[0] ? ex : "?");
    return;
  }
  const NODE *pnode = daw_dp_node(c, pn);
  const MAP m = daw_dp_map_unit(c, pnode, daw_dp_map_at(c, seconds, s, 0));
  const double scale = daw_dp_attr_is(pnode, "unit", "percent") ? 0.01 : 1.0;
  const uint32_t key = daw_note_ex_key(into, k);
  FOR_CHILDREN(c, pn, i) {
    const NODE *pt = daw_dp_node(c, i);
    if (!daw_dp_is(pt, "RealPoint")) {
      continue;
    }
    int64_t tick = daw_dp_at(c, m, daw_dp_attr_num(pt, "time", 0)) - s;
    if (tick > len) {
      continue;
    }
    tick = tick > 0 ? tick : 0;
    const double v = daw_dp_attr_num(pt, "value", 0) * scale;
    const int at = daw_note_ex_add(into, key, (uint8_t)dim, tick, (float)v);
    if (at < 0) {
      c->failed = 1;
      return;
    }
    if (daw_dp_attr_is(pt, "interpolation", "hold")) {
      into->ex[at].shape = DAW_AUTO_HOLD;
    }
  }
}

static void notes(CTX *c, int nn, DAW_TRACK *t, MAP m, PLACE pl,
                  DAW_CLIP *into) {
  if (!into) {
    daw_dp_report(c, "%s: notes on an audio track: dropped", t->name);
    return;
  }
  MAP nm = daw_dp_map_unit(c, daw_dp_node(c, nn), m);
  FOR_CHILDREN(c, nn, i) {
    const NODE *n = daw_dp_node(c, i);
    if (!daw_dp_is(n, "Note")) {
      continue;
    }
    double time = daw_dp_attr_num(n, "time", 0),
           dur = daw_dp_attr_num(n, "duration", 0);
    int64_t s = daw_dp_at(c, nm, time), e = daw_dp_at(c, nm, time + dur);
    if (s < pl.lo || s >= pl.hi) {
      continue;
    }
    e = e > pl.hi ? pl.hi : e;
    double key = daw_dp_attr_num(n, "key", 60),
           vel = daw_dp_attr_num(n, "vel", 0.8);
    if (!(key >= 0 && key <= 127)) {
      continue;
    }
    vel = vel < 0 ? 0 : vel > 1 ? 1 : vel;
    if (!daw_clip_note(into, s - into->start, e > s ? e - s : 1, (uint8_t)key,
                       (float)vel)) {
      c->failed = 1;
      return;
    }
    /* per-note expressions (m7 e5b): Points on transpose, pressure,
     * timbre its curves; the rest said */
    FOR_CHILDREN(c, i, k) {
      if (daw_dp_is(daw_dp_node(c, k), "Points")) {
        note_points(c, k, into, into->n_notes - 1, nm.seconds, s,
                    e > s ? e - s : 1);
      }
    }
    if (c->failed) {
      return;
    }
  }
}

/* a point's value in unit as the mixer param's plain value (dB, pan) */
static float param_value(uint32_t param, const char *unit, double x) {
  if (param == DAW_MIXER_PAN) {
    return (float)(!strcmp(unit, "normalized") ? x * 2 - 1 : x);
  }
  /* a level: in dB, or a linear gain (normalized taken as one) */
  return !strcmp(unit, "decibel") ? (float)x
                                  : daw_mixer_gain_db((float)(x > 0 ? x : 0));
}

/* points of a mixer's parameter into its lane (d5c4): their times by m,
 * a hold a step (the value kept to the next point's tick) */
static void mixer_points(CTX *c, int pn, const PARAM_ID *pid, MAP m) {
  DAW_ENVELOPE *e = daw_env_get(pid->t, DAW_AUTO_MIXER, 0, pid->param);
  if (!e) {
    c->failed = 1;
    return;
  }
  char unit[16];
  if (!daw_dp_attr_str(daw_dp_node(c, pn), "unit", unit, sizeof unit)) {
    snprintf(unit, sizeof unit, "%s", pid->unit);
  }
  const DAW_PARAM_INFO *info = daw_mixer_param(pid->param);
  int64_t held_from = -1;
  float held = 0.0f;
  FOR_CHILDREN(c, pn, i) {
    const NODE *pt = daw_dp_node(c, i);
    if (!daw_dp_is(pt, "RealPoint")) {
      continue;
    }
    const int64_t tick = daw_dp_at(c, m, daw_dp_attr_num(pt, "time", 0));
    const float v = (float)daw_param_to_norm(
        info, param_value(pid->param, unit, daw_dp_attr_num(pt, "value", 0)));
    if (tick < 0) {
      continue;
    }
    if (held_from >= 0 && tick - 1 > held_from &&
        daw_env_insert(e, tick - 1, held) < 0) {
      c->failed = 1;
      return;
    }
    if (daw_env_insert(e, tick, v) < 0) {
      c->failed = 1;
      return;
    }
    const int hold = daw_dp_attr_is(pt, "interpolation", "hold");
    held_from = hold ? tick : -1;
    held = v;
  }
}

static void points(CTX *c, int pn, const DAW_TRACK *t, int in_clip, MAP m) {
  int pts = 0;
  FOR_CHILDREN(c, pn, i) { pts += !daw_dp_is(daw_dp_node(c, i), "Target"); }
  if (!pts) {
    return;
  }
  int tg = daw_dp_child(c, pn, "Target");
  char what[128] = "";
  if (tg >= 0 &&
      !daw_dp_attr_str(daw_dp_node(c, tg), "expression", what, sizeof what)) {
    daw_dp_attr_str(daw_dp_node(c, tg), "parameter", what, sizeof what);
  }
  if (in_clip) {
    daw_dp_report(c, "%s: a clip's %s: not imported", t ? t->name : "?",
                  what[0] ? what : "envelope");
    return;
  }
  /* a mixer's volume, pan or send: a lane (d5c4) */
  for (size_t i = 0; tg >= 0 && i < c->n_params; i++) {
    if (!strcmp(c->params[i].xml_id, what)) {
      mixer_points(c, pn, &c->params[i],
                   daw_dp_map_unit(c, daw_dp_node(c, pn), m));
      return;
    }
  }
  daw_dp_report(c,
                "%s: automation (%s): not imported (only a mixer's volume, pan "
                "and sends)",
                t ? t->name : "the arrangement", what[0] ? what : "?");
}

static int gain_points(const CTX *c, int i) {
  int tg = daw_dp_child(c, i, "Target");
  return tg >= 0 && daw_dp_attr_is(daw_dp_node(c, tg), "expression", "gain");
}

static void content(CTX *c, int parent, DAW_TRACK *t, MAP m, PLACE pl,
                    DAW_CLIP *into, int in_clip) {
  /* a level's gain first: Points on "gain" beside the audio */
  FOR_CHILDREN(c, parent, i) {
    if (in_clip && daw_dp_is(daw_dp_node(c, i), "Points") &&
        gain_points(c, i)) {
      pl.gain += gain_of(c, i, t->name);
    }
  }
  FOR_CHILDREN(c, parent, i) {
    const NODE *n = daw_dp_node(c, i);
    if (daw_dp_is(n, "Notes")) {
      notes(c, i, t, m, pl, into);
    } else if (daw_dp_is(n, "Clips")) {
      MAP cm = daw_dp_map_unit(c, n, m);
      FOR_CHILDREN(c, i, k) {
        if (daw_dp_is(daw_dp_node(c, k), "Clip")) {
          clip(c, k, t, cm, pl, into);
        }
      }
    } else if (daw_dp_is(n, "Lanes")) {
      content(c, i, t, daw_dp_map_unit(c, n, m), pl, into, in_clip);
    } else if (daw_dp_is(n, "Warps")) {
      warps(c, i, t, m, pl);
    } else if (daw_dp_is(n, "Audio")) {
      audio(c, i, t,
            daw_dp_frame_of(c, daw_dp_at(c, daw_dp_map_unit(c, n, m), 0)), pl);
    } else if (daw_dp_is(n, "Points")) {
      if (!(in_clip && gain_points(c, i))) {
        points(c, i, t, in_clip, m);
      }
    } else if (daw_dp_is(n, "Video")) {
      daw_dp_report(c, "video clips: dropped");
    } else if (daw_dp_is(n, "ClipSlot")) {
      daw_dp_report(c, "clip slots (the session view): not imported");
    }
  }
}

/* a track's notes straight on its lane: a clip from the first to the
 * last one's end */
static void bare_notes(CTX *c, int nn, DAW_TRACK *t, MAP m) {
  DAW_CLIP *cl = daw_clip_add(t, 0, 1);
  if (!cl) {
    c->failed = 1;
    return;
  }
  PLACE pl = ALL;
  pl.lo = 0;
  notes(c, nn, t, m, pl, cl);
  if (!cl->n_notes) {
    daw_clip_free(daw_clip_detach(t, t->n_clips - 1));
    return;
  }
  int64_t lo = cl->notes[0].start, hi = 0;
  for (size_t k = 0; k < cl->n_notes; k++) {
    const DAW_NOTE *nt = &cl->notes[k];
    lo = nt->start < lo ? nt->start : lo;
    hi = nt->start + nt->length > hi ? nt->start + nt->length : hi;
  }
  for (size_t k = 0; k < cl->n_notes; k++) {
    cl->notes[k].start -= lo;
  }
  cl->start = lo;
  cl->length = hi - lo;
  grow_end(c, hi);
}

/* whether a lane holds anything: a clip, a note, a point, audio */
static int holds(const CTX *c, int ln) {
  FOR_CHILDREN(c, ln, i) {
    const NODE *e = daw_dp_node(c, i);
    if (daw_dp_is(e, "Clip") || daw_dp_is(e, "Note") || daw_dp_is(e, "Audio") ||
        daw_dp_is(e, "Warp") || daw_dp_is(e, "RealPoint") ||
        daw_dp_is(e, "BoolPoint") || daw_dp_is(e, "IntegerPoint") ||
        daw_dp_is(e, "EnumPoint") || daw_dp_is(e, "Marker") || holds(c, i)) {
      return 1;
    }
  }
  return 0;
}

/* the arrangement's lanes: each names its track */
void daw_dp_lanes(CTX *c, int ln, DAW_TRACK *t, MAP m) {
  const NODE *n = daw_dp_node(c, ln);
  MAP lm = daw_dp_map_unit(c, n, m);
  char id[256];
  if (daw_dp_attr_str(n, "track", id, sizeof id)) {
    int k = daw_dp_track_by_id(c, id);
    t = k >= 0 ? c->p->tracks[k] : NULL;
    if (k == -1 && holds(c, ln)) {
      daw_dp_report(c, "clips or automation on the master: not imported");
    } else if (k == -2) {
      daw_dp_report(c, "lanes of a track that isn't there: dropped");
    }
  }
  PLACE pl = ALL;
  pl.lo = 0;
  FOR_CHILDREN(c, ln, i) {
    const NODE *e = daw_dp_node(c, i);
    if (daw_dp_is(e, "Lanes")) {
      daw_dp_lanes(c, i, t, lm);
    } else if (daw_dp_is(e, "Markers")) {
      daw_dp_markers(c, i, lm);
    } else if (!t) {
      continue;
    } else if (daw_dp_is(e, "Notes")) {
      if (t->kind == DAW_TRACK_MIDI) {
        bare_notes(c, i, t, lm);
      } else {
        daw_dp_report(c, "%s: notes on an audio track: dropped", t->name);
      }
    } else if (daw_dp_is(e, "Points")) {
      points(c, i, t, 0, lm);
    } else if (daw_dp_is(e, "Clips")) {
      MAP cm = daw_dp_map_unit(c, e, lm);
      FOR_CHILDREN(c, i, k) {
        if (daw_dp_is(daw_dp_node(c, k), "Clip")) {
          clip(c, k, t, cm, pl, NULL);
        }
      }
    } else if (daw_dp_is(e, "Warps")) {
      warps(c, i, t, lm, pl);
    } else if (daw_dp_is(e, "Audio")) {
      audio(c, i, t,
            daw_dp_frame_of(c, daw_dp_at(c, daw_dp_map_unit(c, e, lm), 0)), pl);
    } else if (daw_dp_is(e, "Video")) {
      daw_dp_report(c, "video clips: dropped");
    }
  }
}
