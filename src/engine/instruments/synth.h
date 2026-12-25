#ifndef DAW_SYNTH_H
#define DAW_SYNTH_H

#include "engine/device.h"

/* daw.synth: the polyphonic synth (d2d; notes/daw.md). A
 * voice is two oscillators -- the first a 2-operator FM carrier, a sine
 * modulator at a ratio of its pitch moving its phase -- mixed into a
 * zero-delay-feedback filter and an amp envelope; a second envelope and
 * two LFOs (tempo-synced or free) modulate it through a fixed filter
 * envelope and a sixteen-row matrix (Serum's: a source onto nearly any
 * knob). Up to 16 voices with stealing, or
 * one (mono: retriggered, legato: not while notes overlap) with glide.
 * MIDI's mod wheel, pressure and pitch bend arrive as hidden parameters
 * (device.h's midi_param, VST3's IMidiMapping).
 *
 * Control rate: every SYNTH_CR frames -- counted from the instance's
 * start, not a block's, so a render is the same bits at any block size
 * -- a voice's pitch, filter and matrix are worked out again (and as a
 * note starts); gains (the matrix's amp, FM's index, the levels, the
 * volume) ramp across the period, the envelopes run per frame, so
 * nothing steps. Every parameter that would click or thump glides
 * (c-µdsp's smooth.h). */

#define SYNTH_VOICES 16
#define SYNTH_CR 32

/* the parameters, by index */
enum {
  SYN_OSC1_WAVE,
  SYN_OSC1_LEVEL,
  SYN_OSC2_WAVE,
  SYN_OSC2_LEVEL,
  SYN_OSC2_COARSE,
  SYN_OSC2_FINE,
  SYN_FM_AMOUNT,
  SYN_FM_RATIO,
  SYN_CUTOFF,
  SYN_RES,
  SYN_FILTER_MODE,
  SYN_FILTER_ENV,
  SYN_FILTER_KEY,
  SYN_AMP_A,
  SYN_AMP_D,
  SYN_AMP_S,
  SYN_AMP_R,
  SYN_VELOCITY,
  SYN_ENV2_A,
  SYN_ENV2_D,
  SYN_ENV2_S,
  SYN_ENV2_R,
  SYN_LFO1_SHAPE,
  SYN_LFO1_RATE,
  SYN_LFO1_SYNC,
  SYN_LFO1_DIV,
  SYN_LFO1_RETRIG,
  SYN_LFO2_SHAPE,
  SYN_LFO2_RATE,
  SYN_LFO2_SYNC,
  SYN_LFO2_DIV,
  SYN_LFO2_RETRIG,
  SYN_MOD1_SRC,
  SYN_MOD1_DST,
  SYN_MOD1_AMT,
  SYN_MOD2_SRC,
  SYN_MOD2_DST,
  SYN_MOD2_AMT,
  SYN_MOD3_SRC,
  SYN_MOD3_DST,
  SYN_MOD3_AMT,
  SYN_MOD4_SRC,
  SYN_MOD4_DST,
  SYN_MOD4_AMT,
  SYN_MODE,
  SYN_VOICES,
  SYN_GLIDE,
  SYN_BEND_RANGE,
  SYN_VOLUME,
  SYN_WHEEL,    /* hidden: CC 1 */
  SYN_PRESSURE, /* hidden: channel pressure */
  SYN_BEND,     /* hidden: pitch bend, -1..1 */
  /* the matrix's rows 5-16, src / dst / amount each (appended: their ids
   * follow the others') */
  SYN_MOD5_SRC,
  /* each LFO's drawn shape (its "custom"): a count, then SYN_LFO_POINTS
   * points of x, y, curve, sorted by x (device.h's DAW_MOD_MATRIX) */
  SYN_LFO1_POINTS = SYN_MOD5_SRC + 3 * 12,
  SYN_LFO2_POINTS = SYN_LFO1_POINTS + 1 + 3 * 32,
  SYN_PARAMS = SYN_LFO2_POINTS + 1 + 3 * 32,
};

