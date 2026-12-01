/* A MIDI clip's controller lanes (the MIDI update's m2, model.h's
 * DAW_CLIP_CTL): kept by lane and tick, their values between points, the
 * events the score makes of them (the value at the clip's start, each
 * change at its resolution, a program's at its points, cut at the clip's
 * end), the chase at a locate, the file, and the clips' edits -- a split
 * plays the same bits as the clip whole and undoes to the byte. */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/automation.h"
#include "engine/edit.h"
#include "engine/engine.h"
#include "engine/render.h"
#include "engine/score.h"
#include "import/project.h"
#include "rt_guard.h"
#include "taker_device.h"
#include "ui/arrange/arrange.h"

#define RATE 48000
#define BEAT DAW_PPQN
#define BAR (4 * DAW_PPQN)
#define FRAMES (8 * 24000) /* 2 bars at 120 */

/* one MIDI track, the taker on it, a clip of 4 beats at bar 2 */
static DAW_PROJECT *project(DAW_CLIP **clip) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 4 * BAR;
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  taker(&t->chain);
  *clip = daw_clip_add(t, BAR, 4 * BEAT);
  return p;
}

static void test_model(void) {
  DAW_CLIP c = {0};
  daw_clip_ctl_add(&c, DAW_EV_BEND, 0, 100, 0.5f);
  daw_clip_ctl_add(&c, DAW_EV_CC, 74, 50, 0.25f);
  daw_clip_ctl_add(&c, DAW_EV_CC, 74, 0, 0.0f);
  daw_clip_ctl_add(&c, DAW_EV_CC, 1, 10, 2.0f); /* clamped */
  DAW_TEST_ASSERT(c.n_ctls == 4 && c.ctls[0].number == 1 &&
                      c.ctls[0].value == 1.0f && c.ctls[1].number == 74 &&
                      c.ctls[1].tick == 0 && c.ctls[2].tick == 50 &&
                      c.ctls[3].kind == DAW_EV_BEND,
                  "by lane (CC 1, CC 74, the bend), then tick; clamped");
  daw_clip_ctl_add(&c, DAW_EV_CC, 74, 50, 0.75f);
  const int third = daw_clip_ctl_add(&c, DAW_EV_CC, 74, 50, 1.0f);
  size_t first;
  const size_t n = daw_clip_ctl_lane(&c, DAW_EV_CC, 74, &first);
  DAW_TEST_ASSERT(n == 3 && first == 1 && third == 3 &&
                      c.ctls[2].value == 0.25f && c.ctls[3].value == 1.0f,
                  "a jump at 50 (two points), a third there replacing the "
                  "second");
  DAW_TEST_ASSERT(daw_clip_ctl_lane(&c, DAW_EV_CC, 7, &first) == 0 &&
                      first == 1,
                  "a lane it hasn't: none, where it'd go (between CC 1's and "
                  "CC 74's)");
  DAW_TEST_ASSERT(daw_clip_ctl_add(&c, DAW_EV_CC14, 40, 0, 0.5f) < 0 &&
                      daw_clip_ctl_add(&c, DAW_EV_BEND, 3, 0, 0.5f) < 0 &&
                      daw_clip_ctl_add(&c, DAW_EV_SYSEX, 0, 0, 0.5f) < 0,
                  "a 14-bit CC past 31, a bend's number, a SysEx: no lane");
  const double at25 = daw_clip_ctl_at(c.ctls + 1, 3, 25);
  DAW_TEST_ASSERT(fabs(at25 - 0.125) < 1e-9 &&
                      daw_clip_ctl_at(c.ctls + 1, 3, 50) == 1.0f &&
                      daw_clip_ctl_at(c.ctls + 1, 3, 999) == 1.0f &&
                      daw_clip_ctl_at(c.ctls + 1, 3, -5) == 0.0f,
                  "straight between points, the jump's second at it, held "
                  "past the last, the first's before it (%g)",
                  at25);
  daw_clip_ctl_remove(&c, 0);
  DAW_TEST_ASSERT(c.n_ctls == 4 && c.ctls[0].number == 74, "removed");
  DAW_CLIP_CTL prog[2] = {{DAW_EV_PROGRAM, 0, DAW_AUTO_CURVE, 0.0f, 0, 0},
                          {DAW_EV_PROGRAM, 0, DAW_AUTO_CURVE, 1.0f, 0, 100}};
  DAW_TEST_ASSERT(daw_clip_ctl_at(prog, 2, 99) == 0.0f,
                  "a program's held to its next point");
  DAW_CTL_EVENT ev;
  const uint32_t mid = daw_clip_ctl_event(DAW_EV_BEND, 0, 0.5, &ev);
  const float rest = ev.value;
  daw_clip_ctl_event(DAW_EV_BEND, 0, 0.0, &ev);
  const float low = ev.value;
  daw_clip_ctl_event(DAW_EV_BEND, 0, 1.0, &ev);
  DAW_TEST_ASSERT(mid == 8192 && rest == 0.0f && low == -1.0f &&
                      ev.value == 1.0f,
                  "a bend: 0.5 its rest (8192, 0), its ends -1 and 1");
  const uint32_t q = daw_clip_ctl_event(DAW_EV_CC, 7, 0.5, &ev);
  DAW_TEST_ASSERT(q == 64 && ev.value == 64.0f / 127.0f && ev.number == 7,
                  "a CC at 7 bits: 0.5 is 64");
  daw_clip_ctl_event(DAW_EV_PROGRAM, 0, 9.0 / 127.0, &ev);
  DAW_TEST_ASSERT(ev.number == 9 && ev.id == DAW_EV_NO_BANK,
                  "a program its number, no bank");
  DAW_TEST_ASSERT(!strcmp(daw_clip_ctl_kind_id(DAW_EV_CC14), "cc14") &&
                      daw_clip_ctl_kind_of("pressure") == DAW_EV_PRESSURE &&
                      daw_clip_ctl_kind_of("nrpn") == DAW_EV_NRPN &&
                      !strcmp(daw_clip_ctl_kind_id(DAW_EV_RPN), "rpn") &&
                      daw_clip_ctl_kind_of("aftertouch") == -1 &&
                      !daw_clip_ctl_kind_id(DAW_EV_SYSEX),
                  "the kinds' names in the file");
  free(c.ctls);
}

