/* daw.granular (granular.c): silence without a sample, a cloud's size
 * from density and length, a level that doesn't follow density, pitch
 * from the keys, a note's frequency as the grains' train, position and
 * scan, the matrix, voices and releases, the same bits at any block size
 * -- the realtime side under rt_guard throughout. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/hash.h"
#include "engine/instruments/granular.h"
#include "engine/model.h"
#include "rt_guard.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define RATE 48000
#define LEN (RATE * 2)

/* granular_test's render (FNV-1a of its floats), as the synth's */
#define GRANULAR_RENDER_HASH 0x8b9cbeeabd0d76c3ull

static const DAW_DEVICE_TYPE *T;
static DAW_PROJECT *P;
static float *g_x, *g_y;

static DAW_SAMPLE *sine(uint32_t n, double hz) {
  float *f = malloc(n * sizeof(float));
  for (uint32_t i = 0; i < n; i++) {
    f[i] = (float)sin(2.0 * M_PI * hz * i / RATE);
  }
  return daw_sample_add(P, "sine", f, n, RATE, 1);
}

/* n frames: 1 in the first half, -1 in the second */
static DAW_SAMPLE *halves(uint32_t n) {
  float *f = malloc(n * sizeof(float));
  for (uint32_t i = 0; i < n; i++) {
    f[i] = i < n / 2 ? 1.0f : -1.0f;
  }
  return daw_sample_add(P, "halves", f, n, RATE, 1);
}

static void *granular(const DAW_SAMPLE *smp, const float *set) {
  DAW_SETUP su = {RATE, DAW_MAX_BLOCK, NULL, NULL, smp, NULL};
  void *st = calloc(1, T->size(&su));
  T->init(st, &su, smp);
  for (uint32_t i = 0; i < T->n_params; i++) {
    T->set_param(st, i, T->params[i].def);
  }
  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    T->set_param(st, (uint32_t)set[i], set[i + 1]);
  }
  return st;
}

/* note at frame 0 held to `held` (0: all along), rendered in blocks */
static void render(void *st, float *out, uint32_t frames, int note,
                   uint32_t held, uint32_t block) {
  DAW_TRANSPORT tr = {RATE, 0, 0, 0.0, 120.0, 4, 0, 0,
                      0,    0, 4, 0.0, NULL,  0, 0};
  int stage = 0;
  for (uint32_t at = 0; at < frames;) {
    uint32_t k = frames - at < block ? frames - at : block;
    DAW_NOTE_AT n[2];
    uint32_t nn = 0;
    if (stage == 0) {
      n[nn++] = (DAW_NOTE_AT){0, {1, (uint8_t)note, 1.0f, 0}};
      stage = 1;
    }
    if (stage == 1 && held && held < at + k) {
      n[nn++] = (DAW_NOTE_AT){held - at, {0, (uint8_t)note, 0.0f, 0}};
      stage = 2;
    }
    DAW_PROCESS p = {out + 2 * (size_t)at,
                     k,
                     n,
                     nn,
                     NULL,
                     0,
                     &tr,
                     NULL,
                     0,
                     NULL,
                     0,
                     NULL,
                     NULL,
                     0,
                     NULL};
    daw_rt_guarded = 1;
    T->process(st, &p);
    daw_rt_guarded = 0;
    at += k;
  }
}

static double rms(const float *x, uint32_t from, uint32_t to) {
  double e = 0.0;
  for (uint32_t i = from; i < to; i++) {
    e += (double)x[2 * i] * x[2 * i];
  }
  return sqrt(e / (to - from));
}

static double freq(const float *x, uint32_t from, uint32_t to) {
  double first = -1.0, last = 0.0;
  int n = 0;
  for (uint32_t i = from + 1; i < to; i++) {
    float a = x[2 * (i - 1)], b = x[2 * i];
    if (a < 0.0f && b >= 0.0f) {
      double t = (i - 1) + a / (a - b);
      first = first < 0.0 ? t : first;
      last = t;
      n++;
    }
  }
  return n > 1 ? (n - 1) * (double)RATE / (last - first) : 0.0;
}

