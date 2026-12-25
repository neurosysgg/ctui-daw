#ifndef DAW_GRANULAR_H
#define DAW_GRANULAR_H

#include "engine/device.h"

/* daw.granular: a granular instrument, Phase Plant's and Serum 2's idea.
 * Its data is one sample read whole (as the convolver's response: grains
 * read anywhere in it, at any moment), and a note is a cloud of up to
 * GRANULAR_GRAINS grains (c-µdsp's grain.h): each a window over a
 * stretch of the sample at a pitch, started around the note's place in
 * the sample -- position, moved on by scan (1: the sample's own speed,
 * 0: frozen), sprayed -- on a timing of its own:
 *
 *   rate  density grains a second, whatever the note
 *   note  the note's frequency: the grains' train is the pitch, what
 *         they read its formants (transpose moves those alone)
 *   beat  a division of the tempo
 *
 * Grains carry sprays of their own: pitch (free, or snapped to
 * semitones or octaves), pan, level, and a direction. A grain's length
 * and level follow its overlap: never more than the cloud has room for,
 * and quieter by its square root, so density moves the texture, not the
 * loudness. Then a voice's filter and amp envelope, as the sampler's; a
 * second envelope and two LFOs through an eight-row matrix (device.h's
 * DAW_MOD_MATRIX) onto position, sprays, density, length, pitch, the
 * filter, the level.
 *
 * Control rate as the sampler's: every GRANULAR_CR frames from the
 * instance's start; grains start at their frames between, every frame of
 * a voice mixed in slot order, and each voice draws from a generator of
 * its own -- so a render is the same bits at any block size. */

#define GRANULAR_VOICES 16
#define GRANULAR_GRAINS 64
#define GRANULAR_CR 32
#define GRANULAR_ROWS 8

enum {
  GRN_POSITION,
  GRN_SCAN,
  GRN_SPRAY,
  GRN_DIRECTION,
  GRN_TIMING,
  GRN_DENSITY,
  GRN_DIV,
  GRN_JITTER,
  GRN_LENGTH,
  GRN_WINDOW,
  GRN_TRANSPOSE,
  GRN_FINE,
  GRN_ROOT,
  GRN_KEYTRACK,
  GRN_BEND_RANGE,
  GRN_PITCH_SPRAY,
  GRN_SNAP,
  GRN_PAN_SPRAY,
  GRN_LEVEL_SPRAY,
  GRN_ATTACK,
  GRN_DECAY,
  GRN_SUSTAIN,
  GRN_RELEASE,
  GRN_VELOCITY,
  GRN_VOLUME,
  GRN_FILTER_MODE,
  GRN_CUTOFF,
  GRN_RES,
  GRN_ENV2_A,
  GRN_ENV2_D,
  GRN_ENV2_S,
  GRN_ENV2_R,
  GRN_LFO1_SHAPE,
  GRN_LFO1_RATE,
  GRN_LFO1_SYNC,
  GRN_LFO1_DIV,
  GRN_LFO1_RETRIG,
  GRN_LFO2_SHAPE,
  GRN_LFO2_RATE,
  GRN_LFO2_SYNC,
  GRN_LFO2_DIV,
  GRN_LFO2_RETRIG,
  GRN_MOD1_SRC,
  GRN_VOICES = GRN_MOD1_SRC + 3 * GRANULAR_ROWS,
  GRN_WHEEL,    /* hidden: CC 1 */
  GRN_PRESSURE, /* hidden: channel pressure */
  GRN_BEND,     /* hidden: pitch bend, -1..1 */
  GRN_PARAMS,
};

enum { GRN_FORWARD, GRN_REVERSE, GRN_RANDOM };
enum { GRN_TIME_RATE, GRN_TIME_NOTE, GRN_TIME_BEAT };
enum { GRN_SNAP_FREE, GRN_SNAP_SEMITONE, GRN_SNAP_OCTAVE };

/* the matrix's sources */
enum {
  GRN_SRC_OFF,
  GRN_SRC_LFO1,
  GRN_SRC_LFO2,
  GRN_SRC_ENV2,
  GRN_SRC_VELOCITY,
  GRN_SRC_KEY, /* the note from C4, -1..1 over five octaves */
  GRN_SRC_WHEEL,
  GRN_SRC_PRESSURE,
  GRN_SRCS,
};

/* what they move, at amount 1: position by the whole sample, pitch +-24
 * semitones, cutoff +-60, amp x (1 +- 1); the rest a knob's travel */
enum {
  GRN_DST_POSITION,
  GRN_DST_PITCH,
  GRN_DST_SPRAY,
  GRN_DST_DENSITY,
  GRN_DST_LENGTH,
  GRN_DST_PITCH_SPRAY,
  GRN_DST_PAN_SPRAY,
  GRN_DST_CUTOFF,
  GRN_DST_RES,
  GRN_DST_AMP,
  GRN_DSTS,
};

extern const DAW_DEVICE_TYPE daw_granular_type;

/* the voices sounding, their notes into notes (GRANULAR_VOICES of room)
 * unless NULL; and the grains they're playing: for the tests and a
 * screen */
uint32_t daw_granular_voices(const void *state, int *notes);
uint32_t daw_granular_grains(const void *state);

#endif
