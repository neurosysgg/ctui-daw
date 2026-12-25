/* daw.synth (synth.c): its pitch (bend, the second oscillator), voices
 * (the count, stealing, mono, legato, glide), FM, the filter and its
 * envelope, a synced LFO through the matrix, the matrix's later rows
 * onto the knobs (levels, a row's amount, an LFO's rate, a time), the
 * same bits at any block size, and MIDI's controllers through the engine
 * -- the realtime side under rt_guard throughout. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/engine.h"
#include "engine/hash.h"
#include "engine/instruments/synth.h"
#include "rt_guard.h"

#define RATE 48000
#define LEN (RATE * 2)

static const DAW_DEVICE_TYPE *T;

/* test_block_sizes' render (FNV-1a of its floats): a change to the
 * synth's or c-µdsp's arithmetic that moves it is a bug or says why */
#define SYNTH_RENDER_HASH 0xd4e610c2b3e8b6d9ull

/* an instance at its defaults, with the overrides (index, value pairs,
 * ending at -1) set the UI side's way, before it plays */
static void *synth(const float *set) {
  DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, NULL, NULL, NULL};
  void *state = calloc(1, T->size(&setup));

  T->init(state, &setup, NULL);
  for (uint32_t i = 0; i < T->n_params; i++) {
    T->set_param(state, i, T->params[i].def);
  }

  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    T->set_param(state, (uint32_t)set[i], set[i + 1]);
  }

  return state;
}

/* a plain sine through an open filter, held at full level: what the
 * pitch tests listen to */
#define SINE                                                                   \
  SYN_OSC1_WAVE, 0, SYN_OSC1_LEVEL, 1, SYN_CUTOFF, 20000, SYN_FILTER_ENV, 0,   \
      SYN_FILTER_KEY, 0, SYN_AMP_S, 1, SYN_VOLUME, 0, SYN_VELOCITY, 0

typedef struct {
  uint32_t frame; /* from the render's start */
  int note;       /* -1: a parameter change */
  float value;    /* the velocity (0: off), or the parameter's value */
  uint32_t param;
} EV;

static DAW_TRANSPORT g_transport; /* playing at 120 BPM when g_play */
static int g_play;

/* frames into out (stereo) in blocks of block, the events at their
 * frames, under rt_guard */
static void play(void *state, float *out, uint32_t frames, const EV *event,
                 int count, uint32_t block) {
  DAW_NOTE_AT notes[64];
  DAW_PARAM_AT params[64];
  int next = 0;

  for (uint32_t at = 0; at < frames;) {
    uint32_t part = frames - at < block ? frames - at : block;
    uint32_t number = 0;
    uint32_t param_count = 0;

    for (; next < count && event[next].frame < at + part; next++) {
      uint32_t off = event[next].frame - at;
      if (event[next].note >= 0) {
        notes[number++] =
            (DAW_NOTE_AT){off,
                          {event[next].value > 0.0f, (uint8_t)event[next].note,
                           event[next].value, 0}};
      }

      else {
        params[param_count++] =
            (DAW_PARAM_AT){off, event[next].param, event[next].value};
      }
    }

    g_transport = (DAW_TRANSPORT){RATE,  (uint32_t)g_play,
                                  at,    at / 24000.0,
                                  120.0, 4,
                                  0,     0,
                                  0,     0,
                                  4,     0.0,
                                  NULL,  0,
                                  0};
    DAW_PROCESS proc = {out + 2 * (size_t)at,
                        part,
                        notes,
                        number,
                        params,
                        param_count,
                        &g_transport,
                        NULL,
                        0,
                        NULL,
                        0,
                        NULL,
                        NULL,
                        0,
                        NULL};

    daw_rt_guarded = 1;
    T->process(state, &proc);
    daw_rt_guarded = 0;
    at += part;
  }
}

/* the frequency of x's left channel over [from, to): rising zero
 * crossings, interpolated */
