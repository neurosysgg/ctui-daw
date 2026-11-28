/* A MIDI clip's SysEx (the MIDI update's m5c, model.h's DAW_CLIP_SYSEX):
 * kept by tick with their bytes beside them in the same order (added,
 * moved either way, removed, copied, cut); the score's events (at their
 * frames, their bytes, cut at the clip's end, never chased); the file;
 * the clips' edits (a split's halves, a trimmed start, undone to the
 * byte); recorded from the engine (under rt_guard) into the clip under
 * each; and the roll's helpers (labels, a .syx put in spaced out). */
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/capture.h"
#include "engine/edit.h"
#include "engine/engine.h"
#include "engine/midi.h"
#include "engine/score.h"
#include "import/project.h"
#include "rt_guard.h"
#include "ui/arrange/arrange.h"
#include "ui/record.h"
#include "ui/roll.h"

#define RATE 48000
#define BEAT DAW_PPQN
#define BAR (4 * DAW_PPQN)

static const uint8_t A[] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0xf7};
static const uint8_t B[] = {0xf0, 0x43, 0x00, 0xf7};
static const uint8_t C[] = {0xf0, 0x00, 0x20, 0x32, 0x01, 0x02, 0x03, 0xf7};

/* message i of c is m (n bytes) at tick */
static int is(const DAW_CLIP *c, size_t i, int64_t tick, const uint8_t *m,
              size_t n) {
  return i < c->n_sysex && c->sysex[i].tick == tick && c->sysex[i].len == n &&
         !memcmp(daw_clip_sysex_bytes(c, i), m, n);
}

/* the bytes hold the messages' alone, in their order */
static int packed(const DAW_CLIP *c) {
  uint32_t at = 0;
  for (size_t i = 0; i < c->n_sysex; i++) {
    if (c->sysex[i].at != at) {
      return 0;
    }
    at += c->sysex[i].len;
  }
  return at == c->n_sx_data;
}

static void test_model(void) {
  DAW_CLIP c = {0};
  daw_clip_sysex_add(&c, 100, A, sizeof A);
  daw_clip_sysex_add(&c, 0, B, sizeof B);
  daw_clip_sysex_add(&c, 100, C, sizeof C);
  DAW_TEST_ASSERT(c.n_sysex == 3 && is(&c, 0, 0, B, sizeof B) &&
                      is(&c, 1, 100, A, sizeof A) &&
                      is(&c, 2, 100, C, sizeof C) && packed(&c),
                  "by tick, the order put in at one tick, the bytes beside");
  static const uint8_t bad[] = {0xf0, 0x90, 0xf7}, cut[] = {0xf0, 0x01};
  DAW_TEST_ASSERT(daw_clip_sysex_add(&c, 0, bad, sizeof bad) < 0 &&
                      daw_clip_sysex_add(&c, 0, cut, sizeof cut) < 0 &&
                      c.n_sysex == 3,
                  "a status byte inside, no F7: refused");
  size_t i = daw_clip_sysex_move(&c, 0, 500);
  DAW_TEST_ASSERT(i == 2 && is(&c, 0, 100, A, sizeof A) &&
                      is(&c, 1, 100, C, sizeof C) &&
                      is(&c, 2, 500, B, sizeof B) && packed(&c),
                  "moved past the others: last, its bytes with it");
  i = daw_clip_sysex_move(&c, 1, 50);
  DAW_TEST_ASSERT(i == 0 && is(&c, 0, 50, C, sizeof C) &&
                      is(&c, 1, 100, A, sizeof A) &&
                      is(&c, 2, 500, B, sizeof B) && packed(&c),
                  "moved back before one: first");
  i = daw_clip_sysex_move(&c, 0, 100);
  DAW_TEST_ASSERT(i == 1 && is(&c, 1, 100, C, sizeof C) && packed(&c),
                  "onto another's tick: after it");
  DAW_TEST_ASSERT(daw_clip_sysex_at(&c, 480, 30) == 2 &&
                      daw_clip_sysex_at(&c, 300, 30) == -1,
                  "the one near a tick, none too far");
  daw_clip_sysex_remove(&c, 1);
  DAW_TEST_ASSERT(c.n_sysex == 2 && is(&c, 0, 100, A, sizeof A) &&
                      is(&c, 1, 500, B, sizeof B) && packed(&c),
                  "one out: its bytes too");
  DAW_CLIP d = {0};
  DAW_TEST_ASSERT(daw_clip_sysex_copy(&d, &c, 200, 1000, 200) &&
                      d.n_sysex == 1 && is(&d, 0, 300, B, sizeof B),
                  "copied over [200, 1000), shifted");
  daw_clip_sysex_keep_before(&c, 500);
  DAW_TEST_ASSERT(c.n_sysex == 1 && is(&c, 0, 100, A, sizeof A) && packed(&c),
                  "cut at 500: the one there gone");
  free(c.sysex);
  free(c.sx_data);
  free(d.sysex);
  free(d.sx_data);
}