static void test_no_sample(void) {
  void *st = granular(NULL, NULL);
  render(st, g_x, 4096, 60, 0, 512);
  DAW_TEST_ASSERT(rms(g_x, 0, 4096) == 0.0, "no sample: silence");
  DAW_TEST_ASSERT(daw_granular_voices(st, NULL) == 0, "and no voice");
  free(st);
}

static void test_cloud_size(void) {
  /* 100 grains a second of 100 ms: ten at a time */
  const float set[] = {GRN_DENSITY, 100, GRN_LENGTH, 100, -1};
  void *st = granular(sine(RATE, 440.0), set);
  render(st, g_x, RATE / 2, 60, 0, 256);
  const uint32_t n = daw_granular_grains(st);
  DAW_TEST_ASSERT(n >= 9 && n <= 11, "density x length at a time (%u)", n);
  free(st);
  /* more than the cloud has room for: the length gives way */
  const float over[] = {GRN_DENSITY, 2000, GRN_LENGTH, 2000, -1};
  st = granular(sine(RATE, 440.0), over);
  render(st, g_x, RATE / 2, 60, 0, 256);
  const uint32_t m = daw_granular_grains(st);
  DAW_TEST_ASSERT(m > 50 && m <= GRANULAR_GRAINS, "held to the cloud (%u)", m);
  free(st);
}

static void test_level_holds(void) {
  /* a sine's phases add at random across overlapping grains, spread
   * over a spray: the level stays within a factor of two, far from the
   * 10x the overlap would give uncompensated */
  double level[3];
  const float rates[3] = {20, 100, 400};
  DAW_SAMPLE *s = sine(RATE, 997.0);
  for (int i = 0; i < 3; i++) {
    const float set[] = {GRN_DENSITY, rates[i],      GRN_LENGTH, 100, GRN_SPRAY,
                         50,          GRN_PAN_SPRAY, 0,          -1};
    void *st = granular(s, set);
    render(st, g_x, RATE, 60, 0, 256);
    level[i] = rms(g_x, RATE / 4, RATE);
    free(st);
  }
  DAW_TEST_ASSERT(level[0] > 0.05 && level[1] > 0.05 && level[2] > 0.05,
                  "sounding");
  DAW_TEST_ASSERT(level[2] / level[0] < 2.0 && level[0] / level[2] < 2.0,
                  "density isn't loudness (%.3f %.3f %.3f)", level[0], level[1],
                  level[2]);
}

/* one long grain over a sine plays its pitch, keyed from the root */
static void test_pitch(void) {
  const float set[] = {GRN_DENSITY, 4, GRN_LENGTH,    1000,
                       GRN_SPRAY,   0, GRN_WINDOW,    2 /* flat */,
                       GRN_SCAN,    0, GRN_PAN_SPRAY, 0,
                       -1};
  DAW_SAMPLE *s = sine(RATE * 4, 440.0);
  void *st = granular(s, set);
  render(st, g_x, RATE / 2, 72, 0, 256);
  double f = freq(g_x, RATE / 8, RATE / 2);
  DAW_TEST_ASSERT(fabs(1200.0 * log2(f / 880.0)) < 5.0, "an octave up (%.1f)",
                  f);
  free(st);
  const float off[] = {GRN_DENSITY,   4, GRN_LENGTH, 1000, GRN_SPRAY,    0,
                       GRN_WINDOW,    2, GRN_SCAN,   0,    GRN_KEYTRACK, 0,
                       GRN_PAN_SPRAY, 0, -1};
  st = granular(s, off);
  render(st, g_x, RATE / 2, 72, 0, 256);
  f = freq(g_x, RATE / 8, RATE / 2);
  DAW_TEST_ASSERT(fabs(1200.0 * log2(f / 440.0)) < 5.0, "key track off (%.1f)",
                  f);
  free(st);
}