static double freq(const float *x, uint32_t from, uint32_t to) {
  double first = -1.0;
  double last = 0.0;
  int count = 0;

  for (uint32_t i = from + 1; i < to; i++) {
    float a = x[2 * (i - 1)];
    float b = x[2 * i];

    if (a < 0.0f && b >= 0.0f) {
      double t = (i - 1) + a / (a - b);
      first = first < 0.0 ? t : first;
      last = t;
      count++;
    }
  }

  return count > 1 ? (count - 1) * (double)RATE / (last - first) : 0.0;
}

static float peak(const float *x, uint32_t from, uint32_t to) {
  float peak = 0.0f;
  for (uint32_t i = from; i < to; i++) {
    peak = fabsf(x[2 * i]) > peak ? fabsf(x[2 * i]) : peak;
  }

  return peak;
}

static double rms(const float *x, uint32_t from, uint32_t to) {
  double s = 0.0;
  for (uint32_t i = from; i < to; i++) {
    s += (double)x[2 * i] * x[2 * i];
  }

  return sqrt(s / (to - from));
}

/* the amplitude of hz in x over [from, to) (Goertzel) */
static double tone(const float *x, uint32_t from, uint32_t to, double hz) {
  const double w = 2.0 * 3.141592653589793 * hz / RATE;
  const double c = 2.0 * cos(w);
  double s1 = 0.0;
  double s2 = 0.0;

  for (uint32_t i = from; i < to; i++) {
    double s0 = x[2 * i] + c * s1 - s2;
    s2 = s1;
    s1 = s0;
  }

  double re = s1 - s2 * cos(w);
  double im = s2 * sin(w);
  return 2.0 * sqrt(re * re + im * im) / (to - from);
}

static double hz(double note) { return 440.0 * pow(2.0, (note - 69.0) / 12.0); }

static int near(double a, double b, double cents) {
  return fabs(1200.0 * log2(a / b)) < cents;
}

static float *g_sound;

static void test_pitch(void) {
  const float set[] = {SINE, -1};
  void *state = synth(set);
  EV event[] = {{0, 69, 1.0f, 0}};
  play(state, g_sound, RATE / 2, event, 1, 256);
  double f = freq(g_sound, 4800, RATE / 2);

  DAW_TEST_ASSERT(near(f, 440.0, 0.1), "A4 sounds at 440 Hz (%.3f)", f);
  DAW_TEST_ASSERT(fabsf(peak(g_sound, 4800, RATE / 2) - 1.0f) < 1e-3f,
                  "at full level once held");
  free(state);

  const float down[] = {SINE, SYN_OSC1_LEVEL, 0,  SYN_OSC2_LEVEL,
                        1,    SYN_OSC2_WAVE,  0,  SYN_OSC2_COARSE,
                        -12,  SYN_OSC2_FINE,  50, -1};
  state = synth(down);
  event[0].note = 60;
  play(state, g_sound, RATE / 2, event, 1, 256);
  f = freq(g_sound, 4800, RATE / 2);
  DAW_TEST_ASSERT(near(f, hz(48.5), 0.1),
                  "osc 2 alone, an octave and a half semitone down (%.3f)", f);
  free(state);
}

static void test_bend(void) {
  const float set[] = {SINE, -1};
  void *state = synth(set);
  EV events[] = {{0, 69, 1.0f, 0},
                 {9000, -1, 1.0f, SYN_BEND},
                 {30000, -1, -0.5f, SYN_BEND}};
  play(state, g_sound, RATE, events, 3, 512);
  double up = freq(g_sound, 12000, 29000);
  double down = freq(g_sound, 33000, RATE);

  DAW_TEST_ASSERT(near(up, hz(71), 0.1), "bend up a whole range: +2 (%.2f)",
                  up);
  DAW_TEST_ASSERT(near(down, hz(68), 0.1), "half down: -1 (%.2f)", down);
  free(state);
  DAW_TEST_ASSERT(T->midi_param(T, DAW_CTL_BEND) == SYN_BEND &&
                      T->midi_param(T, DAW_CTL_PRESSURE) == SYN_PRESSURE &&
                      T->midi_param(T, 1) == SYN_WHEEL &&
                      T->midi_param(T, 7) == -1,
                  "bend, pressure and the mod wheel map to its parameters");
}

