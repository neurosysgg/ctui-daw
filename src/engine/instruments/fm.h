#ifndef DAW_FM_H
#define DAW_FM_H

#include "engine/device.h"

/* daw.fm: the FM synth after Ableton's Operator (d8; notes/daw.md
 * "d8: the calls"). Four operators A-D, each a wave (a sine,
 * Operator's saws and squares of 3 .. 64 harmonics and their digital
 * ones, a triangle, 4- and 8-bit sines, noise, or a user wave of 64
 * drawn partials: c-µdsp's band-limited tables) at a ratio of the note
 * or a fixed frequency, its level scaled by velocity and key, its own
 * feedback, and its own envelope (c-µdsp's UDSP_OPENV: levels, slopes,
 * hold / loop / beat / sync / trigger). The algorithm says which
 * operators modulate which (by phase, as FM synths do) and which are
 * heard, through the voice's filter (the synth's ZDF, its own
 * envelope). A pitch envelope moves the operators it's on, an LFO per
 * voice, and an eight-row matrix (the synth's, Serum's) sends the LFO,
 * the two envelopes, velocity, key, the wheel and pressure onto pitch,
 * the levels, feedback, the filter and the rest (d8c). Up to 16 voices
 * with stealing, or one (mono, legato) with glide; spread plays each
 * note twice, detuned, left and right.
 *
 * Control rate as the synth's (synth.h): every FM_CR frames counted from
 * the instance's start a voice's pitches and levels are worked out
 * again, the levels ramping across the period, the envelopes per frame:
 * the same bits at any block size. The filter's cutoff, the pitch
 * envelope and the matrix move at the control rate too. */

#define FM_VOICES 16
#define FM_CR 32
#define FM_OPS 4
#define FM_ALGORITHMS 11
#define FM_PARTIALS 64

/* an operator's parameters, from its first (daw_fm_param) */
enum {
  FM_P_WAVE,
  FM_P_COARSE, /* the ratio: 0.5, 1 .. 48 */
  FM_P_FINE,   /* thousandths of the ratio on top */
  FM_P_FIXED,  /* a fixed frequency instead */
  FM_P_FREQ,
  FM_P_LEVEL, /* dB; the least is off */
  FM_P_FEEDBACK,
  FM_P_VEL, /* the level by velocity */
  FM_P_KEY, /* the level by key */
  FM_P_PHASE,
  FM_P_RETRIG, /* the phase starts again with every note */
  FM_P_ATTACK,
  FM_P_DECAY,
  FM_P_RELEASE,
  FM_P_INITIAL,
  FM_P_PEAK,
  FM_P_SUSTAIN,
  FM_P_A_SLOPE,
  FM_P_D_SLOPE,
  FM_P_R_SLOPE,
  FM_P_LOOP,      /* FM_LOOP_* */
  FM_P_LOOP_TIME, /* loop: back to the initial level */
  FM_P_REPEAT,    /* beat / sync: the attack again every this long */
  FM_P_COUNT,
};

/* the filter's and the pitch envelope's parameters, from their first
 * (FM_FENV, FM_PENV): attack, decay, sustain and release first (what a
 * matrix source draws), Operator's rest after */
enum {
  FM_E_ATTACK,
  FM_E_DECAY,
  FM_E_SUSTAIN,
  FM_E_RELEASE,
  FM_E_INITIAL,
  FM_E_PEAK,
  FM_E_END,
  FM_E_A_SLOPE,
  FM_E_D_SLOPE,
  FM_E_R_SLOPE,
  FM_E_LOOP,
  FM_E_LOOP_TIME,
  FM_E_REPEAT,
  FM_E_COUNT,
};

#define FM_MOD_ROWS 8

