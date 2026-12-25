#include "daw_test.h"

#include "engine/tempo.h"

#include <math.h>

static void test_bpm(void) {
  DAW_TEMPO tempo = daw_tempo_bpm(120000, 48000);
  DAW_TEST_ASSERT(daw_tempo_frame(tempo, DAW_PPQN) == 24000,
                  "a beat at 120 BPM is 0.5 s");
  DAW_TEST_ASSERT(daw_tempo_frame(tempo, 1) == 25, "a tick is 25 frames");
  DAW_TEST_ASSERT(daw_tempo_frame(tempo, -1) == -25 &&
                      daw_tempo_frame(tempo, 0) == 0,
                  "negative ticks too");
  tempo = daw_tempo_bpm(128500, 44100);
  /* 4 bars at 128.5 BPM: 16 * 60 / 128.5 s = 329463.035 frames, floored */
  DAW_TEST_ASSERT(daw_tempo_frame(tempo, 16 * DAW_PPQN) == 329463,
                  "128.5 BPM at 44.1 kHz: four bars floor to 329463");
  DAW_TEST_ASSERT(daw_tempo_frame(tempo, -1) == -22,
                  "21.45 frames a tick: tick -1 floors to -22,, not toward it");
  DAW_TEMPO zero = daw_tempo_bpm(0, 48000);

  DAW_TEST_ASSERT(zero.num == 0 && daw_tempo_frame(zero, 1000) == 0,
                  "0 BPM is no tempo");
}

static void test_no_drift(void) {
  /* 10 hours of ticks: still exactly rate * 60 / bpm per beat */
  DAW_TEMPO tempo = daw_tempo_bpm(137000, 48000);
  int64_t beats = 137 * 60 * 10;

  DAW_TEST_ASSERT(daw_tempo_frame(tempo, beats * DAW_PPQN) ==
                      48000LL * 3600 * 10,
                  "10 hours at 137 BPM land on frame 1728000000");
}

static void test_inverse(void) {
  DAW_TEMPO tempo = daw_tempo_bpm(97000, 48000);
  int ok = 1;

  for (int64_t frame = -50; frame < 5000; frame += 7) {
    int64_t tick = daw_tempo_tick(tempo, frame);
    ok &= daw_tempo_frame(tempo, tick) >= frame &&
          daw_tempo_frame(tempo, tick - 1) < frame;
  }

  DAW_TEST_ASSERT(ok,
                  "daw_tempo_tick finds the first tick at or after a frame");
}

static void test_map(void) {
  DAW_TEMPO_MAP tempo_map;
  DAW_TEMPO t120 = daw_tempo_bpm(120000, 48000);
  DAW_TEMPO t97 = daw_tempo_bpm(97000, 48000);
  daw_tempo_map_init(&tempo_map, t97);
  int same = 1;

  for (int64_t k = -100; k < 100000; k += 37) {
    same &= daw_tempo_map_frame(&tempo_map, k) == daw_tempo_frame(t97, k);
  }

  DAW_TEST_ASSERT(same, "one segment: the plain tempo's frames");

  /* 2 bars of 120 in 4/4, then 3/4 at 97 from tick 7680 */
  daw_tempo_map_set(&tempo_map, 0, t120, 4);
  DAW_TEST_ASSERT(daw_tempo_map_set(&tempo_map, 8 * DAW_PPQN, t97, 3) &&
                      tempo_map.n == 2,
                  "a second segment");
  DAW_TEST_ASSERT(tempo_map.segs[1].frame == 192000,
                  "its frame: 8 beats at 120 = 4 s = 192000 frames");
  DAW_TEST_ASSERT(daw_tempo_map_frame(&tempo_map, 9 * DAW_PPQN) ==
                      192000 + daw_tempo_frame(t97, DAW_PPQN),
                  "a tick after it counts from there at 97 BPM");
  int ok = 1;

  for (int64_t frame = 0; frame < 400000; frame += 101) {
    int64_t tick = daw_tempo_map_tick(&tempo_map, frame);
    ok &= daw_tempo_map_frame(&tempo_map, tick) >= frame &&
          daw_tempo_map_frame(&tempo_map, tick - 1) < frame;
  }

  DAW_TEST_ASSERT(ok, "the map's inverse across the change");

  int bar;
  DAW_TEST_ASSERT(daw_tempo_map_beat(&tempo_map, 1, &bar) == DAW_PPQN && !bar,
                  "the beat after tick 1 is beat 2");
  DAW_TEST_ASSERT(
      daw_tempo_map_beat(&tempo_map, 4 * DAW_PPQN, &bar) == 4 * DAW_PPQN && bar,
      "beat 5 in 4/4 starts bar 2");
  DAW_TEST_ASSERT(daw_tempo_map_beat(&tempo_map, 7 * DAW_PPQN + 1, &bar) ==
                          8 * DAW_PPQN &&
                      bar,
                  "the segment's start is a bar");
  DAW_TEST_ASSERT(daw_tempo_map_beat(&tempo_map, 11 * DAW_PPQN, &bar) ==
                          11 * DAW_PPQN &&
                      bar,
                  "3/4 from there: its 4th beat starts a bar");

  int64_t b;
  int64_t beat;
  int64_t rest;
  daw_tempo_map_bbt(&tempo_map, 9 * DAW_PPQN + 5, &b, &beat, &rest);
  DAW_TEST_ASSERT(b == 3 && beat == 2 && rest == 5, "tick 9*960+5 is 3.2 +5");
  daw_tempo_map_bbt(&tempo_map, 11 * DAW_PPQN, &b, &beat, &rest);
  DAW_TEST_ASSERT(b == 4 && beat == 1 && rest == 0, "3/4: beat 12 is 4.1");

  daw_tempo_map_set(&tempo_map, 8 * DAW_PPQN, t120, 4);
  DAW_TEST_ASSERT(tempo_map.n == 2 &&
                      daw_tempo_map_frame(&tempo_map, 16 * DAW_PPQN) == 384000,
                  "a segment replaced at its tick");
  DAW_TEST_ASSERT(
      !daw_tempo_map_set(&tempo_map, -1, t120, 4) &&
          !daw_tempo_map_set(&tempo_map, 0, daw_tempo_bpm(0, 48000), 4),
      "no segment before 0, none without a tempo");
  daw_tempo_map_fini(&tempo_map);
}

