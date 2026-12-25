/* daw.fm (fm.c; d8b): an operator's pitch (its ratio, fine, a fixed
 * frequency, transpose, bend), the algorithms (a modulator's sidebands,
 * carriers side by side, an operator off), feedback, the waves (a
 * band-limited saw high up against the digital one, a user wave's
 * partials), the levels by velocity, the envelopes (attack, trigger,
 * beat's repeats), voices, spread; d8c's filter (cutoff, its envelope),
 * pitch envelope (on the operators it's on), LFO and matrix, the
 * factory presets (each builds and sounds); and the
 * same bits at any block size -- the realtime side under rt_guard
 * throughout. */

#define _DEFAULT_SOURCE

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/hash.h"
#include "engine/instruments/fm.h"
#include "engine/model.h"
#include "import/preset.h"
#include "os/os.h"
#include "rt_guard.h"

#define RATE 48000
#define LEN (RATE * 4)

static const DAW_DEVICE_TYPE *T;

/* test_block_sizes' render (FNV-1a of its floats): a change to fm.c's or
 * c-µdsp's arithmetic that moves it is a bug or says why */
#define FM_RENDER_HASH 0xcfdc77bcbdc01aedull
/* the same with d8c's filter, envelopes, LFO and matrix moving */
#define FM_RENDER_HASH_D8C 0xc02b6a0033801d67ull

#define OP(k, p) (float)daw_fm_param(k, p)

/* an instance at its defaults -- A a sine at 0 dB, the rest off -- the
 * volume at 0 dB, with the overrides (index, value pairs, ending at -1) */
static void *fm(const float *set) {
  DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, NULL, NULL, NULL};
  void *state = calloc(1, T->size(&setup));

  T->init(state, &setup, NULL);
  for (uint32_t i = 0; i < T->n_params; i++) {
    T->set_param(state, i, T->params[i].def);
  }

  T->set_param(state, FM_VOLUME, 0.0f);
  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    T->set_param(state, (uint32_t)set[i], set[i + 1]);
  }

  return state;
}

typedef struct {
  uint32_t frame;
  int note;    /* -1: a parameter change */
  float value; /* the velocity (0: off), or the parameter's value */
  uint32_t param;
} EV;

static DAW_TRANSPORT g_transport;
static int g_play;

/* frames into out (stereo) in blocks of block, the events at their
 * frames, under rt_guard; 120 BPM */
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

