#ifndef DAW_REVERB_H
#define DAW_REVERB_H

#include "engine/device.h"

/* daw.reverb (d2f): c-µdsp's FDN with its predelay, size, decay,
 * damping, diffusion, modulation and width; low and high cut on the
 * wet. Appended for Kilohearts' Reverb (ctui-wm's notes/vst-replace.md
 * "The Reverb, measured"): the mix law (linear, or equal power: dry cos,
 * wet sin of a quarter turn's share), the damping's mode (the low-pass,
 * or a high shelf at its frequency, the highs losing shelf dB a second), the
 * wet's level, a width past 100 % (the side over the mid), early reflections
 * (Kilohearts': eight taps, crossfaded in -- the tail then fed by them as
 * much as by the input). */

enum {
  REV_PREDELAY,
  REV_SIZE,
  REV_DECAY,
  REV_DAMPING,
  REV_DIFFUSION,
  REV_MODULATION,
  REV_WIDTH,
  REV_LOW_CUT,
  REV_HIGH_CUT,
  REV_MIX,
  REV_LAW,
  REV_DAMP_MODE,
  REV_SHELF,
  REV_DIFFUSE,
  REV_EARLY,
  REV_PARAMS
};

extern const DAW_DEVICE_TYPE daw_reverb_type;

#endif
