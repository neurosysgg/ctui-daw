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

static char *text_of(const DAW_PROJECT *p) {
  char err[128];
  return daw_project_text(p, NULL, err, sizeof err);
}

static int builds(DAW_PROJECT *p) {
  char err[256];
  DAW_PLAN *pl = daw_plan_build(p, NULL, err, sizeof err);
  if (!pl) {
    printf("    (%s)\n", err);
  }
  daw_plan_free(pl);
  return pl != NULL;
}

typedef struct {
  DAW_PROJECT *p;
  DAW_HISTORY *h;
  char *before;
} CHECK;

static void start(CHECK *c, const char *label) {
  c->before = text_of(c->p);
  daw_edit_begin(c->h, label, 0);
}

static void check(CHECK *c, const char *what) {
  daw_edit_end(c->h);
  char *after = text_of(c->p);
  int changed = after && c->before && strcmp(after, c->before);
  const char *label = daw_history_undo(c->h);
  char *undone = text_of(c->p);
  int ok_undo = label && undone && c->before && !strcmp(undone, c->before) &&
                builds(c->p);
  const char *again = daw_history_redo(c->h);
  char *redone = text_of(c->p);
  int ok_redo =
      again && redone && after && !strcmp(redone, after) && builds(c->p);
  DAW_TEST_ASSERT(changed && ok_undo && ok_redo,
                  "%s: undone as it was, redone as it became", what);
  free(after);
  free(undone);
  free(redone);
  free(c->before);
  c->before = NULL;
}

/* a track's clips as "start+length[pitch@start ...]" by start */
static const char *clips(const DAW_TRACK *t) {
  static char buf[1024];
  size_t o = 0;
  buf[0] = '\0';
  int64_t from = INT64_MIN;
  for (size_t k = 0; k < t->n_clips; k++) {
    const DAW_CLIP *best = NULL;
    for (size_t i = 0; i < t->n_clips; i++) {
      const DAW_CLIP *c = t->clips[i];
      if (c->start > from && (!best || c->start < best->start)) {
        best = c;
      }
    }
    if (!best) {
      break;
    }
    from = best->start;
    o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%lld+%lld[", k ? " " : "",
                          (long long)best->start, (long long)best->length);
    for (size_t n = 0; n < best->n_notes && o < sizeof buf; n++) {
      o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%u@%lld", n ? " " : "",
                            best->notes[n].pitch,
                            (long long)best->notes[n].start);
    }
    o += (size_t)snprintf(buf + o, sizeof buf - o, "]");
  }
  return buf;
}

/* points as "tick:value" (value in hundredths), "|" a jump's second */
static const char *points(const DAW_AUTO_POINT *p, size_t n) {
  static char buf[1024];
  size_t o = 0;
  buf[0] = '\0';
  for (size_t i = 0; i < n && o < sizeof buf; i++) {
    const int jump = i && p[i].tick == p[i - 1].tick;
    if (!jump) {
      o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%lld:", i ? " " : "",
                            (long long)p[i].tick);
    }
    o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%d", jump ? "|" : "",
                          (int)(p[i].value * 100.0f + 0.5f));
  }
  return buf;
}

static const char *lane(const DAW_ENVELOPE *e) {
  return e ? points(e->points, e->n_points) : "(none)";
}

/* the tempo's points as "BPM@tick", "r" a ramp's */
static const char *tempos(const DAW_PROJECT *p) {
  static char buf[512];
  size_t o = 0;
  buf[0] = '\0';
  const DAW_TEMPO_MAP *m = &p->tempo;
  for (const DAW_TEMPO_SEG *g = m->segs; g && o < sizeof buf;
       g = daw_tempo_map_next(m, g)) {
    o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%u@%lld%s%s",
                          g == m->segs ? "" : " ",
                          (daw_tempo_bpm_milli(g->rate, p->rate) + 500) / 1000,
                          (long long)g->tick, g->ramp ? "r" : "",
                          g->beats_per_bar != 4 ? "/3" : "");
  }
  return buf;
}

