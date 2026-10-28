#ifndef DAW_SHIFTER_H
#define DAW_SHIFTER_H

#include "engine/device.h"

/* daw.shifter (v4d5, ctui-wm's notes/vst-replace.md): Ableton's
 * Shifter in its frequency mode, Kilohearts' Frequency Shifter -- every
 * partial moved by shift Hz (up, or down below 0), not in pitch: the
 * input as an analytic signal (Olli Niemitalo's pair of allpass chains,
 * 90 degrees apart within 0.7 from 0.0005 to 0.4995 of the rate), turned
 * by a quadrature oscillator, one sideband kept. Ring: both sidebands
 * (the input times a cosine). Wide: the right side shifted the other way.
 * Shift 0 passes the input's level, its phase turned (the chains are
 * allpasses). Dry / wet glides; the shift moves the oscillator at once. */

enum { SH_MODE, SH_SHIFT, SH_WIDE, SH_MIX, SH_PARAMS };

#define DAW_SHIFTER_MAX_HZ 5000.0f

extern const DAW_DEVICE_TYPE daw_shifter_type;

#endif
