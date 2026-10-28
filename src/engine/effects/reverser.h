#ifndef DAW_REVERSER_H
#define DAW_REVERSER_H

#include "engine/device.h"

/* daw.reverser (v4d4, ctui-wm's notes/vst-replace.md): Kilohearts'
 * Reverser -- the input played back backwards a slice at a time. A
 * grain starts every slice (synced: one of the delay's divisions at the
 * song's tempo; else ms) and plays the frames just before it backwards,
 * the slice and a crossfade long; the next grain fades in over the last
 * one's fade out (smoothstep's two halves: they always sum to one), so
 * the output never steps. A slice is at most 2 s, its fade at least 2
 * ms; a new length or fade takes the next grain. Dry / wet glides. */

enum { RVS_SYNC, RVS_DIV, RVS_TIME, RVS_FADE, RVS_MIX, RVS_PARAMS };

#define DAW_REVERSER_MAX_S 2

extern const DAW_DEVICE_TYPE daw_reverser_type;

#endif