/* one MIDI track, a clip of 4 beats at bar 2 */
static DAW_PROJECT *project(DAW_CLIP **clip) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 4 * BAR;
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "utrk.voice");
  *clip = daw_clip_add(t, BAR, 4 * BEAT);
  return p;
}

static void test_score(void) {
  DAW_CLIP *c;
  DAW_PROJECT *p = project(&c);
  daw_clip_sysex_add(c, 0, A, sizeof A);
  daw_clip_sysex_add(c, BEAT, B, sizeof B);
  daw_clip_sysex_add(c, 5 * BEAT, C, sizeof C); /* past the clip's end */
  daw_clip_ctl_add(c, DAW_EV_CC, 7, 0, 0.5f);
  char err[256];
  DAW_SCORE *s = daw_score_build(p, err, sizeof err);
  if (!s) {
    DAW_TEST_ASSERT(0, "%s", err);
    daw_project_free(p);
    return;
  }
  const int64_t at = daw_tempo_map_frame(&p->tempo, BAR);
  const int64_t one = daw_tempo_map_frame(&p->tempo, BAR + BEAT);
  const DAW_EVENT *sx[4];
  size_t n = 0;
  for (size_t i = 0; i < s->n_events; i++) {
    if (s->events[i].ctl && s->events[i].c.kind == DAW_EV_SYSEX && n < 4) {
      sx[n++] = &s->events[i];
    }
  }
  DAW_TEST_ASSERT(n == 2 && sx[0]->frame == at && sx[0]->c.len == sizeof A &&
                      !memcmp(sx[0]->c.data, A, sizeof A) &&
                      sx[1]->frame == one && sx[1]->c.len == sizeof B &&
                      !memcmp(sx[1]->c.data, B, sizeof B) &&
                      sx[0]->c.data >= s->sysex &&
                      sx[1]->c.data + sizeof B <= s->sysex + s->n_sysex,
                  "two events at their frames, their bytes in the score's "
                  "pool; the one past the clip's end left out (%zu)",
                  n);
  DAW_CTL_EVENT ch[8];
  uint32_t tr[8];
  const size_t k = daw_score_ctls(s, one + 10, ch, tr, 8);
  DAW_TEST_ASSERT(k == 1 && ch[0].kind == DAW_EV_CC,
                  "chased past them: the CC lane alone, no SysEx (%zu)", k);
  daw_score_free(s);
  c->muted = 1;
  s = daw_score_build(p, err, sizeof err);
  DAW_TEST_ASSERT(s && s->n_events == 0 && s->n_sysex == 0,
                  "a muted clip's: none");
  daw_score_free(s);
  daw_project_free(p);
}