/* the score's events of a lane (kind, number), into ev / frame */
static size_t lane_events(const DAW_SCORE *s, uint8_t kind, uint16_t number,
                          DAW_CTL_EVENT *ev, int64_t *frame, size_t max) {
  size_t n = 0;
  for (size_t i = 0; i < s->n_events && n < max; i++) {
    const DAW_EVENT *e = &s->events[i];
    if (e->ctl && e->c.kind == kind &&
        (kind == DAW_EV_PROGRAM || e->c.number == number)) {
      frame[n] = e->frame;
      ev[n++] = e->c;
    }
  }
  return n;
}

static void test_score(void) {
  DAW_CLIP *c;
  DAW_PROJECT *p = project(&c);
  daw_clip_ctl_add(c, DAW_EV_CC, 74, 0, 0.0f); /* a beat's ramp */
  daw_clip_ctl_add(c, DAW_EV_CC, 74, BEAT, 1.0f);
  daw_clip_ctl_add(c, DAW_EV_BEND, 0, BEAT / 2, 0.5f); /* one point */
  daw_clip_ctl_add(c, DAW_EV_PROGRAM, 0, 0, 5 / 127.0f);
  daw_clip_ctl_add(c, DAW_EV_PROGRAM, 0, BEAT, 9 / 127.0f);
  daw_clip_ctl_add(c, DAW_EV_CC, 1, 0, 0.0f); /* past the clip's end */
  daw_clip_ctl_add(c, DAW_EV_CC, 1, 6 * BEAT, 1.0f);
  const int h = daw_clip_ctl_add(c, DAW_EV_CC, 2, 0, 0.0f); /* held */
  daw_clip_ctl_add(c, DAW_EV_CC, 2, BEAT, 1.0f);
  c->ctls[h].shape = DAW_AUTO_HOLD;
  char err[256];
  DAW_SCORE *s = daw_score_build(p, err, sizeof err);
  if (!s) {
    DAW_TEST_ASSERT(0, "%s", err);
    daw_project_free(p);
    return;
  }
  const int64_t at = daw_tempo_map_frame(&p->tempo, BAR);
  const int64_t beat = daw_tempo_map_frame(&p->tempo, BAR + BEAT) - at;
  const int64_t end = daw_tempo_map_frame(&p->tempo, BAR + 4 * BEAT);
  static DAW_CTL_EVENT ev[1024];
  static int64_t fr[1024];
  size_t n = lane_events(s, DAW_EV_CC, 74, ev, fr, 1024);
  int rising = n > 2;
  for (size_t i = 1; rising && i < n; i++) {
    rising = ev[i].value > ev[i - 1].value && fr[i] > fr[i - 1];
  }
  DAW_TEST_ASSERT(n == BEAT / DAW_SCORE_CTL_GRID + 1 && fr[0] == at &&
                      ev[0].value == 0.0f && rising && fr[n - 1] == at + beat &&
                      ev[n - 1].value == 1.0f,
                  "the ramp: 0 at the clip's start, rising on the grid (%zu "
                  "events), 1 at its last point, nothing after",
                  n);
  n = lane_events(s, DAW_EV_BEND, 0, ev, fr, 1024);
  DAW_TEST_ASSERT(n == 1 && fr[0] == at && ev[0].value == 0.0f,
                  "one point: its value from the clip's start, once");
  n = lane_events(s, DAW_EV_PROGRAM, 0, ev, fr, 1024);
  DAW_TEST_ASSERT(n == 2 && ev[0].number == 5 && fr[0] == at &&
                      ev[1].number == 9 && fr[1] == at + beat,
                  "the programs at their points only");
  n = lane_events(s, DAW_EV_CC, 2, ev, fr, 1024);
  DAW_TEST_ASSERT(n == 2 && ev[0].value == 0.0f && ev[1].value == 1.0f &&
                      fr[1] == at + beat,
                  "a held segment: a jump at the next point");
  n = lane_events(s, DAW_EV_CC, 1, ev, fr, 1024);
  DAW_TEST_ASSERT(n > 2 && fr[n - 1] < end && ev[n - 1].value < 0.7f &&
                      ev[n - 1].value > 0.6f,
                  "a ramp past the clip's end: cut there, two thirds up "
                  "(%g)",
                  n ? ev[n - 1].value : 0.0f);
  size_t k = 0;
  while (k < s->n_events && s->events[k].frame < at) {
    k++;
  }
  DAW_TEST_ASSERT(k < s->n_events && s->events[k].ctl &&
                      s->events[k].c.kind == DAW_EV_CC &&
                      s->events[k].c.number == 1,
                  "at one frame by kind and number: CC 1 first");
  DAW_CTL_EVENT ch[8];
  uint32_t tr[8];
  DAW_TEST_ASSERT(daw_score_ctls(s, at, ch, tr, 8) == 0,
                  "chased at the clip's start: nothing before it");
  n = daw_score_ctls(s, at + beat / 2 + 7, ch, tr, 8);
  int cc74 = -1, prog = -1;
  for (size_t i = 0; i < n; i++) {
    cc74 = ch[i].kind == DAW_EV_CC && ch[i].number == 74 ? (int)i : cc74;
    prog = ch[i].kind == DAW_EV_PROGRAM ? (int)i : prog;
  }
  DAW_TEST_ASSERT(n == 5 && cc74 >= 0 && prog >= 0 &&
                      ch[cc74].value == 64.0f / 127.0f &&
                      ch[prog].number == 5 && tr[0] == 0,
                  "chased mid-ramp: each lane's last (CC 74 at 64, program "
                  "5), five lanes");
  DAW_TEST_ASSERT(daw_score_ctls(s, end, ch, tr, 2) == 2,
                  "no more than asked for");
  daw_score_free(s);
  c->muted = 1;
  s = daw_score_build(p, err, sizeof err);
  DAW_TEST_ASSERT(s && s->n_events == 0 && s->n_lanes == 0,
                  "a muted clip's: none");
  daw_score_free(s);
  daw_project_free(p);
}