static double freq(const float *x, int ch, uint32_t from, uint32_t to) {
  double first = -1.0;
  double last = 0.0;
  int count = 0;

  for (uint32_t i = from + 1; i < to; i++) {
    float a = x[2 * (i - 1) + ch];
    float b = x[2 * i + ch];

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

/* the amplitude of hz in x's left channel over [from, to) (Goertzel) */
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

/* a note held from 0, the rest of half a second, its frequency */
static double held_freq(const float *set, int note) {
  void *state = fm(set);
  EV event[] = {{0, note, 1.0f, 0}};

  play(state, g_sound, RATE / 2, event, 1, 256);
  free(state);
  return freq(g_sound, 0, 4800, RATE / 2);
}

static void test_pitch(void) {
  double f = held_freq(NULL, 69);
  DAW_TEST_ASSERT(near(f, 440.0, 0.1) &&
                      fabsf(peak(g_sound, 4800, RATE / 2) - 1.0f) < 1e-3f,
                  "A alone: A4 at 440 Hz, full level held (%.3f)", f);
  const float two[] = {OP(0, FM_P_COARSE), 2, -1};
  const float half[] = {OP(0, FM_P_COARSE), 0, -1};
  const float fine[] = {OP(0, FM_P_FINE), 500, -1};
  const float fixed[] = {OP(0, FM_P_FIXED), 1, OP(0, FM_P_FREQ), 1000, -1};
  const float transp[] = {FM_TRANSPOSE, -12, -1};
  double f2 = held_freq(two, 69);
  double freq_at = held_freq(half, 69);
  double ff = held_freq(fine, 69);
  double fx = held_freq(fixed, 40);
  double ft = held_freq(transp, 69);
  DAW_TEST_ASSERT(near(f2, 880.0, 0.1) && near(freq_at, 220.0, 0.1) &&
                      near(ff, 660.0, 0.1) && near(fx, 1000.0, 0.1) &&
                      near(ft, 220.0, 0.1),
                  "ratio 2, 0.5, 1 + 500/1000; fixed 1 kHz whatever the "
                  "note; transposed an octave down: %.1f %.1f %.1f %.1f %.1f",
                  f2, freq_at, ff, fx, ft);
  void *state = fm(NULL);
  EV events[] = {{0, 69, 1.0f, 0}, {9000, -1, 1.0f, FM_BEND}};

  play(state, g_sound, RATE / 2, events, 2, 512);
  free(state);
  f = freq(g_sound, 0, 12000, RATE / 2);
  DAW_TEST_ASSERT(near(f, hz(71), 0.1), "bent a whole range up (%.2f)", f);
}

static void test_algorithms(void) {
  uint32_t mods[FM_OPS];
  DAW_TEST_ASSERT(daw_fm_algorithm(0, mods) == 1 && mods[0] == 2 &&
                      mods[1] == 4 && mods[2] == 8 && mods[3] == 0 &&
                      daw_fm_algorithm(10, mods) == 0xf && !mods[0],
                  "the first: D > C > B > A, A heard; the last: all four");
  int ok = 1;

  for (int a = 0; a < FM_ALGORITHMS; a++) {
    const uint32_t out = daw_fm_algorithm(a, mods);
    for (int k = 0; k < FM_OPS; k++) {
      ok &= (mods[k] & ((2u << k) - 1)) == 0; /* only from above */
    }

    ok &= (out & 1) != 0; /* A always heard */
  }

  DAW_TEST_ASSERT(ok, "every algorithm: modulators above what they move");

  /* B at ratio 1 into A: sidebands at multiples of 440 */
  const float fmset[] = {OP(1, FM_P_LEVEL), -12, -1};
  void *state = fm(fmset);
  EV event[] = {{0, 69, 1.0f, 0}};

  play(state, g_sound, RATE / 2, event, 1, 256);
  free(state);
  const double h1 = tone(g_sound, 4800, RATE / 2, 440.0);
  const double h2 = tone(g_sound, 4800, RATE / 2, 880.0);
  const double h3 = tone(g_sound, 4800, RATE / 2, 1320.0);
  DAW_TEST_ASSERT(h2 > 0.1 && h3 > 0.01 && h1 < 0.99,
                  "B into A: harmonics at 880 (%.3f) and 1320 (%.3f) Hz", h2,
                  h3);

  /* all four heard, B at ratio 2: 440 and 880 the same; C off: none of
   * its 1320 */
  const float side[] = {FM_ALGORITHM,
                        10,
                        OP(1, FM_P_LEVEL),
                        0,
                        OP(1, FM_P_COARSE),
                        2,
                        OP(2, FM_P_COARSE),
                        3,
                        -1};
  state = fm(side);
  play(state, g_sound, RATE / 2, event, 1, 256);
  free(state);
  const double a = tone(g_sound, 4800, RATE / 2, 440.0);
  const double b = tone(g_sound, 4800, RATE / 2, 880.0);
  const double c = tone(g_sound, 4800, RATE / 2, 1320.0);

  DAW_TEST_ASSERT(fabs(a - 1.0) < 0.01 && fabs(b - 1.0) < 0.01 && c < 1e-4,
                  "side by side: A and B at full level (%.3f, %.3f), C off "
                  "(%.5f)",
                  a, b, c);
}

static void test_feedback(void) {
  const float fb[] = {OP(0, FM_P_FEEDBACK), 100, -1};
  void *state = fm(fb);
  EV event[] = {{0, 57, 1.0f, 0}};

  play(state, g_sound, RATE / 2, event, 1, 256);
  free(state);
  const double h1 = tone(g_sound, 4800, RATE / 2, 220.0);
  const double h2 = tone(g_sound, 4800, RATE / 2, 440.0);
  const double h3 = tone(g_sound, 4800, RATE / 2, 660.0);

  DAW_TEST_ASSERT(h2 > 0.1 && h3 > 0.03 && h2 < h1 && h3 < h2,
                  "feedback: a sine towards a saw, its harmonics falling "
                  "(%.3f %.3f %.3f)",
                  h1, h2, h3);
}

static void test_waves(void) {
  /* E7 (2637 Hz): its 10th harmonic would fold back to 21630 Hz */
  const double f0 = hz(100);
  const double alias = 48000.0 - 10.0 * f0;
  const float saw[] = {OP(0, FM_P_WAVE), FM_WAVE_SAW3 + 6, -1};
  const float sawd[] = {OP(0, FM_P_WAVE), FM_WAVE_SAW_D, -1};
  void *state = fm(saw);
  EV event[] = {{0, 100, 1.0f, 0}};

  play(state, g_sound, RATE / 2, event, 1, 256);
  free(state);
  const double band = tone(g_sound, 4800, RATE / 2, alias);
  const double fund = tone(g_sound, 4800, RATE / 2, f0);

  state = fm(sawd);
  play(state, g_sound, RATE / 2, event, 1, 256);
  free(state);
  const double digital = tone(g_sound, 4800, RATE / 2, alias);
  DAW_TEST_ASSERT(fund > 0.3 && band < 1e-4 && digital > 0.02,
                  "saw 64 high up: nothing folded back (%.6f), the digital "
                  "saw's alias there (%.4f)",
                  band, digital);

  /* a user wave of the third partial alone: 1320 Hz from A4 */
  const float user[] = {OP(0, FM_P_WAVE),
                        FM_WAVE_USER,
                        (float)daw_fm_partial(0, 1),
                        0,
                        (float)daw_fm_partial(0, 3),
                        1,
                        -1};
  double f = held_freq(user, 69);

  DAW_TEST_ASSERT(near(f, 1320.0, 0.1), "a user wave's partial 3: %.2f Hz", f);
  /* its partials moved while it plays: rebuilt at the period */
  state = fm(user);
  EV mv[] = {{0, 69, 1.0f, 0},
             {12000, -1, 0.0f, daw_fm_partial(0, 3)},
             {12000, -1, 1.0f, daw_fm_partial(0, 2)}};

  play(state, g_sound, RATE / 2, mv, 3, 256);
  free(state);
  f = freq(g_sound, 0, 14400, RATE / 2);
  DAW_TEST_ASSERT(near(f, 880.0, 0.1), "partial 2 instead, live: %.2f", f);
}

static void test_velocity(void) {
  const float vel[] = {OP(0, FM_P_VEL), 100, -1};
  void *state = fm(vel);
  EV event[] = {{0, 69, 0.5f, 0}};

  play(state, g_sound, RATE / 4, event, 1, 256);
  free(state);
  const float top = peak(g_sound, 4800, RATE / 4);

  DAW_TEST_ASSERT(fabsf(top - 0.5f) < 1e-3f,
                  "vel 100 %%: half the velocity, "
                  "half the level (%.4f)",
                  top);
}

static void test_envelopes(void) {
  /* a 100 ms attack: half way at 50 ms */
  const float att[] = {OP(0, FM_P_ATTACK), 100, -1};
  void *state = fm(att);
  EV event[] = {{0, 69, 1.0f, 0}};

  play(state, g_sound, RATE / 4, event, 1, 256);
  free(state);
  const float mid = peak(g_sound, 2350, 2450);
  const float top = peak(g_sound, 5000, 6000);
  DAW_TEST_ASSERT(fabsf(mid - 0.5f) < 0.02f && fabsf(top - 1.0f) < 1e-3f,
                  "attack: %.3f at 50 ms, full at 100", mid);

  /* trigger: through its release while the key stays down */
  const float trig[] = {OP(0, FM_P_LOOP),
                        FM_LOOP_TRIGGER,
                        OP(0, FM_P_DECAY),
                        20,
                        OP(0, FM_P_SUSTAIN),
                        50,
                        OP(0, FM_P_RELEASE),
                        20,
                        -1};
  state = fm(trig);
  play(state, g_sound, RATE / 4, event, 1, 256);
  DAW_TEST_ASSERT(daw_fm_voices(state, NULL) == 0 &&
                      peak(g_sound, RATE / 4 - 256, RATE / 4) == 0.0f,
                  "trigger: done while held, silent");
  free(state);

  /* beat: decays to nothing, again every quarter (24000 frames at 120) */
  const float beat[] = {OP(0, FM_P_LOOP),
                        FM_LOOP_BEAT,
                        OP(0, FM_P_DECAY),
                        50,
                        OP(0, FM_P_SUSTAIN),
                        0,
                        -1};
  state = fm(beat);
  play(state, g_sound, RATE, event, 1, 256);
  free(state);
  const float gap = peak(g_sound, 20000, 23900);
  const float again = peak(g_sound, 24000, 24500);

  DAW_TEST_ASSERT(gap < 1e-3f && again > 0.9f,
                  "beat: silent before the quarter (%.4f), struck again on "
                  "it (%.3f)",
                  gap, again);
}

static void test_voices(void) {
  const float set[] = {FM_VOICES_N, 2, -1};
  void *state = fm(set);
  EV events[] = {{0, 60, 1.0f, 0}, {100, 62, 1.0f, 0}, {200, 64, 1.0f, 0}};
  play(state, g_sound, 1024, events, 3, 256);
  int notes[FM_VOICES];
  const uint32_t count = daw_fm_voices(state, notes);

  DAW_TEST_ASSERT(count == 2 && notes[0] != 60 && notes[1] != 60,
                  "two voices: the oldest stolen");
  free(state);

  const float spread[] = {FM_SPREAD, 100, -1};
  state = fm(spread);
  EV one[] = {{0, 69, 1.0f, 0}};

  play(state, g_sound, RATE / 2, one, 1, 256);
  free(state);
  const double l = freq(g_sound, 0, 4800, RATE / 2);
  const double r = freq(g_sound, 1, 4800, RATE / 2);

  DAW_TEST_ASSERT(near(l, hz(68.75), 0.2) && near(r, hz(69.25), 0.2),
                  "spread: 25 cents down on the left (%.2f), up on the "
                  "right (%.2f)",
                  l, r);
}

#define SAW A_WAVE(FM_WAVE_SAW3 + 6)
#define A_WAVE(w) OP(0, FM_P_WAVE), (w)

static void test_filter(void) {
  /* a saw at 220 Hz, low-passed at 300: its fifth harmonic down */
  const float open[] = {SAW, -1};
  const float shut[] = {SAW, FM_FILTER_ON,  1, FM_CUTOFF, 300, FM_RES,
                        0,   FM_FILTER_KEY, 0, -1};
  EV event[] = {{0, 57, 1.0f, 0}};
  void *state = fm(open);

  play(state, g_sound, RATE / 4, event, 1, 256);
  free(state);
  const double tone_level = tone(g_sound, 2400, RATE / 4, 1100.0);

  state = fm(shut);
  play(state, g_sound, RATE / 4, event, 1, 256);
  free(state);
  const double tone_level_at = tone(g_sound, 2400, RATE / 4, 1100.0);
  DAW_TEST_ASSERT(tone_level > 0.05 && tone_level_at < tone_level / 10.0,
                  "low-passed at 300 Hz: 1100 Hz %.4f -> %.5f", tone_level,
                  tone_level_at);

  /* its envelope: four octaves up at the start, closing over 100 ms */
  const float env[] = {SAW, FM_FILTER_ON,
                       1,   FM_CUTOFF,
                       300, FM_FILTER_KEY,
                       0,   FM_FILTER_ENV,
                       48,  FM_FENV + FM_E_DECAY,
                       100, FM_FENV + FM_E_SUSTAIN,
                       0,   -1};
  state = fm(env);
  play(state, g_sound, RATE / 2, event, 1, 256);
  free(state);
  const double early = tone(g_sound, 0, 1200, 1100.0);
  const double late = tone(g_sound, RATE / 4, RATE / 2, 1100.0);

  DAW_TEST_ASSERT(early > 4.0 * late,
                  "the filter's envelope: bright, then shut (%.4f, %.5f)",
                  early, late);
}

static void test_pitch_env(void) {
  /* held at its sustain of 100 %: an octave up, on A */
  const float up[] = {FM_PENV_AMOUNT, 12, FM_PENV + FM_E_SUSTAIN, 100, -1};
  const float off_a[] = {
      FM_PENV_AMOUNT, 12, FM_PENV + FM_E_SUSTAIN, 100, FM_PENV_A, 0, -1};
  const double f = held_freq(up, 69);
  const double freq = held_freq(off_a, 69);

  DAW_TEST_ASSERT(near(f, 880.0, 0.5) && near(freq, 440.0, 0.1),
                  "the pitch envelope: an octave up on A (%.2f), not with A "
                  "off (%.2f)",
                  f, freq);
}

static void test_lfo_matrix(void) {
  /* a square LFO at 2 Hz onto pitch by half (12 semitones): 880, then 220 */
  const float set[] = {FM_LFO_SHAPE,
                       4,
                       FM_LFO_RATE,
                       2,
                       FM_MOD1_SRC,
                       FM_SRC_LFO,
                       FM_MOD1_SRC + 1,
                       FM_DST_PITCH,
                       FM_MOD1_SRC + 2,
                       0.5f,
                       -1};
  void *state = fm(set);
  EV event[] = {{0, 69, 1.0f, 0}};

  play(state, g_sound, RATE / 2, event, 1, 256);
  free(state);
  const double a = freq(g_sound, 0, 1200, 10800);
  const double b = freq(g_sound, 0, 13200, 22800);
  DAW_TEST_ASSERT((near(a, 880.0, 1) && near(b, 220.0, 1)) ||
                      (near(a, 220.0, 1) && near(b, 880.0, 1)),
                  "a square LFO on pitch: %.1f then %.1f", a, b);

  /* velocity onto A's level by -1/2: full velocity 30 dB down */
  const float vel[] = {FM_MOD1_SRC,
                       FM_SRC_VELOCITY,
                       FM_MOD1_SRC + 1,
                       FM_DST_LEVEL_A,
                       FM_MOD1_SRC + 2,
                       -0.5f,
                       -1};
  state = fm(vel);
  play(state, g_sound, RATE / 4, event, 1, 256);
  free(state);
  const float top = peak(g_sound, 4800, RATE / 4);
  DAW_TEST_ASSERT(fabsf(top - 0.0316f) < 1e-3f,
                  "velocity onto A's level: -30 dB (%.4f)", top);
  const DAW_MOD_MATRIX *matrix = T->matrix;

  DAW_TEST_ASSERT(matrix->dst_of(FM_CUTOFF) == FM_DST_CUTOFF &&
                      matrix->dst_param(FM_DST_LEVEL_A + 2) ==
                          (int)daw_fm_param(2, FM_P_LEVEL) &&
                      matrix->dst_param(FM_DST_PITCH) == -1 &&
                      matrix->n_sources == 3,
                  "the destinations as knobs; three sources drawn");
}

/* presets/daw.fm: each builds onto a track and sounds -- a chord held,
 * released: heard, finite, under +12 dB, silent after its release */
static void test_factory(void) {
  DAW_OS_DIR *folder = daw_os_opendir("../presets/daw.fm");
  DAW_TEST_ASSERT(folder != NULL, "the factory presets' folder");

  if (!folder) {
    return;
  }

  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  int count = 0;
  int ok = 1;
  char bad[256] = "";
  const DAW_OS_DIRENT *entry;

  while ((entry = daw_os_readdir(folder)) != NULL) {
    const size_t len = strlen(entry->d_name);
    if (len < 5 || strcmp(entry->d_name + len - 5, ".json") != 0) {
      continue;
    }

    char path[512];
    char err[256];
    char type[64];
    snprintf(path, sizeof path, "../presets/daw.fm/%s", entry->d_name);
    char *text = daw_preset_read(path, err, sizeof err);
    DAW_DEVICE *fm =
        text && daw_preset_type(text, type, sizeof type) &&
                !strcmp(type, "daw.fm")
            ? daw_preset_build(project, &track->chain, track->chain.n_devices,
                               text, 0, err, sizeof err)
            : NULL;
    free(text);
    int good = fm != NULL;

    if (fm) {
      DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, NULL, NULL, NULL};
      void *state = calloc(1, T->size(&setup));

      T->init(state, &setup, NULL);
      for (uint32_t i = 0; i < T->n_params; i++) {
        T->set_param(state, i, fm->params[i]);
      }

      EV events[] = {{0, 48, 0.8f, 0},        {0, 55, 0.8f, 0},
                     {0, 64, 0.8f, 0},        {RATE / 2, 48, 0.0f, 0},
                     {RATE / 2, 55, 0.0f, 0}, {RATE / 2, 64, 0.0f, 0}};
      play(state, g_sound, LEN, events, 6, 512);
      const float pk = peak(g_sound, 0, RATE / 2);

      good = pk > 0.01f && pk < 4.0f && daw_fm_voices(state, NULL) == 0;
      free(state);
    }

    if (!good && !bad[0]) {
      snprintf(bad, sizeof bad, "%s", entry->d_name);
    }

    ok &= good;
    count++;
  }

  daw_os_closedir(folder);
  daw_project_free(project);
  DAW_TEST_ASSERT(count >= 7 && ok,
                  "%d factory presets, each heard and done "
                  "(%s)",
                  count, bad[0] ? bad : "all");
}

/* everything moving -- notes at odd frames, two modulators, feedback, a
 * table, spread, glide, a looping envelope, knobs turned -- the same
 * bits in any blocks */
static void test_block_sizes(void) {
  const float set[] = {OP(1, FM_P_LEVEL),
                       -6,
                       OP(1, FM_P_COARSE),
                       3,
                       OP(2, FM_P_LEVEL),
                       -18,
                       OP(2, FM_P_WAVE),
                       FM_WAVE_SAW3 + 3,
                       OP(3, FM_P_LEVEL),
                       -24,
                       OP(3, FM_P_FEEDBACK),
                       40,
                       OP(0, FM_P_LOOP),
                       FM_LOOP_LOOP,
                       OP(0, FM_P_DECAY),
                       30,
                       OP(0, FM_P_SUSTAIN),
                       40,
                       OP(0, FM_P_D_SLOPE),
                       0.5f,
                       FM_SPREAD,
                       30,
                       FM_GLIDE,
                       40,
                       -1};
  EV events[] = {{0, 60, 0.9f, 0},
                 {333, 64, 0.7f, 0},
                 {1001, -1, -3.0f, daw_fm_param(1, FM_P_LEVEL)},
                 {2500, 67, 0.5f, 0},
                 {4100, 60, 0.0f, 0},
                 {5000, -1, 0.5f, FM_BEND},
                 {7777, -1, 3.0f, FM_ALGORITHM},
                 {9000, 64, 0.0f, 0},
                 {9001, 67, 0.0f, 0},
                 {12345, 48, 1.0f, 0}};
  static const uint32_t BLOCKS[] = {1024, 256, 37, 1};
  static float ref[2 * 16384];
  int same = 1;

  for (size_t b = 0; b < 4; b++) {
    void *state = fm(set);
    play(state, b ? g_sound : ref, 16384, events, 10, BLOCKS[b]);

    if (b) {
      same &= memcmp(g_sound, ref, sizeof ref) == 0;
    }

    free(state);
  }

  DAW_TEST_ASSERT(same && peak(ref, 0, 16384) > 0.05f,
                  "1024, 256, 37 and 1-frame blocks: the same bits");
  uint64_t hash = daw_fnv(DAW_FNV_BASIS, ref, sizeof ref);
  DAW_TEST_ASSERT(hash == FM_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)hash);

  /* and with d8c's: the filter and its envelope looping, the pitch
   * envelope, an LFO synced, rows onto cutoff, B's level and a row */
  const float more[] = {OP(1, FM_P_LEVEL),
                        -6,
                        FM_FILTER_ON,
                        1,
                        FM_CUTOFF,
                        800,
                        FM_RES,
                        0.6f,
                        FM_FILTER_ENV,
                        24,
                        FM_FENV + FM_E_LOOP,
                        FM_LOOP_LOOP,
                        FM_FENV + FM_E_DECAY,
                        40,
                        FM_PENV_AMOUNT,
                        -7,
                        FM_PENV + FM_E_INITIAL,
                        100,
                        FM_PENV + FM_E_DECAY,
                        80,
                        FM_LFO_SYNC,
                        1,
                        FM_LFO_DIV,
                        5,
                        FM_MOD1_SRC,
                        FM_SRC_LFO,
                        FM_MOD1_SRC + 1,
                        FM_DST_CUTOFF,
                        FM_MOD1_SRC + 2,
                        0.3f,
                        FM_MOD1_SRC + 3,
                        FM_SRC_FENV,
                        FM_MOD1_SRC + 4,
                        FM_DST_LEVEL_A + 1,
                        FM_MOD1_SRC + 5,
                        0.2f,
                        FM_MOD1_SRC + 6,
                        FM_SRC_KEY,
                        FM_MOD1_SRC + 7,
                        FM_DST_AMT1,
                        FM_MOD1_SRC + 8,
                        0.5f,
                        FM_SPREAD,
                        20,
                        -1};
  g_play = 1;

  for (size_t b2 = 0; b2 < 4; b2++) {
    void *state = fm(more);
    play(state, b2 ? g_sound : ref, 16384, events, 10, BLOCKS[b2]);

    if (b2) {
      same &= memcmp(g_sound, ref, sizeof ref) == 0;
    }

    free(state);
  }

  g_play = 0;
  hash = daw_fnv(DAW_FNV_BASIS, ref, sizeof ref);
  DAW_TEST_ASSERT(same && peak(ref, 0, 16384) > 0.05f &&
                      hash == FM_RENDER_HASH_D8C,
                  "d8c's moving too: the same bits in any blocks, the "
                  "hash %016llx",
                  (unsigned long long)hash);
}

int main(void) {
  T = daw_device_type("daw.fm");
  g_sound = calloc(2 * (size_t)LEN, sizeof(float));
  DAW_TEST_ASSERT(T && T->n_params == FM_PARAMS && T->n_groups == 18 &&
                      T->matrix && T->matrix->rows == FM_MOD_ROWS,
                  "daw.fm is a built-in, its parameters in eighteen groups, "
                  "a matrix of eight rows");

  if (!T) {
    return daw_test_summary();
  }

  int ids = 1;
  for (uint32_t i = 0; i < T->n_params; i++) {
    ids &= T->params[i].group < T->n_groups &&
           (int)daw_param_index(T, T->params[i].name) == (int)i &&
           daw_param_by_id(T, T->params[i].id) == (int)i;
  }

  DAW_TEST_ASSERT(ids, "ids and names unique, every group named");
  test_pitch();
  test_algorithms();
  test_feedback();
  test_waves();
  test_velocity();
  test_envelopes();
  test_voices();
  test_filter();
  test_pitch_env();
  test_lfo_matrix();
  test_factory();
  test_block_sizes();
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == 0,
                  "no allocation or lock on the realtime side");
  free(g_sound);

  return daw_test_summary();
}
