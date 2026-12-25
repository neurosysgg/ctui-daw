#ifndef DAW_EFFECTS_H
#define DAW_EFFECTS_H

#include "engine/device.h"
#include "reverb.h"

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
 *   dry / wet; DC filtered out after (the tube curve's offset). Off, a
 *   hard drive aliases; at 4x (c-µdsp's os.h) the curve, the mix and the
 *   follower run at four times the rate; Kilohearts' Distortion's own
 *   (measured) is 4x and its filters after -- a wall from 20 kHz on the
 *   whole output, dry too -- fitted as c-µdsp's sos.h.
 * - daw.reverb (reverb.h): the FDN.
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
  DLY_PAN_LAW,
  DLY_PARAMS
};

/* daw.delay's divisions of the beat ("div left" / "div right"; the
 * Reverser's too): their names, how many beats one lasts, the one
 * lasting beats beats (-1 none does) */
#define DAW_DELAY_DIVS 12
extern const char *const daw_delay_divs[DAW_DELAY_DIVS];
double daw_delay_beats(int division);
int daw_delay_division(double beats);
/* the Delay's repeats (its panel's picture): an impulse on both sides through
 * its own lines at rate and bpm, the wet alone (no duck); `count` points over
 * span_ms, each side's loudest |sample| in each. 0: no room for it */
int daw_delay_response(const float *params, uint32_t rate, double bpm,
                       int count, float span_ms, float *left, float *right);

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
  SAT_OVERSAMPLING,
  SAT_PARAMS
};

extern const DAW_DEVICE_TYPE daw_delay_type;
extern const DAW_DEVICE_TYPE daw_chorus_type;
extern const DAW_DEVICE_TYPE daw_saturator_type;

/* the Saturation's output for a steady input x (a sample's value, -1..1
 * full scale) on channel c (0 left, 1 right: the spread's two biases),
 * from its parameters: drive, curve, bias, dynamics (its follower at |x|),
 * the mix and the output gain -- its DC filter and oversampling aside */
float daw_saturator_curve(const float *params, float x, int c);

/* what it published last (its panel's): its input's peak over a block,
 * the blocks it's made */
typedef struct {
  float level;
  uint32_t blocks;
} DAW_SAT_READING;
void daw_saturator_read(const void *state, DAW_SAT_READING *out);

enum { DIS_AMOUNT, DIS_FREQ, DIS_PINCH, DIS_SPREAD, DIS_MIX, DIS_PARAMS };

extern const DAW_DEVICE_TYPE daw_disperser_type;

#endif
