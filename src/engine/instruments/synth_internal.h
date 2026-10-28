#ifndef DAW_SYNTH_INTERNAL_H
#define DAW_SYNTH_INTERNAL_H

/* What synth.c (the synth) and synth_params.c (its parameters and the
 * matrix's destinations described) share. Only they include it. */

#include "synth.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* the parameters' groups */
enum {
  G_OSC1,
  G_OSC2,
  G_FM,
  G_FILTER,
  G_AMP,
  G_ENV2,
  G_LFO1,
  G_LFO2,
  G_MATRIX,
  G_VOICE,
  G_LFO1_PTS,
  G_LFO2_PTS,
  G_COUNT,
};

/* log2(max / min) of the geometric knobs a destination moves (their
 * travel in octaves), from synth_params.c's DST_PARAM table */
#define OCT_ATTACK 14.287712379549449 /* 0.5 .. 10000 ms */
#define OCT_TIME 13.287712379549449   /* 1 .. 10000 ms */
#define OCT_RATE 9.643856189774724    /* 0.05 .. 40 Hz */
#define OCT_CUTOFF 9.965784284662087  /* 20 .. 20000 Hz */

extern const DAW_PARAM_INFO daw_synth_params[SYN_PARAMS];
extern const char *const daw_synth_groups[G_COUNT];
/* the FM ratios, and a synced LFO's cycles in beats */
extern const double daw_synth_ratio[];
extern const double daw_synth_div_beats[];

/* whether parameter i glides (smoothed) or steps */
int daw_synth_smoothed(uint32_t i);

#endif
