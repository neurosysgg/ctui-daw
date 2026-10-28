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

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/instruments/fm.h"
#include "engine/model.h"
#include "import/preset.h"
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
  DAW_SETUP su = {RATE, DAW_MAX_BLOCK, NULL, NULL, NULL, NULL};
  void *st = calloc(1, T->size(&su));
  T->init(st, &su, NULL);
  for (uint32_t i = 0; i < T->n_params; i++) {
    T->set_param(st, i, T->params[i].def);
  }
  T->set_param(st, FM_VOLUME, 0.0f);
  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    T->set_param(st, (uint32_t)set[i], set[i + 1]);
  }
  return st;
}

typedef struct {
  uint32_t frame;
  int note;    /* -1: a parameter change */
  float value; /* the velocity (0: off), or the parameter's value */
  uint32_t param;
} EV;

static DAW_TRANSPORT g_tr;
static int g_play;

/* frames into out (stereo) in blocks of block, the events at their
 * frames, under rt_guard; 120 BPM */
static void play(void *st, float *out, uint32_t frames, const EV *ev, int n,
                 uint32_t block) {
  DAW_NOTE_AT notes[64];
  DAW_PARAM_AT params[64];
  int next = 0;
  for (uint32_t at = 0; at < frames;) {
    uint32_t k = frames - at < block ? frames - at : block;
    uint32_t nn = 0, np = 0;
    for (; next < n && ev[next].frame < at + k; next++) {
      uint32_t off = ev[next].frame - at;
      if (ev[next].note >= 0) {
        notes[nn++] = (DAW_NOTE_AT){
            off,
            {ev[next].value > 0.0f, (uint8_t)ev[next].note, ev[next].value}};
      } else {
        params[np++] = (DAW_PARAM_AT){off, ev[next].param, ev[next].value};
      }
    }
    g_tr = (DAW_TRANSPORT){RATE,  (uint32_t)g_play,
                           at,    at / 24000.0,
                           120.0, 4,
                           0,     0,
                           0,     0,
                           4,     0.0,
                           NULL,  0,
                           0};
    DAW_PROCESS p = {out + 2 * (size_t)at,
                     k,
                     notes,
                     nn,
                     params,
                     np,
                     &g_tr,
                     NULL,
                     0,
                     NULL,
                     0,
                     NULL};
    daw_rt_guarded = 1;
    T->process(st, &p);
    daw_rt_guarded = 0;
    at += k;
  }
}

static double freq(const float *x, int ch, uint32_t from, uint32_t to) {
  double first = -1.0, last = 0.0;
  int n = 0;
  for (uint32_t i = from + 1; i < to; i++) {
    float a = x[2 * (i - 1) + ch], b = x[2 * i + ch];
    if (a < 0.0f && b >= 0.0f) {
      double t = (i - 1) + a / (a - b);
      first = first < 0.0 ? t : first;
      last = t;
      n++;
    }
  }
  return n > 1 ? (n - 1) * (double)RATE / (last - first) : 0.0;
}

static float peak(const float *x, uint32_t from, uint32_t to) {
  float p = 0.0f;
  for (uint32_t i = from; i < to; i++) {
    p = fabsf(x[2 * i]) > p ? fabsf(x[2 * i]) : p;
  }
  return p;
}

/* the amplitude of hz in x's left channel over [from, to) (Goertzel) */
static double tone(const float *x, uint32_t from, uint32_t to, double hz) {
  const double w = 2.0 * 3.141592653589793 * hz / RATE, c = 2.0 * cos(w);
  double s1 = 0.0, s2 = 0.0;
  for (uint32_t i = from; i < to; i++) {
    double s0 = x[2 * i] + c * s1 - s2;
    s2 = s1;
    s1 = s0;
  }
  double re = s1 - s2 * cos(w), im = s2 * sin(w);
  return 2.0 * sqrt(re * re + im * im) / (to - from);
}

static double hz(double note) { return 440.0 * pow(2.0, (note - 69.0) / 12.0); }

