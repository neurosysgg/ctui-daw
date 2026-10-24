#ifndef DAW_UPDOWN_H
#define DAW_UPDOWN_H

#include "device.h"

/* daw.dynamics (v4c, ctui-wm's notes/vst-replace.md): Kilohearts'
 * Dynamics, one band of c-µdsp's up / down compressor by its slopes --
 * an input gain into a detector (peak or RMS); above the high threshold
 * the high ratio compresses; below the low one the low ratio compresses
 * upward (over 1:1) or expands (under it: 0.25 is 1:4, a gate's way); a
 * soft knee round both; attack, release, an output gain and a dry / wet
 * mix. The ratios' tops are infinity (the level held at the threshold).
 * A boost stops at +30 dB and a level under -80 dB gets none from below;
 * an expansion's cut stops at -120 dB. The gains and the mix glide; the
 * rest moves at once, the detector's attack and release smoothing it. */

enum {
  UD_IN,
  UD_LOW,
  UD_LOW_RATIO,
  UD_HIGH,
  UD_HIGH_RATIO,
  UD_KNEE,
  UD_ATTACK,
  UD_RELEASE,
  UD_DETECTOR,
  UD_OUT,
  UD_MIX,
  UD_PARAMS
};

/* a ratio at its knob's top: infinity */
#define DAW_UPDOWN_RATIO_MAX 100.0f

extern const DAW_DEVICE_TYPE daw_updown_type;

#endif
