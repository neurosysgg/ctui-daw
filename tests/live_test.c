/* Live MIDI in the engine (daw_engine_midi): notes land on their frame
 * inside a cycle -- the same bits as the same note sent as a command at
 * a cycle cut there --, a note off follows its note on's track, the
 * sustain pedal and CC 123, what comes back to the UI; all of it under
 * rt_guard. */

#include <string.h>

#include "daw_test.h"
#include "engine/engine.h"
#include "rt_guard.h"
#include "taker_device.h"

#define RATE 48000
#define LEN 2048

static void process(DAW_ENGINE *engine, float *out, uint32_t frames) {
  daw_rt_guarded = 1;
  daw_engine_process(engine, out, frames);
  daw_rt_guarded = 0;
}

static void midi(DAW_ENGINE *engine, const DAW_MIDI_EVENT *event,
                 uint32_t count) {
  daw_rt_guarded = 1;
  daw_engine_midi(engine, event, count);
  daw_rt_guarded = 0;
}

/* two tracks, a saw and a square, nothing in their clips */
static DAW_PROJECT *project(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track_a = daw_track_add(project, "a", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_b = daw_track_add(project, "b", DAW_TRACK_MIDI, -1);

  daw_device_set(daw_chain_add(&track_a->chain, "utrk.voice"), "wave", 2.0f);
  daw_device_set(daw_chain_add(&track_b->chain, "utrk.voice"), "wave", 1.0f);
  return project;
}

static DAW_ENGINE *engine(DAW_PROJECT *project, uint32_t midi_track) {
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  daw_engine_install(engine, project, err, sizeof err);
  daw_engine_midi_track(engine, midi_track);
  return engine;
}

static DAW_MIDI_EVENT ev(uint32_t offset, DAW_MIDI_KIND kind, uint8_t data1,
                         float value) {
  return (DAW_MIDI_EVENT){offset, (uint8_t)kind, 0, data1, value, 0, 0, NULL};
}

static int silent(const float *x, size_t count) {
  for (size_t i = 0; i < count; i++) {
    if (x[i] != 0.0f) {
      return 0;
    }
  }

  return 1;
}

static void test_offset(void) {
  DAW_PROJECT *song = project();
  uint32_t a = song->tracks[0]->id;
  static float x[LEN * 2];
  static float y[LEN * 2];
  /* live: a note at frame 100 of a 512-frame cycle, its off at 400 of
   * the next */
  DAW_ENGINE *the_engine = engine(song, a);
  process(the_engine, x, 64);
  DAW_MIDI_EVENT on = ev(100, DAW_MIDI_NOTE_ON, 60, 100 / 127.0f);

  midi(the_engine, &on, 1);
  process(the_engine, x + 64 * 2, 512);
  DAW_MIDI_EVENT off = ev(400, DAW_MIDI_NOTE_OFF, 60, 0.0f);

  midi(the_engine, &off, 1);
  process(the_engine, x + 576 * 2, LEN - 576);
  /* the same as commands, at cycles cut there */
  DAW_ENGINE *f = engine(song, 0);

  process(f, y, 64);
  process(f, y + 64 * 2, 100);
  daw_engine_note(f, a, (DAW_NOTE_EVENT){1, 60, 100 / 127.0f, 0});
  process(f, y + 164 * 2, 412);
  process(f, y + 576 * 2, 400);
  daw_engine_note(f, a, (DAW_NOTE_EVENT){0, 60, 0.0f, 0});
  process(f, y + 976 * 2, LEN - 976);
  DAW_TEST_ASSERT(!silent(x, LEN * 2) && memcmp(x, y, sizeof x) == 0,
                  "a live note on its frame: the command's bits at that cut");
  daw_engine_free(the_engine);
  daw_engine_free(f);

  /* an offset past the cycle: its last frame */
  the_engine = engine(song, a);
  on.offset = 9999;
  midi(the_engine, &on, 1);
  process(the_engine, x, 256);
  process(the_engine, x + 256 * 2, 256);
  f = engine(song, 0);
  process(f, y, 255);
  daw_engine_note(f, a, (DAW_NOTE_EVENT){1, 60, 100 / 127.0f, 0});
  process(f, y + 255 * 2, 257);
  DAW_TEST_ASSERT(memcmp(x, y, 512 * 2 * sizeof(float)) == 0,
                  "an offset past the cycle plays at its last frame");
  daw_engine_free(the_engine);
  daw_engine_free(f);

  /* no MIDI track: nothing plays */
  the_engine = engine(song, 0);
  on.offset = 0;
  midi(the_engine, &on, 1);
  process(the_engine, x, 512);
  DAW_TEST_ASSERT(silent(x, 512 * 2), "no MIDI track: silence");
  daw_engine_free(the_engine);
  daw_project_free(song);
}

/* the live run (events at their offsets in one LEN cycle) against the
 * commands on track `track_index` at cuts: on at 0, off at cut */
static int same_as_off_at(DAW_ENGINE *the_engine, const DAW_PROJECT *project,
                          uint32_t track_index, uint32_t cut) {
  static float x[LEN * 2];
  static float y[LEN * 2];
  process(the_engine, x, LEN);
  DAW_ENGINE *f = engine((DAW_PROJECT *)project, 0);

  daw_engine_note(f, track_index, (DAW_NOTE_EVENT){1, 60, 100 / 127.0f, 0});
  process(f, y, cut);
  daw_engine_note(f, track_index, (DAW_NOTE_EVENT){0, 60, 0.0f, 0});
  process(f, y + cut * 2, LEN - cut);
  daw_engine_free(f);

  return !silent(x, LEN * 2) && memcmp(x, y, sizeof x) == 0;
}

static void test_pedal_and_tracks(void) {
  DAW_PROJECT *song = project();
  uint32_t a = song->tracks[0]->id;
  uint32_t b = song->tracks[1]->id;
  DAW_ENGINE *the_engine = engine(song, a);
  DAW_MIDI_EVENT events[] = {ev(0, DAW_MIDI_NOTE_ON, 60, 100 / 127.0f),
                             ev(10, DAW_MIDI_CC, DAW_MIDI_CC_SUSTAIN, 1.0f),
                             ev(20, DAW_MIDI_NOTE_OFF, 60, 0.0f),
                             ev(700, DAW_MIDI_CC, DAW_MIDI_CC_SUSTAIN, 0.0f)};

  midi(the_engine, events, 4);
  DAW_TEST_ASSERT(same_as_off_at(the_engine, song, a, 700),
                  "the pedal holds the off until it's let go (700)");
  daw_engine_free(the_engine);

  the_engine = engine(song, a);
  DAW_MIDI_EVENT event[] = {
      ev(0, DAW_MIDI_NOTE_ON, 60, 100 / 127.0f),
      ev(300, DAW_MIDI_CC, DAW_MIDI_CC_ALL_NOTES_OFF, 0.0f)};

  midi(the_engine, event, 2);
  DAW_TEST_ASSERT(same_as_off_at(the_engine, song, a, 300),
                  "CC 123 ends it (300)");
  daw_engine_free(the_engine);

  /* the note on goes to a; the MIDI track moves to b; its off still
   * ends a's */
  static float x[LEN * 2];
  the_engine = engine(song, a);
  DAW_MIDI_EVENT on = ev(0, DAW_MIDI_NOTE_ON, 60, 100 / 127.0f);

  midi(the_engine, &on, 1);
  process(the_engine, x, 500);
  daw_engine_midi_track(the_engine, b);
  DAW_MIDI_EVENT off = ev(0, DAW_MIDI_NOTE_OFF, 60, 0.0f);
  midi(the_engine, &off, 1);
  DAW_ENGINE *f = engine(song, 0);
  static float y[LEN * 2];

  daw_engine_note(f, a, (DAW_NOTE_EVENT){1, 60, 100 / 127.0f, 0});
  process(f, y, 500);
  daw_engine_note(f, a, (DAW_NOTE_EVENT){0, 60, 0.0f, 0});
  process(the_engine, x + 500 * 2, LEN - 500);
  process(f, y + 500 * 2, LEN - 500);
  DAW_TEST_ASSERT(memcmp(x, y, sizeof x) == 0,
                  "the off follows its note to a after the switch to b");
  daw_engine_free(the_engine);
  daw_engine_free(f);
  daw_project_free(song);
}

static void test_seen(void) {
  DAW_PROJECT *song = project();
  DAW_ENGINE *the_engine = engine(song, song->tracks[0]->id);
  static float x[512 * 2];
  DAW_MIDI_EVENT in[] = {ev(5, DAW_MIDI_NOTE_ON, 64, 0.5f),
                         ev(3, DAW_MIDI_CC, 1, 0.25f),
                         ev(9, DAW_MIDI_NOTE_OFF, 64, 0.0f)};
  midi(the_engine, in, 3);
  int before = daw_rt_violations;
  process(the_engine, x, 512);
  DAW_MIDI_EVENT out[8];
  size_t len = daw_engine_midi_seen(the_engine, out, 8);

  DAW_TEST_ASSERT(len == 3 && out[0].kind == DAW_MIDI_CC &&
                      out[0].offset == 3 && out[1].kind == DAW_MIDI_NOTE_ON &&
                      out[1].data1 == 64 && out[2].kind == DAW_MIDI_NOTE_OFF,
                  "the events back to the UI, in offset order");
  DAW_TEST_ASSERT(daw_engine_midi_seen(the_engine, out, 8) == 0, "... once");
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "the realtime side took them without allocating or locking");
  daw_engine_free(the_engine);
  daw_project_free(song);
}

