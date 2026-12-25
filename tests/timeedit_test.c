/* A time selection's edits past the clips (src/ui/timeedit.c): the
 * automation's and the tempo's stretches copied and pasted, the lines
 * outside kept; the automation cleared; time deleted and inserted over
 * the whole song -- clips, take lanes, lanes, tempo, markers, length.
 * Each edit undone gives back the project's text to the byte, redone
 * what it became, and still builds. */

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/automation.h"
#include "engine/edit.h"
#include "engine/plan/plan.h"
#include "import/project.h"
#include "ui/arrange/arrange.h"
#include "ui/timeedit.h"

#define RATE 48000
#define BEAT DAW_PPQN
#define BAR (4 * DAW_PPQN)

static char *text_of(const DAW_PROJECT *project) {
  char err[128];
  return daw_project_text(project, NULL, err, sizeof err);
}

static int builds(DAW_PROJECT *project) {
  char err[256];
  DAW_PLAN *plan = daw_plan_build(project, NULL, err, sizeof err);

  if (!plan) {
    printf("    (%s)\n", err);
  }

  daw_plan_free(plan);
  return plan != NULL;
}

typedef struct {
  DAW_PROJECT *p;
  DAW_HISTORY *h;
  char *before;
} CHECK;

static void start(CHECK *checks, const char *label) {
  checks->before = text_of(checks->p);
  daw_edit_begin(checks->h, label, 0);
}

static void check(CHECK *checks, const char *what) {
  daw_edit_end(checks->h);
  char *after = text_of(checks->p);
  int changed = after && checks->before && strcmp(after, checks->before);
  const char *label = daw_history_undo(checks->h);
  char *undone = text_of(checks->p);
  int ok_undo = label && undone && checks->before &&
                !strcmp(undone, checks->before) && builds(checks->p);
  const char *again = daw_history_redo(checks->h);
  char *redone = text_of(checks->p);
  int ok_redo =
      again && redone && after && !strcmp(redone, after) && builds(checks->p);

  DAW_TEST_ASSERT(changed && ok_undo && ok_redo,
                  "%s: undone as it was, redone as it became", what);
  free(after);
  free(undone);
  free(redone);
  free(checks->before);
  checks->before = NULL;
}

/* a track's clips as "start+length[pitch@start ...]" by start */
static const char *clips(const DAW_TRACK *track) {
  static char buf[1024];
  size_t off = 0;
  buf[0] = '\0';
  int64_t from = INT64_MIN;

  for (size_t k = 0; k < track->n_clips; k++) {
    const DAW_CLIP *best = NULL;
    for (size_t i = 0; i < track->n_clips; i++) {
      const DAW_CLIP *clip = track->clips[i];
      if (clip->start > from && (!best || clip->start < best->start)) {
        best = clip;
      }
    }

    if (!best) {
      break;
    }

    from = best->start;
    off += (size_t)snprintf(buf + off, sizeof buf - off, "%s%lld+%lld[",
                            k ? " " : "", (long long)best->start,
                            (long long)best->length);

    for (size_t count = 0; count < best->n_notes && off < sizeof buf; count++) {
      off += (size_t)snprintf(buf + off, sizeof buf - off, "%s%u@%lld",
                              count ? " " : "", best->notes[count].pitch,
                              (long long)best->notes[count].start);
    }

    off += (size_t)snprintf(buf + off, sizeof buf - off, "]");
  }

  return buf;
}

/* points as "tick:value" (value in hundredths), "|" a jump's second */
static const char *points(const DAW_AUTO_POINT *point, size_t count) {
  static char buf[1024];
  size_t off = 0;

  buf[0] = '\0';
  for (size_t i = 0; i < count && off < sizeof buf; i++) {
    const int jump = i && point[i].tick == point[i - 1].tick;
    if (!jump) {
      off +=
          (size_t)snprintf(buf + off, sizeof buf - off, "%s%lld:", i ? " " : "",
                           (long long)point[i].tick);
    }

    off +=
        (size_t)snprintf(buf + off, sizeof buf - off, "%s%d", jump ? "|" : "",
                         (int)(point[i].value * 100.0f + 0.5f));
  }

  return buf;
}

static const char *lane(const DAW_ENVELOPE *env) {
  return env ? points(env->points, env->n_points) : "(none)";
}