#define SYN_LFO_POINTS 32
#define SYN_LFO_CUSTOM 6 /* the LFOs' shape list: drawn by points */

/* a drawn LFO's value at t (0..1 of a cycle): the points' parameters
 * from points (its count's index) in params; 0 with none. A segment's
 * curve bends it as an automation lane's (a power up to 4), without libm */
float daw_synth_points_at(const float *params, uint32_t points, double t);

#define SYN_MOD_ROWS 16

/* matrix row `row`'s source (`row` 0..15); its destination and amount follow */
static inline uint32_t daw_synth_mod_src(int row) {
  return row < 4 ? (uint32_t)(SYN_MOD1_SRC + 3 * row)
                 : (uint32_t)(SYN_MOD5_SRC + 3 * (row - 4));
}

/* the matrix: what modulates (SYN_MODn_SRC's list) ... */
enum {
  SYN_SRC_OFF,
  SYN_SRC_LFO1,
  SYN_SRC_LFO2,
  SYN_SRC_ENV2,
  SYN_SRC_VELOCITY,
  SYN_SRC_KEY, /* the note from C4, -1..1 over five octaves */
  SYN_SRC_WHEEL,
  SYN_SRC_PRESSURE,
  SYN_SRC_NOTE_PRESSURE, /* the voice's note's own (m7, MPE) */
  SYN_SRC_TIMBRE,        /* the same, its timbre (MPE's CC 74) */
  SYN_SRCS,
};

/* ... and what it moves, at amount 1: pitch +-24 semitones, FM +-1 of
 * its amount, cutoff +-60 semitones, resonance +-1, amp x (1 +- 1); the
 * rest a knob each, by its whole travel (a time's or a rate's
 * geometric, as the knob turns); a row's amount (AMT1 + r) by its
 * travel too. Per voice, but the LFOs' rates: theirs are the synth's,
 * moved by the newest voice's envelope, velocity and key. */
enum {
  SYN_DST_PITCH,
  SYN_DST_PITCH2,
  SYN_DST_FM,
  SYN_DST_CUTOFF,
  SYN_DST_RES,
  SYN_DST_AMP,
  SYN_DST_LEVEL1,
  SYN_DST_LEVEL2,
  SYN_DST_FINE2,
  SYN_DST_FILTER_ENV,
  SYN_DST_FILTER_KEY,
  SYN_DST_AMP_A,
  SYN_DST_AMP_D,
  SYN_DST_AMP_S,
  SYN_DST_AMP_R,
  SYN_DST_VELOCITY,
  SYN_DST_ENV2_A,
  SYN_DST_ENV2_D,
  SYN_DST_ENV2_S,
  SYN_DST_ENV2_R,
  SYN_DST_LFO1_RATE,
  SYN_DST_LFO2_RATE,
  SYN_DST_GLIDE,
  SYN_DST_VOLUME,
  SYN_DST_AMT1,
  SYN_DSTS = SYN_DST_AMT1 + SYN_MOD_ROWS,
};

/* the destination that moves parameter index (a knob), -1 none */
int daw_synth_dst_of(uint32_t param);
/* the knob destination dst moves (its index), -1 none (pitch, amp) */
int daw_synth_dst_param(int dst);
/* how far along its knob's travel (0..1 of it) dst moves at amount 1 */
double daw_synth_dst_travel(int dst);
/* whether a source swings both ways (-1..1: the LFOs, the key) rather
 * than 0..1 */
int daw_synth_src_bipolar(int src);

enum { SYN_MODE_POLY, SYN_MODE_MONO, SYN_MODE_LEGATO };

extern const DAW_DEVICE_TYPE daw_synth_type;

/* the voices sounding (held or releasing), their notes into notes
 * (SYNTH_VOICES of room) unless NULL: for the tests and a screen */
uint32_t daw_synth_voices(const void *state, int *notes);

#endif
