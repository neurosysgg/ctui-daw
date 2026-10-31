#ifndef DAW_MULTIFX_H
#define DAW_MULTIFX_H

#include "engine/device.h"

/* daw.serumfx: Xfer's Serum 1 FX as measured through the plugin (ctui-wm's
 * notes/vst-replace.md "SerumFX made ours"): the modules the user's
 * projects use, in Serum's rack order -- the Distortion's Downsample (a
 * plain hold of `hold` frames, aliasing as Serum's does), the EQ's two
 * shelves (RBJ's, at their Q), the filter as Serum's "Flg +" at no
 * resonance (half the input a frame late, half one period later through a
 * Catmull-Rom read) or as a bank of five band-passes side by side (Serum's
 * Formant-I at a setting, its formants measured) -- each module mixed by
 * Serum's law (wet 1/2 - cos(pi m) / 2, dry 1 - wet^2) and its output
 * held to +-4 as Serum's are, then the output.
 * No latency (the comb's frame is Serum's own). */

enum {
  SFX_DIST_ON,
  SFX_HOLD,
  SFX_DIST_MIX,
  SFX_EQ_ON,
  SFX_LO_FREQ,
  SFX_LO_GAIN,
  SFX_LO_Q,
  SFX_HI_FREQ,
  SFX_HI_GAIN,
  SFX_HI_Q,
  SFX_FIL_ON,
  SFX_FIL_TYPE,
  SFX_FIL_MIX,
  SFX_COMB_FREQ,
  SFX_FORMANT, /* five of frequency and Q */
  SFX_FORMANT_GAIN = SFX_FORMANT + 10,
  SFX_OUTPUT,
  SFX_PARAMS
};

#define SFX_FORMANTS 5
/* the filter's types */
enum { SFX_COMB, SFX_BANK, SFX_TYPES };

extern const DAW_DEVICE_TYPE daw_multifx_type;

#endif