/* note timing: a train at the note's frequency, whatever the sample */
static void test_note_timing(void) {
  const float set[] = {
      GRN_TIMING, GRN_TIME_NOTE, GRN_LENGTH, 2, GRN_SPRAY, 0, GRN_SCAN,
      0,          GRN_PAN_SPRAY, 0,          -1};
  void *st = granular(sine(RATE, 3000.0), set);
  render(st, g_x, RATE / 2, 57, 0, 256); /* A3: 220 Hz */
  /* the train's strength at 220 Hz against a detuned 233 Hz */
  double re = 0.0, im = 0.0, re2 = 0.0, im2 = 0.0;
  for (uint32_t i = RATE / 8; i < RATE / 2; i++) {
    const double t = 2.0 * M_PI * i / RATE;
    const double y = fabs((double)g_x[2 * i]);
    re += y * cos(t * 220.0);
    im += y * sin(t * 220.0);
    re2 += y * cos(t * 233.08);
    im2 += y * sin(t * 233.08);
  }
  DAW_TEST_ASSERT(hypot(re, im) > 20.0 * hypot(re2, im2),
                  "the note's the train (%.1f / %.1f)", hypot(re, im),
                  hypot(re2, im2));
  free(st);
}

/* position picks the half, scan 0 stays there, scan 1 moves on */
static void test_position_scan(void) {
  DAW_SAMPLE *s = halves(RATE);
  const float first[] = {GRN_POSITION,  10, GRN_SCAN, 0, GRN_SPRAY, 0,
                         GRN_PAN_SPRAY, 0,  -1};
  const float second[] = {GRN_POSITION,  80, GRN_SCAN, 0, GRN_SPRAY, 0,
                          GRN_PAN_SPRAY, 0,  -1};
  const float moving[] = {GRN_POSITION,  10, GRN_SCAN, 1, GRN_SPRAY, 0,
                          GRN_PAN_SPRAY, 0,  -1};
  void *st = granular(s, first);
  render(st, g_x, RATE / 4, 60, 0, 256);
  double sum = 0.0;
  for (uint32_t i = RATE / 8; i < RATE / 4; i++) {
    sum += g_x[2 * i];
  }
  DAW_TEST_ASSERT(sum > 100.0, "the first half: positive");
  free(st);
  st = granular(s, second);
  render(st, g_x, RATE / 4, 60, 0, 256);
  sum = 0.0;
  for (uint32_t i = RATE / 8; i < RATE / 4; i++) {
    sum += g_x[2 * i];
  }
  DAW_TEST_ASSERT(sum < -100.0, "the second half: negative");
  free(st);
  st = granular(s, moving);
  render(st, g_x, RATE, 60, 0, 256);
  double a = 0.0, b = 0.0;
  for (uint32_t i = 2400; i < 19200; i++) {
    a += g_x[2 * i];
  }
  for (uint32_t i = 33600; i < 45600; i++) {
    b += g_x[2 * i];
  }
  DAW_TEST_ASSERT(a > 100.0 && b < -100.0, "scanned across (%.0f, %.0f)", a, b);
  free(st);
}

/* an LFO through the matrix walks the position, an amp row closes it */
static void test_matrix(void) {
  DAW_SAMPLE *s = halves(RATE);
  const float set[] = {GRN_POSITION,
                       30,
                       GRN_SCAN,
                       0,
                       GRN_SPRAY,
                       0,
                       GRN_PAN_SPRAY,
                       0,
                       GRN_LFO1_SHAPE,
                       4, /* square */
                       GRN_LFO1_RATE,
                       2,
                       GRN_MOD1_SRC,
                       GRN_SRC_LFO1,
                       GRN_MOD1_SRC + 1,
                       GRN_DST_POSITION,
                       GRN_MOD1_SRC + 2,
                       0.25f,
                       -1};
  void *st = granular(s, set);
  render(st, g_x, RATE, 60, 0, 256);
  double a = 0.0, b = 0.0;
  /* a square at 2 Hz: +1 for a quarter second (position 55 %), then -1 */
  for (uint32_t i = 6000; i < 10000; i++) {
    a += g_x[2 * i];
  }
  for (uint32_t i = 18000; i < 22000; i++) {
    b += g_x[2 * i];
  }
  DAW_TEST_ASSERT(a < -100.0 && b > 100.0, "the LFO moves it (%.0f, %.0f)", a,
                  b);
  free(st);
  const float shut[] = {GRN_MOD1_SRC,
                        GRN_SRC_VELOCITY,
                        GRN_MOD1_SRC + 1,
                        GRN_DST_AMP,
                        GRN_MOD1_SRC + 2,
                        -1.0f,
                        -1};
  st = granular(s, shut);
  render(st, g_x, RATE / 4, 60, 0, 256);
  DAW_TEST_ASSERT(rms(g_x, 1024, RATE / 4) < 1e-6, "velocity, amount -1: shut");
  free(st);
}

