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

/* message i of `clip` is `mask` (`len` bytes) at tick */
static int is(const DAW_CLIP *clip, size_t i, int64_t tick, const uint8_t *mask,
              size_t len) {
  return i < clip->n_sysex && clip->sysex[i].tick == tick &&
         clip->sysex[i].len == len &&
         !memcmp(daw_clip_sysex_bytes(clip, i), mask, len);
}

/* the bytes hold the messages' alone, in their order */
static int packed(const DAW_CLIP *clip) {
  uint32_t at = 0;
  for (size_t i = 0; i < clip->n_sysex; i++) {
    if (clip->sysex[i].at != at) {
      return 0;
    }

    at += clip->sysex[i].len;
  }

  return at == clip->n_sx_data;
}

static void test_model(void) {
  DAW_CLIP clip = {0};
  daw_clip_sysex_add(&clip, 100, A, sizeof A);
  daw_clip_sysex_add(&clip, 0, B, sizeof B);
  daw_clip_sysex_add(&clip, 100, C, sizeof C);
  DAW_TEST_ASSERT(clip.n_sysex == 3 && is(&clip, 0, 0, B, sizeof B) &&
                      is(&clip, 1, 100, A, sizeof A) &&
                      is(&clip, 2, 100, C, sizeof C) && packed(&clip),
                  "by tick, the order put in at one tick, the bytes beside");
  static const uint8_t bad[] = {0xf0, 0x90, 0xf7};
  static const uint8_t cut[] = {0xf0, 0x01};
  DAW_TEST_ASSERT(daw_clip_sysex_add(&clip, 0, bad, sizeof bad) < 0 &&
                      daw_clip_sysex_add(&clip, 0, cut, sizeof cut) < 0 &&
                      clip.n_sysex == 3,
                  "a status byte inside, no F7: refused");
  size_t i = daw_clip_sysex_move(&clip, 0, 500);

  DAW_TEST_ASSERT(i == 2 && is(&clip, 0, 100, A, sizeof A) &&
                      is(&clip, 1, 100, C, sizeof C) &&
                      is(&clip, 2, 500, B, sizeof B) && packed(&clip),
                  "moved past the others: last, its bytes with it");
  i = daw_clip_sysex_move(&clip, 1, 50);
  DAW_TEST_ASSERT(i == 0 && is(&clip, 0, 50, C, sizeof C) &&
                      is(&clip, 1, 100, A, sizeof A) &&
                      is(&clip, 2, 500, B, sizeof B) && packed(&clip),
                  "moved back before one: first");
  i = daw_clip_sysex_move(&clip, 0, 100);
  DAW_TEST_ASSERT(i == 1 && is(&clip, 1, 100, C, sizeof C) && packed(&clip),
                  "onto another's tick: after it");
  DAW_TEST_ASSERT(daw_clip_sysex_at(&clip, 480, 30) == 2 &&
                      daw_clip_sysex_at(&clip, 300, 30) == -1,
                  "the one near a tick, none too far");
  daw_clip_sysex_remove(&clip, 1);
  DAW_TEST_ASSERT(clip.n_sysex == 2 && is(&clip, 0, 100, A, sizeof A) &&
                      is(&clip, 1, 500, B, sizeof B) && packed(&clip),
                  "one out: its bytes too");
  DAW_CLIP other_clip = {0};

  DAW_TEST_ASSERT(daw_clip_sysex_copy(&other_clip, &clip, 200, 1000, 200) &&
                      other_clip.n_sysex == 1 &&
                      is(&other_clip, 0, 300, B, sizeof B),
                  "copied over [200, 1000), shifted");
  daw_clip_sysex_keep_before(&clip, 500);
  DAW_TEST_ASSERT(clip.n_sysex == 1 && is(&clip, 0, 100, A, sizeof A) &&
                      packed(&clip),
                  "cut at 500: the one there gone");
  free(clip.sysex);
  free(clip.sx_data);
  free(other_clip.sysex);
  free(other_clip.sx_data);
}

/* one MIDI track, a clip of 4 beats at bar 2 */
static DAW_PROJECT *project(DAW_CLIP **clip) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 4 * BAR;
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);

  daw_chain_add(&track->chain, "utrk.voice");
  *clip = daw_clip_add(track, BAR, 4 * BEAT);
  return project;
}

