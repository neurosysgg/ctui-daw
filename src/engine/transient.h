#ifndef DAW_TRANSIENT_H
#define DAW_TRANSIENT_H

#include "device.h"

/* daw.transient (v4d6, ctui-wm's notes/vst-replace.md): a transient
 * shaper, Kilohearts' Transient Shaper's knobs -- two pairs of peak
 * followers on the louder channel's level (stereo-linked; |x| averaged
 * over 10 ms, so a steady tone reads as steady):
 *
 * - attack: a fast one against a slow one rising, the same fall: how far
 *   the fast is ahead (dB) is an onset, raised (or, under 0, lowered) by
 *   the attack's share of it;
 * - sustain: a slow one against a fast one falling, the same rise: how
 *   far the slow lags behind (dB) is a tail, raised or lowered the same
 *   way by the sustain's share; pump lengthens that slow fall up to ten
 *   times (the tail's swell);
 * - speed scales every follower's time (2: twice as fast).
 *
 * The gain is held to +-24 dB; clip softly limits the output to +-1
 * (c-µdsp's soft curve, slope 1 at 0); an output gain and a dry / wet
 * after. The knobs glide; the followers' times move at once. */

enum {
  TS_ATTACK,
  TS_SUSTAIN,
  TS_SPEED,
  TS_PUMP,
  TS_CLIP,
  TS_OUTPUT,
  TS_MIX,
  TS_PARAMS
};

extern const DAW_DEVICE_TYPE daw_transient_type;

#endif
