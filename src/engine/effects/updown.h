#ifndef DAW_UPDOWN_H
#define DAW_UPDOWN_H

#include "engine/device.h"
#include "engine/effects/dynamics.h"

/* daw.dynamics (v4c, notes/vst-replace.md): Kilohearts'
 * Dynamics, one band of c-µdsp's up / down compressor by its slopes --
 * an input gain into a detector (peak or RMS); above the high threshold
 * the high ratio compresses; below the low one the low ratio compresses
 * upward (over 1:1) or expands (under it: 0.25 is 1:4, a gate's way); a
 * soft knee round both; attack, release, an output gain and a dry / wet
 * mix. The ratios' tops are infinity (the level held at the threshold).
 * A boost stops at +30 dB and a level under -80 dB gets none from below;
 * an expansion's cut stops at -120 dB. The gains and the mix glide; the
 * rest moves at once, the detector's attack and release smoothing it.
 *
 * Appended (notes/vst-replace.md "Kilohearts' Dynamics,
 * measured"): a third detector, power -- c-µdsp's: the mean square of
 * both channels through a one-pole, attack rising, release falling, the
 * gain the curve's at once (Kilohearts' own) --, a lookahead (0-10 ms:
 * the audio that late behind the detector, the device's latency), the
 * high ratio down to 0.5 (1:2, an upward expansion) and the knee to 25
 * dB, Kilohearts' ranges. */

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
  UD_LOOKAHEAD,
  UD_PARAMS
};

/* UD_DETECTOR's values (c-µdsp's: 2 its UDSP_UDCOMP_POWER) */
enum { UD_PEAK, UD_RMS, UD_POWER };

/* a ratio at its knob's top: infinity */
#define DAW_UPDOWN_RATIO_MAX 100.0f

extern const DAW_DEVICE_TYPE daw_updown_type;

/* its meter and its static curve (dynamics.h's daw_dynamics_read and
 * daw_dynamics_curve) */
void daw_updown_read(const void *state, DAW_DYN_READING *out);
float daw_updown_curve(const float *params, float in_db);

#endif