static int has(const int *notes, uint32_t count, int note) {
  for (uint32_t i = 0; i < count; i++) {
    if (notes[i] == note) {
      return 1;
    }
  }

  return 0;
}

static void test_voices(void) {
  const float set[] = {SYN_VOICES, 4, -1};
  void *state = synth(set);
  EV events[8];

  for (int i = 0; i < 6; i++) {
    events[i] = (EV){(uint32_t)i * 100, 60 + i, 0.8f, 0};
  }

  events[6] = (EV){700, 64, 0.5f, 0}; /* struck again: its own voice */
  play(state, g_sound, 1024, events, 7, 256);
  int notes[SYNTH_VOICES];
  uint32_t count = daw_synth_voices(state, notes);
  DAW_TEST_ASSERT(count == 4 && has(notes, count, 62) &&
                      has(notes, count, 63) && has(notes, count, 64) &&
                      has(notes, count, 65),
                  "four voices: the two oldest stolen, a restrike kept");
  EV off[4];

  for (int i = 0; i < 4; i++) {
    off[i] = (EV){(uint32_t)i, 62 + i, 0.0f, 0};
  }

  play(state, g_sound, RATE / 2, off, 4, 256); /* the release is 200 ms */
  DAW_TEST_ASSERT(daw_synth_voices(state, NULL) == 0 &&
                      peak(g_sound, RATE / 2 - 256, RATE / 2) == 0.0f,
                  "released: no voices, silence to the bit");
  free(state);

  /* a released voice goes before a held one */
  const float two[] = {SYN_VOICES, 2, SYN_AMP_R, 2000, -1};
  state = synth(two);
  EV ev2[] = {{0, 60, 1.0f, 0},
              {10, 61, 1.0f, 0},
              {300, 60, 0.0f, 0},
              {600, 62, 1.0f, 0}};

  play(state, g_sound, 1024, ev2, 4, 1024);
  count = daw_synth_voices(state, notes);
  DAW_TEST_ASSERT(count == 2 && has(notes, count, 61) && has(notes, count, 62),
                  "the released note's voice is taken, not the held one's");
  free(state);
}

