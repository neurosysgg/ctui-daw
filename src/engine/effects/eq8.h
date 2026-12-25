#ifndef DAW_EQ8_H
#define DAW_EQ8_H

#include "engine/device.h"
#include "engine/monitors/monitor.h"

/* daw.eq8: a parametric EQ of eight bands, Ableton's EQ Eight (the
 * user's call, d2f). Each band is on or off, one of sixteen shapes (cuts
 * at 12 and 48 dB an octave, shelves, a bell, a notch, a band pass --
 * FL's Parametric EQ 2's, fl4 --, then c-µdsp's matched ones, cramped
 * nowhere: a bell, the shelves, first-order cuts and shelves -- Ozone
 * 11's EQ's), a frequency, a gain (+-18 dB: FL's
 * range, past Ableton's 15) and a Q; globally a scale on every band's gain
 * (-100 % turns a boost into the same cut) and an output gain. c-µdsp's eq.c
 * does the filtering; frequency, gain, Q, scale and output glide. Stereo only
 * (no L/R or M/S modes yet). */

#define EQ8_BANDS 8

/* band b's parameters: EQ8_BAND(b) + one of these */
enum { EQ8_ON, EQ8_SHAPE, EQ8_FREQ, EQ8_GAIN, EQ8_Q, EQ8_PER_BAND };
#define EQ8_BAND(band) ((band) * EQ8_PER_BAND)
#define EQ8_SCALE (EQ8_BANDS * EQ8_PER_BAND)
#define EQ8_OUTPUT (EQ8_SCALE + 1)
#define EQ8_PARAMS (EQ8_OUTPUT + 1)

extern const DAW_DEVICE_TYPE daw_eq8_type;

/* what it puts out, for the spectrum behind its curve (monitor.h's
 * DAW_MON_TAP: written while watched), from daw_plan_state()'s state */
/* (the UI side's reading of a state it doesn't own but for the tap's
 * watch, an atomic of that protocol's) */
DAW_MON_TAP *daw_eq8_tap(const void *state);

/* the curve its parameters (plain, EQ8_PARAMS of them) draw: the gain
 * at hz, linear, every band on and the output in it */
float daw_eq8_curve(const float *params, float hz, uint32_t rate);

#endif