static void test_meter(void) {
  DAW_TEMPO_MAP tempo_map;
  DAW_TEMPO t120 = daw_tempo_bpm(120000, 48000);

  daw_tempo_map_init(&tempo_map, t120);
  DAW_TEST_ASSERT(tempo_map.segs[0].beats_per_bar == 4 &&
                      tempo_map.segs[0].beat_unit == 4 &&
                      daw_tempo_seg_bar(&tempo_map.segs[0]) == 4 * DAW_PPQN,
                  "a new map is 4/4");
  DAW_TEST_ASSERT(daw_tempo_map_set_meter(&tempo_map, 0, t120, 6, 8) &&
                      daw_tempo_seg_beat(&tempo_map.segs[0]) == DAW_PPQN / 2 &&
                      daw_tempo_seg_bar(&tempo_map.segs[0]) == 3 * DAW_PPQN,
                  "6/8: an eighth a beat, three quarters a bar");
  int bar;
  DAW_TEST_ASSERT(daw_tempo_map_beat(&tempo_map, 1, &bar) == DAW_PPQN / 2 &&
                      !bar &&
                      daw_tempo_map_beat(&tempo_map, 5 * DAW_PPQN / 2 + 1,
                                         &bar) == 3 * DAW_PPQN &&
                      bar,
                  "6/8's beats are eighths, its 7th starts bar 2");

  int64_t b;
  int64_t beat;
  int64_t rest;
  daw_tempo_map_bbt(&tempo_map, 3 * DAW_PPQN + DAW_PPQN / 2 + 7, &b, &beat,
                    &rest);
  DAW_TEST_ASSERT(b == 2 && beat == 2 && rest == 7,
                  "6/8: 3.5 quarters + 7 is 2.2 +7");
  /* 5/4 from bar 3 (6 quarters in), then removed */
  DAW_TEST_ASSERT(
      daw_tempo_map_set_meter(&tempo_map, 6 * DAW_PPQN, t120, 5, 4) &&
          tempo_map.n == 2,
      "5/4 from bar 3");
  daw_tempo_map_bbt(&tempo_map, 11 * DAW_PPQN, &b, &beat, &rest);
  DAW_TEST_ASSERT(b == 4 && beat == 1, "bar 4 a 5/4 bar after bar 3");
  DAW_TEST_ASSERT(!daw_tempo_map_remove(&tempo_map, 0) &&
                      daw_tempo_map_remove(&tempo_map, 1) && tempo_map.n == 1 &&
                      !daw_tempo_map_remove(&tempo_map, 1),
                  "the first segment stays; a later one goes");
  DAW_TEST_ASSERT(!daw_tempo_map_set_meter(&tempo_map, 0, t120, 3, 3) &&
                      !daw_tempo_map_set_meter(&tempo_map, 0, t120, 0, 4) &&
                      !daw_tempo_map_set_meter(&tempo_map, 0, t120, 4, 64) &&
                      daw_tempo_meter_ok(7, 16) && daw_tempo_meter_ok(1, 1),
                  "a meter's denominator a power of two to 32, 1..64 beats");
  DAW_TEST_ASSERT(daw_tempo_bpm_milli(t120, 48000) == 120000 &&
                      daw_tempo_bpm_milli(daw_tempo_bpm(97531, 44100), 44100) ==
                          97531,
                  "the BPM back from a rate");
  daw_tempo_map_fini(&tempo_map);
}

static size_t points(const DAW_TEMPO_MAP *tempo_map) {
  size_t count = 0;
  for (const DAW_TEMPO_SEG *seg = tempo_map->segs; seg;
       seg = daw_tempo_map_next(tempo_map, seg)) {
    count++;
  }

  return count;
}