static void test_score(void) {
  DAW_CLIP *clip;
  DAW_PROJECT *song = project(&clip);

  daw_clip_sysex_add(clip, 0, A, sizeof A);
  daw_clip_sysex_add(clip, BEAT, B, sizeof B);
  daw_clip_sysex_add(clip, 5 * BEAT, C, sizeof C); /* past the clip's end */
  daw_clip_ctl_add(clip, DAW_EV_CC, 7, 0, 0.5f);
  char err[256];
  DAW_SCORE *score = daw_score_build(song, err, sizeof err);

  if (!score) {
    DAW_TEST_ASSERT(0, "%s", err);
    daw_project_free(song);
    return;
  }

  const int64_t at = daw_tempo_map_frame(&song->tempo, BAR);
  const int64_t one = daw_tempo_map_frame(&song->tempo, BAR + BEAT);
  const DAW_EVENT *sx[4];
  size_t count = 0;

  for (size_t i = 0; i < score->n_events; i++) {
    if (score->events[i].ctl && score->events[i].c.kind == DAW_EV_SYSEX &&
        count < 4) {
      sx[count++] = &score->events[i];
    }
  }

  DAW_TEST_ASSERT(
      count == 2 && sx[0]->frame == at && sx[0]->c.len == sizeof A &&
          !memcmp(sx[0]->c.data, A, sizeof A) && sx[1]->frame == one &&
          sx[1]->c.len == sizeof B && !memcmp(sx[1]->c.data, B, sizeof B) &&
          sx[0]->c.data >= score->sysex &&
          sx[1]->c.data + sizeof B <= score->sysex + score->n_sysex,
      "two events at their frames, their bytes in the score's "
      "pool; the one past the clip's end left out (%zu)",
      count);
  DAW_CTL_EVENT ch[8];
  uint32_t tr[8];
  const size_t idx = daw_score_ctls(score, one + 10, ch, tr, 8);

  DAW_TEST_ASSERT(idx == 1 && ch[0].kind == DAW_EV_CC,
                  "chased past them: the CC lane alone, no SysEx (%zu)", idx);
  daw_score_free(score);
  clip->muted = 1;
  score = daw_score_build(song, err, sizeof err);
  DAW_TEST_ASSERT(score && score->n_events == 0 && score->n_sysex == 0,
                  "a muted clip's: none");
  daw_score_free(score);
  daw_project_free(song);
}

static void test_file(void) {
  DAW_CLIP *clip;
  DAW_PROJECT *song = project(&clip);

  daw_clip_sysex_add(clip, 0, A, sizeof A);
  daw_clip_sysex_add(clip, 480, C, sizeof C);
  char err[256];
  char warn[256];
  char *text = daw_project_text(song, NULL, err, sizeof err);
  DAW_PROJECT *reloaded =
      text
          ? daw_project_parse(text, NULL, 0, err, sizeof err, warn, sizeof warn)
          : NULL;
  char *again =
      reloaded ? daw_project_text(reloaded, NULL, err, sizeof err) : NULL;
  const DAW_CLIP *track = reloaded && reloaded->tracks[0]->n_clips
                              ? reloaded->tracks[0]->clips[0]
                              : NULL;

  DAW_TEST_ASSERT(text && strstr(text, "\"sysex\": [") &&
                      strstr(text, "[0, \"F0411042 12F7\"]") == NULL &&
                      strstr(text, "[0, \"F041104212F7\"]") &&
                      strstr(text, "[480, \"F0002032010203F7\"]"),
                  "written: [tick, the bytes as hex]");
  DAW_TEST_ASSERT(again && !strcmp(text, again) && track &&
                      track->n_sysex == 2 && is(track, 0, 0, A, sizeof A) &&
                      is(track, 1, 480, C, sizeof C),
                  "read back: the same text, the same bytes");
  daw_project_free(reloaded);
  free(again);
  /* not hex, odd, not a message, not a pair: skipped */
  const char *mark = "\"sysex\": [";
  char *at = text ? strstr(text, mark) : NULL;

  if (at) {
    const size_t head = (size_t)(at - text) + strlen(mark);
    const char *bad = "[0, \"F0zz F7\"], [0, \"F041F\"], [0, \"F09001F7\"], "
                      "[0, 5], \"F0F7\", [7, \"f001f7\"], ";
    char *buf = malloc(strlen(text) + strlen(bad) + 1);

    memcpy(buf, text, head);
    strcpy(buf + head, bad);
    strcat(buf, text + head);
    reloaded =
        daw_project_parse(buf, NULL, 0, err, sizeof err, warn, sizeof warn);
    track = reloaded && reloaded->tracks[0]->n_clips
                ? reloaded->tracks[0]->clips[0]
                : NULL;
    static const uint8_t low[] = {0xf0, 0x01, 0xf7};

    DAW_TEST_ASSERT(track && track->n_sysex == 3 &&
                        is(track, 0, 0, A, sizeof A) &&
                        is(track, 1, 7, low, sizeof low),
                    "the broken ones left out; lowercase hex read");
    daw_project_free(reloaded);
    free(buf);
  }

  free(text);
  /* none: nothing written */
  clip->n_sysex = clip->n_sx_data = 0;
  text = daw_project_text(song, NULL, err, sizeof err);
  DAW_TEST_ASSERT(text && !strstr(text, "sysex"), "none: no \"sysex\"");
  free(text);
  daw_project_free(song);
}