static void test_mono_legato(void) {
  const float mono[] = {SINE, SYN_MODE, SYN_MODE_MONO, -1};
  void *state = synth(mono);
  EV events[] = {{0, 60, 1.0f, 0},
                 {12000, 64, 1.0f, 0},
                 {24000, 64, 0.0f, 0},
                 {36000, 60, 0.0f, 0}};
  play(state, g_sound, RATE, events, 4, 256);
  double a = freq(g_sound, 2000, 12000);
  double b = freq(g_sound, 14000, 24000);
  double c = freq(g_sound, 26000, 36000);

  DAW_TEST_ASSERT(near(a, hz(60), 0.2) && near(b, hz(64), 0.2) &&
                      near(c, hz(60), 0.2),
                  "mono: the latest key, then back to the one still down");
  DAW_TEST_ASSERT(daw_synth_voices(state, NULL) == 0 &&
                      peak(g_sound, RATE - 100, RATE) == 0.0f,
                  "one voice, done once both keys are up");
  free(state);

  /* the envelope again (mono) or not (legato) as an overlapping key goes
   * down: a decay to 0.5 that a retrigger lifts back to 1 */
  for (int mode = SYN_MODE_MONO; mode <= SYN_MODE_LEGATO; mode++) {
    const float set[] = {SINE,      SYN_MODE, (float)mode, SYN_AMP_A, 5,
                         SYN_AMP_D, 10,       SYN_AMP_S,   0.5f,      -1};
    state = synth(set);
    EV e2[] = {{0, 60, 1.0f, 0}, {9600, 67, 1.0f, 0}};
    play(state, g_sound, 14400, e2, 2, 256);
    float before = peak(g_sound, 7200, 9600);
    float after = peak(g_sound, 9600, 11000);

    if (mode == SYN_MODE_MONO) {
      DAW_TEST_ASSERT(fabsf(before - 0.5f) < 0.01f && after > 0.95f,
                      "mono retriggers: %.3f -> %.3f", before, after);
    }

    else {
      DAW_TEST_ASSERT(fabsf(after - 0.5f) < 0.01f,
                      "legato doesn't: %.3f -> %.3f", before, after);
    }

    free(state);
  }

  /* legato's glide: from the held note to the new one in 200 ms */
  const float glide[] = {SINE, SYN_MODE, SYN_MODE_LEGATO, SYN_GLIDE, 200, -1};
  state = synth(glide);
  EV e3[] = {{0, 60, 1.0f, 0}, {9600, 72, 1.0f, 0}};
  play(state, g_sound, RATE, e3, 2, 256);
  double start = freq(g_sound, 9600, 10560);
  double mid = freq(g_sound, 13800, 15000);
  double end = freq(g_sound, 21000, RATE);

  DAW_TEST_ASSERT(start < hz(62) && mid > hz(64) && mid < hz(69) &&
                      near(end, hz(72), 0.2),
                  "glides 60 -> 72: %.1f, %.1f, then %.1f", start, mid, end);
  free(state);
}

static void test_fm(void) {
  const float plain[] = {SINE, -1};
  const float fm[] = {SINE, SYN_FM_AMOUNT, 0.3f, SYN_FM_RATIO, 1, -1};
  EV event[] = {{0, 57, 1.0f, 0}}; /* 220 Hz */
  void *state = synth(plain);
  play(state, g_sound, RATE / 2, event, 1, 256);
  double h1 = tone(g_sound, 4800, RATE / 2, 220.0);
  double h2 = tone(g_sound, 4800, RATE / 2, 440.0);

  free(state);
  state = synth(fm);
  play(state, g_sound, RATE / 2, event, 1, 256);
  double f1 = tone(g_sound, 4800, RATE / 2, 220.0);
  double f2 = tone(g_sound, 4800, RATE / 2, 440.0);
  double tone_level = tone(g_sound, 4800, RATE / 2, 660.0);

  DAW_TEST_ASSERT(h1 > 0.99 && h2 < 1e-3, "no FM: the sine alone (%.3f, %.5f)",
                  h1, h2);
  /* index 0.3 * 8 = 2.4 rad; at ratio 1 the lower sidebands fold onto
   * the upper ones: f is J0 - J2 = 0.0025 - 0.4310, 2f J1 + J3 = 0.5202 +
   * 0.1981, 3f J2 - J4 = 0.4310 - 0.0643 (Bessel's, |.|) */
  DAW_TEST_ASSERT(fabs(f1 - 0.4285) < 0.01 && fabs(f2 - 0.7183) < 0.01 &&
                      fabs(tone_level - 0.3667) < 0.01,
                  "FM 0.3 at ratio 1: the sidebands Bessel's functions give "
                  "(%.3f %.3f %.3f)",
                  f1, f2, tone_level);
  free(state);
}

