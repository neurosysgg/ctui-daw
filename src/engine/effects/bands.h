#ifndef DAW_BANDS_H
#define DAW_BANDS_H

#include "engine/device.h"
#include "engine/model.h"

/* daw.bands (d10d): an effect rack's split into bands, made by the plan
 * for a rack splitting so (model.h's DAW_RACK_BANDS) -- not a device: no
 * picker, no panel. c-µdsp's Linkwitz-Riley crossover (xover.h) into
 * buffers of its own, a chain then copying out its band. Its parameters:
 * the rack's split points (DAW_RACK_SPLIT(k)'s, gliding as an effect's
 * knobs do, held ascending), then how many bands (the rack's parts),
 * then the slope (12 dB for DAW_RACK_BANDS_12), then linear phase
 * (DAW_RACK_BANDS_LINEAR: low passes as FIRs, c-µdsp's xover_fir, the
 * bands their differences -- a latency, the input back exactly as their
 * sum). Its process() reads io, leaving it as it is. */

#define DAW_BANDS_N (DAW_RACK_BANDS_MAX - 1) /* the parameter: the bands */

extern const DAW_DEVICE_TYPE daw_bands_type;

/* band `idx` (0 the lowest) of what the last process() split: frames stereo */
const float *daw_bands_out(const void *state, uint32_t idx);

#endif
