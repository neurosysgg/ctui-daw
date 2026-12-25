#include "latency.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CLICK_FRAMES 4
#define CLICK_LEVEL 0.5f
#define CLEAR 8.0f /* the onset this far over the noise before it, at least */

int daw_latency_init(DAW_LATENCY *latency, uint32_t rate, uint32_t clicks) {
  memset(latency, 0, sizeof(*latency));
  latency->rate = rate;
  latency->every = rate / 2;
  latency->clicks = clicks;
  latency->in = calloc((size_t)latency->every * clicks, sizeof(float));

  return latency->in != NULL;
}

void daw_latency_fini(DAW_LATENCY *latency) {
  free(latency->in);
  latency->in = NULL;
}

void daw_latency_cycle(DAW_LATENCY *latency, float *out, uint32_t frames,
                       const float *in) {
  memset(out, 0, (size_t)frames * 2 * sizeof(float));
  if (!atomic_load_explicit(&latency->go, memory_order_acquire) ||
      atomic_load_explicit(&latency->done, memory_order_relaxed)) {
    return;
  }

  const uint64_t total = (uint64_t)latency->every * latency->clicks;
  for (uint32_t i = 0; i < frames && latency->t < total; i++, latency->t++) {
    const uint64_t at = latency->t % latency->every;
    if (at < CLICK_FRAMES) {
      out[2 * i] = out[2 * i + 1] = at % 2 ? -CLICK_LEVEL : CLICK_LEVEL;
    }

    latency->in[latency->t] = in ? in[i] : 0.0f;
  }

  if (latency->t == total) {
    atomic_store_explicit(&latency->done, 1, memory_order_release);
  }
}

static int by_value(const void *a, const void *b) {
  const int64_t x = *(const int64_t *)a;
  const int64_t y = *(const int64_t *)b;
  return (x > y) - (x < y);
}

DAW_LATENCY_RESULT daw_latency_result(const DAW_LATENCY *latency) {
  DAW_LATENCY_RESULT result = {0, 0, 0};
  int64_t found[64];

  for (uint32_t k = 0; k < latency->clicks && result.heard < 64; k++) {
    const float *w = latency->in + (size_t)k * latency->every;
    float peak = 0.0f;
    uint32_t at = 0;

    for (uint32_t i = 0; i < latency->every; i++) {
      if (fabsf(w[i]) > peak) {
        peak = fabsf(w[i]);
        at = i;
      }
    }

    uint32_t onset = at;
    while (onset > 0 && fabsf(w[onset - 1]) >= peak * 0.5f) {
      onset--;
    }

    /* the noise: the loudest before the onset, a little way back */
    float noise = 0.0f;
    for (uint32_t i = 0; i + 8 < onset; i++) {
      noise = fabsf(w[i]) > noise ? fabsf(w[i]) : noise;
    }

    if (peak > 1e-4f && peak >= noise * CLEAR) {
      found[result.heard++] = onset;
    }
  }

  if (result.heard) {
    qsort(found, result.heard, sizeof(found[0]), by_value);
    result.frames = found[result.heard / 2];
    result.spread = found[result.heard - 1] - found[0];
  }

  return result;
}
