#ifndef DAW_RACKMIX_H
#define DAW_RACKMIX_H

#include "engine/device.h"

/* daw.rackmix (ctui-wm's notes/vst-replace.md v4b): an effect rack's dry
 * / wet and output gain (model.h's DAW_RACK_MIX, DAW_RACK_GAIN), made by
 * the plan for every effect rack -- not a device: no picker, no panel;
 * the rack's two knobs are forwarded to it as its split points are to
 * daw.bands. Its main input is the rack's chains summed, its aux input
 * what came into the rack (the plan's delay compensation aligning the
 * two): out = gain * (mix * wet + (1 - mix) * dry), the two products
 * gliding as an effect's knobs do. At 100 % and 0 dB, settled, io is
 * left as it is: the same bits as a rack without it. */

/* its parameters, as the rack's after DAW_RACK_MIX */
enum { RACKMIX_MIX, RACKMIX_GAIN, RACKMIX_PARAMS };

extern const DAW_DEVICE_TYPE daw_rackmix_type;

#endif