/* the parameters, by index */
enum {
  FM_ALGORITHM,
  FM_MODE,
  FM_VOICES_N,
  FM_GLIDE,
  FM_SPREAD,
  FM_TRANSPOSE,
  FM_TIME, /* every envelope's times, x0.1 .. x10 */
  FM_BEND_RANGE,
  FM_VOLUME,
  FM_WHEEL,    /* hidden: CC 1 */
  FM_PRESSURE, /* hidden: channel pressure */
  FM_BEND,     /* hidden: pitch bend, -1..1 */
  FM_OP1,      /* operator A's first; B, C and D follow */
  /* each operator's user wave: FM_PARTIALS amplitudes (their editor's) */
  FM_PARTIALS1 = FM_OP1 + FM_OPS * FM_P_COUNT,
  /* d8c's, appended */
  FM_FILTER_ON = FM_PARTIALS1 + FM_OPS * FM_PARTIALS,
  FM_FILTER_MODE,
  FM_CUTOFF,
  FM_RES,
  FM_FILTER_ENV, /* semitones at the envelope's 1 */
  FM_FILTER_KEY,
  FM_FILTER_VEL,                  /* semitones at full velocity */
  FM_FENV,                        /* the filter's envelope: FM_E_* */
  FM_PENV = FM_FENV + FM_E_COUNT, /* the pitch envelope's (levels -1..1) */
  FM_PENV_AMOUNT = FM_PENV + FM_E_COUNT, /* semitones at its 1 */
  FM_PENV_A, /* .. D: whether it moves that operator */
  FM_LFO_SHAPE = FM_PENV_A + FM_OPS,
  FM_LFO_RATE,
  FM_LFO_SYNC,
  FM_LFO_DIV,
  FM_LFO_RETRIG,
  FM_MOD1_SRC, /* the matrix: source, destination, amount a row */
  FM_PARAMS = FM_MOD1_SRC + 3 * FM_MOD_ROWS,
};

static inline uint32_t daw_fm_param(int op, int p) {
  return (uint32_t)(FM_OP1 + op * FM_P_COUNT + p);
}

/* operator op's harmonic h (1 .. 64) in its user wave */
static inline uint32_t daw_fm_partial(int op, int h) {
  return (uint32_t)(FM_PARTIALS1 + op * FM_PARTIALS + h - 1);
}

/* FM_P_WAVE's list */
enum {
  FM_WAVE_SINE,
  FM_WAVE_SINE4,
  FM_WAVE_SINE8,
  FM_WAVE_SAW_D,
  FM_WAVE_SAW3, /* .. 64: 3, 4, 6, 8, 16, 32, 64 harmonics */
  FM_WAVE_SQUARE_D = FM_WAVE_SAW3 + 7,
  FM_WAVE_SQUARE3,
  FM_WAVE_TRIANGLE = FM_WAVE_SQUARE3 + 7,
  FM_WAVE_NOISE,
  FM_WAVE_USER,
  FM_WAVES,
};

enum {
  FM_LOOP_NONE,
  FM_LOOP_LOOP,
  FM_LOOP_BEAT,
  FM_LOOP_SYNC,
  FM_LOOP_TRIGGER
};
enum { FM_MODE_POLY, FM_MODE_MONO, FM_MODE_LEGATO };

/* the matrix's sources (FM_MODn_SRC's list) ... */
enum {
  FM_SRC_OFF,
  FM_SRC_LFO,
  FM_SRC_FENV,
  FM_SRC_PENV,
  FM_SRC_VELOCITY,
  FM_SRC_KEY, /* the note from C4, -1..1 over five octaves */
  FM_SRC_WHEEL,
  FM_SRC_PRESSURE,
  FM_SRCS,
};

/* ... and what they move, at amount 1: pitch +-24 semitones, the cutoff
 * +-60; the rest a knob each by its whole travel (the LFO's rate
 * geometric); a row's amount by its travel too */
enum {
  FM_DST_PITCH,
  FM_DST_LEVEL_A,                              /* .. D */
  FM_DST_FEEDBACK_A = FM_DST_LEVEL_A + FM_OPS, /* .. D */
  FM_DST_CUTOFF = FM_DST_FEEDBACK_A + FM_OPS,
  FM_DST_RES,
  FM_DST_FILTER_ENV,
  FM_DST_PENV,
  FM_DST_LFO_RATE,
  FM_DST_VOLUME,
  FM_DST_AMT1,
  FM_DSTS = FM_DST_AMT1 + FM_MOD_ROWS,
};

/* algorithm `at` (0 .. 10): which operators modulate each (a bit per
 * operator, A the lowest) into mods[FM_OPS], and which are heard -- an
 * operator is modulated only by ones after it (D the top) */
uint32_t daw_fm_algorithm(int algorithm, uint32_t mods[FM_OPS]);

extern const DAW_DEVICE_TYPE daw_fm_type;

/* the voices sounding, their notes into notes (FM_VOICES of room) unless
 * NULL: for the tests and a screen */
uint32_t daw_fm_voices(const void *state, int *notes);

#endif