static void render(DAW_PROJECT *p, float *out) {
  DAW_RENDER r;
  char err[256];
  memset(out, 0, FRAMES * 2 * sizeof(float));
  if (!daw_render_open(&r, p, 0, err, sizeof err)) {
    DAW_TEST_ASSERT(0, "render: %s", err);
    return;
  }
  daw_render_next(&r, out, FRAMES);
  daw_render_close(&r);
}

/* the clip's lane heard where the score put it; a split's two halves the
 * same bits; undone to the byte; a trimmed start keeps what's hidden */
static void test_render_and_edits(void) {
  DAW_CLIP *c;
  DAW_PROJECT *p = project(&c);
  daw_clip_ctl_add(c, DAW_EV_CC, 7, 0, 0.0f);
  daw_clip_ctl_add(c, DAW_EV_CC, 7, 2 * BEAT, 1.0f);
  static float a[FRAMES * 2], b[FRAMES * 2];
  render(p, a);
  const int64_t at = daw_tempo_map_frame(&p->tempo, BAR);
  const int64_t two = daw_tempo_map_frame(&p->tempo, BAR + 2 * BEAT);
  DAW_TEST_ASSERT(a[2 * at] == 10000 * (1 + DAW_EV_CC) + 7 &&
                      a[2 * at + 1] == 0.0f && a[2 * two + 1] == 1.0f,
                  "heard: CC 7 at 0 at the clip's start, 1 two beats in");
  char err[256];
  char *before = daw_project_text(p, NULL, err, sizeof err);
  DAW_HISTORY *h = daw_history_new(p, 16);
  daw_edit_begin(h, "Split", 0);
  DAW_CLIP *tail = daw_arr_split(h, p, p->tracks[0], c, BAR + BEAT);
  daw_edit_end(h);
  DAW_TEST_ASSERT(tail && c->n_ctls == 2 && c->ctls[1].tick == BEAT &&
                      c->ctls[1].value == 0.5f && tail->n_ctls == 2 &&
                      tail->ctls[0].tick == 0 && tail->ctls[0].value == 0.5f &&
                      tail->ctls[1].tick == BEAT && tail->ctls[1].value == 1.0f,
                  "split a beat in: the head's lane to 0.5 at the cut, the "
                  "tail's from it");
  render(p, b);
  DAW_TEST_ASSERT(!memcmp(a, b, sizeof a), "the two halves: the same bits");
  daw_history_undo(h);
  char *undone = daw_project_text(p, NULL, err, sizeof err);
  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone),
                  "undone: the text to the byte");
  daw_edit_begin(h, "Trim", 0);
  daw_arr_trim_start(h, p, p->tracks[0], p->tracks[0]->clips[0], BAR + BEAT);
  daw_edit_end(h);
  const DAW_CLIP *t = p->tracks[0]->clips[0];
  DAW_TEST_ASSERT(t->n_ctls == 2 && t->ctls[0].tick == -BEAT &&
                      t->ctls[1].tick == BEAT,
                  "a start trimmed: the points where they were, the first "
                  "hidden before it");
  render(p, b);
  const int64_t one = daw_tempo_map_frame(&p->tempo, BAR + BEAT);
  DAW_TEST_ASSERT(b[2 * one + 1] == 64.0f / 127.0f && b[2 * at] == 0.0f,
                  "it starts at the value there (64), nothing before (%g)",
                  b[2 * one + 1]);
  free(before);
  free(undone);
  daw_history_free(h);
  daw_project_free(p);
}