static void test_file(void) {
  DAW_CLIP *c;
  DAW_PROJECT *p = project(&c);
  daw_clip_sysex_add(c, 0, A, sizeof A);
  daw_clip_sysex_add(c, 480, C, sizeof C);
  char err[256], warn[256];
  char *text = daw_project_text(p, NULL, err, sizeof err);
  DAW_PROJECT *q = text ? daw_project_parse(text, NULL, 0, err, sizeof err,
                                            warn, sizeof warn)
                        : NULL;
  char *again = q ? daw_project_text(q, NULL, err, sizeof err) : NULL;
  const DAW_CLIP *d =
      q && q->tracks[0]->n_clips ? q->tracks[0]->clips[0] : NULL;
  DAW_TEST_ASSERT(text && strstr(text, "\"sysex\": [") &&
                      strstr(text, "[0, \"F0411042 12F7\"]") == NULL &&
                      strstr(text, "[0, \"F041104212F7\"]") &&
                      strstr(text, "[480, \"F0002032010203F7\"]"),
                  "written: [tick, the bytes as hex]");
  DAW_TEST_ASSERT(again && !strcmp(text, again) && d && d->n_sysex == 2 &&
                      is(d, 0, 0, A, sizeof A) && is(d, 1, 480, C, sizeof C),
                  "read back: the same text, the same bytes");
  daw_project_free(q);
  free(again);
  /* not hex, odd, not a message, not a pair: skipped */
  const char *mark = "\"sysex\": [";
  char *at = text ? strstr(text, mark) : NULL;
  if (at) {
    const size_t head = (size_t)(at - text) + strlen(mark);
    const char *bad = "[0, \"F0zz F7\"], [0, \"F041F\"], [0, \"F09001F7\"], "
                      "[0, 5], \"F0F7\", [7, \"f001f7\"], ";
    char *t = malloc(strlen(text) + strlen(bad) + 1);
    memcpy(t, text, head);
    strcpy(t + head, bad);
    strcat(t, text + head);
    q = daw_project_parse(t, NULL, 0, err, sizeof err, warn, sizeof warn);
    d = q && q->tracks[0]->n_clips ? q->tracks[0]->clips[0] : NULL;
    static const uint8_t low[] = {0xf0, 0x01, 0xf7};
    DAW_TEST_ASSERT(d && d->n_sysex == 3 && is(d, 0, 0, A, sizeof A) &&
                        is(d, 1, 7, low, sizeof low),
                    "the broken ones left out; lowercase hex read");
    daw_project_free(q);
    free(t);
  }
  free(text);
  /* none: nothing written */
  c->n_sysex = c->n_sx_data = 0;
  text = daw_project_text(p, NULL, err, sizeof err);
  DAW_TEST_ASSERT(text && !strstr(text, "sysex"), "none: no \"sysex\"");
  free(text);
  daw_project_free(p);
}

/* a split's halves each take theirs; a trimmed start keeps the one before
 * it hidden; undone to the byte */
