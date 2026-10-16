#ifndef DAW_CR_H
#define DAW_CR_H

#include <stdint.h>

/* A gain ramping over a control period of `period` frames, anchored where
 * it was set: at frame j of the period it is base + step * (j - at + 1),
 * whichever blocks the period is rendered in -- so a render is the same
 * bits at any block size (the engine's cycles, the offline render's
 * blocks). The instruments' (synth.c, sampler.c): their periods count
 * from the instance's start, not a block's. */
typedef struct {
  float base, step;
  uint32_t at;
} DAW_CR_RAMP;

/* the value at the period's end: where the next one starts */
static inline void daw_cr_next(DAW_CR_RAMP *r, uint32_t period) {
  r->base += r->step * (float)(period - r->at);
  r->step = 0.0f;
  r->at = 0;
}

/* to target by the period's end, from where it is at frame pos */
static inline void daw_cr_to(DAW_CR_RAMP *r, float target, uint32_t pos,
                             uint32_t period) {
  if (pos > r->at) {
    r->base += r->step * (float)(pos - r->at);
  }
  r->at = pos;
  r->step = (target - r->base) / (float)(period - pos);
}

static inline void daw_cr_set(DAW_CR_RAMP *r, float value, uint32_t pos) {
  *r = (DAW_CR_RAMP){value, 0.0f, pos};
}

static inline float daw_cr_at(const DAW_CR_RAMP *r, uint32_t j) {
  return r->base + r->step * (float)(j - r->at + 1);
}

#endif