/* m1: a keyboard's other events reach the MIDI track's instrument at
 * their frames as they came -- a poly pressure with its note's id, a
 * program with no bank -- CC 74, which its type maps, as its parameter;
 * its notes numbered, an off with its on's id, a new note a new one */
static void test_ctls(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  taker(&track->chain);
  DAW_ENGINE *the_engine = engine(project, track->id);
  static float x[256 * 2];
  DAW_MIDI_EVENT in[] = {ev(4, DAW_MIDI_NOTE_ON, 60, 0.5f),
                         ev(8, DAW_MIDI_POLY_PRESSURE, 60, 0.25f),
                         ev(12, DAW_MIDI_CC, TAKER_CC, 0.5f),
                         ev(16, DAW_MIDI_CC, 7, 0.75f),
                         ev(20, DAW_MIDI_BEND, 0, -1.0f),
                         ev(24, DAW_MIDI_PROGRAM, 9, 0.0f),
                         ev(28, DAW_MIDI_PRESSURE, 0, 0.5f),
                         ev(30, DAW_MIDI_NOTE_OFF, 60, 0.0f),
                         ev(40, DAW_MIDI_NOTE_ON, 62, 0.5f)};

  midi(the_engine, in, 9);
  process(the_engine, x, 256);
  const float l[] = {x[8],  x[16], x[24], x[32], x[40],
                     x[48], x[56], x[60], x[80]};
  const float r[] = {x[9],  x[17], x[25], x[33], x[41],
                     x[49], x[57], x[61], x[81]};

  DAW_TEST_ASSERT(l[0] == 1060 && r[0] == 1 && l[7] == 2060 && r[7] == 1 &&
                      l[8] == 1062 && r[8] == 2,
                  "notes numbered live: 60's on and off 1, 62's 2 (%g %g %g)",
                  r[0], r[7], r[8]);
  DAW_TEST_ASSERT(
      l[1] == 10000 * (1 + DAW_EV_POLY_PRESSURE) + 60 && r[1] == 1.25f,
      "the poly pressure at 8 with its note's id (%g %g)", l[1], r[1]);
  DAW_TEST_ASSERT(l[2] == 100000 && r[2] == 0.5f,
                  "CC 74 its parameter's change at 12 (%g)", l[2]);
  DAW_TEST_ASSERT(l[3] == 10000 * (1 + DAW_EV_CC) + 7 && r[3] == 0.75f &&
                      l[4] == 10000 * (1 + DAW_EV_BEND) && r[4] == -1.0f &&
                      l[5] == 10000 * (1 + DAW_EV_PROGRAM) + 9 &&
                      l[6] == 10000 * (1 + DAW_EV_PRESSURE) && r[6] == 0.5f,
                  "CC 7, the bend, the program, the pressure at theirs (%g %g "
                  "%g %g)",
                  l[3], l[4], l[5], l[6]);
  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);
  daw_engine_free(the_engine);
  daw_project_free(project);
}

