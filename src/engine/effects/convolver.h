#ifndef DAW_CONVOLVER_H
#define DAW_CONVOLVER_H

#include "engine/device.h"

/* daw.convolver (d12; Ableton's Hybrid Reverb's convolution half,
 * Kilohearts' Convolver): a signal convolved with an impulse response --
 * a room's, a hall's, a cabinet's -- its data, a sample (model.h's
 * DAW_SAMPLE: WAV / FLAC, read whole at its own rate).
 *
 * The response as heard is made from the file on the UI side (prepare,
 * the DAW_PARAM_REBUILD knobs): start and end cut it, reverse turns it
 * round, stretch makes it longer or shorter (resampled by c-µdsp's
 * varispeed sinc from the file's rate to the project's at once: a bigger
 * room, lower -- Kilohearts' Stretch), pitch moves it up or down keeping
 * its length (c-µdsp's phase vocoder first), an attack fades it in,
 * decay shortens its tail (an exponential, 100 % none), fade out takes
 * the last part of it down to nothing (Kilohearts' curve), feedback sends
 * what comes out back in (Kilohearts' Convolver's: a short slice of a
 * response rings as a resonator) -- baked into the response, c-µdsp's
 * irfb: the loop through the response and the predelay it's built with,
 * its gain the knob over the response's loudest frequency, so under 100 %
 * it always rings out (to -90 dB, CONV_MAX_SECONDS at most), FB_BLOCK
 * frames round the loop past the predelay (Kilohearts': 65); a true
 * stereo response is fed back channel by channel --, tone tilts it
 * darker or brighter after that, outside the loop (Kilohearts'
 * Convolver's: 4 dB an octave at +-100 % round 700 Hz, flat under 25 Hz,
 * minimum phase) -- and it's normalised to one loudness whatever the
 * file's (noise through it comes out as loud as it went in) before the
 * fades, the feedback and the tone: the attack (a quarter sine), decay
 * and fade out (Kilohearts' curve) each made up for by the energy it
 * takes, on its own (all measured through the plugin: ctui-wm's
 * notes/render-tests.md).
 *
 * No latency (d12b): the response's first CONV_HEAD frames convolved
 * directly, the rest by c-µdsp's partitioned convolution in three stages
 * -- partitions of CONV_HEAD up to CONV_MID, of CONV_MID up to
 * CONV_BLOCK, of CONV_BLOCK after -- each stage's latency the frames
 * ahead of its partitions. A stage's multiply-adds a frame go with its
 * partitions, not its block: the long tail in big ones costs ~1/8 of
 * small ones (session 255), and its multiply-adds spread over its period,
 * a slice each CONV_HEAD frames, so its boundary is no spike (session 103). The
 * same bits however the host cuts its blocks.
 *
 * Its channels: a mono file convolves both sides with the one response,
 * a stereo one each side with its own, a four-channel one is true stereo
 * -- left in to left out, left to right, right to left, right to right,
 * in that order (each input heard on both sides). Other counts: the
 * first two as stereo, past eight none.
 *
 * Live (automatable): the predelay ahead of the convolution (gliding,
 * as a tape's), the wet's width, low and high cut and gain, dry / wet. */

/* the taps heard directly, the small stage's block; the middle one's;
 * the big one's (every stage's block divides it) */
#define CONV_HEAD 64
#define CONV_MID 512
#define CONV_BLOCK 4096
/* the longest response kept, after stretch: longer files are cut */
#define CONV_MAX_SECONDS 30

enum {
  CONV_PREDELAY,
  CONV_STRETCH,
  CONV_PITCH,
  CONV_START,
  CONV_END,
  CONV_ATTACK,
  CONV_DECAY,
  CONV_FADE_OUT,
  CONV_REVERSE,
  CONV_FEEDBACK,
  CONV_TONE,
  CONV_WIDTH,
  CONV_LOW_CUT,
  CONV_HIGH_CUT,
  CONV_GAIN,
  CONV_MIX,
  CONV_PARAMS
};

extern const DAW_DEVICE_TYPE daw_convolver_type;

/* the response's frames as prepared (at the project's rate), and its
 * channels' layout (1 mono, 2 stereo, 4 true stereo; 0 none): for the
 * tests and the panel */
uint32_t daw_convolver_frames(const void *st, uint32_t *layout);

#endif