static void test_ramp(void) {
  DAW_TEMPO_MAP tempo_map;
  const DAW_TEMPO t120 = daw_tempo_bpm(120000, 48000);
  const DAW_TEMPO t60 = daw_tempo_bpm(60000, 48000);
  const int64_t end = 16 * DAW_PPQN; /* 4 bars */

  daw_tempo_map_init(&tempo_map, t120);
  daw_tempo_map_set(&tempo_map, end, t60, 4);
  const int64_t steady = daw_tempo_map_frame(&tempo_map, end);

  DAW_TEST_ASSERT(!daw_tempo_map_set_ramp(&tempo_map, 5, 1) &&
                      daw_tempo_map_set_ramp(&tempo_map, 0, 1),
                  "a ramp starts at a point");
  DAW_TEST_ASSERT(tempo_map.n == 2 + end / DAW_TEMPO_STEP &&
                      points(&tempo_map) == 2,
                  "120 -> 60 over 4 bars: a step every 128th, two points");
  /* linear in BPM: 16 beats take 60 * 16 / (60 - 120) * ln(60 / 120) s
   * = 16 ln 2 = 11.09 s; each step plays its middle's tempo */
  const double want = 48000.0 * 16 * 0.6931471805599453;
  const int64_t got = daw_tempo_map_frame(&tempo_map, end);

  DAW_TEST_ASSERT(fabs((double)got - want) < want * 1e-5 && got > steady / 2,
                  "the ramp's length within a frame or so of the curve's");
  DAW_TEST_ASSERT(got == 532336, "and the same frames every time");
  int mono = 1;
  int inv = 1;

  for (int64_t k = 0; k <= end + 100; k += 7) {
    mono &= daw_tempo_map_frame(&tempo_map, k + 7) >
            daw_tempo_map_frame(&tempo_map, k);
    const int64_t frame = daw_tempo_map_frame(&tempo_map, k);

    inv &= daw_tempo_map_tick(&tempo_map, frame) <= k &&
           daw_tempo_map_frame(&tempo_map,
                               daw_tempo_map_tick(&tempo_map, frame)) == frame;
  }

  DAW_TEST_ASSERT(mono && inv, "frames rise through the ramp, ticks back");
  DAW_TEST_ASSERT(
      daw_tempo_bpm_milli(daw_tempo_map_at(&tempo_map, end / 2)->rate, 48000) ==
          90000,
      "halfway: 90 BPM");
  int64_t b;
  int64_t beat;
  int64_t rest;
  daw_tempo_map_bbt(&tempo_map, end, &b, &beat, &rest);

  int bar;
  DAW_TEST_ASSERT(
      b == 5 && beat == 1 && rest == 0 &&
          daw_tempo_map_beat(&tempo_map, DAW_PPQN + 1, &bar) == 2 * DAW_PPQN &&
          !bar && daw_tempo_map_point(&tempo_map, 5000) == tempo_map.segs &&
          daw_tempo_map_next(&tempo_map, tempo_map.segs)->tick == end,
      "the steps start no bars: bar 5 where the ramp ends");
  /* a point inside the ramp splits it; replacing one keeps its ramp */
  daw_tempo_map_set(&tempo_map, end / 2, t60, 4);
  DAW_TEST_ASSERT(points(&tempo_map) == 3 &&
                      tempo_map.n == 3 + end / 2 / DAW_TEMPO_STEP,
                  "a point inside: the ramp ends there (flat after it)");
  daw_tempo_map_set_meter(&tempo_map, 0, t120, 4, 4);
  DAW_TEST_ASSERT(tempo_map.segs[0].ramp && tempo_map.n > 3,
                  "a point set again keeps its ramp");
  DAW_TEST_ASSERT(!daw_tempo_map_remove(&tempo_map, 1),
                  "a step isn't a point to remove");
  const size_t mid =
      (size_t)(daw_tempo_map_next(&tempo_map, tempo_map.segs) - tempo_map.segs);

  DAW_TEST_ASSERT(daw_tempo_map_remove(&tempo_map, mid) &&
                      points(&tempo_map) == 2 &&
                      tempo_map.n == 2 + end / DAW_TEMPO_STEP,
                  "removed: the ramp runs to the next point again");
  DAW_TEST_ASSERT(daw_tempo_map_set_ramp(&tempo_map, 0, 0) && tempo_map.n == 2,
                  "no ramp: no steps");
  /* a long ramp's steps get longer */
  daw_tempo_map_set(&tempo_map, end, t120, 4);
  daw_tempo_map_set(&tempo_map, 1000000 * (int64_t)DAW_PPQN, t60, 4);
  daw_tempo_map_set_ramp(&tempo_map, end, 1);
  DAW_TEST_ASSERT(points(&tempo_map) == 3 &&
                      tempo_map.n <= 3 + DAW_TEMPO_RAMP_STEPS &&
                      tempo_map.n > 3 + DAW_TEMPO_RAMP_STEPS - 2,
                  "a million beats of ramp: still at most 4096 steps");
  daw_tempo_map_fini(&tempo_map);
}

int main(void) {
  test_bpm();
  test_ramp();
  test_meter();
  test_no_drift();
  test_inverse();
  test_map();

  return daw_test_summary();
}