/* m3: a port's events, a channel's */
static DAW_MIDI_EVENT pev(uint32_t offset, DAW_MIDI_KIND kind, uint8_t data1,
                          float value, uint8_t port, uint8_t channel) {
  return (DAW_MIDI_EVENT){offset, (uint8_t)kind, channel, data1,
                          value,  port,          0,       NULL};
}

/* the engine with listeners `listener` (`count` of them) after the events in
 * (one LEN cycle) against notes as commands: on at 0 on each of `table`
 * (`count_a` of them), each's off at its cut (LEN: none) */
static int heard_cuts(const DAW_PROJECT *project,
                      const DAW_ENGINE_LISTENER *listener, size_t count,
                      const DAW_MIDI_EVENT *in, uint32_t nin,
                      const uint32_t *table, size_t count_a,
                      const uint32_t *cut) {
  static float x[LEN * 2];
  static float y[LEN * 2];
  char err[128];
  DAW_ENGINE *the_engine = daw_engine_new(RATE);

  daw_engine_install(the_engine, project, err, sizeof err);
  daw_engine_midi_listen(the_engine, listener, count);
  process(the_engine, x, 1); /* the listeners in place */
  midi(the_engine, in, nin);
  process(the_engine, x + 2, LEN - 1);
  DAW_ENGINE *f = engine((DAW_PROJECT *)project, 0);

  process(f, y, 1);
  for (size_t i = 0; i < count_a; i++) {
    daw_engine_note(f, table[i], (DAW_NOTE_EVENT){1, 60, 100 / 127.0f, 0});
  }

  uint32_t at = 0;
  while (at < LEN - 1) {
    uint32_t next = LEN - 1;
    for (size_t i = 0; i < count_a; i++) {
      next = cut[i] > at && cut[i] < next ? cut[i] : next;
    }

    process(f, y + 2 + at * 2, next - at);
    for (size_t i = 0; i < count_a; i++) {
      if (cut[i] == next) {
        daw_engine_note(f, table[i], (DAW_NOTE_EVENT){0, 60, 0.0f, 0});
      }
    }

    at = next;
  }

  daw_engine_free(the_engine);
  daw_engine_free(f);
  return memcmp(x, y, sizeof x) == 0;
}