static int near(double a, double b, double cents) {
  return fabs(1200.0 * log2(a / b)) < cents;
}

static float *g_x;

/* a note held from 0, the rest of half a second, its frequency */
static double held_freq(const float *set, int note) {
  void *st = fm(set);
  EV ev[] = {{0, note, 1.0f, 0}};
  play(st, g_x, RATE / 2, ev, 1, 256);
  free(st);
  return freq(g_x, 0, 4800, RATE / 2);
}

static void test_pitch(void) {
  double f = held_freq(NULL, 69);
  DAW_TEST_ASSERT(near(f, 440.0, 0.1) &&
                      fabsf(peak(g_x, 4800, RATE / 2) - 1.0f) < 1e-3f,
                  "A alone: A4 at 440 Hz, full level held (%.3f)", f);
  const float two[] = {OP(0, FM_P_COARSE), 2, -1};
  const float half[] = {OP(0, FM_P_COARSE), 0, -1};
  const float fine[] = {OP(0, FM_P_FINE), 500, -1};
  const float fixed[] = {OP(0, FM_P_FIXED), 1, OP(0, FM_P_FREQ), 1000, -1};
  const float transp[] = {FM_TRANSPOSE, -12, -1};
  double f2 = held_freq(two, 69), fh = held_freq(half, 69),
         ff = held_freq(fine, 69), fx = held_freq(fixed, 40),
         ft = held_freq(transp, 69);
  DAW_TEST_ASSERT(near(f2, 880.0, 0.1) && near(fh, 220.0, 0.1) &&
                      near(ff, 660.0, 0.1) && near(fx, 1000.0, 0.1) &&
                      near(ft, 220.0, 0.1),
                  "ratio 2, 0.5, 1 + 500/1000; fixed 1 kHz whatever the "
                  "note; transposed an octave down: %.1f %.1f %.1f %.1f %.1f",
                  f2, fh, ff, fx, ft);
  void *st = fm(NULL);
  EV ev[] = {{0, 69, 1.0f, 0}, {9000, -1, 1.0f, FM_BEND}};
  play(st, g_x, RATE / 2, ev, 2, 512);
  free(st);
  f = freq(g_x, 0, 12000, RATE / 2);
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
  void *st = fm(fmset);
  EV ev[] = {{0, 69, 1.0f, 0}};
  play(st, g_x, RATE / 2, ev, 1, 256);
  free(st);
  const double h1 = tone(g_x, 4800, RATE / 2, 440.0),
               h2 = tone(g_x, 4800, RATE / 2, 880.0),
               h3 = tone(g_x, 4800, RATE / 2, 1320.0);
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
  st = fm(side);
  play(st, g_x, RATE / 2, ev, 1, 256);
  free(st);
  const double a = tone(g_x, 4800, RATE / 2, 440.0),
               b = tone(g_x, 4800, RATE / 2, 880.0),
               c = tone(g_x, 4800, RATE / 2, 1320.0);
  DAW_TEST_ASSERT(fabs(a - 1.0) < 0.01 && fabs(b - 1.0) < 0.01 && c < 1e-4,
                  "side by side: A and B at full level (%.3f, %.3f), C off "
                  "(%.5f)",
                  a, b, c);
}

static void test_feedback(void) {
  const float fb[] = {OP(0, FM_P_FEEDBACK), 100, -1};
  void *st = fm(fb);
  EV ev[] = {{0, 57, 1.0f, 0}};
  play(st, g_x, RATE / 2, ev, 1, 256);
  free(st);
  const double h1 = tone(g_x, 4800, RATE / 2, 220.0),
               h2 = tone(g_x, 4800, RATE / 2, 440.0),
               h3 = tone(g_x, 4800, RATE / 2, 660.0);
  DAW_TEST_ASSERT(h2 > 0.1 && h3 > 0.03 && h2 < h1 && h3 < h2,
                  "feedback: a sine towards a saw, its harmonics falling "
                  "(%.3f %.3f %.3f)",
                  h1, h2, h3);
}

