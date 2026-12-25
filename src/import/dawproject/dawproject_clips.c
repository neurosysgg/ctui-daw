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
  const DAW_CLIP *x = *(DAW_CLIP *const *)a;
  const DAW_CLIP *y = *(DAW_CLIP *const *)b;
  return x->start < y->start ? -1 : x->start > y->start;
}

static void grow_end(CTX *ctx, int64_t end) {
  if (end > ctx->end) {
    ctx->end = end;
  }
}

/* an Audio's file, read; NULL (reported) when there's none */
static DAW_SAMPLE *audio_sample(CTX *ctx, int an, DAW_TRACK *track) {
  if (track->kind != DAW_TRACK_AUDIO) {
    daw_dp_report(ctx, "%s: audio on a MIDI track: dropped", track->name);
    return NULL;
  }

  int file_node = daw_dp_child(ctx, an, "File");
  char path[1024] = "";

  if (file_node >= 0) {
    daw_dp_attr_str(daw_dp_node(ctx, file_node), "path", path, sizeof path);
  }

  if (!path[0]) {
    daw_dp_report(ctx, "%s: an audio clip without a file", track->name);
    return NULL;
  }

  if (!ctx->files || !ctx->files->sample) {
    daw_dp_report(ctx, "audio clips: no files read");
    return NULL;
  }

  char err[512] = "";
  DAW_SAMPLE *sample = ctx->files->sample(
      ctx->files->user, ctx->p, path,
      daw_dp_attr_bool(daw_dp_node(ctx, file_node), "external", 0), err,
      sizeof err);

  if (!sample) {
    daw_dp_report(ctx, "%s: %s", path, err[0] ? err : "can't be read");
  }

  return sample;
}

static int64_t sample_frames(const DAW_SAMPLE *sample) {
  return (int64_t)(sample->total ? sample->total : sample->frame_count);
}

/* clip `clip`'s fades and gain from its place, the song grown to its end */
static void finish_audio(CTX *ctx, DAW_CLIP *clip, PLACE place) {
  clip->gain = place.gain;
  const int64_t hi = clip->start + clip->length;
  const int64_t frames =
      daw_dp_frame_of(ctx, hi) - daw_dp_frame_of(ctx, clip->start);

  if (place.fade_in > 0) {
    clip->fade_in = place.fade_in < frames ? place.fade_in : frames;
  }

  if (place.fade_out > 0) {
    clip->fade_out = place.fade_out < frames ? place.fade_out : frames;
  }

  grow_end(ctx, hi);
}

/* an Audio's file as a clip, its frame 0 sounding at frame origin, cut
 * to the window and the file's end */