static int heard_as(const DAW_PROJECT *project,
                    const DAW_ENGINE_LISTENER *listener, size_t count,
                    const DAW_MIDI_EVENT *in, uint32_t nin,
                    const uint32_t *table, size_t count_a, uint32_t cut) {
  const uint32_t cuts[2] = {cut, cut};
  return heard_cuts(project, listener, count, in, nin, table, count_a, cuts);
}

/* m3: the tracks hearing the MIDI in -- by port and channel, a note on
 * several, recorded only, the pedal and CC 123 a port's channel's; all
 * under rt_guard */
static void test_listeners(void) {
  DAW_PROJECT *song = project();
  const uint32_t a = song->tracks[0]->id;
  const uint32_t b = song->tracks[1]->id;
  const uint32_t ab[] = {a, b};
  const float value = 100 / 127.0f;
  const int before = daw_rt_violations;
  /* a on port 2's channel 3, b on everything */
  const DAW_ENGINE_LISTENER listeners[] = {{a, 2, 3, 1, 0, 0},
                                           {b, DAW_MIDI_PORT_ANY, 0, 1, 0, 0}};
  DAW_MIDI_EVENT n1[] = {pev(0, DAW_MIDI_NOTE_ON, 60, value, 1, 2),
                         pev(300, DAW_MIDI_NOTE_OFF, 60, 0, 1, 2)};
  DAW_TEST_ASSERT(heard_as(song, listeners, 2, n1, 2, &b, 1, 300),
                  "port 1's note: b's alone (a takes port 2)");
  DAW_MIDI_EVENT n2[] = {pev(0, DAW_MIDI_NOTE_ON, 60, value, 2, 2),
                         pev(300, DAW_MIDI_NOTE_OFF, 60, 0, 2, 2)};
  DAW_TEST_ASSERT(heard_as(song, listeners, 2, n2, 2, ab, 2, 300),
                  "port 2's channel 3: both play it, its off ends both");
  DAW_MIDI_EVENT n3[] = {pev(0, DAW_MIDI_NOTE_ON, 60, value, 2, 0),
                         pev(300, DAW_MIDI_NOTE_OFF, 60, 0, 2, 0)};
  DAW_TEST_ASSERT(heard_as(song, listeners, 2, n3, 2, &b, 1, 300),
                  "port 2's channel 1: not a's (channel 3)");
  const DAW_ENGINE_LISTENER none[] = {{a, DAW_MIDI_PORT_NONE, 0, 1, 0, 0},
                                      {b, DAW_MIDI_PORT_ANY, 0, 0, 0, 0}};
  DAW_TEST_ASSERT(heard_as(song, none, 2, n2, 2, NULL, 0, 300),
                  "no port (the keyboard's alone) hears none, a track "
                  "recording only plays none");
  /* the pedal on channel 2 holds channel 2's off, not channel 1's */
  DAW_MIDI_EVENT pd[] = {pev(0, DAW_MIDI_NOTE_ON, 60, value, 0, 0),
                         pev(10, DAW_MIDI_CC, DAW_MIDI_CC_SUSTAIN, 1, 0, 1),
                         pev(200, DAW_MIDI_NOTE_OFF, 60, 0, 0, 0),
                         pev(700, DAW_MIDI_CC, DAW_MIDI_CC_SUSTAIN, 0, 0, 1)};
  const DAW_ENGINE_LISTENER all[] = {{a, DAW_MIDI_PORT_ANY, 0, 1, 0, 0}};

  DAW_TEST_ASSERT(heard_as(song, all, 1, pd, 4, &a, 1, 200),
                  "another channel's pedal holds nothing");
  pd[1].channel = pd[3].channel = 0;
  DAW_TEST_ASSERT(heard_as(song, all, 1, pd, 4, &a, 1, 700),
                  "its own channel's pedal holds it to 700");
  /* one pitch from two ports: port 1's off ends port 1's, CC 123 on
   * port 3 ends port 3's */
  DAW_MIDI_EVENT two[] = {
      pev(0, DAW_MIDI_NOTE_ON, 60, value, 1, 0),
      pev(0, DAW_MIDI_NOTE_ON, 60, value, 3, 0),
      pev(200, DAW_MIDI_NOTE_OFF, 60, 0, 1, 0),
      pev(500, DAW_MIDI_CC, DAW_MIDI_CC_ALL_NOTES_OFF, 0, 3, 1)};
  const DAW_ENGINE_LISTENER one[] = {{a, 1, 0, 1, 0, 0}, {b, 3, 0, 1, 0, 0}};
  const uint32_t c200[] = {200, LEN};
  const uint32_t c500[] = {200, 500};

  DAW_TEST_ASSERT(heard_cuts(song, one, 2, two, 3, ab, 2, c200),
                  "a pitch from two ports a note each: port 1's off ends "
                  "a's alone");
  DAW_TEST_ASSERT(heard_cuts(song, one, 2, two, 4, ab, 2, c200),
                  "CC 123 on another channel of port 3: b's held; ...");
  two[3].channel = 0;
  DAW_TEST_ASSERT(heard_cuts(song, one, 2, two, 4, ab, 2, c500),
                  "... on its own channel: ended at 500");
  /* the patch moved port 1 to slot 4 under a held key: its off, on 4,
   * still ends it -- but not while 4's own note of that pitch sounds */
  DAW_MIDI_EVENT moved[] = {pev(0, DAW_MIDI_NOTE_ON, 60, value, 1, 0),
                            pev(300, DAW_MIDI_NOTE_OFF, 60, 0, 4, 0)};
  DAW_TEST_ASSERT(heard_as(song, all, 1, moved, 2, &a, 1, 300),
                  "an off from another port ends the one it missed");
  const DAW_ENGINE_LISTENER by[] = {{a, 1, 0, 1, 0, 0}, {b, 4, 0, 1, 0, 0}};
  DAW_MIDI_EVENT both[] = {pev(0, DAW_MIDI_NOTE_ON, 60, value, 1, 0),
                           pev(0, DAW_MIDI_NOTE_ON, 60, value, 4, 0),
                           pev(300, DAW_MIDI_NOTE_OFF, 60, 0, 4, 0)};
  const uint32_t c300[] = {LEN, 300};

  DAW_TEST_ASSERT(heard_cuts(song, by, 2, both, 3, ab, 2, c300),
                  "... its own port's first: a's held");
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "none of it allocated or locked on the realtime side");
  daw_project_free(song);
}

int main(void) {
  test_offset();
  test_ctls();
  test_pedal_and_tracks();
  test_seen();
  test_listeners();

  return daw_test_summary();
}
