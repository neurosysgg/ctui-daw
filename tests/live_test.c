/* Live MIDI in the engine (daw_engine_midi): notes land on their frame
 * inside a cycle -- the same bits as the same note sent as a command at
 * a cycle cut there --, a note off follows its note on's track, the
 * sustain pedal and CC 123, what comes back to the UI; all of it under
 * rt_guard. */

#include <string.h>

#include "daw_test.h"
#include "engine/engine.h"
#include "rt_guard.h"

#define RATE 48000
#define LEN 2048

static void process(DAW_ENGINE *e, float *out, uint32_t frames) {
  daw_rt_guarded = 1;
  daw_engine_process(e, out, frames);
  daw_rt_guarded = 0;
}

static void midi(DAW_ENGINE *e, const DAW_MIDI_EVENT *ev, uint32_t n) {
  daw_rt_guarded = 1;
  daw_engine_midi(e, ev, n);
  daw_rt_guarded = 0;
}

/* two tracks, a saw and a square, nothing in their clips */
static DAW_PROJECT *project(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *a = daw_track_add(p, "a", DAW_TRACK_MIDI, -1);
  DAW_TRACK *b = daw_track_add(p, "b", DAW_TRACK_MIDI, -1);
  daw_device_set(daw_chain_add(&a->chain, "utrk.voice"), "wave", 2.0f);
  daw_device_set(daw_chain_add(&b->chain, "utrk.voice"), "wave", 1.0f);
  return p;
}

static DAW_ENGINE *engine(DAW_PROJECT *p, uint32_t midi_track) {
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  daw_engine_midi_track(e, midi_track);
  return e;
}

static DAW_MIDI_EVENT ev(uint32_t offset, DAW_MIDI_KIND kind, uint8_t d1,
                         float value) {
  return (DAW_MIDI_EVENT){offset, (uint8_t)kind, 0, d1, value};
}

static int silent(const float *x, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (x[i] != 0.0f) {
      return 0;
    }
  }
  return 1;
}

static void test_offset(void) {
  DAW_PROJECT *p = project();
  uint32_t a = p->tracks[0]->id;
  static float x[LEN * 2], y[LEN * 2];
  /* live: a note at frame 100 of a 512-frame cycle, its off at 400 of
   * the next */
  DAW_ENGINE *e = engine(p, a);
  process(e, x, 64);
  DAW_MIDI_EVENT on = ev(100, DAW_MIDI_NOTE_ON, 60, 100 / 127.0f);
  midi(e, &on, 1);
  process(e, x + 64 * 2, 512);
  DAW_MIDI_EVENT off = ev(400, DAW_MIDI_NOTE_OFF, 60, 0.0f);
  midi(e, &off, 1);
  process(e, x + 576 * 2, LEN - 576);
  /* the same as commands, at cycles cut there */
  DAW_ENGINE *f = engine(p, 0);
  process(f, y, 64);
  process(f, y + 64 * 2, 100);
  daw_engine_note(f, a, (DAW_NOTE_EVENT){1, 60, 100 / 127.0f});
  process(f, y + 164 * 2, 412);
  process(f, y + 576 * 2, 400);
  daw_engine_note(f, a, (DAW_NOTE_EVENT){0, 60, 0.0f});
  process(f, y + 976 * 2, LEN - 976);
  DAW_TEST_ASSERT(!silent(x, LEN * 2) && memcmp(x, y, sizeof x) == 0,
                  "a live note on its frame: the command's bits at that cut");
  daw_engine_free(e);
  daw_engine_free(f);

  /* an offset past the cycle: its last frame */
  e = engine(p, a);
  on.offset = 9999;
  midi(e, &on, 1);
  process(e, x, 256);
  process(e, x + 256 * 2, 256);
  f = engine(p, 0);
  process(f, y, 255);
  daw_engine_note(f, a, (DAW_NOTE_EVENT){1, 60, 100 / 127.0f});
  process(f, y + 255 * 2, 257);
  DAW_TEST_ASSERT(memcmp(x, y, 512 * 2 * sizeof(float)) == 0,
                  "an offset past the cycle plays at its last frame");
  daw_engine_free(e);
  daw_engine_free(f);

  /* no MIDI track: nothing plays */
  e = engine(p, 0);
  on.offset = 0;
  midi(e, &on, 1);
  process(e, x, 512);
  DAW_TEST_ASSERT(silent(x, 512 * 2), "no MIDI track: silence");
  daw_engine_free(e);
  daw_project_free(p);
}

/* the live run (events at their offsets in one LEN cycle) against the
 * commands on track t at cuts: on at 0, off at cut */
