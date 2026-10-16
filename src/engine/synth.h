#ifndef DAW_SYNTH_H
#define DAW_SYNTH_H

#include "device.h"

/* daw.synth: the polyphonic synth (d2d; ctui-wm's notes/daw.md). A
 * voice is two oscillators -- the first a 2-operator FM carrier, a sine
 * modulator at a ratio of its pitch moving its phase -- mixed into a
 * zero-delay-feedback filter and an amp envelope; a second envelope and
 * two LFOs (tempo-synced or free) modulate it through a fixed filter
 * envelope and a four-slot matrix. Up to 16 voices with stealing, or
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
  SYN_PARAMS,
};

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
  SYN_SRCS,
};

/* ... and what it moves, at amount 1: pitch +-24 semitones, FM +-1 of
 * its amount, cutoff +-60 semitones, resonance +-1, amp x (1 +- 1) */
enum {
  SYN_DST_PITCH,
  SYN_DST_PITCH2,
  SYN_DST_FM,
  SYN_DST_CUTOFF,
  SYN_DST_RES,
  SYN_DST_AMP,
  SYN_DSTS,
};

enum { SYN_MODE_POLY, SYN_MODE_MONO, SYN_MODE_LEGATO };

extern const DAW_DEVICE_TYPE daw_synth_type;

/* the voices sounding (held or releasing), their notes into notes
 * (SYNTH_VOICES of room) unless NULL: for the tests and a screen */
uint32_t daw_synth_voices(const void *st, int *notes);

#endif
