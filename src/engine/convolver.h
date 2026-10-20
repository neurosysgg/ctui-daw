#ifndef DAW_CONVOLVER_H
#define DAW_CONVOLVER_H

#include "device.h"

/* daw.convolver (d12; Ableton's Hybrid Reverb's convolution half,
 * Kilohearts' Convolver): a signal convolved with an impulse response --
 * a room's, a hall's, a cabinet's -- its data, a sample (model.h's
 * DAW_SAMPLE: WAV / FLAC, read whole at its own rate).
 *
 * The response as heard is made from the file on the UI side (prepare,
 * the DAW_PARAM_REBUILD knobs): start and end cut it, reverse turns it
 * round, size stretches it (resampled by c-µdsp's varispeed sinc from
 * the file's rate to the project's at once: a bigger room, lower), an
 * attack fades it in and decay shortens its tail (an exponential, 100 %
 * none), and it's normalised to one loudness whatever the file's
 * (noise through it comes out as loud as it went in). Then c-µdsp's
 * uniformly partitioned convolution: one block of CONV_BLOCK frames of
 * latency, reported (the plan's delay compensation lines it up), the
 * dry delayed with it.
 *
 * Its channels: a mono file convolves both sides with the one response,
 * a stereo one each side with its own, a four-channel one is true stereo
 * -- left in to left out, left to right, right to left, right to right,
 * in that order (each input heard on both sides). Other counts: the
 * first two as stereo, past eight none.
 *
 * Live (automatable): the predelay ahead of the convolution (gliding,
 * as a tape's), the wet's width, low and high cut and gain, dry / wet. */

#define CONV_BLOCK 512
/* the longest response kept, after size: longer files are cut */
#define CONV_MAX_SECONDS 30

enum {
  CONV_PREDELAY,
  CONV_SIZE,
  CONV_START,
  CONV_END,
  CONV_ATTACK,
  CONV_DECAY,
  CONV_REVERSE,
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