static void audio(CTX *ctx, int an, DAW_TRACK *track, int64_t origin,
                  PLACE place) {
  DAW_SAMPLE *sample = audio_sample(ctx, an, track);
  if (!sample) {
    return;
  }

  int64_t total = sample_frames(sample);
  int64_t fs = daw_dp_tick_of(ctx, origin);
  int64_t frame_end = daw_dp_tick_of(ctx, origin + total);
  int64_t lo = place.lo > fs ? place.lo : fs;
  int64_t hi = place.hi;

  if (hi > frame_end) {
    if (hi - frame_end > (int64_t)DAW_PPQN * 4 * 64) {
      daw_dp_report(ctx, "audio clips far past their file's end: cut there");
    }

    hi = frame_end;
  }

  if (hi <= lo) {
    return;
  }

  int64_t offset = daw_dp_frame_of(ctx, lo) - origin;
  offset = offset < 0 ? 0 : offset > total ? total : offset;
  DAW_CLIP *clip =
      daw_clip_add_audio(track, lo, hi - lo, sample, offset, ctx->p->rate);

  if (!clip) {
    ctx->failed = 1;
    return;
  }

  finish_audio(ctx, clip, place);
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
static uint32_t warp_bpm(const CTX *ctx, const WARP *w, size_t count,
                         uint32_t rate) {
  for (size_t i = 0; i + 1 < count; i++) {
    const double tail = (double)(daw_dp_frame_of(ctx, w[i + 1].tick) -
                                 daw_dp_frame_of(ctx, w[i].tick));
    const double speed = (double)(w[i + 1].frame - w[i].frame) / tail;

    if (!(speed <= DAW_CLIP_SPEED_MAX && speed >= 1.0 / 64)) {
      return 0;
    }
  }

  const double beats = (double)(w[count - 1].tick - w[0].tick) / DAW_PPQN;
  const double bpm =
      beats * 60.0 * rate / (double)(w[count - 1].frame - w[0].frame);
  return bpm >= 20.0 && bpm <= 999.0 ? (uint32_t)llround(bpm * 1000.0) : 0;
}

/* an Audio's file as a warped clip (d7c): two warps its BPM, more its
 * warp markers too, cut to the window and the file */
static void audio_warped(CTX *ctx, int an, DAW_TRACK *track, const WARP *w,
                         size_t count, PLACE place) {
  DAW_SAMPLE *sample = audio_sample(ctx, an, track);
  if (!sample) {
    return;
  }

  uint32_t bpm = warp_bpm(ctx, w, count, sample->rate);
  if (!bpm) {
    daw_dp_report(ctx,
                  "warps too far from their file's speed: at its own speed "
                  "from their first");
    audio(ctx, an, track, daw_dp_frame_of(ctx, w[0].tick) - w[0].frame, place);
    return;
  }

  char alg[64];
  if (!daw_dp_attr_str(daw_dp_node(ctx, an), "algorithm", alg, sizeof alg)) {
    daw_dp_report(ctx, "warped audio clips: played Re-Pitch (speed and pitch "
                       "together; the source names no algorithm)");
  }

  else if (!repitched(alg)) {
    daw_dp_report(ctx,
                  "warped audio clips: played Re-Pitch (speed and pitch "
                  "together; the source's %s kept pitch)",
                  alg);
  }

  /* within the tolerance of a steady tempo: that tempo, a copy */
  const DAW_TEMPO_SEG *seg = daw_tempo_map_at(&ctx->p->tempo, w[0].tick);
  const DAW_TEMPO_SEG *g1 = daw_tempo_map_at(&ctx->p->tempo, w[count - 1].tick);
  const uint32_t steady =
      (uint32_t)llround(60000.0 * sample->rate * (double)seg->rate.den /
                        ((double)DAW_PPQN * (double)seg->rate.num));

  if (count == 2 && seg == g1 &&
      fabs((double)bpm / steady - 1) <= WARP_TOLERANCE) {
    bpm = steady;
  }

  /* the map on a clip from tick 0 of the timeline, to find its edges:
   * two warps the first and the BPM */
  DAW_WARP_MARKER *marker = malloc(count * sizeof *marker);
  if (!marker) {
    ctx->failed = 1;
    return;
  }

  for (size_t i = 0; i < count; i++) {
    marker[i] = (DAW_WARP_MARKER){w[i].tick, w[i].frame};
  }

  DAW_CLIP map = {.sample = sample,
                  .warp = 1,
                  .bpm_milli = bpm,
                  .markers = marker,
                  .n_markers = count > 2 ? count : 1};
  const int64_t ts = daw_clip_tick_of(&map, &ctx->p->tempo, 0);
  const int64_t tick_end =
      daw_clip_tick_of(&map, &ctx->p->tempo, sample_frames(sample));
  int64_t lo = place.lo > ts ? place.lo : ts;
  int64_t hi = place.hi;

  if (hi > tick_end) {
    if (hi - tick_end > (int64_t)DAW_PPQN * 4 * 64) {
      daw_dp_report(ctx, "audio clips far past their file's end: cut there");
    }

    hi = tick_end;
  }

  const int64_t offset =
      hi > lo ? daw_clip_offset_at(&map, &ctx->p->tempo, lo) : 0;
  free(marker);

  if (hi <= lo) {
    return;
  }

  DAW_CLIP *clip =
      daw_clip_add_audio(track, lo, hi - lo, sample, offset, ctx->p->rate);
  if (!clip) {
    ctx->failed = 1;
    return;
  }

  clip->warp = 1;
  clip->bpm_milli = bpm;
  /* past two the markers: those in the clip and the one either side
   * (the speed across its edges), at most what a clip holds */
  size_t i0 = 0;
  size_t i1 = count;

  while (count > 2 && i0 + 1 < count && w[i0 + 1].tick <= lo) {
    i0++;
  }

  while (count > 2 && i1 - 1 > i0 + 1 && w[i1 - 2].tick >= hi) {
    i1--;
  }

  if (count > 2 && i1 - i0 > DAW_CLIP_MARKERS_MAX) {
    daw_dp_report(ctx, "warps past %d in a clip: the rest at its BPM",
                  DAW_CLIP_MARKERS_MAX);
    i1 = i0 + DAW_CLIP_MARKERS_MAX;
  }

  for (size_t i = i0; count > 2 && i < i1; i++) {
    if (daw_clip_marker_add(clip, w[i].tick - lo, w[i].frame) < 0) {
      ctx->failed = 1; /* in order (read so): only memory */
      return;
    }
  }

  finish_audio(ctx, clip, place);
}

/* a Warps: its Audio's file as a warped clip -- two warps in seconds of
 * it or more (d7c) -- else placed by its first warp; the source's
 * algorithm reported when it kept pitch (played Re-Pitch here) */
static void warps(CTX *ctx, int wn, DAW_TRACK *track, MAP map, PLACE place) {
  const NODE *wnode = daw_dp_node(ctx, wn);
  MAP tm = daw_dp_map_unit(ctx, wnode, map);
  int content_seconds = daw_dp_unit(wnode, "contentTimeUnit", 1);
  size_t len = 0;
  size_t bad = 0;
  FOR_CHILDREN(ctx, wn, i) { len += daw_dp_is(daw_dp_node(ctx, i), "Warp"); }
  WARP *w = len ? malloc(len * sizeof *w) : NULL;

  if (len && !w) {
    ctx->failed = 1;
    return;
  }

  /* the warps rising in both: one out of order dropped */
  size_t count = 0;
  FOR_CHILDREN(ctx, wn, i) {
    if (!daw_dp_is(daw_dp_node(ctx, i), "Warp")) {
      continue;
    }

    WARP warp = {
        daw_dp_at(ctx, tm, daw_dp_attr_num(daw_dp_node(ctx, i), "time", 0)),
        content_seconds ? daw_dp_secs(ctx, daw_dp_attr_num(daw_dp_node(ctx, i),
                                                           "contentTime", 0))
                        : 0};
    if (!count || !content_seconds ||
        (warp.tick > w[count - 1].tick && warp.frame > w[count - 1].frame)) {
      w[count++] = warp;
    }

    else {
      bad++;
    }
  }

  if (!content_seconds) {
    daw_dp_report(ctx, "warps in beats of content: placed at their first warp");
    count = count ? 1 : 0;
  }

  if (bad) {
    daw_dp_report(ctx, "warps out of order: dropped");
  }

  int found = 0;
  FOR_CHILDREN(ctx, wn, i) {
    if (!daw_dp_is(daw_dp_node(ctx, i), "Audio")) {
      continue;
    }

    found = 1;
    if (count >= 2) {
      audio_warped(ctx, i, track, w, count, place);
    }

    else {
      audio(ctx, i, track,
            count ? daw_dp_frame_of(ctx, w[0].tick) - w[0].frame
                  : daw_dp_frame_of(ctx, daw_dp_at(ctx, tm, 0)),
            place);
    }
  }

  if (!found) {
    daw_dp_report(ctx, "warped content other than audio: dropped");
  }

  free(w);
}

static void content(CTX *ctx, int parent, DAW_TRACK *track, MAP map,
                    PLACE place, DAW_CLIP *into, int in_clip);

/* a clip in a window, onto `track`: a MIDI track's outermost clip is the one
 * made, the clips inside it adding their notes to it */
static void clip(CTX *ctx, int cn, DAW_TRACK *track, MAP map, PLACE place,
                 DAW_CLIP *into) {
  const NODE *node = daw_dp_node(ctx, cn);
  if (place.depth >= MAX_CLIP_DEPTH) {
    daw_dp_report(ctx, "clips nested deeper than %d: dropped", MAX_CLIP_DEPTH);
    return;
  }

  if (!daw_dp_attr_bool(node, "enable", 1)) {
    daw_dp_report(ctx, "disabled clips: dropped");
    return;
  }

  double time = daw_dp_attr_num(node, "time", 0);
  int64_t t0 = daw_dp_at(ctx, map, time);
  double duration = daw_dp_attr_num(node, "duration", -1);
  int64_t t1 = duration >= 0 ? daw_dp_at(ctx, map, time + duration) : place.hi;
  PLACE in = place;

  in.depth++;
  in.lo = t0 > place.lo ? t0 : place.lo;
  in.hi = t1 < place.hi ? t1 : place.hi;

  if (in.hi <= in.lo) {
    return;
  }

  int cs = daw_dp_unit(node, "contentTimeUnit", map.seconds);
  double playstart = daw_dp_attr_num(node, "playStart", 0);

  if (playstart < 0) {
    /* before the content's start (DawVert writes such): from its start */
    daw_dp_report(ctx,
                  "%s: clips playing from before their content: from its start",
                  track->name);
    playstart = 0;
  }

  MAP cm = daw_dp_map_at(ctx, cs, t0, playstart);
  int fs = daw_dp_unit(node, "fadeTimeUnit", map.seconds);
  double fadeintime = daw_dp_attr_num(node, "fadeInTime", 0);
  double fadeouttime = daw_dp_attr_num(node, "fadeOutTime", 0);

  if (fadeintime > 0) {
    in.fade_in = daw_dp_span_frames(ctx, fs, in.lo, fadeintime);
  }

  if (fadeouttime > 0) {
    in.fade_out = daw_dp_span_frames(ctx, fs, in.hi, fadeouttime);
  }

  if (track->kind == DAW_TRACK_MIDI && !into) {
    into = daw_clip_add(track, in.lo, in.hi - in.lo);
    if (!into) {
      ctx->failed = 1;
      return;
    }

    grow_end(ctx, in.hi);
  }

  double loopstart = daw_dp_attr_num(node, "loopStart", 0);
  double loopend = daw_dp_attr_num(node, "loopEnd", -1);

  if (loopend <= loopstart) {
    content(ctx, cn, track, cm, in, into, 1);
    return;
  }

  if (track->kind != DAW_TRACK_MIDI) {
    daw_dp_report(ctx, "looped audio clips: played once");
    int64_t at = daw_dp_at(ctx, cm, loopend);

    in.hi = at < in.hi ? at : in.hi;
    if (in.hi > in.lo) {
      content(ctx, cn, track, cm, in, into, 1);
    }

    return;
  }

  if (daw_dp_at(ctx, cm, loopend) - daw_dp_at(ctx, cm, loopstart) <
      MIN_LOOP_TICKS) {
    daw_dp_report(ctx, "%s: loops shorter than a 1/64 note: played once",
                  track->name);
    content(ctx, cn, track, cm, in, into, 1);
    return;
  }

  /* the first pass from playStart to the loop's end, then the loop over
   * and over to the clip's end */
  for (int k = 0; k < MAX_REPEATS; k++) {
    if (++ctx->passes > MAX_PASSES) {
      daw_dp_report(ctx, "loops repeated more than %ld times in all: cut there",
                    MAX_PASSES);
      break;
    }

    if (k == MAX_REPEATS - 1) {
      daw_dp_report(ctx, "%s: a loop repeated more than %d times: cut there",
                    track->name, MAX_REPEATS);
    }

    double shift = k * (loopend - loopstart);
    MAP rm = cm;

    if (rm.seconds) {
      rm.frame += daw_dp_secs(ctx, shift);
    }

    else {
      rm.tick = daw_dp_clamp_tick((double)rm.tick + shift * DAW_PPQN);
    }

    int64_t lo = daw_dp_at(ctx, rm, k ? loopstart : playstart);
    int64_t hi = daw_dp_at(ctx, rm, loopend);

    if (lo >= in.hi || hi <= lo) {
      break;
    }

    PLACE rep = in;
    rep.lo = lo > in.lo ? lo : in.lo;
    rep.hi = hi < in.hi ? hi : in.hi;

    if (rep.hi > rep.lo) {
      content(ctx, cn, track, rm, rep, into, 1);
    }
  }
}

/* a clip's gain from its Points on "gain" (the first value), dB */
static float gain_of(CTX *ctx, int points_node, const char *track) {
  int first = -1;
  int node = 0;

  FOR_CHILDREN(ctx, points_node, i) {
    if (daw_dp_is(daw_dp_node(ctx, i), "RealPoint")) {
      first = first < 0 ? i : first;
      node++;
    }
  }

  if (first < 0) {
    return 0;
  }

  if (node > 1) {
    daw_dp_report(ctx, "%s: a clip's gain envelope: its first value", track);
  }

  double value = daw_dp_attr_num(daw_dp_node(ctx, first), "value", 1);
  if (daw_dp_attr_is(daw_dp_node(ctx, points_node), "unit", "decibel")) {
    return (float)value;
  }

  return value > 0 ? (float)(20 * log10(value)) : -150.0f;
}

/* a Note's Points (pn) as note `idx` of into's curve: its times from the
 * note's start (at tick s, `len` long; seconds: its timeline's unit), a
 * hold point a step, the rest linear; transpose in semitones, pressure
 * and timbre 0..1 (a percent's / 100). Another expression said. */
static void note_points(CTX *ctx, int pn, DAW_CLIP *into, size_t idx,
                        int seconds, int64_t s, int64_t len) {
  int points_node = 0;
  FOR_CHILDREN(ctx, pn, i) {
    points_node += daw_dp_is(daw_dp_node(ctx, i), "RealPoint");
  }

  if (!points_node) {
    return;
  }

  const int tg = daw_dp_child(ctx, pn, "Target");
  char ex[64] = "";

  if (tg >= 0) {
    daw_dp_attr_str(daw_dp_node(ctx, tg), "expression", ex, sizeof ex);
  }

  const int dim = !strcmp(ex, "transpose") ? DAW_EXPR_PITCH
                  : !strcmp(ex, "pressure") || !strcmp(ex, "polyPressure")
                      ? DAW_EXPR_PRESSURE
                  : !strcmp(ex, "timbre") ? DAW_EXPR_TIMBRE
                                          : -1;
  if (dim < 0) {
    daw_dp_report(ctx, "per-note expressions (%s): not imported",
                  ex[0] ? ex : "?");
    return;
  }

  const NODE *pnode = daw_dp_node(ctx, pn);
  const MAP map =
      daw_dp_map_unit(ctx, pnode, daw_dp_map_at(ctx, seconds, s, 0));
  const double scale = daw_dp_attr_is(pnode, "unit", "percent") ? 0.01 : 1.0;
  const uint32_t key = daw_note_ex_key(into, idx);

  FOR_CHILDREN(ctx, pn, i) {
    const NODE *pt = daw_dp_node(ctx, i);
    if (!daw_dp_is(pt, "RealPoint")) {
      continue;
    }

    int64_t tick = daw_dp_at(ctx, map, daw_dp_attr_num(pt, "time", 0)) - s;
    if (tick > len) {
      continue;
    }

    tick = tick > 0 ? tick : 0;
    const double value = daw_dp_attr_num(pt, "value", 0) * scale;
    const int at = daw_note_ex_add(into, key, (uint8_t)dim, tick, (float)value);

    if (at < 0) {
      ctx->failed = 1;
      return;
    }

    if (daw_dp_attr_is(pt, "interpolation", "hold")) {
      into->ex[at].shape = DAW_AUTO_HOLD;
    }
  }
}

static void notes(CTX *ctx, int number, DAW_TRACK *track, MAP map, PLACE place,
                  DAW_CLIP *into) {
  if (!into) {
    daw_dp_report(ctx, "%s: notes on an audio track: dropped", track->name);
    return;
  }

  MAP nm = daw_dp_map_unit(ctx, daw_dp_node(ctx, number), map);
  FOR_CHILDREN(ctx, number, i) {
    const NODE *node = daw_dp_node(ctx, i);
    if (!daw_dp_is(node, "Note")) {
      continue;
    }

    double time = daw_dp_attr_num(node, "time", 0);
    double duration = daw_dp_attr_num(node, "duration", 0);
    int64_t at = daw_dp_at(ctx, nm, time);
    int64_t found_at = daw_dp_at(ctx, nm, time + duration);

    if (at < place.lo || at >= place.hi) {
      continue;
    }

    found_at = found_at > place.hi ? place.hi : found_at;
    double key = daw_dp_attr_num(node, "key", 60);
    double velocity = daw_dp_attr_num(node, "vel", 0.8);

    if (!(key >= 0 && key <= 127)) {
      continue;
    }

    velocity = velocity < 0 ? 0 : velocity > 1 ? 1 : velocity;
    if (!daw_clip_note(into, at - into->start,
                       found_at > at ? found_at - at : 1, (uint8_t)key,
                       (float)velocity)) {
      ctx->failed = 1;
      return;
    }

    /* per-note expressions (m7 e5b): Points on transpose, pressure,
     * timbre its curves; the rest said */
    FOR_CHILDREN(ctx, i, k) {
      if (daw_dp_is(daw_dp_node(ctx, k), "Points")) {
        note_points(ctx, k, into, into->n_notes - 1, nm.seconds, at,
                    found_at > at ? found_at - at : 1);
      }
    }

    if (ctx->failed) {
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

/* points of a mixer's parameter into its lane (d5c4): their times by `map`,
 * a hold a step (the value kept to the next point's tick) */
static void mixer_points(CTX *ctx, int pn, const PARAM_ID *pid, MAP map) {
  DAW_ENVELOPE *env = daw_env_get(pid->t, DAW_AUTO_MIXER, 0, pid->param);
  if (!env) {
    ctx->failed = 1;
    return;
  }

  char unit[16];
  if (!daw_dp_attr_str(daw_dp_node(ctx, pn), "unit", unit, sizeof unit)) {
    snprintf(unit, sizeof unit, "%s", pid->unit);
  }

  const DAW_PARAM_INFO *info = daw_mixer_param(pid->param);
  int64_t held_from = -1;
  float held = 0.0f;

  FOR_CHILDREN(ctx, pn, i) {
    const NODE *pt = daw_dp_node(ctx, i);
    if (!daw_dp_is(pt, "RealPoint")) {
      continue;
    }

    const int64_t tick = daw_dp_at(ctx, map, daw_dp_attr_num(pt, "time", 0));
    const float value = (float)daw_param_to_norm(
        info, param_value(pid->param, unit, daw_dp_attr_num(pt, "value", 0)));

    if (tick < 0) {
      continue;
    }

    if (held_from >= 0 && tick - 1 > held_from &&
        daw_env_insert(env, tick - 1, held) < 0) {
      ctx->failed = 1;
      return;
    }

    if (daw_env_insert(env, tick, value) < 0) {
      ctx->failed = 1;
      return;
    }

    const int hold = daw_dp_attr_is(pt, "interpolation", "hold");
    held_from = hold ? tick : -1;
    held = value;
  }
}

static void points(CTX *ctx, int pn, const DAW_TRACK *track, int in_clip,
                   MAP map) {
  int points_node = 0;
  FOR_CHILDREN(ctx, pn, i) {
    points_node += !daw_dp_is(daw_dp_node(ctx, i), "Target");
  }

  if (!points_node) {
    return;
  }

  int tg = daw_dp_child(ctx, pn, "Target");
  char what[128] = "";

  if (tg >= 0 &&
      !daw_dp_attr_str(daw_dp_node(ctx, tg), "expression", what, sizeof what)) {
    daw_dp_attr_str(daw_dp_node(ctx, tg), "parameter", what, sizeof what);
  }

  if (in_clip) {
    daw_dp_report(ctx, "%s: a clip's %s: not imported",
                  track ? track->name : "?", what[0] ? what : "envelope");
    return;
  }

  /* a mixer's volume, pan or send: a lane (d5c4) */
  for (size_t i = 0; tg >= 0 && i < ctx->n_params; i++) {
    if (!strcmp(ctx->params[i].xml_id, what)) {
      mixer_points(ctx, pn, &ctx->params[i],
                   daw_dp_map_unit(ctx, daw_dp_node(ctx, pn), map));
      return;
    }
  }

  daw_dp_report(ctx,
                "%s: automation (%s): not imported (only a mixer's volume, pan "
                "and sends)",
                track ? track->name : "the arrangement", what[0] ? what : "?");
}

static int gain_points(const CTX *ctx, int i) {
  int tg = daw_dp_child(ctx, i, "Target");
  return tg >= 0 && daw_dp_attr_is(daw_dp_node(ctx, tg), "expression", "gain");
}

static void content(CTX *ctx, int parent, DAW_TRACK *track, MAP map,
                    PLACE place, DAW_CLIP *into, int in_clip) {
  /* a level's gain first: Points on "gain" beside the audio */
  FOR_CHILDREN(ctx, parent, i) {
    if (in_clip && daw_dp_is(daw_dp_node(ctx, i), "Points") &&
        gain_points(ctx, i)) {
      place.gain += gain_of(ctx, i, track->name);
    }
  }

  FOR_CHILDREN(ctx, parent, i) {
    const NODE *node = daw_dp_node(ctx, i);
    if (daw_dp_is(node, "Notes")) {
      notes(ctx, i, track, map, place, into);
    }

    else if (daw_dp_is(node, "Clips")) {
      MAP cm = daw_dp_map_unit(ctx, node, map);
      FOR_CHILDREN(ctx, i, k) {
        if (daw_dp_is(daw_dp_node(ctx, k), "Clip")) {
          clip(ctx, k, track, cm, place, into);
        }
      }
    }

    else if (daw_dp_is(node, "Lanes")) {
      content(ctx, i, track, daw_dp_map_unit(ctx, node, map), place, into,
              in_clip);
    }

    else if (daw_dp_is(node, "Warps")) {
      warps(ctx, i, track, map, place);
    }

    else if (daw_dp_is(node, "Audio")) {
      audio(ctx, i, track,
            daw_dp_frame_of(ctx,
                            daw_dp_at(ctx, daw_dp_map_unit(ctx, node, map), 0)),
            place);
    }

    else if (daw_dp_is(node, "Points")) {
      if (!(in_clip && gain_points(ctx, i))) {
        points(ctx, i, track, in_clip, map);
      }
    }

    else if (daw_dp_is(node, "Video")) {
      daw_dp_report(ctx, "video clips: dropped");
    }

    else if (daw_dp_is(node, "ClipSlot")) {
      daw_dp_report(ctx, "clip slots (the session view): not imported");
    }
  }
}

/* a track's notes straight on its lane: a clip from the first to the
 * last one's end */
static void bare_notes(CTX *ctx, int number, DAW_TRACK *track, MAP map) {
  DAW_CLIP *clip = daw_clip_add(track, 0, 1);
  if (!clip) {
    ctx->failed = 1;
    return;
  }

  PLACE place = ALL;
  place.lo = 0;
  notes(ctx, number, track, map, place, clip);

  if (!clip->n_notes) {
    daw_clip_free(daw_clip_detach(track, track->n_clips - 1));
    return;
  }

  int64_t lo = clip->notes[0].start;
  int64_t hi = 0;

  for (size_t k = 0; k < clip->n_notes; k++) {
    const DAW_NOTE *note = &clip->notes[k];
    lo = note->start < lo ? note->start : lo;
    hi = note->start + note->length > hi ? note->start + note->length : hi;
  }

  for (size_t k = 0; k < clip->n_notes; k++) {
    clip->notes[k].start -= lo;
  }

  clip->start = lo;
  clip->length = hi - lo;
  grow_end(ctx, hi);
}

/* whether a lane holds anything: a clip, a note, a point, audio */
static int holds(const CTX *ctx, int ln) {
  FOR_CHILDREN(ctx, ln, i) {
    const NODE *node = daw_dp_node(ctx, i);
    if (daw_dp_is(node, "Clip") || daw_dp_is(node, "Note") ||
        daw_dp_is(node, "Audio") || daw_dp_is(node, "Warp") ||
        daw_dp_is(node, "RealPoint") || daw_dp_is(node, "BoolPoint") ||
        daw_dp_is(node, "IntegerPoint") || daw_dp_is(node, "EnumPoint") ||
        daw_dp_is(node, "Marker") || holds(ctx, i)) {
      return 1;
    }
  }

  return 0;
}

/* the arrangement's lanes: each names its track */
void daw_dp_lanes(CTX *ctx, int ln, DAW_TRACK *track, MAP map) {
  const NODE *node = daw_dp_node(ctx, ln);
  MAP lm = daw_dp_map_unit(ctx, node, map);
  char id[256];

  if (daw_dp_attr_str(node, "track", id, sizeof id)) {
    int idx = daw_dp_track_by_id(ctx, id);
    track = idx >= 0 ? ctx->p->tracks[idx] : NULL;

    if (idx == -1 && holds(ctx, ln)) {
      daw_dp_report(ctx, "clips or automation on the master: not imported");
    }

    else if (idx == -2) {
      daw_dp_report(ctx, "lanes of a track that isn't there: dropped");
    }
  }

  PLACE place = ALL;
  place.lo = 0;

  FOR_CHILDREN(ctx, ln, i) {
    const NODE *other_node = daw_dp_node(ctx, i);
    if (daw_dp_is(other_node, "Lanes")) {
      daw_dp_lanes(ctx, i, track, lm);
    }

    else if (daw_dp_is(other_node, "Markers")) {
      daw_dp_markers(ctx, i, lm);
    }

    else if (!track) {
      continue;
    }

    else if (daw_dp_is(other_node, "Notes")) {
      if (track->kind == DAW_TRACK_MIDI) {
        bare_notes(ctx, i, track, lm);
      }

      else {
        daw_dp_report(ctx, "%s: notes on an audio track: dropped", track->name);
      }
    }

    else if (daw_dp_is(other_node, "Points")) {
      points(ctx, i, track, 0, lm);
    }

    else if (daw_dp_is(other_node, "Clips")) {
      MAP cm = daw_dp_map_unit(ctx, other_node, lm);
      FOR_CHILDREN(ctx, i, k) {
        if (daw_dp_is(daw_dp_node(ctx, k), "Clip")) {
          clip(ctx, k, track, cm, place, NULL);
        }
      }
    }

    else if (daw_dp_is(other_node, "Warps")) {
      warps(ctx, i, track, lm, place);
    }

    else if (daw_dp_is(other_node, "Audio")) {
      audio(ctx, i, track,
            daw_dp_frame_of(
                ctx, daw_dp_at(ctx, daw_dp_map_unit(ctx, other_node, lm), 0)),
            place);
    }

    else if (daw_dp_is(other_node, "Video")) {
      daw_dp_report(ctx, "video clips: dropped");
    }
  }
}
