#ifndef DAW_MBDYNAMICS_H
#define DAW_MBDYNAMICS_H

#include "engine/device.h"

/* daw.mbdynamics: multiband dynamics at linear phase, iZotope Ozone 11's
 * Dynamics' (notes/vst-replace.md "Ozone 11", its laws measured;
 * decided: a device of its own, one a channel in a mid / side
 * rack). Up to four bands, split as daw.imager splits (the bilinear
 * Butterworth run forward and backward: c-µdsp's udsp_xover_fir, by
 * partitioned convolution; 8 ms late); in each a compressor on the band
 * itself -- c-µdsp's UDSP_COMP: a quadratic knee its width wide, the peak
 * (the louder channel's) or the RMS (read 3 dB up, as Ozone's), and a
 * second knee (Ozone's "Lim" stage: past its threshold the slope 1 /
 * ratio2, its term there whatever the first does, smoothed on its own) --
 * its gain, its own mix; the bands summed, a mix with the dry (the input
 * as late) and an output gain. Its times are Ozone's knobs: the peak the
 * largest over the last ~5 ms (blocks of 3.3), held over a waveform's
 * troughs (let go over 0.033 x release), the reduction smoothed in dB at
 * 0.56 x attack and 0.81 x release, then a one-pole of 0.068 x attack;
 * the Lim stage's at 0.59 x its attack and 0.44 x its release, then let
 * go through a tail of 0.139 x the band's release (fitted on its steps,
 * sines, music and noise: Ozone's template on music within 0.02 dB of
 * its level, 0.2-0.3 dB rms of its envelope). The bands and splits make
 * the filters (the instance rebuilt); the rest moves as it plays. */

#define MB_LP_BANDS 4

/* a band's knobs, from its first: MBD_BAND(b) + one of these */
enum {
  MBD_THRESHOLD,
  MBD_RATIO,
  MBD_KNEE,
  MBD_ATTACK,
  MBD_RELEASE,
  MBD_LIM_ON,
  MBD_LIM_THRESHOLD,
  MBD_LIM_RATIO,
  MBD_LIM_KNEE,
  MBD_LIM_ATTACK,
  MBD_LIM_RELEASE,
  MBD_GAIN,
  MBD_BAND_MIX,
  MBD_PER_BAND
};

enum {
  MBD_N_BANDS,
  MBD_SPLIT, /* the first of three, Hz */
  MBD_BAND0 = MBD_SPLIT + MB_LP_BANDS - 1,
  MBD_DETECTOR = MBD_BAND0 + MBD_PER_BAND * MB_LP_BANDS,
  MBD_MIX,
  MBD_OUTPUT,
  MBD_PARAMS
};
#define MBD_BAND(band) (MBD_BAND0 + MBD_PER_BAND * (band))

#define MBD_CENTRE_MS 8.0

/* what its panel shows live (src/ui/bands.h), read from any thread, as
 * daw.multiband's: each band's peak over its last block (the band as it
 * comes out of the crossover, 8 ms late) and the gain its compressor put
 * on at the block's end as its band mix takes it, both plain; the bands
 * past its count read nothing (0) and no gain (1); blocks, how many it's
 * published (still: it slept, or isn't played) */
typedef struct {
  float level[MB_LP_BANDS], gain[MB_LP_BANDS];
  uint32_t blocks;
} DAW_MBD_READING;
void daw_mbdynamics_read(const void *state, DAW_MBD_READING *out);

extern const DAW_DEVICE_TYPE daw_mbdynamics_type;

#endif