static void test_waves(void) {
  /* E7 (2637 Hz): its 10th harmonic would fold back to 21630 Hz */
  const double f0 = hz(100), alias = 48000.0 - 10.0 * f0;
  const float saw[] = {OP(0, FM_P_WAVE), FM_WAVE_SAW3 + 6, -1};
  const float sawd[] = {OP(0, FM_P_WAVE), FM_WAVE_SAW_D, -1};
  void *st = fm(saw);
  EV ev[] = {{0, 100, 1.0f, 0}};
  play(st, g_x, RATE / 2, ev, 1, 256);
  free(st);
  const double band = tone(g_x, 4800, RATE / 2, alias),
               fund = tone(g_x, 4800, RATE / 2, f0);
  st = fm(sawd);
  play(st, g_x, RATE / 2, ev, 1, 256);
  free(st);
  const double digital = tone(g_x, 4800, RATE / 2, alias);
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
  st = fm(user);
  EV mv[] = {{0, 69, 1.0f, 0},
             {12000, -1, 0.0f, daw_fm_partial(0, 3)},
             {12000, -1, 1.0f, daw_fm_partial(0, 2)}};
  play(st, g_x, RATE / 2, mv, 3, 256);
  free(st);
  f = freq(g_x, 0, 14400, RATE / 2);
  DAW_TEST_ASSERT(near(f, 880.0, 0.1), "partial 2 instead, live: %.2f", f);
}

static void test_velocity(void) {
  const float vel[] = {OP(0, FM_P_VEL), 100, -1};
  void *st = fm(vel);
  EV ev[] = {{0, 69, 0.5f, 0}};
  play(st, g_x, RATE / 4, ev, 1, 256);
  free(st);
  const float p = peak(g_x, 4800, RATE / 4);
  DAW_TEST_ASSERT(fabsf(p - 0.5f) < 1e-3f,
                  "vel 100 %%: half the velocity, "
                  "half the level (%.4f)",
                  p);
}

static void test_envelopes(void) {
  /* a 100 ms attack: half way at 50 ms */
  const float att[] = {OP(0, FM_P_ATTACK), 100, -1};
  void *st = fm(att);
  EV ev[] = {{0, 69, 1.0f, 0}};
  play(st, g_x, RATE / 4, ev, 1, 256);
  free(st);
  const float mid = peak(g_x, 2350, 2450), top = peak(g_x, 5000, 6000);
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
  st = fm(trig);
  play(st, g_x, RATE / 4, ev, 1, 256);
  DAW_TEST_ASSERT(daw_fm_voices(st, NULL) == 0 &&
                      peak(g_x, RATE / 4 - 256, RATE / 4) == 0.0f,
                  "trigger: done while held, silent");
  free(st);

  /* beat: decays to nothing, again every quarter (24000 frames at 120) */
  const float beat[] = {OP(0, FM_P_LOOP),
                        FM_LOOP_BEAT,
                        OP(0, FM_P_DECAY),
                        50,
                        OP(0, FM_P_SUSTAIN),
                        0,
                        -1};
  st = fm(beat);
  play(st, g_x, RATE, ev, 1, 256);
  free(st);
  const float gap = peak(g_x, 20000, 23900), again = peak(g_x, 24000, 24500);
  DAW_TEST_ASSERT(gap < 1e-3f && again > 0.9f,
                  "beat: silent before the quarter (%.4f), struck again on "
                  "it (%.3f)",
                  gap, again);
}

