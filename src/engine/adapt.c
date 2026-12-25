#include "adapt.h"

void daw_adapt_init(DAW_ADAPT *adapt, uint32_t rate) {
  *adapt = (DAW_ADAPT){.up = 0.5,
                       .safe = 0.8,
                       .window = 5ull * rate,
                       .most_wait = 80ull * rate,
                       .wait = 5ull * rate};
}

unsigned daw_adapt_cycle(DAW_ADAPT *adapt, double load, uint32_t frames,
                         int rolling, unsigned using, unsigned most) {
  if (most < 2) {
    return 1;
  }

  if (using < 2) {
    if (rolling) {
      adapt->since_try += frames;
    }

    if (load <= adapt->up) {
      return 1;
    }

    /* a try that didn't hold waits longer next time */
    if (adapt->tried && adapt->since_try < adapt->wait) {
      adapt->wait = adapt->wait * 2 < adapt->most_wait ? adapt->wait * 2
                                                       : adapt->most_wait;
    }

    else {
      adapt->wait = adapt->window;
    }

    adapt->tried = 0;
    adapt->frames = 0;
    adapt->peak = 0;

    return most;
  }

  if (!rolling) {
    return using;
  }

  adapt->frames += frames;
  adapt->peak = load > adapt->peak ? load : adapt->peak;

  if (adapt->frames < adapt->wait) {
    return using;
  }

  const int fits = adapt->peak < adapt->safe;
  adapt->frames = 0;
  adapt->peak = 0;

  if (!fits) {
    return using;
  }

  adapt->tried = 1;
  adapt->since_try = 0;
  return 1;
}
