#ifndef DAW_SAMPLER_DEVICE_H
#define DAW_SAMPLER_DEVICE_H

#include "engine/device.h"

/* daw.sampler: the multi-sample sampler (d2e; ctui-wm's notes/daw.md).
 * Its data is a keymap (model.h's DAW_KEYMAP: SFZ's regions): a note
 * starts a voice for every region answering its key and velocity -- the
 * velocity layers, the round robin's turn, the random layer its draw
 * falls in -- a note off releases them and starts the release-triggered
 * ones; a region's group chokes the voices whose off_by it is.
 *
 * A voice reads its sample through a window: the frames a control period
 * needs, copied (a loop unrolled on the way) and resampled with
 * c-µdsp's cubic at the period's pitch -- key tracking, transpose, tune,
 * the knobs, the bend. Then the filter (Simper's, per channel), the amp
 * envelope, the region's volume, pan and velocity.
 *
 * The sample's own effects (FL's channel sampler's, here live and
 * undoable; the file is never touched): reversed -- taken at a note's
 * start, the region read from its end, offset and loop mirrored --,
 * inverted, its sides swapped or summed, normalized to its loudest frame
 * and faded at either end of what plays, in the sample's own time. What
 * isn't in memory neither reverses nor counts for the peak: a streamed
 * sample does so over its head (daw_folder_single keeps one file's whole
 * up to DAW_SAMPLE_ONE_FILE).
 *
 * Control rate as the synth's: every SAMPLER_CR frames counted from the
 * instance's start, so a render is the same bits at any block size. */

#define SAMPLER_VOICES 64
#define SAMPLER_CR 32

enum {
  SMP_TRANSPOSE,
  SMP_FINE,
  SMP_BEND_RANGE,
  SMP_ATTACK,
  SMP_DECAY,
  SMP_SUSTAIN,
  SMP_RELEASE,
  SMP_VELOCITY,
  SMP_VOLUME,
  SMP_FILTER_MODE,
  SMP_CUTOFF,
  SMP_RES,
  SMP_VOICES,
  SMP_BEND, /* hidden: pitch bend, -1..1 */
  SMP_REVERSE,
  SMP_INVERT,
  SMP_SWAP,
  SMP_MONO,
  SMP_NORMALIZE,
  SMP_FADE_IN,
  SMP_FADE_OUT,
  SMP_PARAMS,
};

/* SMP_FILTER_MODE's list: off, then c-µdsp's low / band / high */
enum { SMP_FILTER_OFF, SMP_FILTER_LOW, SMP_FILTER_BAND, SMP_FILTER_HIGH };

extern const DAW_DEVICE_TYPE daw_sampler_type;

/* the voices sounding (held or releasing), their notes into notes
 * (SAMPLER_VOICES of room) unless NULL: for the tests and a screen */
uint32_t daw_sampler_voices(const void *st, int *notes);

#endif
