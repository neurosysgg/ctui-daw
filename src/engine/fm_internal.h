#ifndef DAW_FM_INTERNAL_H
#define DAW_FM_INTERNAL_H

/* What fm.c (the synth) and fm_params.c (its parameters described)
 * share. Only they include it. */

#include "fm.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* the parameters' groups */
enum {
  G_OSC,                  /* A, B, C, D: the operators' oscillators */
  G_ENV = G_OSC + FM_OPS, /* their envelopes */
  G_VOICE = G_ENV + FM_OPS,
  G_PARTS,                     /* their user waves' partials (the editor's) */
  G_FILTER = G_PARTS + FM_OPS, /* d8c's */
  G_FENV,
  G_PENV,
  G_LFO,
  G_MATRIX,
  G_COUNT,
};

extern const DAW_PARAM_INFO daw_fm_params[FM_PARAMS];
extern const char *const daw_fm_groups[G_COUNT];
/* the LFO's divisions and the repeats' lengths, in beats */
extern const double daw_fm_div_beats[];
extern const double daw_fm_repeat_beats[];

/* whether parameter i glides (smoothed) or steps */
int daw_fm_smoothed(uint32_t i);

#endif
