#include "daw_test.h"

#include "engine/tempo.h"

static void test_bpm(void) {
  DAW_TEMPO t = daw_tempo_bpm(120000, 48000);
  DAW_TEST_ASSERT(daw_tempo_frame(t, DAW_PPQN) == 24000,
                  "a beat at 120 BPM is 0.5 s");
  DAW_TEST_ASSERT(daw_tempo_frame(t, 1) == 25, "a tick is 25 frames");
  DAW_TEST_ASSERT(daw_tempo_frame(t, -1) == -25 && daw_tempo_frame(t, 0) == 0,
                  "negative ticks too");
  t = daw_tempo_bpm(128500, 44100);
  /* 4 bars at 128.5 BPM: 16 * 60 / 128.5 s = 329463.035 frames, floored */
  DAW_TEST_ASSERT(daw_tempo_frame(t, 16 * DAW_PPQN) == 329463,
                  "128.5 BPM at 44.1 kHz: four bars floor to 329463");
  DAW_TEST_ASSERT(daw_tempo_frame(t, -1) == -22,
                  "21.45 frames a tick: tick -1 floors to -22,, not toward it");
  DAW_TEMPO zero = daw_tempo_bpm(0, 48000);
  DAW_TEST_ASSERT(zero.num == 0 && daw_tempo_frame(zero, 1000) == 0,
                  "0 BPM is no tempo");
}

static void test_no_drift(void) {
  /* 10 hours of ticks: still exactly rate * 60 / bpm per beat */
  DAW_TEMPO t = daw_tempo_bpm(137000, 48000);
  int64_t beats = 137 * 60 * 10;
  DAW_TEST_ASSERT(daw_tempo_frame(t, beats * DAW_PPQN) == 48000LL * 3600 * 10,
                  "10 hours at 137 BPM land on frame 1728000000");
}

static void test_inverse(void) {
  DAW_TEMPO t = daw_tempo_bpm(97000, 48000);
  int ok = 1;
  for (int64_t f = -50; f < 5000; f += 7) {
    int64_t k = daw_tempo_tick(t, f);
    ok &= daw_tempo_frame(t, k) >= f && daw_tempo_frame(t, k - 1) < f;
  }
  DAW_TEST_ASSERT(ok,
                  "daw_tempo_tick finds the first tick at or after a frame");
}

static void test_map(void) {
  DAW_TEMPO_MAP m;
  DAW_TEMPO t120 = daw_tempo_bpm(120000, 48000);
  DAW_TEMPO t97 = daw_tempo_bpm(97000, 48000);
  daw_tempo_map_init(&m, t97);
  int same = 1;
  for (int64_t k = -100; k < 100000; k += 37) {
    same &= daw_tempo_map_frame(&m, k) == daw_tempo_frame(t97, k);
  }
  DAW_TEST_ASSERT(same, "one segment: the plain tempo's frames");

  /* 2 bars of 120 in 4/4, then 3/4 at 97 from tick 7680 */
  daw_tempo_map_set(&m, 0, t120, 4);
  DAW_TEST_ASSERT(daw_tempo_map_set(&m, 8 * DAW_PPQN, t97, 3) && m.n == 2,
                  "a second segment");
  DAW_TEST_ASSERT(m.segs[1].frame == 192000,
                  "its frame: 8 beats at 120 = 4 s = 192000 frames");
  DAW_TEST_ASSERT(daw_tempo_map_frame(&m, 9 * DAW_PPQN) ==
                      192000 + daw_tempo_frame(t97, DAW_PPQN),
                  "a tick after it counts from there at 97 BPM");
  int ok = 1;
  for (int64_t f = 0; f < 400000; f += 101) {
    int64_t k = daw_tempo_map_tick(&m, f);
    ok &= daw_tempo_map_frame(&m, k) >= f && daw_tempo_map_frame(&m, k - 1) < f;
  }
  DAW_TEST_ASSERT(ok, "the map's inverse across the change");

  int bar;
  DAW_TEST_ASSERT(daw_tempo_map_beat(&m, 1, &bar) == DAW_PPQN && !bar,
                  "the beat after tick 1 is beat 2");
  DAW_TEST_ASSERT(daw_tempo_map_beat(&m, 4 * DAW_PPQN, &bar) == 4 * DAW_PPQN &&
                      bar,
                  "beat 5 in 4/4 starts bar 2");
  DAW_TEST_ASSERT(
      daw_tempo_map_beat(&m, 7 * DAW_PPQN + 1, &bar) == 8 * DAW_PPQN && bar,
      "the segment's start is a bar");
  DAW_TEST_ASSERT(
      daw_tempo_map_beat(&m, 11 * DAW_PPQN, &bar) == 11 * DAW_PPQN && bar,
      "3/4 from there: its 4th beat starts a bar");

  int64_t b, bt, r;
  daw_tempo_map_bbt(&m, 9 * DAW_PPQN + 5, &b, &bt, &r);
  DAW_TEST_ASSERT(b == 3 && bt == 2 && r == 5, "tick 9*960+5 is 3.2 +5");
  daw_tempo_map_bbt(&m, 11 * DAW_PPQN, &b, &bt, &r);
  DAW_TEST_ASSERT(b == 4 && bt == 1 && r == 0, "3/4: beat 12 is 4.1");

  daw_tempo_map_set(&m, 8 * DAW_PPQN, t120, 4);
  DAW_TEST_ASSERT(m.n == 2 && daw_tempo_map_frame(&m, 16 * DAW_PPQN) == 384000,
                  "a segment replaced at its tick");
  DAW_TEST_ASSERT(!daw_tempo_map_set(&m, -1, t120, 4) &&
                      !daw_tempo_map_set(&m, 0, daw_tempo_bpm(0, 48000), 4),
                  "no segment before 0, none without a tempo");
  daw_tempo_map_fini(&m);
}