/* a split's halves each take theirs; a trimmed start keeps the one before
 * it hidden; undone to the byte */
static void test_edits(void) {
  DAW_CLIP *clip;
  DAW_PROJECT *song = project(&clip);

  daw_clip_sysex_add(clip, 0, A, sizeof A);
  daw_clip_sysex_add(clip, 2 * BEAT, B, sizeof B);
  char err[256];
  char *before = daw_project_text(song, NULL, err, sizeof err);
  DAW_HISTORY *history = daw_history_new(song, 16);
  daw_edit_begin(history, "Split", 0);
  DAW_CLIP *tail =
      daw_arr_split(history, song, song->tracks[0], clip, BAR + BEAT);

  daw_edit_end(history);
  DAW_TEST_ASSERT(tail && clip->n_sysex == 1 && is(clip, 0, 0, A, sizeof A) &&
                      tail->n_sysex == 1 && is(tail, 0, BEAT, B, sizeof B),
                  "split a beat in: each half its own, the tail's from its "
                  "start");
  daw_history_undo(history);
  char *undone = daw_project_text(song, NULL, err, sizeof err);

  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone),
                  "undone: the text to the byte");
  free(undone);
  daw_edit_begin(history, "Trim", 0);
  daw_arr_trim_start(history, song, song->tracks[0], song->tracks[0]->clips[0],
                     BAR + BEAT);
  daw_edit_end(history);
  const DAW_CLIP *track = song->tracks[0]->clips[0];
  DAW_TEST_ASSERT(track->n_sysex == 2 && track->sysex[0].tick == -BEAT &&
                      track->sysex[1].tick == BEAT,
                  "a start trimmed: where they were, the first hidden");
  char err2[256];
  DAW_SCORE *score = daw_score_build(song, err2, sizeof err2);
  size_t len = 0;

  for (size_t i = 0; score && i < score->n_events; i++) {
    len += score->events[i].ctl && score->events[i].c.kind == DAW_EV_SYSEX;
  }

  DAW_TEST_ASSERT(len == 1, "the hidden one not played (%zu)", len);
  daw_score_free(score);
  daw_history_undo(history);
  undone = daw_project_text(song, NULL, err, sizeof err);
  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone), "undone again");
  free(undone);
  free(before);
  daw_history_free(history);
  daw_project_free(song);
}

/* played into an armed MIDI track while recording: the capture keeps it
 * (its bytes, its tick), with no allocation; the take puts it into the
 * clip under it, one undo */
static void test_record(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 16 * BEAT;
  DAW_TRACK *keys_track = daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  daw_engine_install(engine, project, err, sizeof err);
  daw_engine_midi_track(engine, keys_track->id);
  DAW_CAPTURE *capture = daw_capture_new(0, 1);

  capture->midi_track[0] = keys_track->id;
  capture->n_midi = 1;
  daw_engine_record(engine, capture);
  daw_engine_play(engine);
  static float out[512];
  const int before = daw_rt_violations;

  for (int i = 0; i < 10; i++) {
    daw_rt_guarded = 1;
    daw_engine_process(engine, out, 256);
    daw_rt_guarded = 0;
  }

  static uint8_t msg[] = {0xf0, 0x41, 0x10, 0x00, 0x12, 0xf7};
  const DAW_MIDI_EVENT events[] = {
      {40, DAW_MIDI_SYSEX, 0, 0, 0.0f, 0, sizeof msg, msg},
      {40, DAW_MIDI_NOTE_ON, 0, 60, 1.0f, 0, 0, NULL}};

  daw_rt_guarded = 1;
  daw_engine_midi(engine, events, 2);
  daw_engine_process(engine, out, 256);
  daw_rt_guarded = 0;
  msg[1] = 0x7f; /* the driver's buffer, reused */
  const DAW_MIDI_EVENT off = {0, DAW_MIDI_NOTE_OFF, 0, 60, 0.0f, 0, 0, NULL};

  for (int i = 0; i < 10; i++) {
    daw_rt_guarded = 1;
    if (i == 5) {
      daw_engine_midi(engine, &off, 1);
    }

    daw_engine_process(engine, out, 256);
    daw_rt_guarded = 0;
  }

  daw_engine_stop(engine);
  daw_engine_process(engine, out, 256);
  const int64_t tick = daw_tempo_map_tick(&project->tempo, 10 * 256 + 40);

  DAW_TEST_ASSERT(atomic_load(&capture->n_sx) == 1 &&
                      capture->sx[0].tick == tick &&
                      capture->sx[0].len == sizeof msg &&
                      capture->sx_bytes[1] == 0x41 && capture->sx[0].lane == 0,
                  "kept: its tick, its bytes as they came (%u)",
                  atomic_load(&capture->n_sx));
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "nothing allocated or locked on the way");
  daw_engine_free(engine);
  char terr[128];
  char *was = daw_project_text(project, NULL, terr, sizeof terr);
  DAW_HISTORY *history = daw_history_new(project, 10);
  daw_edit_begin(history, "Record", 0);
  const int count =
      daw_ui_take_notes(history, project, keys_track, capture, NULL, NULL);
  daw_edit_end(history);
  const DAW_CLIP *clip = keys_track->n_clips ? keys_track->clips[0] : NULL;

  msg[1] = 0x41;
  DAW_TEST_ASSERT(count == 2 && clip && clip->n_notes == 1 &&
                      clip->n_sysex == 1 &&
                      is(clip, 0, tick - clip->start, msg, sizeof msg),
                  "the take: the note's clip made, the SysEx in it at its "
                  "tick (%d)",
                  count);
  daw_history_undo(history);
  char *undone = daw_project_text(project, NULL, terr, sizeof terr);

  DAW_TEST_ASSERT(was && undone && !strcmp(was, undone), "one undo");
  free(was);
  free(undone);
  daw_history_free(history);
  daw_capture_free(capture);
  daw_project_free(project);
}

