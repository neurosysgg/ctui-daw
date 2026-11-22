#ifndef DAW_FX_H
#define DAW_FX_H

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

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

/* a reading the panel shows (a multiband's levels), a float in a relaxed
 * atomic: written whole from the realtime thread, read whole from any */
static inline void daw_fx_publish(_Atomic uint32_t *at, float v) {
  uint32_t u;
  memcpy(&u, &v, sizeof u);
  atomic_store_explicit(at, u, memory_order_relaxed);
}

static inline float daw_fx_reading(const _Atomic uint32_t *at) {
  const uint32_t u =
      atomic_load_explicit((_Atomic uint32_t *)at, memory_order_relaxed);
  float v;
  memcpy(&v, &u, sizeof v);
  return v;
}

/* a dynamics device's meter (dynamics.h's DAW_DYN_READING): the peak of
 * what its detector hears over a block, and the gain it put on last,
 * published at the block's end; nothing in its output moves */
typedef struct {
  float peak;
  _Atomic uint32_t level, gain, blocks;
} DAW_FX_METER;

/* (at no reduction until it plays) */
static inline void daw_fx_meter_init(DAW_FX_METER *m) {
  daw_fx_publish(&m->gain, 1.0f);
}

/* frames of x (interleaved stereo) into the block's peak */
static inline void daw_fx_meter_peak(DAW_FX_METER *m, const float *x,
                                     uint32_t frames) {
  float p = m->peak;
  for (uint32_t i = 0; i < 2 * frames; i++) {
    const float a = x[i] < 0.0f ? -x[i] : x[i];
    p = a > p ? a : p;
  }
  m->peak = p;
}

/* the block's end: its peak and gain (linear) out, the peak started over */
static inline void daw_fx_meter_publish(DAW_FX_METER *m, float gain) {
  daw_fx_publish(&m->level, m->peak);
  daw_fx_publish(&m->gain, gain);
  m->peak = 0.0f;
  atomic_fetch_add_explicit(&m->blocks, 1, memory_order_relaxed);
}

/* what it published last, from any thread */
static inline void daw_fx_meter_read(const DAW_FX_METER *m, float *level,
                                     float *gain, uint32_t *blocks) {
  *level = daw_fx_reading(&m->level);
  *gain = daw_fx_reading(&m->gain);
  *blocks = atomic_load_explicit((_Atomic uint32_t *)&m->blocks,
                                 memory_order_relaxed);
}

/* the frames to the control period's next boundary from pos (0..STEP-1),
 * at most n */
static inline uint32_t daw_fx_chunk(uint32_t pos, uint32_t n) {
  uint32_t k = DAW_FX_STEP - pos;
  return n < k ? n : k;
}

#endif
