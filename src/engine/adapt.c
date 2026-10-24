#include "adapt.h"

void daw_adapt_init(DAW_ADAPT *a, uint32_t rate) {
  *a = (DAW_ADAPT){.up = 0.5,
                   .safe = 0.8,
                   .window = 5ull * rate,
                   .most_wait = 80ull * rate,
                   .wait = 5ull * rate};
}

unsigned daw_adapt_cycle(DAW_ADAPT *a, double load, uint32_t frames,
                         int rolling, unsigned using, unsigned most) {
  if (most < 2) {
    return 1;
  }
  if (using < 2) {
    if (rolling) {
      a->since_try += frames;
    }
    if (load <= a->up) {
      return 1;
    }
    /* a try that didn't hold waits longer next time */
    if (a->tried && a->since_try < a->wait) {
      a->wait = a->wait * 2 < a->most_wait ? a->wait * 2 : a->most_wait;
    } else {
      a->wait = a->window;
    }
    a->tried = 0;
    a->frames = 0;
    a->peak = 0;
    return most;
  }
  if (!rolling) {
    return using;
  }
  a->frames += frames;
  a->peak = load > a->peak ? load : a->peak;
  if (a->frames < a->wait) {
    return using;
  }
  const int fits = a->peak < a->safe;
  a->frames = 0;
  a->peak = 0;
  if (!fits) {
    return using;
  }
  a->tried = 1;
  a->since_try = 0;
  return 1;
}
