#ifndef DAW_PHASER_H
#define DAW_PHASER_H

#include "engine/device.h"

/* daw.phaser (v4d3, ctui-wm's notes/vst-replace.md): Ableton's
 * Phaser-Flanger, Kilohearts' Phaser and Flanger.
 *
 * - phaser: pairs of first-order allpasses, a notch a pair, swept round
 *   a frequency by a sine LFO -- amount 100 % five octaves either way --,
 *   the chain's output fed back into it;
 * - flanger: a delay swept by the LFO from its time over its depth, fed
 *   back; or barberpole: two taps rising (or falling: the scroll's sign)
 *   from nothing to time + depth, half a turn apart, each faded in and
 *   out (sin^2: the two always sum to one), so the comb moves without
 *   end and never jumps.
 *
 * Either way the effect is the input and the swept copy at half each (the
 * notches); dry / wet blends it with the input as it came. The LFO's
 * right side runs phase degrees ahead of its left. Every amount glides;
 * the rate and the scroll move the sweep's pace at once. The render
 * uses no libm: an allpass' tan from c-µdsp's sines, the sweep's octaves
 * from its exp2 -- the same bits on every build. */

enum {
  PH_MODE,
  PH_NOTCHES,
  PH_FREQ,
  PH_AMOUNT,
  PH_TIME,
  PH_DEPTH,
  PH_RATE,
  PH_PHASE,
  PH_FEEDBACK,
  PH_BARBERPOLE,
  PH_SCROLL,
  PH_MIX,
  PH_STAGE_KIND,
  PH_SHAPE,
  PH_SCROLL_MODE,
  PH_PARAMS
};

#define DAW_PHASER_NOTCHES 12
#define DAW_PHASER_OCTAVES 5.0f /* amount 100 %: this far either way */

extern const DAW_DEVICE_TYPE daw_phaser_type;

#endif