static void test_filter(void) {
  /* a 110 Hz saw: a low cutoff takes its upper harmonics (12 dB an
   * octave: its 10th, ~1.9 octaves over 300 Hz, -22 dB or more) */
  const float open[] = {SINE, SYN_OSC1_WAVE, 2, -1};
  const float shut[] = {SINE, SYN_OSC1_WAVE, 2, SYN_CUTOFF, 300, -1};
  EV event[] = {{0, 45, 1.0f, 0}};
  void *state = synth(open);
  play(state, g_sound, RATE / 4, event, 1, 256);
  double a = tone(g_sound, 2400, RATE / 4, 1100.0);

  free(state);
  state = synth(shut);
  play(state, g_sound, RATE / 4, event, 1, 256);
  double b = tone(g_sound, 2400, RATE / 4, 1100.0);

  DAW_TEST_ASSERT(a > 0.04 && b < a / 12,
                  "the 10th harmonic, open %.4f, at 300 Hz %.5f", a, b);
  free(state);

  /* its envelope: five octaves up at the attack, back down in 100 ms */
  const float env[] = {SINE, SYN_OSC1_WAVE,
                       2,    SYN_CUTOFF,
                       200,  SYN_FILTER_ENV,
                       1,    SYN_ENV2_A,
                       0.5f, SYN_ENV2_D,
                       100,  SYN_ENV2_S,
                       0,    -1};
  state = synth(env);
  play(state, g_sound, RATE / 2, event, 1, 256);
  double early = tone(g_sound, 240, 1200, 1100.0);
  double late = tone(g_sound, 12000, 16800, 1100.0);

  DAW_TEST_ASSERT(early > 5 * late,
                  "bright at the start, dark after (%.4f %.5f)", early, late);
  free(state);
}

/* LFO 1 as a square, synced to a quarter note at 120 BPM, gating the amp
 * through the matrix: silent the first half of each beat, loud the
 * second */
static void test_lfo_sync(void) {
  const float set[] = {SINE,
                       SYN_LFO1_SHAPE,
                       4,
                       SYN_LFO1_SYNC,
                       1,
                       SYN_LFO1_DIV,
                       3,
                       SYN_MOD1_SRC,
                       SYN_SRC_LFO1,
                       SYN_MOD1_DST,
                       SYN_DST_AMP,
                       SYN_MOD1_AMT,
                       -1,
                       -1};
  void *state = synth(set);
  EV event[] = {{0, 69, 1.0f, 0}};

  g_play = 1;
  play(state, g_sound, RATE, event, 1, 256);
  g_play = 0;
  double rms_at = rms(g_sound, 1000, 11000);
  double q2 = rms(g_sound, 13000, 23000);
  double q3 = rms(g_sound, 25000, 35000);
  double q4 = rms(g_sound, 37000, 47000);

  DAW_TEST_ASSERT(rms_at < 1e-3 && q3 < 1e-3 && q2 > 1.0 && q4 > 1.0,
                  "on the beat's grid: %.4f %.3f %.4f %.3f", rms_at, q2, q3,
                  q4);
  free(state);
}

/* row r's three parameters set */
#define ROW(row, src, dst, amount)                                             \
  (float)daw_synth_mod_src(row), src, (float)daw_synth_mod_src(row) + 1, dst,  \
      (float)daw_synth_mod_src(row) + 2, amount

/* rows 5-16 onto the knobs: velocity onto a level, the wheel onto
 * another row's amount and onto an LFO's rate, velocity onto the attack;
 * a row taken out gives the knob back */
