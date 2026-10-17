#include "latency.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CLICK_FRAMES 4
#define CLICK_LEVEL 0.5f
#define CLEAR 8.0f /* the onset this far over the noise before it, at least */

int daw_latency_init(DAW_LATENCY *m, uint32_t rate, uint32_t clicks) {
  memset(m, 0, sizeof(*m));
  m->rate = rate;
  m->every = rate / 2;
  m->clicks = clicks;
  m->in = calloc((size_t)m->every * clicks, sizeof(float));
  return m->in != NULL;
}

void daw_latency_fini(DAW_LATENCY *m) {
  free(m->in);
  m->in = NULL;
}

void daw_latency_cycle(DAW_LATENCY *m, float *out, uint32_t frames,
                       const float *in) {
  memset(out, 0, (size_t)frames * 2 * sizeof(float));
  if (!atomic_load_explicit(&m->go, memory_order_acquire) ||
      atomic_load_explicit(&m->done, memory_order_relaxed)) {
    return;
  }
  const uint64_t total = (uint64_t)m->every * m->clicks;
  for (uint32_t i = 0; i < frames && m->t < total; i++, m->t++) {
    const uint64_t at = m->t % m->every;
    if (at < CLICK_FRAMES) {
      out[2 * i] = out[2 * i + 1] = at % 2 ? -CLICK_LEVEL : CLICK_LEVEL;
    }
    m->in[m->t] = in ? in[i] : 0.0f;
  }
  if (m->t == total) {
    atomic_store_explicit(&m->done, 1, memory_order_release);
  }
}

static int by_value(const void *a, const void *b) {
  const int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
  return (x > y) - (x < y);
}

DAW_LATENCY_RESULT daw_latency_result(const DAW_LATENCY *m) {
  DAW_LATENCY_RESULT r = {0, 0, 0};
  int64_t found[64];
  for (uint32_t k = 0; k < m->clicks && r.heard < 64; k++) {
    const float *w = m->in + (size_t)k * m->every;
    float peak = 0.0f;
    uint32_t at = 0;
    for (uint32_t i = 0; i < m->every; i++) {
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
      found[r.heard++] = onset;
    }
  }
  if (r.heard) {
    qsort(found, r.heard, sizeof(found[0]), by_value);
    r.frames = found[r.heard / 2];
    r.spread = found[r.heard - 1] - found[0];
  }
  return r;
}