/* the engine's chase: located into the ramp, the lane's value there
 * reaches the instrument in the next block's first frame */
static void test_chase(void) {
  DAW_CLIP *c;
  DAW_PROJECT *p = project(&c);
  daw_clip_ctl_add(c, DAW_EV_CC, 7, 0, 0.0f);
  daw_clip_ctl_add(c, DAW_EV_CC, 7, BEAT, 1.0f);
  char err[256];
  DAW_ENGINE *e = daw_engine_new(RATE);
  static float x[512 * 2];
  if (!daw_engine_install(e, p, err, sizeof err)) {
    DAW_TEST_ASSERT(0, "%s", err);
    daw_engine_free(e);
    daw_project_free(p);
    return;
  }
  daw_engine_play(e);
  daw_rt_guarded = 1;
  daw_engine_process(e, x, 256);
  daw_rt_guarded = 0;
  daw_engine_locate(e, BAR + BEAT / 2 + 7);
  int found = 0;
  float value = -1.0f;
  for (int k = 0; k < 4 && !found; k++) {
    daw_rt_guarded = 1;
    daw_engine_process(e, x, 512);
    daw_rt_guarded = 0;
    for (int i = 0; i < 512 && !found; i++) {
      if (x[2 * i] == 10000 * (1 + DAW_EV_CC) + 7) {
        found = 1;
        value = x[2 * i + 1];
      }
    }
  }
  DAW_TEST_ASSERT(found && value == 64.0f / 127.0f,
                  "located mid-ramp: CC 7 at the value there (%g)", value);
  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);
  daw_engine_free(e);
  daw_project_free(p);
}

