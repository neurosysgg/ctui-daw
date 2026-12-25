#ifndef DAW_CR_H
#define DAW_CR_H

#include <math.h>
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
static inline void daw_cr_next(DAW_CR_RAMP *ramp, uint32_t period) {
  ramp->base += ramp->step * (float)(period - ramp->at);
  ramp->step = 0.0f;
  ramp->at = 0;
}

/* to target by the period's end, from where it is at frame pos */
static inline void daw_cr_to(DAW_CR_RAMP *ramp, float target, uint32_t pos,
                             uint32_t period) {
  if (pos > ramp->at) {
    ramp->base += ramp->step * (float)(pos - ramp->at);
  }

  ramp->at = pos;
  ramp->step = (target - ramp->base) / (float)(period - pos);
}

static inline void daw_cr_set(DAW_CR_RAMP *ramp, float value, uint32_t pos) {
  *ramp = (DAW_CR_RAMP){value, 0.0f, pos};
}

static inline float daw_cr_at(const DAW_CR_RAMP *ramp, uint32_t j) {
  return ramp->base + ramp->step * (float)(j - ramp->at + 1);
}

/* A function's last argument and its value: a control period's exp2s
 * (a few hundred cycles each) are mostly of what they were the period
 * before -- a note held, a knob still. daw_memo_hit() says whether x is
 * the argument y is of; if not, x is taken and the caller sets y. */
typedef struct {
  double x, y;
} DAW_MEMO;

/* nothing yet: NaN equals no argument */
static inline void daw_memo_clear(DAW_MEMO *memo) {
  memo->x = NAN;
  memo->y = 0.0;
}

static inline int daw_memo_hit(DAW_MEMO *memo, double x) {
  if (x == memo->x) {
    return 1;
  }

  memo->x = x;
  return 0;
}

#endif
