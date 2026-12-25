#ifndef DAW_FM_INTERNAL_H
#define DAW_FM_INTERNAL_H

/* What fm.c (the synth) and fm_params.c (its parameters, the matrix's
 * destinations and the type described) share. Only they include it. */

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

/* log2(max / min) of the cutoff's and the LFO rate's knobs */
#define OCT_CUTOFF 9.965784284662087 /* 20 .. 20000 Hz */
#define OCT_RATE 9.643856189774724   /* 0.05 .. 40 Hz */

/* the matrix's row `row`'s first parameter (its source; then destination,
 * amount) */
static inline uint32_t daw_fm_mod_row(int row) {
  return (uint32_t)(FM_MOD1_SRC + 3 * row);
}

/* the type's slots (fm.c's) */
size_t daw_fm_size(const DAW_SETUP *setup);
void daw_fm_init(void *state, const DAW_SETUP *setup, const void *data);
void daw_fm_set(void *state, uint32_t i, float x);
void daw_fm_process(void *state, const DAW_PROCESS *proc);
uint32_t daw_fm_tail(const void *state);

#endif
