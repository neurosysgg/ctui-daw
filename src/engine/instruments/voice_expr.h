#ifndef DAW_VOICE_EXPR_H
#define DAW_VOICE_EXPR_H

#include <stdint.h>

#include "engine/device.h"
#include "synth/smooth.h"

/* A voice's note's expressions (the MIDI update's m7 e3; DAW_EV_EXPR):
 * its note's id and a value a dimension, each gliding to the latest it
 * was sent over DAW_VOICE_EXPR_MS (the score's steps, a grid apart,
 * joined), the first after the note's on jumping there. At rest (0 each,
 * a note with no curves) they move nothing. The built-ins' (Synth, FM,
 * Sampler, Granular): pitch always onto the voice's; the Synth's pressure
 * and timbre sources of its matrix, the others' a fixed pair -- pressure
 * up to +6 dB on the level, timbre up to two octaves on the filter. */

#define DAW_VOICE_EXPR_MS 8.0f

typedef struct {
  uint32_t id;
  uint8_t fresh; /* the dimensions still to jump (a bit each) */
  UDSP_SMOOTH x[DAW_EXPRS];
} DAW_VOICE_EXPR;

/* a glide's steps, `per` frames a step at rate */
static inline uint32_t daw_vex_steps(uint32_t rate, uint32_t per) {
  const uint32_t n =
      (uint32_t)(DAW_VOICE_EXPR_MS * 0.001f * (float)rate / (float)per);
  return n ? n : 1;
}

/* a new note, id's: at rest, the first of each to jump */
static inline void daw_vex_start(DAW_VOICE_EXPR *e, uint32_t id,
                                 uint32_t steps) {
  e->id = id;
  for (int d = 0; d < DAW_EXPRS; d++) {
    udsp_smooth_init(&e->x[d], 0.0f, steps);
  }
  e->fresh = (1u << DAW_EXPRS) - 1;
}

/* ev onto e if it's e's note's: 0 not, 1 gliding to it, 2 there now */
static inline int daw_vex_take(DAW_VOICE_EXPR *e, const DAW_CTL_EVENT *ev) {
  if (ev->kind != DAW_EV_EXPR || !ev->id || ev->id != e->id ||
      ev->number >= DAW_EXPRS) {
    return 0;
  }
  const uint8_t bit = (uint8_t)(1u << ev->number);
  if (e->fresh & bit) {
    udsp_smooth_init(&e->x[ev->number], ev->value, e->x[ev->number].frames);
    e->fresh &= (uint8_t)~bit;
    return 2;
  }
  udsp_smooth_to(&e->x[ev->number], ev->value);
  return 1;
}

/* a step on */
static inline void daw_vex_step(DAW_VOICE_EXPR *e) {
  for (int d = 0; d < DAW_EXPRS; d++) {
    udsp_smooth_skip(&e->x[d], 1);
  }
}

static inline float daw_vex(const DAW_VOICE_EXPR *e, int dim) {
  return e->x[dim].value;
}

/* the fixed pair's: pressure's gain (1 .. 2, +6 dB), timbre's semitones
 * on a cutoff (0 .. 24) */
static inline float daw_vex_gain(const DAW_VOICE_EXPR *e) {
  return 1.0f + e->x[DAW_EXPR_PRESSURE].value;
}
static inline float daw_vex_cutoff(const DAW_VOICE_EXPR *e) {
  return 24.0f * e->x[DAW_EXPR_TIMBRE].value;
}

#endif
