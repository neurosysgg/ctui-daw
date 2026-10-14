#include "tempo.h"

DAW_TEMPO daw_tempo_bpm(uint32_t bpm_milli, uint32_t rate) {
  DAW_TEMPO t = {(uint64_t)rate * 60u * 1000u, (uint64_t)bpm_milli * DAW_PPQN};
  if (bpm_milli == 0 || rate == 0) {
    t.num = 0;
    t.den = 1;
  }
  return t;
}

/* floor of a / b for a signed a, b > 0 */
static int64_t floor_div(__int128 a, __int128 b) {
  __int128 q = a / b;
  if (a % b != 0 && a < 0) {
    q--;
  }
  return (int64_t)q;
}

int64_t daw_tempo_frame(DAW_TEMPO t, int64_t tick) {
  return floor_div((__int128)tick * (__int128)t.num, (__int128)t.den);
}

int64_t daw_tempo_tick(DAW_TEMPO t, int64_t frame) {
  if (t.num == 0) {
    return 0;
  }
  /* ceil(frame * den / num), then down while the tick before still
   * reaches frame (floor rounding makes the inverse inexact) */
  __int128 a = (__int128)frame * (__int128)t.den;
  int64_t tick = -floor_div(-a, (__int128)t.num);
  while (daw_tempo_frame(t, tick - 1) >= frame) {
    tick--;
  }
  while (daw_tempo_frame(t, tick) < frame) {
    tick++;
  }
  return tick;
}
