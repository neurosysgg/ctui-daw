#ifndef DAW_EFFECTS_H
#define DAW_EFFECTS_H

#include "device.h"

/* The time and colour effects (d2f), Ableton's, over c-µdsp's line.c,
 * fdn.c and shape.c:
 *
 * - daw.delay: left and right times in divisions of the beat (synced)
 *   or ms, linked or not, ping-pong, feedback through a band of its own
 *   (low and high cut around a frequency); a time that moves glides
 *   there, the repeats bending in pitch as a tape's would; the wet
 *   ducked under the input (Kilohearts' Delay: a compressor's gain keyed
 *   by it, as much of it as duck says) and panned.
 * - daw.chorus: two voices (chorus), three (ensemble) or one, wet only
 *   (vibrato), each a delay swept by a sine; feedback, width.
 * - daw.saturator: a drive into one of shape.c's curves, an output gain,
 *   dry / wet; DC filtered out after (the tube curve's offset). No
 *   oversampling yet: a hard drive aliases.
 * - daw.reverb: the FDN with its predelay, size, decay, damping,
 *   diffusion, modulation and width; low and high cut on the wet.
 * - daw.disperser (d10b, Kilohearts' Disperser): c-µdsp's chain of
 *   allpasses -- the amount its stages, the frequency, the pinch (their
 *   Q), the spread (octaves fanned around it) -- and dry / wet.
 *
 * Every gain, mix and frequency glides; the delay's times glide on their
 * own (the tape), the reverb's size and decay a period at a time. */

enum {
  DLY_SYNC,
  DLY_DIV_L,
  DLY_DIV_R,
  DLY_MS_L,
  DLY_MS_R,
  DLY_LINK,
  DLY_PINGPONG,
  DLY_FEEDBACK,
  DLY_FILTER,
  DLY_FREQ,
  DLY_WIDTH,
  DLY_MIX,
  DLY_DUCK,
  DLY_PAN,
  DLY_TONE,
  DLY_DUCK_MODE,
  DLY_PARAMS
};

/* daw.delay's divisions of the beat ("div left" / "div right"; the
 * Reverser's too): their names, how many beats one lasts, the one
 * lasting beats beats (-1 none does) */
#define DAW_DELAY_DIVS 12
extern const char *const daw_delay_divs[DAW_DELAY_DIVS];
double daw_delay_beats(int div);
int daw_delay_division(double beats);

enum {
  CHO_MODE,
  CHO_RATE,
  CHO_DEPTH,
  CHO_DELAY,
  CHO_FEEDBACK,
  CHO_WIDTH,
  CHO_MIX,
  CHO_PARAMS
};

enum {
  SAT_DRIVE,
  SAT_CURVE,
  SAT_OUTPUT,
  SAT_MIX,
  SAT_BIAS,
  SAT_SPREAD,
  SAT_DYNAMICS,
  SAT_DC,
  SAT_PARAMS
};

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
  REV_PARAMS
};

extern const DAW_DEVICE_TYPE daw_delay_type;
extern const DAW_DEVICE_TYPE daw_chorus_type;
extern const DAW_DEVICE_TYPE daw_saturator_type;
extern const DAW_DEVICE_TYPE daw_reverb_type;

enum { DIS_AMOUNT, DIS_FREQ, DIS_PINCH, DIS_SPREAD, DIS_MIX, DIS_PARAMS };

extern const DAW_DEVICE_TYPE daw_disperser_type;

#endif