static void test_matrix_rows(void) {
  /* velocity: osc 1 at 0.5, up to 1 at full velocity */
  const float level[] = {SINE, SYN_OSC1_LEVEL,
                         0.5f, SYN_MOD1_SRC,
                         0,    ROW(8, SYN_SRC_VELOCITY, SYN_DST_LEVEL1, 0.5f),
                         -1};
  float pk[2];

  for (int k = 0; k < 2; k++) {
    void *state = synth(level);
    EV event[] = {{0, 69, k ? 1.0f : 0.01f, 0}};

    play(state, g_sound, 9600, event, 1, 256);
    pk[k] = peak(g_sound, 4800, 9600);
    free(state);
  }

  DAW_TEST_ASSERT(fabsf(pk[0] - 0.5f) < 0.02f && fabsf(pk[1] - 1.0f) < 0.02f,
                  "velocity onto level 1: %.3f soft, %.3f hard", pk[0], pk[1]);

  /* the wheel's row at 0 onto pitch, another moving its amount to 0.5:
   * an octave up */
  const float amt[] = {SINE,
                       SYN_MOD1_SRC,
                       0,
                       SYN_WHEEL,
                       1,
                       ROW(1, SYN_SRC_WHEEL, SYN_DST_PITCH, 0.0f),
                       ROW(9, SYN_SRC_WHEEL, SYN_DST_AMT1 + 1, 0.25f),
                       -1};
  void *state = synth(amt);
  EV note[] = {{0, 69, 1.0f, 0}};
  play(state, g_sound, 9600, note, 1, 256);
  const double up = freq(g_sound, 2400, 9600);

  free(state);
  DAW_TEST_ASSERT(near(up, 880.0, 1.0), "a row onto row 2's amount: %.1f Hz",
                  up);

  /* LFO 1 (a 4 Hz square, +-12 st) twice as fast by the wheel: its
   * second half-cycle by 1/16 s */
  const float rate[] = {SINE,
                        SYN_LFO1_SHAPE,
                        4,
                        SYN_MOD1_AMT,
                        0.5f,
                        SYN_WHEEL,
                        1,
                        ROW(10, SYN_SRC_WHEEL, SYN_DST_LFO1_RATE,
                            (float)(1.0 / 9.643856189774724)),
                        -1};
  double low[2];

  for (int k = 0; k < 2; k++) {
    float set[64];
    memcpy(set, rate, sizeof rate);

    if (!k) {
      set[sizeof rate / sizeof *rate - 2] = 0.0f; /* the row's amount */
    }

    state = synth(set);
    play(state, g_sound, 9600, note, 1, 256);
    low[k] = freq(g_sound, 3600, 5600);
    free(state);
  }

  DAW_TEST_ASSERT(near(low[0], 880.0, 2.0) && near(low[1], 220.0, 2.0),
                  "the LFO's rate doubled: %.1f Hz, then %.1f Hz", low[0],
                  low[1]);

  /* a second's attack, velocity taking it down 7 octaves (~8 ms); the
   * row taken out: the second's again */
  const float att[] = {SINE,
                       SYN_MOD1_SRC,
                       0,
                       SYN_AMP_A,
                       1000,
                       ROW(15, SYN_SRC_VELOCITY, SYN_DST_AMP_A,
                           (float)(-7.0 / 14.287712379549449)),
                       -1};
  state = synth(att);
  play(state, g_sound, 4800, note, 1, 256);
  const float fast = peak(g_sound, 2400, 4800);
  T->set_param(state, daw_synth_mod_src(15), SYN_SRC_OFF);
  EV again[] = {{0, 69, 0.0f, 0}, {4800, 69, 1.0f, 0}};
  play(state, g_sound, 4800 * 3, again, 2, 256);
  const float slow = peak(g_sound, 4800 * 2 + 2400, 4800 * 3);

  free(state);
  DAW_TEST_ASSERT(fast > 0.95f && slow < 0.25f,
                  "velocity onto the attack: %.3f by 50 ms, %.3f without", fast,
                  slow);
  DAW_TEST_ASSERT(daw_synth_dst_of(SYN_CUTOFF) == SYN_DST_CUTOFF &&
                      daw_synth_dst_of(SYN_OSC2_COARSE) == SYN_DST_PITCH2 &&
                      daw_synth_dst_of(daw_synth_mod_src(3) + 2) ==
                          SYN_DST_AMT1 + 3 &&
                      daw_synth_dst_of(SYN_OSC1_WAVE) < 0 &&
                      daw_synth_dst_param(SYN_DST_PITCH) < 0,
                  "the knobs a destination stands for");
}

/* a drawn LFO ("custom"): a square drawn by four points plays as the
 * list's square does; a curve bends a segment as the editor draws it */