static DAW_ENVELOPE *volume(DAW_TRACK *t) {
  return daw_env_find(t, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
}

/* A (a synth, a bar-long clip at bar 2; its volume from 0.2 at 0 to 0.8
 * at bar 3, its synth's first knob 0.5 at bar 2), B (a synth, a 4-bar
 * clip from 0, a note each bar); 120 BPM, 140 from bar 3; a marker at
 * bar 4 */
static DAW_PROJECT *project(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *a = daw_track_add(p, "A", DAW_TRACK_MIDI, -1);
  DAW_TRACK *b = daw_track_add(p, "B", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *sa = daw_chain_add(&a->chain, "daw.synth");
  daw_chain_add(&b->chain, "daw.synth");
  DAW_CLIP *c = daw_clip_add(a, BAR, BAR);
  daw_clip_note(c, 0, BEAT, 60, 0.5f);
  daw_clip_note(c, 2 * BEAT, BEAT, 62, 0.5f);
  DAW_CLIP *d = daw_clip_add(b, 0, 4 * BAR);
  for (int i = 0; i < 4; i++) {
    daw_clip_note(d, i * BAR, BEAT, (uint8_t)(48 + i), 0.75f);
  }
  DAW_ENVELOPE *v = daw_env_get(a, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  daw_env_insert(v, 0, 0.2f);
  daw_env_insert(v, 2 * BAR, 0.8f);
  DAW_ENVELOPE *k = daw_env_get(a, DAW_AUTO_DEVICE, sa->id, 0);
  daw_env_insert(k, BAR, 0.5f);
  daw_tempo_map_set(&p->tempo, 2 * BAR, daw_tempo_bpm(140000, RATE), 4);
  daw_marker_add(p, 3 * BAR, "Verse");
  p->length = 4 * BAR;
  return p;
}

static void test_env_range(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *a = c.p->tracks[0], *b = c.p->tracks[1];

  DAW_TIME_ENV *e;
  size_t n;
  DAW_TEST_ASSERT(daw_time_env_copy(a, BAR, 3 * BAR, &e, &n) && n == 2,
                  "A's two lanes copied");
  DAW_TEST_ASSERT(!strcmp(points(e[0].points, e[0].n), "0:50 3840:80 7680:80"),
                  "the volume's stretch: its value at the start, its point, "
                  "its value at the end (%s)",
                  points(e[0].points, e[0].n));
  DAW_TEST_ASSERT(!strcmp(points(e[1].points, e[1].n), "0:50 7680:50"),
                  "the knob's: its point at the start (%s)",
                  points(e[1].points, e[1].n));

  /* onto A two bars on: the volume's line before and after kept */
  start(&c, "Paste");
  DAW_TEST_ASSERT(daw_time_env_paste(c.h, c.p, a, e, n, 2 * BAR, 3 * BAR),
                  "pasted onto A");
  DAW_TEST_ASSERT(
      !strcmp(lane(volume(a)), "0:20 7680:80 11520:80|50 15360:80 19200:80"),
      "A's volume: 0.8 held up to bar 4, the stretch, 0.8 on "
      "(%s)",
      lane(volume(a)));
  check(&c, "lanes pasted");

  /* onto B: its volume made, its knob's value either side; A's synth
   * isn't B's */
  start(&c, "Paste");
  daw_time_env_paste(c.h, c.p, b, e, n, 2 * BAR, 0);
  const DAW_ENVELOPE *bv = volume(b);
  DAW_TEST_ASSERT(bv && bv->n_points == 5 && bv->points[1].tick == 0 &&
                      bv->points[1].value == 0.5f &&
                      bv->points[0].value == bv->points[4].value &&
                      b->n_envs == 1,
                  "B's volume from its knob, the stretch, back to the knob; "
                  "no lane for A's synth (%s)",
                  lane(bv));
  check(&c, "a lane made by a paste");
  daw_time_env_free(e, n);

  start(&c, "Delete");
  DAW_TEST_ASSERT(daw_time_env_clear(c.h, a, BAR, 3 * BAR), "cleared");
  DAW_TEST_ASSERT(
      !strcmp(lane(volume(a)), "0:20 3840:50 11520:80|50 15360:80 19200:80"),
      "A's volume (the paste's): a line from bar 2's value to "
      "bar 4's (%s)",
      lane(volume(a)));
  check(&c, "lanes cleared");

  DAW_TEST_ASSERT(daw_time_env_copy(a, 6 * BAR, 7 * BAR, &e, &n) && n == 2 &&
                      !strcmp(points(e[0].points, e[0].n), "0:80 3840:80"),
                  "past the last point: the last value held");
  daw_time_env_free(e, n);
  daw_history_free(c.h);
  daw_project_free(c.p);
}

static void test_tempo_range(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TIME_TEMPO t;
  DAW_TEST_ASSERT(daw_time_tempo_copy(c.p, BAR, 3 * BAR, &t) && t.n == 2,
                  "bars 2-3's tempo copied: its start's and bar 3's");
  start(&c, "Paste");
  DAW_TEST_ASSERT(daw_time_tempo_paste(c.h, c.p, &t, 2 * BAR, 4 * BAR),
                  "pasted at bar 5");
  DAW_TEST_ASSERT(!strcmp(tempos(c.p), "120@0 140@7680 120@15360 140@19200"),
                  "120 from bar 5, 140 from bar 6, on after it (%s)",
                  tempos(c.p));
  check(&c, "a tempo pasted");
  daw_history_undo(c.h);

  /* over a meter change: the meter kept, the copied tempo there */
  daw_tempo_map_set(&c.p->tempo, 5 * BAR, daw_tempo_bpm(140000, RATE), 3);
  start(&c, "Paste");
  daw_time_tempo_paste(c.h, c.p, &t, 2 * BAR, 4 * BAR);
  DAW_TEST_ASSERT(!strcmp(tempos(c.p), "120@0 140@7680 120@15360 140@19200/3"),
                  "bar 6's 3/4 kept, 140 there the copy's (%s)", tempos(c.p));
  check(&c, "a tempo pasted over a meter");
  daw_time_tempo_free(&t);

  /* bar 1 (120, nothing changing) pasted at bar 2: no point needed */
  daw_history_undo(c.h);
  daw_time_tempo_copy(c.p, 0, BAR, &t);
  start(&c, "Paste");
  daw_time_tempo_paste(c.h, c.p, &t, BAR, BAR);
  DAW_TEST_ASSERT(!strcmp(tempos(c.p), "120@0 140@7680 140@19200/3"),
                  "120 on through bar 2: no point made (%s)", tempos(c.p));
  daw_edit_end(c.h);
  free(c.before);
  daw_time_tempo_free(&t);

  /* a ramp: its value at the start, ramping on */
  daw_history_undo(c.h);
  daw_tempo_map_set_ramp(&c.p->tempo, 0, 1);
  DAW_TEST_ASSERT(daw_time_tempo_copy(c.p, BAR, 2 * BAR, &t) && t.n == 1 &&
                      t.points[0].ramp &&
                      daw_tempo_bpm_milli(t.points[0].rate, RATE) == 130000,
                  "a ramp's middle: 130 BPM, ramping");
  daw_time_tempo_free(&t);
  daw_history_free(c.h);
  daw_project_free(c.p);
}

static void test_delete(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *a = c.p->tracks[0], *b = c.p->tracks[1];
  /* a take on B: its clip over bar 2 to bar 4 */
  daw_edit_begin(c.h, "Take", 0);
  DAW_TRACK *take = daw_arr_take_new(c.h, b);
  daw_edit_end(c.h);
  daw_clip_add(take, BAR + BEAT, 2 * BAR);

  start(&c, "Delete Time");
  DAW_TEST_ASSERT(daw_time_delete(c.h, c.p, BAR, 2 * BAR), "bar 2 deleted");
  DAW_TEST_ASSERT(!a->n_clips, "A's clip, all in it, gone (%s)", clips(a));
  DAW_TEST_ASSERT(!strcmp(clips(b), "0+3840[48@0] 3840+7680[50@0 51@3840]"),
                  "B's clip: its first bar, then the rest from bar 2 (%s)",
                  clips(b));
  DAW_TEST_ASSERT(!strcmp(clips(take), "3840+4800[]"),
                  "the take's clip from bar 3 on, moved back (%s)",
                  clips(take));
  DAW_TEST_ASSERT(!strcmp(lane(volume(a)), "0:20 3840:50|80"),
                  "A's volume: up to 0.5, then 0.8 as from bar 3 (%s)",
                  lane(volume(a)));
  DAW_TEST_ASSERT(!strcmp(tempos(c.p), "120@0 140@3840"),
                  "140 from bar 2 now (%s)", tempos(c.p));
  DAW_TEST_ASSERT(c.p->markers[0].tick == 2 * BAR && c.p->length == 3 * BAR,
                  "the marker a bar back, the song a bar shorter");
  check(&c, "time deleted");

  /* the stretch with the marker: it stays, at the cut */
  daw_history_undo(c.h);
  start(&c, "Delete Time");
  daw_time_delete(c.h, c.p, 3 * BAR - BEAT, 3 * BAR + BEAT);
  DAW_TEST_ASSERT(c.p->n_markers == 1 && c.p->markers[0].tick == 3 * BAR - BEAT,
                  "a marker in the stretch: at its start");
  check(&c, "time over a marker deleted");
  daw_history_free(c.h);
  daw_project_free(c.p);
}

static void test_insert(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *a = c.p->tracks[0], *b = c.p->tracks[1];
  start(&c, "Insert Silence");
  DAW_TEST_ASSERT(daw_time_insert(c.h, c.p, BAR, BAR), "a bar at bar 2");
  DAW_TEST_ASSERT(!strcmp(clips(a), "7680+3840[60@0 62@1920]"),
                  "A's clip a bar later (%s)", clips(a));
  DAW_TEST_ASSERT(!strcmp(clips(b), "0+3840[48@0] 7680+11520[49@0 50@3840 "
                                    "51@7680]"),
                  "B's clip split there, its rest a bar later (%s)", clips(b));
  DAW_TEST_ASSERT(!strcmp(lane(volume(a)), "0:20 3840:50 7680:50 11520:80"),
                  "A's volume held at 0.5 across it (%s)", lane(volume(a)));
  DAW_TEST_ASSERT(!strcmp(tempos(c.p), "120@0 140@11520"),
                  "the tempo held (no point), 140 a bar later (%s)",
                  tempos(c.p));
  DAW_TEST_ASSERT(c.p->markers[0].tick == 4 * BAR && c.p->length == 5 * BAR,
                  "the marker a bar on, the song a bar longer");
  check(&c, "silence inserted");
  daw_history_undo(c.h);

  /* at the start: the first point's tempo held, no point after it */
  start(&c, "Insert Silence");
  daw_time_insert(c.h, c.p, 0, BAR);
  DAW_TEST_ASSERT(!strcmp(tempos(c.p), "120@0 140@11520"),
                  "a bar at 0: 140 a bar later, nothing else (%s)",
                  tempos(c.p));
  check(&c, "silence inserted at the start");
  daw_history_undo(c.h);

  /* inside a ramp: held at its value there, ramping on after */
  daw_tempo_map_set_ramp(&c.p->tempo, 0, 1);
  start(&c, "Insert Silence");
  daw_time_insert(c.h, c.p, BAR, BAR);
  DAW_TEST_ASSERT(!strcmp(tempos(c.p), "120@0r 130@3840 130@7680r 140@11520"),
                  "the ramp to 130 at bar 2, held, ramping on from bar 3 (%s)",
                  tempos(c.p));
  check(&c, "silence inserted in a ramp");
  daw_history_free(c.h);
  daw_project_free(c.p);
}

/* the loop brace (the project's, saved): moved by the time's edits in
 * their command, off when it's taken out whole */
static void test_loop(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  c.p->loop[0] = BAR + BEAT;
  c.p->loop[1] = 3 * BAR;
  c.p->looping = 1;
  start(&c, "Delete Time");
  daw_time_delete(c.h, c.p, BAR, 2 * BAR);
  DAW_TEST_ASSERT(c.p->loop[0] == BAR && c.p->loop[1] == 2 * BAR &&
                      c.p->looping,
                  "a loop's start in the deleted bar: at the cut, its end a "
                  "bar back");
  check(&c, "the loop with the time deleted");
  daw_history_undo(c.h);
  start(&c, "Delete Time");
  daw_time_delete(c.h, c.p, BAR, 3 * BAR);
  DAW_TEST_ASSERT(c.p->loop[0] == BAR && c.p->loop[1] == BAR && !c.p->looping,
                  "taken out whole: off");
  check(&c, "the loop deleted with its time");
  daw_history_undo(c.h);
  start(&c, "Insert Silence");
  daw_time_insert(c.h, c.p, BAR, BAR);
  DAW_TEST_ASSERT(c.p->loop[0] == 2 * BAR + BEAT && c.p->loop[1] == 4 * BAR &&
                      c.p->looping,
                  "silence before it: the loop a bar later");
  check(&c, "the loop with silence inserted");
  daw_history_free(c.h);
  daw_project_free(c.p);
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
    CHECK c = {project(), NULL, NULL};
    c.h = daw_history_new(c.p, 100);
    DAW_ENVELOPE *v = volume(c.p->tracks[0]);
    v->points[0].curve = 0.8f * (float)sign;
    DAW_ENVELOPE old = *v;
    DAW_AUTO_POINT keep[2];
    memcpy(keep, v->points, sizeof keep);
    old.points = keep;
    start(&c, "Delete Time");
    daw_time_delete(c.h, c.p, BAR / 2, BAR);
    double left = 0.0, right = 0.0;
    for (int64_t t = 0; t < BAR / 2; t += BEAT / 4) {
      const double d = fabs(daw_env_at(v, t) - daw_env_at(&old, t));
      left = d > left ? d : left;
    }
    for (int64_t t = BAR / 2; t < 3 * BAR / 2; t += BEAT / 4) {
      const double d = fabs(daw_env_at(v, t) - daw_env_at(&old, t + BAR / 2));
      right = d > right ? d : right;
    }
    const double exact = sign > 0 ? left : right,
                 fitted = sign > 0 ? right : left;
    /* (the curve kept as it was: 0.13 off on the bent-up's second
     * piece; one power's best there 0.0119) */
    DAW_TEST_ASSERT(exact < 1e-6 && fitted < 0.015,
                    "bent %s, half a bar cut: the %s piece exact, the other "
                    "within 0.015 of a 0.6 rise (%g, %g)",
                    sign > 0 ? "up" : "down", sign > 0 ? "first" : "second",
                    exact, fitted);
    check(&c, "a curved segment cut");
    daw_history_free(c.h);
    daw_project_free(c.p);
  }
}

/* a held segment cut by Delete Time: held still, to its next point */
static void test_shape_cut(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_ENVELOPE *v = volume(c.p->tracks[0]);
  v->points[0].shape = DAW_AUTO_HOLD;
  start(&c, "Delete Time");
  daw_time_delete(c.h, c.p, BAR / 2, BAR);
  int held = 1;
  for (int64_t t = 0; t < 3 * BAR / 2; t += BEAT / 4) {
    held &= fabs(daw_env_at(v, t) - 0.2) < 1e-6;
  }
  DAW_TEST_ASSERT(held && fabs(daw_env_at(v, 3 * BAR / 2) - 0.8) < 1e-6,
                  "held at 0.2 across the cut, the jump where the point went");
  check(&c, "a held segment cut");
  daw_history_free(c.h);
  daw_project_free(c.p);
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
