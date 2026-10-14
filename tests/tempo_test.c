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

int main(void) {
  test_bpm();
  test_no_drift();
  test_inverse();
  return daw_test_summary();
}
