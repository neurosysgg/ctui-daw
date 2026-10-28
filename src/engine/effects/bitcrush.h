#ifndef DAW_BITCRUSH_H
#define DAW_BITCRUSH_H

#include "engine/device.h"

/* daw.bitcrush: Kilohearts' Bitcrush, measured through the plugin
 * (ctui-wm's notes/render-tests.md "Kilohearts' Bitcrush"). The wet, at
 * 4x (c-µdsp's os.h): an elliptic low pass at 44.1 kHz's scale (the
 * plugin's input and output filter both: flat to 17 kHz, -13 dB at
 * 20.2, a notch at 22.2, -46 beyond); the ADC (the same filter at the
 * hold's rate, on from 50 %); a hold at the rate, its edges fractional
 * (the value taken where the edge falls, the step band-limited where it
 * falls: no images fold back); each held value rounded to 2^-(bits - 1) steps
 * (halves up, no clip) after dither (uniform, +-dither x half a step), quantize
 * the share of the rounding; the DAC (the filter at the rate, on from 50 %);
 * the 44.1 kHz filter again. The dry untouched -- in the plugin it isn't
 * delayed; here it's late by the wet's own delay behind the plugin's,
 * DAW_BC_DRY frames (one less with the ADC off) -- and the mix linear.
 * Late the plugin's 3 and those. */

enum {
  BC_RATE,
  BC_BITS,
  BC_ADC,
  BC_DAC,
  BC_DITHER,
  BC_QUANTIZE,
  BC_MIX,
  BC_PARAMS
};

#define DAW_BC_DRY 8

extern const DAW_DEVICE_TYPE daw_bitcrush_type;

#endif
