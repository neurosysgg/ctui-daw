#ifndef DAW_UTILITY_H
#define DAW_UTILITY_H

#include "engine/device.h"
#include "fx.h"
#include "fx/velvet.h"

/* daw.utility (v1, Ableton's Utility): a stereo signal's plumbing, every
 * part of it automatable --
 *
 * - the input: which channels (left on both, stereo, right on both,
 *   swapped), either side's phase turned over, the DC filtered out (a
 *   low cut at 10 Hz, the saturator's);
 * - the width: the side scaled 0..400 % (0 mono), or in mid / side mode
 *   one knob from mid alone (-100) through both (0) to side alone (100);
 *   mono outright; bass mono -- below a frequency the signal on both
 *   sides alike (c-µdsp's Linkwitz-Riley crossover: the low band's mid
 *   on both, the high band kept; the whole through its allpass, as any
 *   crossover's); stereoize (appended for Ozone Imager 2, notes/vst-replace.md
 *   v6b, its law measured): the mid added to the
 *   side through a delay (its time) or a velvet-noise decorrelator
 *   (c-µdsp's; its taps drawn over the time, Ozone's segments and
 *   density), as much as the width is past 100 % -- none at 100 % or
 *   under, in mid / side mode or mono; the time steps (the taps drawn
 *   anew), the switch crossfades;
 * - the output: a gain (-70 dB is silence, Ableton's -inf; up to +35),
 *   the balance (the mixer's law: the centre unity both sides), mute; a
 *   level (0..100 %, linear: appended for LFOTool's ducks, notes/vst-replace.md
 *   v6), gliding only a modulator's tick
 *   (DAW_MOD_CR) so a rack's LFO moves it as drawn; a pan (-100..100 %:
 *   appended for LFOTool's autopans, its law measured -- unity at the
 *   centre, +3 dB the side panned to), gliding the same way.
 *
 * Everything else glides (fx.h's 20 ms) -- the switches too, as crossfades,
 * so a mute or a phase flip automated doesn't click. The channels, phase
 * and width make one 2x2 matrix in effect, but each stage keeps its own
 * coefficients gliding, so a move between two settings is the stages'
 * moves, not a straight line between the matrices. */

enum {
  UT_CHANNEL,
  UT_PHASE_L,
  UT_PHASE_R,
  UT_DC,
  UT_WIDTH_MODE,
  UT_WIDTH,
  UT_MID_SIDE,
  UT_MONO,
  UT_BASS_MONO,
  UT_BASS_FREQ,
  UT_GAIN,
  UT_BALANCE,
  UT_MUTE,
  UT_LEVEL,
  UT_STEREOIZE,
  UT_STZ_TIME,
  UT_PAN,
  UT_PARAMS
};

/* UT_STEREOIZE's values */
enum { UT_STZ_OFF, UT_STZ_DELAY, UT_STZ_DIFFUSE };

/* UT_CHANNEL's values */
enum { UT_LEFT, UT_STEREO, UT_RIGHT, UT_SWAP };

/* UT_GAIN at its floor: silence */
#define DAW_UTILITY_FLOOR_DB -70.0f

extern const DAW_DEVICE_TYPE daw_utility_type;

/* its levels in and out (fx.h's DAW_FX_LEVELS: watched, taken while so),
 * an instance's */
DAW_FX_LEVELS *daw_utility_levels(const void *state);

/* stereoize's taps for ms (1..20) at rate: the delay's one, the
 * diffuser's drawn (Ozone's law; daw.imager's too) */
void daw_utility_stz_taps(float ms, uint32_t rate, UDSP_VELVET *delay,
                          UDSP_VELVET *diffuse);

#endif