static void test_lfo_points(void) {
  const float sq[] = {SINE, SYN_LFO1_SHAPE, 4, SYN_MOD1_AMT, 0.5f, -1};
  float drawn[64];
  memcpy(drawn, sq, sizeof sq);
  int at = (int)(sizeof sq / sizeof *sq) - 1;
  static const float PTS[4][2] = {{0, 1}, {0.5f, 1}, {0.5f, -1}, {1, -1}};

  drawn[at++] = SYN_LFO1_SHAPE;
  drawn[at++] = SYN_LFO_CUSTOM;
  drawn[at++] = SYN_LFO1_POINTS;
  drawn[at++] = 4;

  for (int i = 0; i < 4; i++) {
    drawn[at++] = (float)(SYN_LFO1_POINTS + 1 + 3 * i);
    drawn[at++] = PTS[i][0];
    drawn[at++] = (float)(SYN_LFO1_POINTS + 2 + 3 * i);
    drawn[at++] = PTS[i][1];
  }

  drawn[at] = -1;
  static float ref[2 * 48000];
  EV note[] = {{0, 69, 1.0f, 0}};
  void *state = synth(sq);

  play(state, ref, 48000, note, 1, 256);
  free(state);
  state = synth(drawn);
  play(state, g_sound, 48000, note, 1, 256);
  free(state);
  DAW_TEST_ASSERT(memcmp(ref, g_sound, sizeof ref) == 0 &&
                      rms(g_sound, 0, 48000) > 0.1,
                  "a square drawn by points: the list's square, bit for bit");
  float params[SYN_PARAMS] = {0};

  params[SYN_LFO1_POINTS] = 2;
  params[SYN_LFO1_POINTS + 1] = 0.0f;
  params[SYN_LFO1_POINTS + 2] = -1.0f;
  params[SYN_LFO1_POINTS + 3] = 1.0f; /* bent late */
  params[SYN_LFO1_POINTS + 4] = 0.5f;
  params[SYN_LFO1_POINTS + 5] = 1.0f;
  const float mid = daw_synth_points_at(params, SYN_LFO1_POINTS, 0.25);
  const float back = daw_synth_points_at(params, SYN_LFO1_POINTS, 0.75);

  DAW_TEST_ASSERT(fabsf(mid - (-1.0f + 2.0f * 0.0625f)) < 1e-4f &&
                      fabsf(back) < 1e-6f &&
                      daw_synth_points_at(params, SYN_LFO2_POINTS, 0.3) == 0.0f,
                  "a curve of 1: u^4 (%.4f); the last into the first a cycle "
                  "on (%.4f); none: 0",
                  mid, back);
}

/* everything moving -- poly notes at odd frames, FM, glide, an LFO, a
 * filter envelope, knobs turned -- the same bits in any blocks */
static void test_block_sizes(void) {
  const float set[] = {
      SYN_FM_AMOUNT, 0.2f,         SYN_GLIDE, 50,      SYN_OSC2_LEVEL,
      0.5f,          SYN_MOD1_AMT, 0.1f,      SYN_RES, 0.7f,
      SYN_AMP_R,     40,           -1};
  EV events[] = {{0, 60, 0.9f, 0},
                 {333, 64, 0.7f, 0},
                 {1001, -1, 400.0f, SYN_CUTOFF},
                 {2500, 67, 0.5f, 0},
                 {4100, 60, 0.0f, 0},
                 {5000, -1, 0.5f, SYN_BEND},
                 {7777, -1, 0.0f, SYN_FM_AMOUNT},
                 {9000, 64, 0.0f, 0},
                 {9001, 67, 0.0f, 0},
                 {12345, 48, 1.0f, 0}};
  static const uint32_t BLOCKS[] = {1024, 256, 37, 1};
  static float ref[2 * 16384];
  int same = 1;

  for (size_t b = 0; b < 4; b++) {
    void *state = synth(set);
    play(state, b ? g_sound : ref, 16384, events, 10, BLOCKS[b]);

    if (b) {
      same &= memcmp(g_sound, ref, sizeof ref) == 0;
    }

    free(state);
  }

  DAW_TEST_ASSERT(same && rms(ref, 0, 16384) > 0.01,
                  "1024, 256, 37 and 1-frame blocks: the same bits");
  /* and on every build (gcc, clang, SSE2, AVX2): the render pinned */
  const uint64_t hash = daw_fnv(DAW_FNV_BASIS, ref, sizeof ref);

  DAW_TEST_ASSERT(hash == SYNTH_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)hash);
}