/* the tempo's points as "BPM@tick", "r" a ramp's */
static const char *tempos(const DAW_PROJECT *project) {
  static char buf[512];
  size_t off = 0;
  buf[0] = '\0';
  const DAW_TEMPO_MAP *tempo_map = &project->tempo;

  for (const DAW_TEMPO_SEG *seg = tempo_map->segs; seg && off < sizeof buf;
       seg = daw_tempo_map_next(tempo_map, seg)) {
    off += (size_t)snprintf(
        buf + off, sizeof buf - off, "%s%u@%lld%s%s",
        seg == tempo_map->segs ? "" : " ",
        (daw_tempo_bpm_milli(seg->rate, project->rate) + 500) / 1000,
        (long long)seg->tick, seg->ramp ? "r" : "",
        seg->beats_per_bar != 4 ? "/3" : "");
  }

  return buf;
}

static DAW_ENVELOPE *volume(DAW_TRACK *track) {
  return daw_env_find(track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
}

/* A (a synth, a bar-long clip at bar 2; its volume from 0.2 at 0 to 0.8
 * at bar 3, its synth's first knob 0.5 at bar 2), B (a synth, a 4-bar
 * clip from 0, a note each bar); 120 BPM, 140 from bar 3; a marker at
 * bar 4 */
static DAW_PROJECT *project(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track_a = daw_track_add(project, "A", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_b = daw_track_add(project, "B", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *synth = daw_chain_add(&track_a->chain, "daw.synth");
  daw_chain_add(&track_b->chain, "daw.synth");
  DAW_CLIP *clip = daw_clip_add(track_a, BAR, BAR);

  daw_clip_note(clip, 0, BEAT, 60, 0.5f);
  daw_clip_note(clip, 2 * BEAT, BEAT, 62, 0.5f);
  DAW_CLIP *other_clip = daw_clip_add(track_b, 0, 4 * BAR);

  for (int i = 0; i < 4; i++) {
    daw_clip_note(other_clip, i * BAR, BEAT, (uint8_t)(48 + i), 0.75f);
  }

  DAW_ENVELOPE *env = daw_env_get(track_a, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  daw_env_insert(env, 0, 0.2f);
  daw_env_insert(env, 2 * BAR, 0.8f);
  DAW_ENVELOPE *envelope = daw_env_get(track_a, DAW_AUTO_DEVICE, synth->id, 0);

  daw_env_insert(envelope, BAR, 0.5f);
  daw_tempo_map_set(&project->tempo, 2 * BAR, daw_tempo_bpm(140000, RATE), 4);
  daw_marker_add(project, 3 * BAR, "Verse");
  project->length = 4 * BAR;

  return project;
}

static void test_env_range(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *track_a = checks.p->tracks[0];
  DAW_TRACK *track_b = checks.p->tracks[1];

  DAW_TIME_ENV *env;
  size_t len;
  DAW_TEST_ASSERT(daw_time_env_copy(track_a, BAR, 3 * BAR, &env, &len) &&
                      len == 2,
                  "A's two lanes copied");
  DAW_TEST_ASSERT(
      !strcmp(points(env[0].points, env[0].n), "0:50 3840:80 7680:80"),
      "the volume's stretch: its value at the start, its point, "
      "its value at the end (%s)",
      points(env[0].points, env[0].n));
  DAW_TEST_ASSERT(!strcmp(points(env[1].points, env[1].n), "0:50 7680:50"),
                  "the knob's: its point at the start (%s)",
                  points(env[1].points, env[1].n));

  /* onto A two bars on: the volume's line before and after kept */
  start(&checks, "Paste");
  DAW_TEST_ASSERT(daw_time_env_paste(checks.h, checks.p, track_a, env, len,
                                     2 * BAR, 3 * BAR),
                  "pasted onto A");
  DAW_TEST_ASSERT(!strcmp(lane(volume(track_a)),
                          "0:20 7680:80 11520:80|50 15360:80 19200:80"),
                  "A's volume: 0.8 held up to bar 4, the stretch, 0.8 on "
                  "(%s)",
                  lane(volume(track_a)));
  check(&checks, "lanes pasted");

  /* onto B: its volume made, its knob's value either side; A's synth
   * isn't B's */
  start(&checks, "Paste");
  daw_time_env_paste(checks.h, checks.p, track_b, env, len, 2 * BAR, 0);
  const DAW_ENVELOPE *bv = volume(track_b);

  DAW_TEST_ASSERT(bv && bv->n_points == 5 && bv->points[1].tick == 0 &&
                      bv->points[1].value == 0.5f &&
                      bv->points[0].value == bv->points[4].value &&
                      track_b->n_envs == 1,
                  "B's volume from its knob, the stretch, back to the knob; "
                  "no lane for A's synth (%s)",
                  lane(bv));
  check(&checks, "a lane made by a paste");
  daw_time_env_free(env, len);

  start(&checks, "Delete");
  DAW_TEST_ASSERT(daw_time_env_clear(checks.h, track_a, BAR, 3 * BAR),
                  "cleared");
  DAW_TEST_ASSERT(!strcmp(lane(volume(track_a)),
                          "0:20 3840:50 11520:80|50 15360:80 19200:80"),
                  "A's volume (the paste's): a line from bar 2's value to "
                  "bar 4's (%s)",
                  lane(volume(track_a)));
  check(&checks, "lanes cleared");

  DAW_TEST_ASSERT(daw_time_env_copy(track_a, 6 * BAR, 7 * BAR, &env, &len) &&
                      len == 2 &&
                      !strcmp(points(env[0].points, env[0].n), "0:80 3840:80"),
                  "past the last point: the last value held");
  daw_time_env_free(env, len);
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

static void test_tempo_range(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TIME_TEMPO tempo;
  DAW_TEST_ASSERT(daw_time_tempo_copy(checks.p, BAR, 3 * BAR, &tempo) &&
                      tempo.n == 2,
                  "bars 2-3's tempo copied: its start's and bar 3's");
  start(&checks, "Paste");
  DAW_TEST_ASSERT(
      daw_time_tempo_paste(checks.h, checks.p, &tempo, 2 * BAR, 4 * BAR),
      "pasted at bar 5");
  DAW_TEST_ASSERT(
      !strcmp(tempos(checks.p), "120@0 140@7680 120@15360 140@19200"),
      "120 from bar 5, 140 from bar 6, on after it (%s)", tempos(checks.p));
  check(&checks, "a tempo pasted");
  daw_history_undo(checks.h);

  /* over a meter change: the meter kept, the copied tempo there */
  daw_tempo_map_set(&checks.p->tempo, 5 * BAR, daw_tempo_bpm(140000, RATE), 3);
  start(&checks, "Paste");
  daw_time_tempo_paste(checks.h, checks.p, &tempo, 2 * BAR, 4 * BAR);
  DAW_TEST_ASSERT(
      !strcmp(tempos(checks.p), "120@0 140@7680 120@15360 140@19200/3"),
      "bar 6's 3/4 kept, 140 there the copy's (%s)", tempos(checks.p));
  check(&checks, "a tempo pasted over a meter");
  daw_time_tempo_free(&tempo);

  /* bar 1 (120, nothing changing) pasted at bar 2: no point needed */
  daw_history_undo(checks.h);
  daw_time_tempo_copy(checks.p, 0, BAR, &tempo);
  start(&checks, "Paste");
  daw_time_tempo_paste(checks.h, checks.p, &tempo, BAR, BAR);
  DAW_TEST_ASSERT(!strcmp(tempos(checks.p), "120@0 140@7680 140@19200/3"),
                  "120 on through bar 2: no point made (%s)", tempos(checks.p));
  daw_edit_end(checks.h);
  free(checks.before);
  daw_time_tempo_free(&tempo);

  /* a ramp: its value at the start, ramping on */
  daw_history_undo(checks.h);
  daw_tempo_map_set_ramp(&checks.p->tempo, 0, 1);
  DAW_TEST_ASSERT(daw_time_tempo_copy(checks.p, BAR, 2 * BAR, &tempo) &&
                      tempo.n == 1 && tempo.points[0].ramp &&
                      daw_tempo_bpm_milli(tempo.points[0].rate, RATE) == 130000,
                  "a ramp's middle: 130 BPM, ramping");
  daw_time_tempo_free(&tempo);
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

static void test_delete(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *track_a = checks.p->tracks[0];
  DAW_TRACK *track_b = checks.p->tracks[1];
  /* a take on B: its clip over bar 2 to bar 4 */
  daw_edit_begin(checks.h, "Take", 0);
  DAW_TRACK *take = daw_arr_take_new(checks.h, track_b);

  daw_edit_end(checks.h);
  daw_clip_add(take, BAR + BEAT, 2 * BAR);

  start(&checks, "Delete Time");
  DAW_TEST_ASSERT(daw_time_delete(checks.h, checks.p, BAR, 2 * BAR),
                  "bar 2 deleted");
  DAW_TEST_ASSERT(!track_a->n_clips, "A's clip, all in it, gone (%s)",
                  clips(track_a));
  DAW_TEST_ASSERT(
      !strcmp(clips(track_b), "0+3840[48@0] 3840+7680[50@0 51@3840]"),
      "B's clip: its first bar, then the rest from bar 2 (%s)", clips(track_b));
  DAW_TEST_ASSERT(!strcmp(clips(take), "3840+4800[]"),
                  "the take's clip from bar 3 on, moved back (%s)",
                  clips(take));
  DAW_TEST_ASSERT(!strcmp(lane(volume(track_a)), "0:20 3840:50|80"),
                  "A's volume: up to 0.5, then 0.8 as from bar 3 (%s)",
                  lane(volume(track_a)));
  DAW_TEST_ASSERT(!strcmp(tempos(checks.p), "120@0 140@3840"),
                  "140 from bar 2 now (%s)", tempos(checks.p));
  DAW_TEST_ASSERT(checks.p->markers[0].tick == 2 * BAR &&
                      checks.p->length == 3 * BAR,
                  "the marker a bar back, the song a bar shorter");
  check(&checks, "time deleted");

  /* the stretch with the marker: it stays, at the cut */
  daw_history_undo(checks.h);
  start(&checks, "Delete Time");
  daw_time_delete(checks.h, checks.p, 3 * BAR - BEAT, 3 * BAR + BEAT);
  DAW_TEST_ASSERT(checks.p->n_markers == 1 &&
                      checks.p->markers[0].tick == 3 * BAR - BEAT,
                  "a marker in the stretch: at its start");
  check(&checks, "time over a marker deleted");
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

static void test_insert(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *track_a = checks.p->tracks[0];
  DAW_TRACK *track_b = checks.p->tracks[1];

  start(&checks, "Insert Silence");
  DAW_TEST_ASSERT(daw_time_insert(checks.h, checks.p, BAR, BAR),
                  "a bar at bar 2");
  DAW_TEST_ASSERT(!strcmp(clips(track_a), "7680+3840[60@0 62@1920]"),
                  "A's clip a bar later (%s)", clips(track_a));
  DAW_TEST_ASSERT(
      !strcmp(clips(track_b), "0+3840[48@0] 7680+11520[49@0 50@3840 "
                              "51@7680]"),
      "B's clip split there, its rest a bar later (%s)", clips(track_b));
  DAW_TEST_ASSERT(
      !strcmp(lane(volume(track_a)), "0:20 3840:50 7680:50 11520:80"),
      "A's volume held at 0.5 across it (%s)", lane(volume(track_a)));
  DAW_TEST_ASSERT(!strcmp(tempos(checks.p), "120@0 140@11520"),
                  "the tempo held (no point), 140 a bar later (%s)",
                  tempos(checks.p));
  DAW_TEST_ASSERT(checks.p->markers[0].tick == 4 * BAR &&
                      checks.p->length == 5 * BAR,
                  "the marker a bar on, the song a bar longer");
  check(&checks, "silence inserted");
  daw_history_undo(checks.h);

  /* at the start: the first point's tempo held, no point after it */
  start(&checks, "Insert Silence");
  daw_time_insert(checks.h, checks.p, 0, BAR);
  DAW_TEST_ASSERT(!strcmp(tempos(checks.p), "120@0 140@11520"),
                  "a bar at 0: 140 a bar later, nothing else (%s)",
                  tempos(checks.p));
  check(&checks, "silence inserted at the start");
  daw_history_undo(checks.h);

  /* inside a ramp: held at its value there, ramping on after */
  daw_tempo_map_set_ramp(&checks.p->tempo, 0, 1);
  start(&checks, "Insert Silence");
  daw_time_insert(checks.h, checks.p, BAR, BAR);
  DAW_TEST_ASSERT(
      !strcmp(tempos(checks.p), "120@0r 130@3840 130@7680r 140@11520"),
      "the ramp to 130 at bar 2, held, ramping on from bar 3 (%s)",
      tempos(checks.p));
  check(&checks, "silence inserted in a ramp");
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

/* the loop brace (the project's, saved): moved by the time's edits in
 * their command, off when it's taken out whole */
static void test_loop(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  checks.p->loop[0] = BAR + BEAT;
  checks.p->loop[1] = 3 * BAR;
  checks.p->looping = 1;
  start(&checks, "Delete Time");
  daw_time_delete(checks.h, checks.p, BAR, 2 * BAR);
  DAW_TEST_ASSERT(checks.p->loop[0] == BAR && checks.p->loop[1] == 2 * BAR &&
                      checks.p->looping,
                  "a loop's start in the deleted bar: at the cut, its end a "
                  "bar back");
  check(&checks, "the loop with the time deleted");
  daw_history_undo(checks.h);
  start(&checks, "Delete Time");
  daw_time_delete(checks.h, checks.p, BAR, 3 * BAR);
  DAW_TEST_ASSERT(checks.p->loop[0] == BAR && checks.p->loop[1] == BAR &&
                      !checks.p->looping,
                  "taken out whole: off");
  check(&checks, "the loop deleted with its time");
  daw_history_undo(checks.h);
  start(&checks, "Insert Silence");
  daw_time_insert(checks.h, checks.p, BAR, BAR);
  DAW_TEST_ASSERT(checks.p->loop[0] == 2 * BAR + BEAT &&
                      checks.p->loop[1] == 4 * BAR && checks.p->looping,
                  "silence before it: the loop a bar later");
  check(&checks, "the loop with silence inserted");
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

/* a curved segment cut by a range's edge: what's left of it on the line
 * it was (each piece's bend fitted; exact where the power's
 * self-similar) */
static void test_curve_cut(void) {
  DAW_TEST_ASSERT(daw_time_sub_curve(0.5f, 0.0, 0.3) == 0.5f &&
                      daw_time_sub_curve(-0.5f, 0.3, 1.0) == -0.5f &&
                      daw_time_sub_curve(0.0f, 0.2, 0.6) == 0.0f,
                  "a bend up's start, a bend down's end: the same curve");
  const float rest = daw_time_sub_curve(0.5f, 0.5, 1.0);

  DAW_TEST_ASSERT(rest > 0.0f && rest < 0.5f, "a bend up's end: gentler (%g)",
                  (double)rest);
  for (int sign = -1; sign <= 1; sign += 2) {
    CHECK checks = {project(), NULL, NULL};
    checks.h = daw_history_new(checks.p, 100);
    DAW_ENVELOPE *env = volume(checks.p->tracks[0]);
    env->points[0].curve = 0.8f * (float)sign;
    DAW_ENVELOPE old = *env;
    DAW_AUTO_POINT keep[2];

    memcpy(keep, env->points, sizeof keep);
    old.points = keep;
    start(&checks, "Delete Time");
    daw_time_delete(checks.h, checks.p, BAR / 2, BAR);
    double left = 0.0;
    double right = 0.0;

    for (int64_t tick = 0; tick < BAR / 2; tick += BEAT / 4) {
      const double d = fabs(daw_env_at(env, tick) - daw_env_at(&old, tick));
      left = d > left ? d : left;
    }

    for (int64_t tick = BAR / 2; tick < 3 * BAR / 2; tick += BEAT / 4) {
      const double d =
          fabs(daw_env_at(env, tick) - daw_env_at(&old, tick + BAR / 2));
      right = d > right ? d : right;
    }

    const double exact = sign > 0 ? left : right;
    const double fitted = sign > 0 ? right : left;

    /* (the curve kept as it was: 0.13 off on the bent-up's second
     * piece; one power's best there 0.0119) */
    DAW_TEST_ASSERT(exact < 1e-6 && fitted < 0.015,
                    "bent %s, half a bar cut: the %s piece exact, the other "
                    "within 0.015 of a 0.6 rise (%g, %g)",
                    sign > 0 ? "up" : "down", sign > 0 ? "first" : "second",
                    exact, fitted);
    check(&checks, "a curved segment cut");
    daw_history_free(checks.h);
    daw_project_free(checks.p);
  }
}

/* a held segment cut by Delete Time: held still, to its next point */
static void test_shape_cut(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_ENVELOPE *env = volume(checks.p->tracks[0]);

  env->points[0].shape = DAW_AUTO_HOLD;
  start(&checks, "Delete Time");
  daw_time_delete(checks.h, checks.p, BAR / 2, BAR);
  int held = 1;

  for (int64_t tick = 0; tick < 3 * BAR / 2; tick += BEAT / 4) {
    held &= fabs(daw_env_at(env, tick) - 0.2) < 1e-6;
  }

  DAW_TEST_ASSERT(held && fabs(daw_env_at(env, 3 * BAR / 2) - 0.8) < 1e-6,
                  "held at 0.2 across the cut, the jump where the point went");
  check(&checks, "a held segment cut");
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

int main(void) {
  test_curve_cut();
  test_shape_cut();
  test_loop();
  test_env_range();
  test_tempo_range();
  test_delete();
  test_insert();

  return daw_test_summary();
}
