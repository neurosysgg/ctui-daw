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
static inline void daw_fx_glide(UDSP_SMOOTH *smooth, float x, int live) {
  if (live) {
    udsp_smooth_to(smooth, x);
  }

  else {
    udsp_smooth_init(smooth, x, smooth->frames);
  }
}

/* dB -> a gain, without libm (udsp_exp2: the same bits everywhere) */
static inline float daw_fx_db(float db) {
  return (float)udsp_exp2(db * (3.321928094887362 / 20.0));
}

/* a reading the panel shows (a multiband's levels), a float in a relaxed
 * atomic: written whole from the realtime thread, read whole from any */
static inline void daw_fx_publish(_Atomic uint32_t *at, float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof bits);
  atomic_store_explicit(at, bits, memory_order_relaxed);
}

static inline float daw_fx_reading(const _Atomic uint32_t *at) {
  const uint32_t bits =
      atomic_load_explicit((_Atomic uint32_t *)at, memory_order_relaxed);
  float value;
  memcpy(&value, &bits, sizeof value);

  return value;
}

/* a dynamics device's meter (dynamics.h's DAW_DYN_READING): the peak of
 * what its detector hears over a block, and the gain it put on last,
 * published at the block's end; nothing in its output moves */
typedef struct {
  float peak;
  _Atomic uint32_t level, gain, blocks;
} DAW_FX_METER;

/* (at no reduction until it plays) */
static inline void daw_fx_meter_init(DAW_FX_METER *meter) {
  daw_fx_publish(&meter->gain, 1.0f);
}

/* frames of x (interleaved stereo) into the block's peak */
static inline void daw_fx_meter_peak(DAW_FX_METER *meter, const float *x,
                                     uint32_t frames) {
  float peak = meter->peak;
  for (uint32_t i = 0; i < 2 * frames; i++) {
    const float a = x[i] < 0.0f ? -x[i] : x[i];
    peak = a > peak ? a : peak;
  }

  meter->peak = peak;
}

/* the block's end: its peak and gain (linear) out, the peak started over */
static inline void daw_fx_meter_publish(DAW_FX_METER *meter, float gain) {
  daw_fx_publish(&meter->level, meter->peak);
  daw_fx_publish(&meter->gain, gain);
  meter->peak = 0.0f;
  atomic_fetch_add_explicit(&meter->blocks, 1, memory_order_relaxed);
}

/* what it published last, from any thread */
static inline void daw_fx_meter_read(const DAW_FX_METER *meter, float *level,
                                     float *gain, uint32_t *blocks) {
  *level = daw_fx_reading(&meter->level);
  *gain = daw_fx_reading(&meter->gain);
  *blocks = atomic_load_explicit((_Atomic uint32_t *)&meter->blocks,
                                 memory_order_relaxed);
}

/* a device's levels in and out, left and right (its panel's meters), taken
 * only while watched: the UI side sets watch to the frames it wants them
 * for yet (half a second, every frame it draws them), process() counts it
 * down -- unwatched, a load a block. Each block's peaks published at its
 * end; nothing in the output moves */
enum { DAW_FX_IN_L, DAW_FX_IN_R, DAW_FX_OUT_L, DAW_FX_OUT_R, DAW_FX_LEVELS_N };
typedef struct {
  _Atomic uint32_t watch;
  float peak[DAW_FX_LEVELS_N];
  _Atomic uint32_t level[DAW_FX_LEVELS_N], blocks;
} DAW_FX_LEVELS;

/* the realtime side's, at a block's start: whether it's watched (counted
 * down by frames) */
static inline int daw_fx_levels_on(DAW_FX_LEVELS *levels, uint32_t frames) {
  const uint32_t want =
      atomic_load_explicit(&levels->watch, memory_order_relaxed);
  if (!want) {
    return 0;
  }

  atomic_store_explicit(&levels->watch, want > frames ? want - frames : 0,
                        memory_order_relaxed);
  return 1;
}

/* frames of x (interleaved stereo) into the peaks at at (DAW_FX_IN_L or
 * DAW_FX_OUT_L) and the next */
static inline void daw_fx_levels_peak(DAW_FX_LEVELS *levels, int at,
                                      const float *x, uint32_t frames) {
  float l = levels->peak[at];
  float r = levels->peak[at + 1];

  for (uint32_t i = 0; i < frames; i++) {
    const float a = x[2 * i] < 0.0f ? -x[2 * i] : x[2 * i];
    const float b = x[2 * i + 1] < 0.0f ? -x[2 * i + 1] : x[2 * i + 1];

    l = a > l ? a : l;
    r = b > r ? b : r;
  }

  levels->peak[at] = l;
  levels->peak[at + 1] = r;
}

/* the block's end: its peaks out, started over */
static inline void daw_fx_levels_publish(DAW_FX_LEVELS *levels) {
  for (int k = 0; k < DAW_FX_LEVELS_N; k++) {
    daw_fx_publish(&levels->level[k], levels->peak[k]);
    levels->peak[k] = 0.0f;
  }

  atomic_fetch_add_explicit(&levels->blocks, 1, memory_order_relaxed);
}

/* the UI side's: watched for frames more */
static inline void daw_fx_levels_watch(DAW_FX_LEVELS *levels, uint32_t frames) {
  atomic_store_explicit(&levels->watch, frames, memory_order_relaxed);
}

/* what it published last, from any thread */
static inline void daw_fx_levels_read(const DAW_FX_LEVELS *levels, float *level,
                                      uint32_t *blocks) {
  for (int k = 0; k < DAW_FX_LEVELS_N; k++) {
    level[k] = daw_fx_reading(&levels->level[k]);
  }

  *blocks = atomic_load_explicit((_Atomic uint32_t *)&levels->blocks,
                                 memory_order_relaxed);
}

/* the frames to the control period's next boundary from pos (0..STEP-1),
 * at most `count` */
static inline uint32_t daw_fx_chunk(uint32_t pos, uint32_t count) {
  uint32_t part = DAW_FX_STEP - pos;
  return count < part ? count : part;
}

#endif
