#ifndef DAW_IMAGER_H
#define DAW_IMAGER_H

#include "engine/device.h"

/* daw.imager: a multiband stereo imager at linear phase, Ozone 11
 * Imager's (ctui-wm's notes/vst-replace.md "Ozone 11 Imager", its laws
 * measured; the user's call: a device of its own, linear phase as
 * Ozone's). Up to four bands, split by Linkwitz-Riley's magnitudes at
 * zero phase (c-µdsp's udsp_xover_fir: bands of low passes' differences,
 * summing to a delay); in each the side scaled by 1 + width / 100 (-100
 * mono .. +100 twice as wide); stereoize adds as much of the band's mid,
 * delayed (or through the Utility's diffuser), to its side as its width
 * is past 0; recover puts what a narrowed band's width takes off its side
 * into the mid, turned a quarter behind (c-µdsp's FIR Hilbert), at its
 * gain. All of it a set of FIRs on the mid and the side, convolved
 * (c-µdsp's partitioned convolution) in IM_BLOCK frames: late by
 * IM_CENTRE_MS (Ozone's 384 frames at 48 kHz), IM_RECOVER_MS more with
 * recover (1225 in all). The bands, the splits and recover make the
 * filters (the instance rebuilt); the widths, stereoize, its time and
 * recover's gain move as it plays. */

#define IM_BANDS 4

enum {
  IM_N_BANDS,
  IM_SPLIT,                           /* the first of IM_BANDS - 1, Hz */
  IM_WIDTH = IM_SPLIT + IM_BANDS - 1, /* the first of IM_BANDS, % */
  IM_STEREOIZE = IM_WIDTH + IM_BANDS, /* off, delay, diffuse */
  IM_STZ_TIME,                        /* ms */
  IM_RECOVER,                         /* on / off */
  IM_RECOVER_GAIN,                    /* dB */
  IM_PARAMS
};

#define IM_CENTRE_MS 8.0
#define IM_RECOVER_MS 17.5208333 /* 841 frames at 48 kHz */

extern const DAW_DEVICE_TYPE daw_imager_type;

#endif