static void test_meter(void) {
  DAW_TEMPO_MAP m;
  DAW_TEMPO t120 = daw_tempo_bpm(120000, 48000);
  daw_tempo_map_init(&m, t120);
  DAW_TEST_ASSERT(m.segs[0].beats_per_bar == 4 && m.segs[0].beat_unit == 4 &&
                      daw_tempo_seg_bar(&m.segs[0]) == 4 * DAW_PPQN,
                  "a new map is 4/4");
  DAW_TEST_ASSERT(daw_tempo_map_set_meter(&m, 0, t120, 6, 8) &&
                      daw_tempo_seg_beat(&m.segs[0]) == DAW_PPQN / 2 &&
                      daw_tempo_seg_bar(&m.segs[0]) == 3 * DAW_PPQN,
                  "6/8: an eighth a beat, three quarters a bar");
  int bar;
  DAW_TEST_ASSERT(daw_tempo_map_beat(&m, 1, &bar) == DAW_PPQN / 2 && !bar &&
                      daw_tempo_map_beat(&m, 5 * DAW_PPQN / 2 + 1, &bar) ==
                          3 * DAW_PPQN &&
                      bar,
                  "6/8's beats are eighths, its 7th starts bar 2");
  int64_t b, bt, r;
  daw_tempo_map_bbt(&m, 3 * DAW_PPQN + DAW_PPQN / 2 + 7, &b, &bt, &r);
  DAW_TEST_ASSERT(b == 2 && bt == 2 && r == 7,
                  "6/8: 3.5 quarters + 7 is 2.2 +7");
  /* 5/4 from bar 3 (6 quarters in), then removed */
  DAW_TEST_ASSERT(daw_tempo_map_set_meter(&m, 6 * DAW_PPQN, t120, 5, 4) &&
                      m.n == 2,
                  "5/4 from bar 3");
  daw_tempo_map_bbt(&m, 11 * DAW_PPQN, &b, &bt, &r);
  DAW_TEST_ASSERT(b == 4 && bt == 1, "bar 4 a 5/4 bar after bar 3");
  DAW_TEST_ASSERT(!daw_tempo_map_remove(&m, 0) && daw_tempo_map_remove(&m, 1) &&
                      m.n == 1 && !daw_tempo_map_remove(&m, 1),
                  "the first segment stays; a later one goes");
  DAW_TEST_ASSERT(!daw_tempo_map_set_meter(&m, 0, t120, 3, 3) &&
                      !daw_tempo_map_set_meter(&m, 0, t120, 0, 4) &&
                      !daw_tempo_map_set_meter(&m, 0, t120, 4, 64) &&
                      daw_tempo_meter_ok(7, 16) && daw_tempo_meter_ok(1, 1),
                  "a meter's denominator a power of two to 32, 1..64 beats");
  DAW_TEST_ASSERT(daw_tempo_bpm_milli(t120, 48000) == 120000 &&
                      daw_tempo_bpm_milli(daw_tempo_bpm(97531, 44100), 44100) ==
                          97531,
                  "the BPM back from a rate");
  daw_tempo_map_fini(&m);
}

int main(void) {
  test_bpm();
  test_meter();
  test_no_drift();
  test_inverse();
  test_map();
  return daw_test_summary();
}