static void test_file(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 4 * BAR;
  DAW_TRACK *tr = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  daw_chain_add(&tr->chain, "utrk.voice"); /* a type the file finds */
  DAW_CLIP *c = daw_clip_add(tr, BAR, 4 * BEAT);
  daw_clip_note(c, 0, BEAT, 60, 0.5f);
  daw_clip_ctl_add(c, DAW_EV_CC14, 1, 0, 0.25f);
  const int k = daw_clip_ctl_add(c, DAW_EV_BEND, 0, 480, 0.5f);
  c->ctls[k].curve = 0.3f;
  c->ctls[k].shape = DAW_AUTO_HOLD;
  daw_clip_ctl_add(c, DAW_EV_PRESSURE, 0, 960, 1.0f);
  char err[256], warn[256];
  char *text = daw_project_text(p, NULL, err, sizeof err);
  DAW_PROJECT *q = text ? daw_project_parse(text, NULL, 0, err, sizeof err,
                                            warn, sizeof warn)
                        : NULL;
  char *again = q ? daw_project_text(q, NULL, err, sizeof err) : NULL;
  const DAW_CLIP *d =
      q && q->tracks[0]->n_clips ? q->tracks[0]->clips[0] : NULL;
  DAW_TEST_ASSERT(text && strstr(text, "\"ctls\": [") &&
                      strstr(text, "[\"bend\", 0, 480, 0.5, 0.3, \"hold\"]"),
                  "written: [kind, number, tick, value, curve, shape]");
  DAW_TEST_ASSERT(again && !strcmp(text, again) && d && d->n_ctls == 3 &&
                      d->ctls[1].shape == DAW_AUTO_HOLD &&
                      d->ctls[1].curve == 0.3f,
                  "read back: the same text, the shape and curve kept");
  daw_project_free(q);
  free(again);
  /* a lane it can't have, a kind unknown, a value off its range: skipped */
  const char *mark = "\"ctls\": [";
  char *at = text ? strstr(text, mark) : NULL;
  if (at) {
    const size_t head = (size_t)(at - text) + strlen(mark);
    const char *bad = "[\"aftertouch\", 0, 0, 0.5], [\"nrpn\", 16384, 0, "
                      "0.5], [\"cc\", 200, 0, 0.5], "
                      "[\"cc\", 3, 0, 1.5], [\"cc\", 4, 0, 0.5, 0, \"nope\"], ";
    char *t = malloc(strlen(text) + strlen(bad) + 1);
    memcpy(t, text, head);
    strcpy(t + head, bad);
    strcat(t, text + head);
    q = daw_project_parse(t, NULL, 0, err, sizeof err, warn, sizeof warn);
    d = q && q->tracks[0]->n_clips ? q->tracks[0]->clips[0] : NULL;
    DAW_TEST_ASSERT(d && d->n_ctls == 4 && d->ctls[0].number == 4 &&
                        d->ctls[0].shape == DAW_AUTO_CURVE,
                    "a kind unknown, NRPN 16384, CC 200, a value of 1.5: "
                    "left out; a shape unknown a curve");
    daw_project_free(q);
    free(t);
  }
  free(text);
  daw_project_free(p);
}

