#ifndef DAW_FM_H
#define DAW_FM_H

#include "device.h"

/* daw.fm: the FM synth after Ableton's Operator (d8; ctui-wm's
 * notes/daw.md "d8: the calls"). Four operators A-D, each a wave (a sine,
 * Operator's saws and squares of 3 .. 64 harmonics and their digital
 * ones, a triangle, 4- and 8-bit sines, noise, or a user wave of 64
 * drawn partials: c-µdsp's band-limited tables) at a ratio of the note
 * or a fixed frequency, its level scaled by velocity and key, its own
 * feedback, and its own envelope (c-µdsp's UDSP_OPENV: levels, slopes,
 * hold / loop / beat / sync / trigger). The algorithm says which
 * operators modulate which (by phase, as FM synths do) and which are
 * heard. Up to 16 voices with stealing, or one (mono, legato) with
 * glide; spread plays each note twice, detuned, left and right.
 *
 * Control rate as the synth's (synth.h): every FM_CR frames counted from
 * the instance's start a voice's pitches and levels are worked out
 * again, the levels ramping across the period, the envelopes per frame:
 * the same bits at any block size. */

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
  FM_PARAMS = FM_PARTIALS1 + FM_OPS * FM_PARTIALS,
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

/* algorithm a (0 .. 10): which operators modulate each (a bit per
 * operator, A the lowest) into mods[FM_OPS], and which are heard -- an
 * operator is modulated only by ones after it (D the top) */
uint32_t daw_fm_algorithm(int a, uint32_t mods[FM_OPS]);

extern const DAW_DEVICE_TYPE daw_fm_type;

/* the voices sounding, their notes into notes (FM_VOICES of room) unless
 * NULL: for the tests and a screen */
uint32_t daw_fm_voices(const void *st, int *notes);

#endif