static void test_edits(void) {
  DAW_CLIP *c;
  DAW_PROJECT *p = project(&c);
  daw_clip_sysex_add(c, 0, A, sizeof A);
  daw_clip_sysex_add(c, 2 * BEAT, B, sizeof B);
  char err[256];
  char *before = daw_project_text(p, NULL, err, sizeof err);
  DAW_HISTORY *h = daw_history_new(p, 16);
  daw_edit_begin(h, "Split", 0);
  DAW_CLIP *tail = daw_arr_split(h, p, p->tracks[0], c, BAR + BEAT);
  daw_edit_end(h);
  DAW_TEST_ASSERT(tail && c->n_sysex == 1 && is(c, 0, 0, A, sizeof A) &&
                      tail->n_sysex == 1 && is(tail, 0, BEAT, B, sizeof B),
                  "split a beat in: each half its own, the tail's from its "
                  "start");
  daw_history_undo(h);
  char *undone = daw_project_text(p, NULL, err, sizeof err);
  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone),
                  "undone: the text to the byte");
  free(undone);
  daw_edit_begin(h, "Trim", 0);
  daw_arr_trim_start(h, p, p->tracks[0], p->tracks[0]->clips[0], BAR + BEAT);
  daw_edit_end(h);
  const DAW_CLIP *t = p->tracks[0]->clips[0];
  DAW_TEST_ASSERT(t->n_sysex == 2 && t->sysex[0].tick == -BEAT &&
                      t->sysex[1].tick == BEAT,
                  "a start trimmed: where they were, the first hidden");
  char err2[256];
  DAW_SCORE *s = daw_score_build(p, err2, sizeof err2);
  size_t n = 0;
  for (size_t i = 0; s && i < s->n_events; i++) {
    n += s->events[i].ctl && s->events[i].c.kind == DAW_EV_SYSEX;
  }
  DAW_TEST_ASSERT(n == 1, "the hidden one not played (%zu)", n);
  daw_score_free(s);
  daw_history_undo(h);
  undone = daw_project_text(p, NULL, err, sizeof err);
  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone), "undone again");
  free(undone);
  free(before);
  daw_history_free(h);
  daw_project_free(p);
}

/* played into an armed MIDI track while recording: the capture keeps it
 * (its bytes, its tick), with no allocation; the take puts it into the
 * clip under it, one undo */
static void test_record(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 16 * BEAT;
  DAW_TRACK *t = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  daw_engine_midi_track(e, t->id);
  DAW_CAPTURE *c = daw_capture_new(0, 1);
  c->midi_track[0] = t->id;
  c->n_midi = 1;
  daw_engine_record(e, c);
  daw_engine_play(e);
  static float out[512];
  const int before = daw_rt_violations;
  for (int i = 0; i < 10; i++) {
    daw_rt_guarded = 1;
    daw_engine_process(e, out, 256);
    daw_rt_guarded = 0;
  }
  static uint8_t msg[] = {0xf0, 0x41, 0x10, 0x00, 0x12, 0xf7};
  const DAW_MIDI_EVENT ev[] = {
      {40, DAW_MIDI_SYSEX, 0, 0, 0.0f, 0, sizeof msg, msg},
      {40, DAW_MIDI_NOTE_ON, 0, 60, 1.0f, 0, 0, NULL}};
  daw_rt_guarded = 1;
  daw_engine_midi(e, ev, 2);
  daw_engine_process(e, out, 256);
  daw_rt_guarded = 0;
  msg[1] = 0x7f; /* the driver's buffer, reused */
  const DAW_MIDI_EVENT off = {0, DAW_MIDI_NOTE_OFF, 0, 60, 0.0f, 0, 0, NULL};
  for (int i = 0; i < 10; i++) {
    daw_rt_guarded = 1;
    if (i == 5) {
      daw_engine_midi(e, &off, 1);
    }
    daw_engine_process(e, out, 256);
    daw_rt_guarded = 0;
  }
  daw_engine_stop(e);
  daw_engine_process(e, out, 256);
  const int64_t tick = daw_tempo_map_tick(&p->tempo, 10 * 256 + 40);
  DAW_TEST_ASSERT(atomic_load(&c->n_sx) == 1 && c->sx[0].tick == tick &&
                      c->sx[0].len == sizeof msg && c->sx_bytes[1] == 0x41 &&
                      c->sx[0].lane == 0,
                  "kept: its tick, its bytes as they came (%u)",
                  atomic_load(&c->n_sx));
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "nothing allocated or locked on the way");
  daw_engine_free(e);
  char terr[128];
  char *was = daw_project_text(p, NULL, terr, sizeof terr);
  DAW_HISTORY *h = daw_history_new(p, 10);
  daw_edit_begin(h, "Record", 0);
  const int n = daw_ui_take_notes(h, p, t, c, NULL, NULL);
  daw_edit_end(h);
  const DAW_CLIP *cl = t->n_clips ? t->clips[0] : NULL;
  msg[1] = 0x41;
  DAW_TEST_ASSERT(n == 2 && cl && cl->n_notes == 1 && cl->n_sysex == 1 &&
                      is(cl, 0, tick - cl->start, msg, sizeof msg),
                  "the take: the note's clip made, the SysEx in it at its "
                  "tick (%d)",
                  n);
  daw_history_undo(h);
  char *undone = daw_project_text(p, NULL, terr, sizeof terr);
  DAW_TEST_ASSERT(was && undone && !strcmp(was, undone), "one undo");
  free(was);
  free(undone);
  daw_history_free(h);
  daw_capture_free(c);
  daw_project_free(p);
}

