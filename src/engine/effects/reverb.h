#ifndef DAW_REVERB_H
#define DAW_REVERB_H

#include "engine/device.h"

/* daw.reverb (d2f): c-µdsp's FDN with its predelay, size, decay,
 * damping, diffusion, modulation and width; low and high cut on the
 * wet. Appended for Kilohearts' Reverb (notes/vst-replace.md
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

/* the Reverb's decay (its panel's picture): an impulse on both sides
 * through its own tail at rate, the wet alone; n points spaced by log
 * time from lo_ms to hi_ms, each the energy over its stretch (dB, its
 * loudest point 0) of the wet whole and of its highs (over 4 kHz), as far
 * as the first DAW_REVERB_SHOWN_MS of it (past that, -INFINITY); its end
 * there in *worked (ms). 0: no room for it */
#define DAW_REVERB_SHOWN_MS 4000.0f
int daw_reverb_response(const float *params, uint32_t rate, int count,
                        float lo_ms, float hi_ms, float *whole_db,
                        float *highs_db, float *worked);

#endif