static void test_roll(void) {
  DAW_CLIP *clip;
  DAW_PROJECT *song = project(&clip);
  static uint8_t bytes[sizeof A + sizeof B + sizeof C];

  memcpy(bytes, A, sizeof A);
  memcpy(bytes + sizeof A, B, sizeof B);
  memcpy(bytes + sizeof A + sizeof B, C, sizeof C);
  const size_t at[] = {0, sizeof A, sizeof A + sizeof B};
  const size_t len[] = {sizeof A, sizeof B, sizeof C};
  DAW_HISTORY *history = daw_history_new(song, 10);
  daw_edit_begin(history, "Put in SysEx", 0);
  const int count = daw_roll_sysex_put(history, clip, BEAT, bytes, at, len, 3,
                                       &song->tempo, RATE, 20.0);
  daw_edit_end(history);
  /* at 120 BPM a beat is 24000 frames: A's 6 bytes go in 92 frames, then
   * 960 of gap */
  const int64_t frame1 =
      daw_tempo_map_frame(&song->tempo, BAR + BEAT) + 92 + 960;
  const int64_t t1 = daw_tempo_map_tick(&song->tempo, frame1) - BAR;
  DAW_TEST_ASSERT(
      count == 3 && clip->n_sysex == 3 && is(clip, 0, BEAT, A, sizeof A) &&
          is(clip, 1, t1, B, sizeof B) && clip->sysex[2].tick > t1,
      "a .syx's three at the cursor on, each after the one "
      "before has gone and the gap (%d; %lld, want %lld)",
      count, clip->n_sysex > 1 ? (long long)clip->sysex[1].tick : -1ll,
      (long long)t1);
  char buf[160];

  daw_roll_sysex_label(clip, 0, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "41 6B"), "labelled by maker and length (%s)",
                  buf);
  daw_roll_sysex_label(clip, 2, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "00 20 32 8B"), "a three-byte maker (%s)", buf);
  daw_roll_sysex_text(clip, 0, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "SysEx 41, 6 bytes: F0 41 10 42 12 F7"),
                  "the status line's: its bytes (%s)", buf);
  DAW_ROLL_LANE ls[8];
  daw_clip_ctl_add(clip, DAW_EV_CC, 7, 0, 0.5f);
  const int nl = daw_roll_lanes(clip, ls, 8);

  DAW_TEST_ASSERT(nl == 2 && ls[0].kind == DAW_EV_CC &&
                      ls[1].kind == DAW_EV_SYSEX,
                  "its lane listed after the controllers'");
  daw_edit_begin(history, "Move SysEx", 0);
  const size_t i = daw_roll_sysex_move(history, clip, 0, -50);

  daw_edit_end(history);
  DAW_TEST_ASSERT(i == 0 && clip->sysex[0].tick == 0,
                  "moved before the clip's start: at it");
  daw_history_undo(history);
  daw_history_undo(history);
  DAW_TEST_ASSERT(clip->n_sysex == 0 && clip->n_sx_data == 0,
                  "undone: none again");
  daw_history_free(history);
  daw_project_free(song);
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