static int same_as_off_at(DAW_ENGINE *e, const DAW_PROJECT *p, uint32_t t,
                          uint32_t cut) {
  static float x[LEN * 2], y[LEN * 2];
  process(e, x, LEN);
  DAW_ENGINE *f = engine((DAW_PROJECT *)p, 0);
  daw_engine_note(f, t, (DAW_NOTE_EVENT){1, 60, 100 / 127.0f});
  process(f, y, cut);
  daw_engine_note(f, t, (DAW_NOTE_EVENT){0, 60, 0.0f});
  process(f, y + cut * 2, LEN - cut);
  daw_engine_free(f);
  return !silent(x, LEN * 2) && memcmp(x, y, sizeof x) == 0;
}

static void test_pedal_and_tracks(void) {
  DAW_PROJECT *p = project();
  uint32_t a = p->tracks[0]->id, b = p->tracks[1]->id;
  DAW_ENGINE *e = engine(p, a);
  DAW_MIDI_EVENT s[] = {ev(0, DAW_MIDI_NOTE_ON, 60, 100 / 127.0f),
                        ev(10, DAW_MIDI_CC, DAW_MIDI_CC_SUSTAIN, 1.0f),
                        ev(20, DAW_MIDI_NOTE_OFF, 60, 0.0f),
                        ev(700, DAW_MIDI_CC, DAW_MIDI_CC_SUSTAIN, 0.0f)};
  midi(e, s, 4);
  DAW_TEST_ASSERT(same_as_off_at(e, p, a, 700),
                  "the pedal holds the off until it's let go (700)");
  daw_engine_free(e);

  e = engine(p, a);
  DAW_MIDI_EVENT c[] = {ev(0, DAW_MIDI_NOTE_ON, 60, 100 / 127.0f),
                        ev(300, DAW_MIDI_CC, DAW_MIDI_CC_ALL_NOTES_OFF, 0.0f)};
  midi(e, c, 2);
  DAW_TEST_ASSERT(same_as_off_at(e, p, a, 300), "CC 123 ends it (300)");
  daw_engine_free(e);

  /* the note on goes to a; the MIDI track moves to b; its off still
   * ends a's */
  static float x[LEN * 2];
  e = engine(p, a);
  DAW_MIDI_EVENT on = ev(0, DAW_MIDI_NOTE_ON, 60, 100 / 127.0f);
  midi(e, &on, 1);
  process(e, x, 500);
  daw_engine_midi_track(e, b);
  DAW_MIDI_EVENT off = ev(0, DAW_MIDI_NOTE_OFF, 60, 0.0f);
  midi(e, &off, 1);
  DAW_ENGINE *f = engine(p, 0);
  static float y[LEN * 2];
  daw_engine_note(f, a, (DAW_NOTE_EVENT){1, 60, 100 / 127.0f});
  process(f, y, 500);
  daw_engine_note(f, a, (DAW_NOTE_EVENT){0, 60, 0.0f});
  process(e, x + 500 * 2, LEN - 500);
  process(f, y + 500 * 2, LEN - 500);
  DAW_TEST_ASSERT(memcmp(x, y, sizeof x) == 0,
                  "the off follows its note to a after the switch to b");
  daw_engine_free(e);
  daw_engine_free(f);
  daw_project_free(p);
}

static void test_seen(void) {
  DAW_PROJECT *p = project();
  DAW_ENGINE *e = engine(p, p->tracks[0]->id);
  static float x[512 * 2];
  DAW_MIDI_EVENT in[] = {ev(5, DAW_MIDI_NOTE_ON, 64, 0.5f),
                         ev(3, DAW_MIDI_CC, 1, 0.25f),
                         ev(9, DAW_MIDI_NOTE_OFF, 64, 0.0f)};
  midi(e, in, 3);
  int before = daw_rt_violations;
  process(e, x, 512);
  DAW_MIDI_EVENT out[8];
  size_t n = daw_engine_midi_seen(e, out, 8);
  DAW_TEST_ASSERT(n == 3 && out[0].kind == DAW_MIDI_CC && out[0].offset == 3 &&
                      out[1].kind == DAW_MIDI_NOTE_ON && out[1].data1 == 64 &&
                      out[2].kind == DAW_MIDI_NOTE_OFF,
                  "the events back to the UI, in offset order");
  DAW_TEST_ASSERT(daw_engine_midi_seen(e, out, 8) == 0, "... once");
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "the realtime side took them without allocating or locking");
  daw_engine_free(e);
  daw_project_free(p);
}

int main(void) {
  test_offset();
  test_pedal_and_tracks();
  test_seen();
  return daw_test_summary();
}
