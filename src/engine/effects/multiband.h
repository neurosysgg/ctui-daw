#ifndef DAW_MULTIBAND_H
#define DAW_MULTIBAND_H

#include "engine/device.h"

/* daw.multiband (d10c): Ableton's Multiband Dynamics over c-µdsp's
 * Linkwitz-Riley crossover (xover.h) and its up / down compressor
 * (dyn.h's UDSP_UDCOMP): three bands split at two frequencies, each its
 * input gain, a threshold above which it's pulled down and one below
 * which it's pulled up (each with its ratio), attack, release and an
 * output gain; the amount scales every ratio's effect (0: none), the
 * time every attack and release; peak or RMS; an output gain. OTT is a
 * factory preset of it (presets/daw.multiband/OTT.json). The gains and
 * the split points glide; the rest moves at once, the detectors' own
 * attack and release smoothing it. An upward boost stops at the up max
 * (+30 dB), a band under the floor (-80 dB; at its bottom none) gets
 * none (no endless lift of the noise floor) -- the two appended for
 * Xfer's OTT (notes/vst-replace.md v5), whose lift goes to +35
 * dB with no floor. */

#define MB_BANDS 3

enum {
  MB_AMOUNT,
  MB_TIME,
  MB_LOW_SPLIT,
  MB_HIGH_SPLIT,
  MB_DETECTOR,
  MB_OUTPUT,
  MB_BAND0, /* the low band's first; the middle's and the high's follow */
};

/* a band's parameters, from its first */
enum {
  MB_IN,
  MB_ABOVE,
  MB_ABOVE_RATIO,
  MB_BELOW,
  MB_BELOW_RATIO,
  MB_ATTACK,
  MB_RELEASE,
  MB_OUT,
  MB_BAND_N,
};

/* after the bands' (appended) */
enum {
  MB_UP_MAX = MB_BAND0 + MB_BANDS * MB_BAND_N,
  MB_FLOOR,
  MB_PARAMS,
};

/* the floor's bottom: no floor */
#define MB_FLOOR_NONE (-150.0f)

static inline uint32_t daw_mb_param(int band, int p) {
  return (uint32_t)(MB_BAND0 + band * MB_BAND_N + p);
}

/* what its panel shows live (src/ui/bands.h), read from any thread: each
 * band's peak over its last block after its input gain (the level its
 * detector reads) and the gain its compressor put on at the block's end,
 * both plain; blocks, how many it's published (still: it slept, or isn't
 * played). Relaxed atomics: one written as a whole, never torn */
typedef struct {
  float level[MB_BANDS], gain[MB_BANDS];
  uint32_t blocks;
} DAW_MB_READING;
void daw_multiband_read(const void *state, DAW_MB_READING *out);

extern const DAW_DEVICE_TYPE daw_multiband_type;

#endif