static void test_voices(void) {
  const float set[] = {FM_VOICES_N, 2, -1};
  void *st = fm(set);
  EV ev[] = {{0, 60, 1.0f, 0}, {100, 62, 1.0f, 0}, {200, 64, 1.0f, 0}};
  play(st, g_x, 1024, ev, 3, 256);
  int notes[FM_VOICES];
  const uint32_t n = daw_fm_voices(st, notes);
  DAW_TEST_ASSERT(n == 2 && notes[0] != 60 && notes[1] != 60,
                  "two voices: the oldest stolen");
  free(st);

  const float spread[] = {FM_SPREAD, 100, -1};
  st = fm(spread);
  EV one[] = {{0, 69, 1.0f, 0}};
  play(st, g_x, RATE / 2, one, 1, 256);
  free(st);
  const double l = freq(g_x, 0, 4800, RATE / 2),
               r = freq(g_x, 1, 4800, RATE / 2);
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
  EV ev[] = {{0, 57, 1.0f, 0}};
  void *st = fm(open);
  play(st, g_x, RATE / 4, ev, 1, 256);
  free(st);
  const double h5 = tone(g_x, 2400, RATE / 4, 1100.0);
  st = fm(shut);
  play(st, g_x, RATE / 4, ev, 1, 256);
  free(st);
  const double l5 = tone(g_x, 2400, RATE / 4, 1100.0);
  DAW_TEST_ASSERT(h5 > 0.05 && l5 < h5 / 10.0,
                  "low-passed at 300 Hz: 1100 Hz %.4f -> %.5f", h5, l5);

  /* its envelope: four octaves up at the start, closing over 100 ms */
  const float env[] = {SAW, FM_FILTER_ON,
                       1,   FM_CUTOFF,
                       300, FM_FILTER_KEY,
                       0,   FM_FILTER_ENV,
                       48,  FM_FENV + FM_E_DECAY,
                       100, FM_FENV + FM_E_SUSTAIN,
                       0,   -1};
  st = fm(env);
  play(st, g_x, RATE / 2, ev, 1, 256);
  free(st);
  const double early = tone(g_x, 0, 1200, 1100.0),
               late = tone(g_x, RATE / 4, RATE / 2, 1100.0);
  DAW_TEST_ASSERT(early > 4.0 * late,
                  "the filter's envelope: bright, then shut (%.4f, %.5f)",
                  early, late);
}

static void test_pitch_env(void) {
  /* held at its sustain of 100 %: an octave up, on A */
  const float up[] = {FM_PENV_AMOUNT, 12, FM_PENV + FM_E_SUSTAIN, 100, -1};
  const float off_a[] = {
      FM_PENV_AMOUNT, 12, FM_PENV + FM_E_SUSTAIN, 100, FM_PENV_A, 0, -1};
  const double f = held_freq(up, 69), g = held_freq(off_a, 69);
  DAW_TEST_ASSERT(near(f, 880.0, 0.5) && near(g, 440.0, 0.1),
                  "the pitch envelope: an octave up on A (%.2f), not with A "
                  "off (%.2f)",
                  f, g);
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
  void *st = fm(set);
  EV ev[] = {{0, 69, 1.0f, 0}};
  play(st, g_x, RATE / 2, ev, 1, 256);
  free(st);
  const double a = freq(g_x, 0, 1200, 10800), b = freq(g_x, 0, 13200, 22800);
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
  st = fm(vel);
  play(st, g_x, RATE / 4, ev, 1, 256);
  free(st);
  const float p = peak(g_x, 4800, RATE / 4);
  DAW_TEST_ASSERT(fabsf(p - 0.0316f) < 1e-3f,
                  "velocity onto A's level: -30 dB (%.4f)", p);
  const DAW_MOD_MATRIX *m = T->matrix;
  DAW_TEST_ASSERT(m->dst_of(FM_CUTOFF) == FM_DST_CUTOFF &&
                      m->dst_param(FM_DST_LEVEL_A + 2) ==
                          (int)daw_fm_param(2, FM_P_LEVEL) &&
                      m->dst_param(FM_DST_PITCH) == -1 && m->n_sources == 3,
                  "the destinations as knobs; three sources drawn");
}

/* presets/daw.fm: each builds onto a track and sounds -- a chord held,
 * released: heard, finite, under +12 dB, silent after its release */
