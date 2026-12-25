#ifndef DAW_VINTAGECOMP_H
#define DAW_VINTAGECOMP_H

#include "engine/device.h"
#include "engine/effects/dynamics.h"

/* daw.vintagecomp: iZotope Ozone 11's Vintage Compressor (notes/vst-replace.md
 * "Ozone 11's Vintage Compressor, measured and
 * built"; one a channel in a mid / side rack, as daw.mbdynamics) over
 * c-µdsp's UDSP_VCOMP: a feedback compressor -- the detector reads the
 * output -- with an analog peak detector, charged at 0.45 x attack while
 * the output is above it and leaking at 10 + 0.53 x release always (a
 * steady level reads short of itself: more attack, less reduction), its
 * key through a first-order high pass, a bell (half its gain, 0.84 x its
 * Q) and a high shelf (twice its gain, Q 0.5). Modes: sharp (a hard
 * knee), balanced (2.5 dB), smooth (the threshold 7.3 dB up, the slope
 * 0.71 of the ratio's, an 8 dB knee: fitted on one setting, never heard
 * in a project). Auto gain: the input's and the output's mean |x| over
 * 500 ms, their ratio the makeup. The knobs' ranges Ozone's (the release
 * 30-150 ms, the bell 800-9000 Hz, the shelf 4-12 kHz). */

enum {
  VC_THRESHOLD,
  VC_RATIO,
  VC_ATTACK,
  VC_RELEASE,
  VC_MODE,
  VC_SC_HP,
  VC_SC_BELL_FREQ,
  VC_SC_BELL_GAIN,
  VC_SC_BELL_Q,
  VC_SC_SHELF_FREQ,
  VC_SC_SHELF_GAIN,
  VC_AUTO_GAIN,
  VC_OUTPUT,
  VC_PARAMS
};

enum { VC_SHARP, VC_BALANCED, VC_SMOOTH };

extern const DAW_DEVICE_TYPE daw_vintagecomp_type;

/* its meter and its static curve (dynamics.h's daw_dynamics_read and
 * daw_dynamics_curve) */
void daw_vintagecomp_read(const void *state, DAW_DYN_READING *out);
float daw_vintagecomp_curve(const float *params, float in_db);

#endif