/* RPN and NRPN lanes: a 14-bit number (978 and 1234 the same in their low
 * byte: kept apart), a 14-bit data entry, played and saved as they are */
static void test_params(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 4 * BAR;
  DAW_TRACK *tr = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  daw_chain_add(&tr->chain, "utrk.voice"); /* a type the file finds */
  DAW_CLIP *c = daw_clip_add(tr, BAR, 4 * BEAT);
  DAW_TEST_ASSERT(daw_clip_ctl_lane_ok(DAW_EV_NRPN, 16383) &&
                      daw_clip_ctl_lane_ok(DAW_EV_RPN, 0) &&
                      !daw_clip_ctl_lane_ok(DAW_EV_NRPN, 16384) &&
                      daw_clip_ctl_add(c, DAW_EV_RPN, 16384, 0, 0.5f) < 0,
                  "an RPN's or NRPN's number 0 .. 16383");
  daw_clip_ctl_add(c, DAW_EV_NRPN, 1234, 0, 0.0f);
  daw_clip_ctl_add(c, DAW_EV_NRPN, 1234, BEAT, 1.0f);
  daw_clip_ctl_add(c, DAW_EV_NRPN, 978, 0, 0.5f);
  daw_clip_ctl_add(c, DAW_EV_RPN, 0, 0, 1536.0f / 16383.0f); /* 12, 0 */
  size_t first;
  DAW_TEST_ASSERT(daw_clip_ctl_lane(c, DAW_EV_NRPN, 1234, &first) == 2 &&
                      daw_clip_ctl_lane(c, DAW_EV_NRPN, 978, &first) == 1 &&
                      c->ctls[first].number == 978,
                  "NRPN 1234 and 978: two lanes");
  DAW_CTL_EVENT one;
  DAW_TEST_ASSERT(
      daw_clip_ctl_steps(DAW_EV_RPN) == 16383 &&
          daw_clip_ctl_event(DAW_EV_RPN, 0, 1536.0 / 16383.0, &one) == 1536 &&
          one.kind == DAW_EV_RPN && one.number == 0,
      "a data entry at 14 bits: 12 is 1536");
  char err[256], warn[256];
  DAW_SCORE *s = daw_score_build(p, err, sizeof err);
  static DAW_CTL_EVENT ev[1024];
  static int64_t fr[1024];
  const size_t n = s ? lane_events(s, DAW_EV_NRPN, 1234, ev, fr, 1024) : 0;
  const size_t m = s ? lane_events(s, DAW_EV_NRPN, 978, ev + n, fr, 1) : 0;
  DAW_TEST_ASSERT(n == BEAT / DAW_SCORE_CTL_GRID + 1 && ev[0].value == 0.0f &&
                      ev[n - 1].value == 1.0f && ev[n - 1].number == 1234 &&
                      m == 1 && ev[n].value == 8192.0f / 16383.0f,
                  "played: NRPN 1234's ramp (%zu events), 978's point", n);
  daw_score_free(s);
  char *text = daw_project_text(p, NULL, err, sizeof err);
  DAW_PROJECT *q = text ? daw_project_parse(text, NULL, 0, err, sizeof err,
                                            warn, sizeof warn)
                        : NULL;
  const DAW_CLIP *d =
      q && q->tracks[0]->n_clips ? q->tracks[0]->clips[0] : NULL;
  DAW_TEST_ASSERT(text && strstr(text, "[\"nrpn\", 1234, 0, 0") &&
                      strstr(text, "[\"rpn\", 0, 0, ") && d &&
                      d->n_ctls == c->n_ctls &&
                      daw_clip_ctl_lane(d, DAW_EV_NRPN, 1234, &first) == 2 &&
                      daw_clip_ctl_lane(d, DAW_EV_NRPN, 978, &first) == 1,
                  "saved and read back: \"rpn\", \"nrpn\", their numbers");
  daw_project_free(q);
  free(text);
  daw_project_free(p);
}

int main(void) {
  test_model();
  test_params();
  test_score();
  test_render_and_edits();
  test_chase();
  test_file();
  return daw_test_summary();
}