/* through the engine: live MIDI's bend and mod wheel reach the synth on
 * the MIDI track as its parameters */
static void test_engine_controllers(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *synth_track = daw_track_add(project, "synth", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *synth = daw_chain_add(&synth_track->chain, "daw.synth");
  const float set[] = {SINE, SYN_MOD2_AMT, 0.5f, -1}; /* wheel -> +12 st */

  for (int i = 0; set[i] >= 0.0f; i += 2) {
    synth->params[(int)set[i]] = set[i + 1];
  }

  synth->params[SYN_MOD2_DST] = SYN_DST_PITCH;
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  daw_engine_install(engine, project, err, sizeof err);
  daw_engine_midi_track(engine, synth_track->id);
  int before = atomic_load(&daw_rt_violations);
  DAW_MIDI_EVENT events[] = {{10, DAW_MIDI_NOTE_ON, 0, 69, 1.0f, 0, 0, NULL},
                             {0, DAW_MIDI_BEND, 0, 0, 1.0f, 0, 0, NULL},
                             {0, DAW_MIDI_CC, 0, 1, 1.0f, 0, 0, NULL}};
  uint32_t at = 0;

  for (int c = 0; c < 3; c++) {
    daw_rt_guarded = 1;
    daw_engine_midi(engine, &events[c], 1);
    daw_engine_process(engine, g_sound + 2 * at, 12000);
    daw_rt_guarded = 0;
    at += 12000;
  }

  double plain = freq(g_sound, 2400, 12000);
  double bent = freq(g_sound, 14400, 24000);
  double wheel = freq(g_sound, 26400, 36000);

  DAW_TEST_ASSERT(near(plain, 440.0, 0.2) && near(bent, hz(71), 0.2) &&
                      near(wheel, hz(83), 0.2),
                  "a note, bent +2, the wheel +12 more: %.1f %.1f %.1f", plain,
                  bent, wheel);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "no allocation or lock on the realtime side");
  daw_engine_free(engine);
  daw_project_free(project);
}

int main(void) {
  T = daw_device_type("daw.synth");
  g_sound = calloc(2 * (size_t)LEN, sizeof(float));
  DAW_TEST_ASSERT(T && T->n_groups == 12 && T->n_params == SYN_PARAMS,
                  "daw.synth is a built-in, its parameters in twelve groups");

  if (!T) {
    free(g_sound);
    return daw_test_summary();
  }

  int ids = 1;
  for (uint32_t i = 0; i < T->n_params; i++) {
    ids &= T->params[i].id == i + 1 && T->params[i].group < T->n_groups &&
           (int)daw_param_index(T, T->params[i].name) == (int)i;
  }

  DAW_TEST_ASSERT(ids, "ids 1.., names unique, every group named");
  test_pitch();
  test_bend();
  test_voices();
  test_mono_legato();
  test_fm();
  test_filter();
  test_lfo_sync();
  test_matrix_rows();
  test_lfo_points();
  test_block_sizes();
  test_engine_controllers();
  int before = atomic_load(&daw_rt_violations);

  DAW_TEST_ASSERT(before == 0, "the device's own process(): nothing either");
  free(g_sound);
  return daw_test_summary();
}