static void test_roll(void) {
  DAW_CLIP *c;
  DAW_PROJECT *p = project(&c);
  static uint8_t bytes[sizeof A + sizeof B + sizeof C];
  memcpy(bytes, A, sizeof A);
  memcpy(bytes + sizeof A, B, sizeof B);
  memcpy(bytes + sizeof A + sizeof B, C, sizeof C);
  const size_t at[] = {0, sizeof A, sizeof A + sizeof B};
  const size_t len[] = {sizeof A, sizeof B, sizeof C};
  DAW_HISTORY *h = daw_history_new(p, 10);
  daw_edit_begin(h, "Put in SysEx", 0);
  const int n =
      daw_roll_sysex_put(h, c, BEAT, bytes, at, len, 3, &p->tempo, RATE, 20.0);
  daw_edit_end(h);
  /* at 120 BPM a beat is 24000 frames: A's 6 bytes go in 92 frames, then
   * 960 of gap */
  const int64_t f1 = daw_tempo_map_frame(&p->tempo, BAR + BEAT) + 92 + 960;
  const int64_t t1 = daw_tempo_map_tick(&p->tempo, f1) - BAR;
  DAW_TEST_ASSERT(n == 3 && c->n_sysex == 3 && is(c, 0, BEAT, A, sizeof A) &&
                      is(c, 1, t1, B, sizeof B) && c->sysex[2].tick > t1,
                  "a .syx's three at the cursor on, each after the one "
                  "before has gone and the gap (%d; %lld, want %lld)",
                  n, c->n_sysex > 1 ? (long long)c->sysex[1].tick : -1ll,
                  (long long)t1);
  char buf[160];
  daw_roll_sysex_label(c, 0, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "41 6B"), "labelled by maker and length (%s)",
                  buf);
  daw_roll_sysex_label(c, 2, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "00 20 32 8B"), "a three-byte maker (%s)", buf);
  daw_roll_sysex_text(c, 0, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "SysEx 41, 6 bytes: F0 41 10 42 12 F7"),
                  "the status line's: its bytes (%s)", buf);
  DAW_ROLL_LANE ls[8];
  daw_clip_ctl_add(c, DAW_EV_CC, 7, 0, 0.5f);
  const int nl = daw_roll_lanes(c, ls, 8);
  DAW_TEST_ASSERT(nl == 2 && ls[0].kind == DAW_EV_CC &&
                      ls[1].kind == DAW_EV_SYSEX,
                  "its lane listed after the controllers'");
  daw_edit_begin(h, "Move SysEx", 0);
  const size_t i = daw_roll_sysex_move(h, c, 0, -50);
  daw_edit_end(h);
  DAW_TEST_ASSERT(i == 0 && c->sysex[0].tick == 0,
                  "moved before the clip's start: at it");
  daw_history_undo(h);
  daw_history_undo(h);
  DAW_TEST_ASSERT(c->n_sysex == 0 && c->n_sx_data == 0, "undone: none again");
  daw_history_free(h);
  daw_project_free(p);
}

int main(void) {
  test_model();
  test_score();
  test_file();
  test_edits();
  test_record();
  test_roll();
  return daw_test_summary();
}