static void test_factory(void) {
  DIR *dir = opendir("../presets/daw.fm");
  DAW_TEST_ASSERT(dir != NULL, "the factory presets' folder");
  if (!dir) {
    return;
  }
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  int n = 0, ok = 1;
  char bad[256] = "";
  struct dirent *de;
  while ((de = readdir(dir)) != NULL) {
    const size_t len = strlen(de->d_name);
    if (len < 5 || strcmp(de->d_name + len - 5, ".json") != 0) {
      continue;
    }
    char path[512], err[256], type[64];
    snprintf(path, sizeof path, "../presets/daw.fm/%s", de->d_name);
    char *text = daw_preset_read(path, err, sizeof err);
    DAW_DEVICE *d = text && daw_preset_type(text, type, sizeof type) &&
                            !strcmp(type, "daw.fm")
                        ? daw_preset_build(p, &t->chain, t->chain.n_devices,
                                           text, 0, err, sizeof err)
                        : NULL;
    free(text);
    int good = d != NULL;
    if (d) {
      DAW_SETUP su = {RATE, DAW_MAX_BLOCK, NULL, NULL, NULL, NULL};
      void *st = calloc(1, T->size(&su));
      T->init(st, &su, NULL);
      for (uint32_t i = 0; i < T->n_params; i++) {
        T->set_param(st, i, d->params[i]);
      }
      EV ev[] = {{0, 48, 0.8f, 0},        {0, 55, 0.8f, 0},
                 {0, 64, 0.8f, 0},        {RATE / 2, 48, 0.0f, 0},
                 {RATE / 2, 55, 0.0f, 0}, {RATE / 2, 64, 0.0f, 0}};
      play(st, g_x, LEN, ev, 6, 512);
      const float pk = peak(g_x, 0, RATE / 2);
      good = pk > 0.01f && pk < 4.0f && daw_fm_voices(st, NULL) == 0;
      free(st);
    }
    if (!good && !bad[0]) {
      snprintf(bad, sizeof bad, "%s", de->d_name);
    }
    ok &= good;
    n++;
  }
  closedir(dir);
  daw_project_free(p);
  DAW_TEST_ASSERT(n >= 7 && ok,
                  "%d factory presets, each heard and done "
                  "(%s)",
                  n, bad[0] ? bad : "all");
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
  EV ev[] = {{0, 60, 0.9f, 0},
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
    void *st = fm(set);
    play(st, b ? g_x : ref, 16384, ev, 10, BLOCKS[b]);
    if (b) {
      same &= memcmp(g_x, ref, sizeof ref) == 0;
    }
    free(st);
  }
  DAW_TEST_ASSERT(same && peak(ref, 0, 16384) > 0.05f,
                  "1024, 256, 37 and 1-frame blocks: the same bits");
  uint64_t h = 0xcbf29ce484222325ull;
  const unsigned char *b = (const unsigned char *)ref;
  for (size_t i = 0; i < sizeof ref; i++) {
    h = (h ^ b[i]) * 0x100000001b3ull;
  }
  DAW_TEST_ASSERT(h == FM_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h);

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
    void *st = fm(more);
    play(st, b2 ? g_x : ref, 16384, ev, 10, BLOCKS[b2]);
    if (b2) {
      same &= memcmp(g_x, ref, sizeof ref) == 0;
    }
    free(st);
  }
  g_play = 0;
  h = 0xcbf29ce484222325ull;
  for (size_t i = 0; i < sizeof ref; i++) {
    h = (h ^ b[i]) * 0x100000001b3ull;
  }
  DAW_TEST_ASSERT(same && peak(ref, 0, 16384) > 0.05f &&
                      h == FM_RENDER_HASH_D8C,
                  "d8c's moving too: the same bits in any blocks, the "
                  "hash %016llx",
                  (unsigned long long)h);
}

int main(void) {
  T = daw_device_type("daw.fm");
  g_x = calloc(2 * (size_t)LEN, sizeof(float));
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
  free(g_x);
  return daw_test_summary();
}
