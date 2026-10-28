#ifndef DAW_FX_H
#define DAW_FX_H

#include <stdint.h>

#include "synth/pitch.h"
#include "synth/smooth.h"

/* What the effects (d2f: eq8.c, dyn.c, ...) share: their parameters'
 * glide, and a control period counted from the instance's start, not a
 * block's -- so a render is the same bits at any block size, as the
 * instruments' (cr.h). */

/* a parameter's glide, and the frames between coefficient updates while
 * one glides */
#define DAW_FX_SMOOTH_MS 20
#define DAW_FX_STEP 32

static inline uint32_t daw_fx_smooth_frames(uint32_t rate) {
  return rate * DAW_FX_SMOOTH_MS / 1000;
}

/* to x: gliding while the instance plays, at once before */
static inline void daw_fx_glide(UDSP_SMOOTH *s, float x, int live) {
  if (live) {
    udsp_smooth_to(s, x);
  } else {
    udsp_smooth_init(s, x, s->frames);
  }
}

/* dB -> a gain, without libm (udsp_exp2: the same bits everywhere) */
static inline float daw_fx_db(float db) {
  return (float)udsp_exp2(db * (3.321928094887362 / 20.0));
}

/* the frames to the control period's next boundary from pos (0..STEP-1),
 * at most n */
static inline uint32_t daw_fx_chunk(uint32_t pos, uint32_t n) {
  uint32_t k = DAW_FX_STEP - pos;
  return n < k ? n : k;
}

#endif