static void test_voices_release(void) {
  const float set[] = {GRN_RELEASE, 10, GRN_VOICES, 2, -1};
  void *st = granular(sine(RATE, 440.0), set);
  render(st, g_x, RATE / 2, 60, 4800, 256);
  DAW_TEST_ASSERT(daw_granular_voices(st, NULL) == 0, "released and gone");
  DAW_TEST_ASSERT(daw_granular_grains(st) == 0, "its grains with it");
  DAW_TEST_ASSERT(rms(g_x, RATE / 4, RATE / 2) == 0.0, "silent after");
  free(st);
}

static uint64_t fnv(const float *x, size_t n) {
  return daw_fnv(DAW_FNV_BASIS, x, n * sizeof(float));
}

/* everything at once, at any block size, the same bits */
static void test_block_sizes(void) {
  float *f = malloc(2 * RATE * sizeof(float));
  for (uint32_t i = 0; i < RATE; i++) {
    f[2 * i] =
        (float)sin(2.0 * M_PI * 311.0 * i / RATE) * (1.0f - (float)i / RATE);
    f[2 * i + 1] = (float)sin(2.0 * M_PI * 467.0 * i / RATE);
  }
  DAW_SAMPLE *s = daw_sample_add(P, "st", f, RATE, RATE, 2);
  const float set[] = {GRN_DENSITY,
                       120,
                       GRN_LENGTH,
                       60,
                       GRN_JITTER,
                       0.4f,
                       GRN_SPRAY,
                       20,
                       GRN_DIRECTION,
                       GRN_RANDOM,
                       GRN_PITCH_SPRAY,
                       12,
                       GRN_SNAP,
                       GRN_SNAP_OCTAVE,
                       GRN_LEVEL_SPRAY,
                       0.5f,
                       GRN_WINDOW,
                       3,
                       GRN_FILTER_MODE,
                       1,
                       GRN_CUTOFF,
                       3000,
                       GRN_MOD1_SRC,
                       GRN_SRC_LFO1,
                       GRN_MOD1_SRC + 1,
                       GRN_DST_CUTOFF,
                       GRN_MOD1_SRC + 2,
                       0.3f,
                       GRN_MOD1_SRC + 3,
                       GRN_SRC_ENV2,
                       GRN_MOD1_SRC + 4,
                       GRN_DST_POSITION,
                       GRN_MOD1_SRC + 5,
                       0.2f,
                       -1};
  void *st = granular(s, set);
  render(st, g_x, LEN, 64, RATE, 1024);
  free(st);
  const uint32_t blocks[] = {1, 7, 64, 333};
  for (size_t b = 0; b < sizeof blocks / sizeof blocks[0]; b++) {
    st = granular(s, set);
    render(st, g_y, LEN, 64, RATE, blocks[b]);
    DAW_TEST_ASSERT(!memcmp(g_x, g_y, 2 * LEN * sizeof(float)),
                    "the same bits in blocks of %u", blocks[b]);
    free(st);
  }
  DAW_TEST_ASSERT(rms(g_x, RATE / 4, RATE / 2) > 0.01, "sounding");
  const uint64_t h = fnv(g_x, 2 * LEN);
  DAW_TEST_ASSERT(h == GRANULAR_RENDER_HASH, "the render's hash: 0x%llxull",
                  (unsigned long long)h);
}

int main(void) {
  T = daw_device_type("daw.granular");
  P = daw_project_new(RATE);
  g_x = calloc(2 * LEN, sizeof(float));
  g_y = calloc(2 * LEN, sizeof(float));
  DAW_TEST_ASSERT(T && T == &daw_granular_type, "daw.granular is a built-in");
  test_no_sample();
  test_cloud_size();
  test_level_holds();
  test_pitch();
  test_note_timing();
  test_position_scan();
  test_matrix();
  test_voices_release();
  test_block_sizes();
  DAW_TEST_ASSERT(daw_rt_violations == 0,
                  "the realtime side allocated and locked nothing (%d)",
                  (int)daw_rt_violations);
  free(g_x);
  free(g_y);
  daw_project_free(P);
  return daw_test_summary();
}
