/* daw.vocoder (notes/vst-replace.md "The vocoder"): the
 * modulator resynthesized through itself with enhance (as loud as it
 * came), the noise carrier's bands where the modulator's are and as loud,
 * formant moving them, the external carrier silent unrouted and heard
 * routed, pitch tracking finding the modulator's pitch, the gate,
 * freeze, unison's pan, unvoiced noise, the passes, dry / wet 0 the
 * input to the bit, and the same bits at any block size -- the realtime
 * side under rt_guard throughout. */

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "analysis/yin.h"
#include "daw_test.h"
#include "engine/effects/vocoder.h"
#include "engine/hash.h"
#include "rt_guard.h"

#define RATE 48000
#define LEN RATE
#define PI 3.141592653589793

static const DAW_DEVICE_TYPE *const T = &daw_vocoder_type;

/* an instance at its defaults, then the overrides (index, value pairs,
 * ending at -1) */
static void *inst(const float *set) {
  DAW_SETUP su = {RATE, DAW_MAX_BLOCK, NULL, NULL, NULL, NULL};
  void *st = calloc(1, T->size(&su));
  T->init(st, &su, NULL);
  for (uint32_t i = 0; i < T->n_params; i++) {
    T->set_param(st, i, T->params[i].def);
  }
  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    T->set_param(st, (uint32_t)set[i], set[i + 1]);
  }
  return st;
}

typedef struct {
  uint32_t frame, param;
  float value;
} CHANGE;

static DAW_TRANSPORT g_tr = {RATE, 1, 0, 0.0, 120.0, 4, 0, 0,
                             0,    0, 4, 0.0, NULL,  0, 0};

/* io in blocks of block, the changes at their frames; aux (NULL:
 * unrouted) on the sidechain */
static void run(void *st, float *io, const float *aux, uint32_t frames,
                const CHANGE *ch, int n, uint32_t block) {
  DAW_PARAM_AT params[16];
  int next = 0;
  for (uint32_t at = 0; at < frames;) {
    const uint32_t k = frames - at < block ? frames - at : block;
    uint32_t np = 0;
    for (; next < n && ch[next].frame < at + k; next++) {
      params[np++] =
          (DAW_PARAM_AT){ch[next].frame - at, ch[next].param, ch[next].value};
    }
    float *x = io + 2 * (size_t)at;
    DAW_BUS in[2] = {
        {x, 2, 1, 0},
        {aux ? (float *)aux + 2 * (size_t)at : NULL, 2, aux != NULL, 0}};
    DAW_BUS out[1] = {{x, 2, 1, 0}};
    DAW_PROCESS p = {x, k,   NULL, 0,    params, np, &g_tr, in,
                     2, out, 1,    NULL, NULL,   0,  NULL};
    daw_rt_guarded = 1;
    T->process(st, &p);
    daw_rt_guarded = 0;
    at += k;
  }
}

static float g_x[LEN * 2], g_y[LEN * 2], g_aux[LEN * 2];

static void sine(float *x, uint32_t frames, double hz, float amp) {
  for (uint32_t i = 0; i < frames; i++) {
    x[2 * i] = x[2 * i + 1] = amp * (float)sin(2 * PI * hz * i / RATE);
  }
}

static void noise(float *x, uint32_t frames, uint32_t seed) {
  for (uint32_t i = 0; i < 2 * frames; i++) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    x[i] = (float)(int32_t)seed * (0.5f / 2147483648.0f);
  }
}

/* channel c's level over [from, to), as a sine's amplitude */
static double level_ch(const float *x, int c, uint32_t from, uint32_t to) {
  double s = 0.0;
  for (uint32_t i = from; i < to; i++) {
    s += (double)x[2 * i + c] * x[2 * i + c];
  }
  return sqrt(2.0 * s / (to - from));
}

static double level(const float *x, uint32_t from, uint32_t to) {
  return level_ch(x, 0, from, to);
}

/* the left channel's amplitude at hz over [from, to), by correlation */
static double at_hz(const float *x, double hz, uint32_t from, uint32_t to) {
  double re = 0, im = 0;
  for (uint32_t i = from; i < to; i++) {
    re += x[2 * i] * cos(2 * PI * hz * i / RATE);
    im += x[2 * i] * sin(2 * PI * hz * i / RATE);
  }
  return 2 * hypot(re, im) / (to - from);
}

static double db(double g) { return 20.0 * log10(g); }

static uint64_t fnv(const float *x, size_t n) {
  return daw_fnv(DAW_FNV_BASIS, x, n * sizeof(float));
}

/* the modulator its own carrier, enhance on, depth 100 %: as loud as it
 * came, and still a sine at its frequency (Ableton's formant shifter
 * with no shift) */
static void test_resynth(void) {
  const float set[] = {VOC_CARRIER, DAW_VOCODER_MODULATOR, VOC_ENHANCE, 1, -1};
  const double hz[] = {200, 1000, 1187, 5000};
  double worst = 0, purity = 1;
  for (int k = 0; k < 4; k++) {
    void *st = inst(set);
    sine(g_x, LEN, hz[k], 0.25f);
    run(st, g_x, NULL, LEN, NULL, 0, 256);
    const double l = level(g_x, LEN / 2, LEN),
                 f = at_hz(g_x, hz[k], LEN / 2, LEN);
    worst = fmax(worst, fabs(db(l / 0.25)));
    purity = fmin(purity, f / l);
    free(st);
  }
  DAW_TEST_ASSERT(worst < 1.0 && purity > 0.99,
                  "a sine resynthesized through itself (at centres and "
                  "between): within %.2f dB, %.3f of it at its frequency",
                  worst, purity);
}

/* the noise carrier under a 1 kHz modulator: as loud (the bands brought
 * to a sine's level), at 1 kHz more than an octave away; formant +12 st
 * moves it an octave up */
static void test_noise_formant(void) {
  float set[] = {VOC_BANDS, 40, VOC_FORMANT, 0, -1};
  void *st = inst(set);
  sine(g_x, LEN, 1000, 0.25f);
  run(st, g_x, NULL, LEN, NULL, 0, 512);
  const double l = level(g_x, LEN / 2, LEN);
  memcpy(g_y, g_x, sizeof g_x);
  free(st);
  set[3] = 12;
  st = inst(set);
  sine(g_x, LEN, 1000, 0.25f);
  run(st, g_x, NULL, LEN, NULL, 0, 512);
  free(st);
  /* the bands' energy round 1 kHz and 2 kHz: a sum of correlations over
   * a third of an octave */
  double a1 = 0, a2 = 0, b1 = 0, b2 = 0;
  for (int k = 0; k <= 11; k++) {
    a1 += at_hz(g_y, 900 + 20 * k, LEN / 2, LEN);
    b1 += at_hz(g_x, 900 + 20 * k, LEN / 2, LEN);
    a2 += at_hz(g_y, 1800 + 40 * k, LEN / 2, LEN);
    b2 += at_hz(g_x, 1800 + 40 * k, LEN / 2, LEN);
  }
  DAW_TEST_ASSERT(fabs(db(l / 0.25)) < 4.0 && a1 > 3 * a2 && b2 > 3 * b1,
                  "noise under 1 kHz: %.1f dB of it, 1 kHz %.2f over 2 kHz; "
                  "formant +12: 2 kHz %.2f over 1 kHz",
                  db(l / 0.25), a1 / a2, b2 / b1);
}

/* external: silence unrouted, the sidechain's noise vocoded routed */
static void test_external(void) {
  const float set[] = {VOC_CARRIER, DAW_VOCODER_EXTERNAL, -1};
  void *st = inst(set);
  sine(g_x, LEN / 4, 500, 0.5f);
  run(st, g_x, NULL, LEN / 4, NULL, 0, 128);
  const double off = level(g_x, 0, LEN / 4);
  free(st);
  st = inst(set);
  sine(g_x, LEN / 4, 500, 0.5f);
  noise(g_aux, LEN / 4, 7);
  run(st, g_x, g_aux, LEN / 4, NULL, 0, 128);
  const double on = level(g_x, LEN / 8, LEN / 4);
  free(st);
  DAW_TEST_ASSERT(off == 0.0 && on > 1e-3, "external: %g unrouted, %.3f routed",
                  off, on);
}

/* the modulator from the sidechain (VOC_SOURCE): the inputs swapped --
 * the same bits as the modulator on the input with the two exchanged;
 * the sidechain unrouted, silence */
static void test_swap(void) {
  const float side[] = {VOC_CARRIER, DAW_VOCODER_EXTERNAL, VOC_SOURCE,
                        DAW_VOCODER_FROM_SIDECHAIN, -1};
  const float plain[] = {VOC_CARRIER, DAW_VOCODER_EXTERNAL, -1};
  static float a[LEN / 4 * 2], b[LEN / 4 * 2];
  sine(a, LEN / 4, 500, 0.5f);
  noise(b, LEN / 4, 9);
  void *st = inst(side);
  memcpy(g_x, a, sizeof a);
  run(st, g_x, b, LEN / 4, NULL, 0, 128);
  free(st);
  st = inst(plain);
  memcpy(g_y, b, sizeof b);
  run(st, g_y, a, LEN / 4, NULL, 0, 128);
  free(st);
  st = inst(side);
  memcpy(g_aux, a, sizeof a);
  run(st, g_aux, NULL, LEN / 4, NULL, 0, 128);
  free(st);
  DAW_TEST_ASSERT(!memcmp(g_x, g_y, sizeof a) &&
                      level(g_x, LEN / 8, LEN / 4) > 1e-3 &&
                      level(g_aux, 0, LEN / 4) == 0.0,
                  "the modulator from the sidechain: the inputs swapped, the "
                  "same bits; unrouted, silence");
}

/* pitch tracking under a 220 Hz pulse train (every harmonic there):
 * the output's own pitch 220 Hz once it has found it; the octave down
 * with pitch -12 */
static double tracked(float pitch) {
  const float set[] = {VOC_CARRIER, DAW_VOCODER_TRACKING, VOC_PITCH, pitch, -1};
  void *st = inst(set);
  for (uint32_t i = 0; i < LEN; i++) {
    const double ph = fmod(220.0 * i / RATE, 1.0);
    g_x[2 * i] = g_x[2 * i + 1] = (float)(0.3 * (ph < 0.2 ? 1 : -0.25));
  }
  run(st, g_x, NULL, LEN, NULL, 0, 333);
  free(st);
  enum { W = 4800 };
  static float mono[W], scratch[W];
  for (int i = 0; i < W; i++) {
    mono[i] = g_x[2 * (LEN - W + i)];
  }
  return udsp_yin(mono, W, RATE, 50, 1000, 0.2f, scratch, NULL);
}

static void test_tracking(void) {
  const double a = tracked(0), b = tracked(-12);
  DAW_TEST_ASSERT(fabs(a - 220) < 2 && fabs(b - 110) < 1.5,
                  "pitch tracking: %.1f Hz, at -12 st %.1f Hz", a, b);
}

/* the gate: an envelope under it silences its band (a -40 dB sine under
 * a -30 dB gate: nothing); freeze: the envelopes held once the input
 * stops, the carrier going on */
static void test_gate_freeze(void) {
  const float gated[] = {VOC_GATE, -30, -1};
  void *st = inst(gated);
  sine(g_x, LEN / 4, 1000, 0.01f);
  run(st, g_x, NULL, LEN / 4, NULL, 0, 256);
  const double g = level(g_x, LEN / 8, LEN / 4);
  free(st);
  st = inst(NULL);
  sine(g_x, LEN / 2, 1000, 0.25f);
  memset(g_x + LEN / 2, 0, sizeof(float) * LEN);
  const CHANGE fr[] = {{LEN / 4, VOC_FREEZE, 1}};
  run(st, g_x, NULL, LEN, fr, 1, 256);
  const double before = level(g_x, LEN / 8, LEN / 4),
               after = level(g_x, LEN * 3 / 4, LEN);
  free(st);
  DAW_TEST_ASSERT(g == 0.0 && fabs(db(after / before)) < 1.5,
                  "gate: %g; frozen after the input stopped %.2f dB of before",
                  g, db(after / before));
}

/* two voices panned 100 % apart, shifted: the left takes the envelope
 * from below, the right from above -- different bands each side */
static void test_unison(void) {
  const float set[] = {VOC_CARRIER,
                       DAW_VOCODER_MODULATOR,
                       VOC_VOICES,
                       2,
                       VOC_UPAN,
                       100,
                       VOC_USHIFT,
                       12,
                       VOC_CHANNELS,
                       DAW_VOCODER_STEREO,
                       -1};
  void *st = inst(set);
  noise(g_x, LEN / 2, 3);
  run(st, g_x, NULL, LEN / 2, NULL, 0, 256);
  free(st);
  double d = 0, s = 0;
  for (uint32_t i = LEN / 4; i < LEN / 2; i++) {
    d += fabs(g_x[2 * i] - g_x[2 * i + 1]);
    s += fabs(g_x[2 * i]) + fabs(g_x[2 * i + 1]);
  }
  DAW_TEST_ASSERT(d > 0.3 * s, "unison panned apart: the sides differ %.2f",
                  d / s);
}

/* unvoiced: with no carrier (external, unrouted) and sens 100 %, its
 * noise alone is vocoded; with sens 0 nothing is */
static void test_unvoiced(void) {
  float set[] = {
      VOC_CARRIER, DAW_VOCODER_EXTERNAL, VOC_UNVOICED, 0, VOC_SENS, 100, -1};
  void *st = inst(set);
  noise(g_x, LEN / 4, 5);
  run(st, g_x, NULL, LEN / 4, NULL, 0, 256);
  const double on = level(g_x, LEN / 8, LEN / 4);
  free(st);
  set[5] = 0;
  st = inst(set);
  noise(g_x, LEN / 4, 5);
  run(st, g_x, NULL, LEN / 4, NULL, 0, 256);
  const double off = level(g_x, LEN / 8, LEN / 4);
  free(st);
  DAW_TEST_ASSERT(on > 0.01 && off == 0.0, "unvoiced: %.3f at 100 %%, %g at 0",
                  on, off);
}

/* the passes: mod at 0 dB with no carrier is the input (its high pass at
 * 20 Hz); dry / wet 0 is the input to the bit */
static void test_pass_mix(void) {
  const float pass[] = {VOC_CARRIER, DAW_VOCODER_EXTERNAL, VOC_MOD, 0, -1};
  void *st = inst(pass);
  sine(g_x, LEN / 4, 1000, 0.5f);
  run(st, g_x, NULL, LEN / 4, NULL, 0, 256);
  const double l = level(g_x, LEN / 8, LEN / 4);
  free(st);
  const float dry[] = {VOC_MIX, 0, -1};
  st = inst(dry);
  noise(g_x, LEN / 4, 9);
  memcpy(g_y, g_x, sizeof(float) * LEN / 2);
  run(st, g_x, NULL, LEN / 4, NULL, 0, 256);
  free(st);
  DAW_TEST_ASSERT(
      fabs(db(l / 0.5)) < 0.1 && !memcmp(g_x, g_y, sizeof(float) * LEN / 2),
      "mod pass: %.3f dB of the input; dry / wet 0 the input", db(l / 0.5));
}

/* every carrier, knobs moving, the same bits at any block size */
static void test_blocks(void) {
  for (int c = 0; c < 4; c++) {
    const float set[] = {VOC_CARRIER, (float)c, VOC_ENHANCE,  (float)(c & 1),
                         VOC_VOICES,  3,        VOC_USHIFT,   5,
                         VOC_NOISE,   -20,      VOC_UNVOICED, -12,
                         -1};
    const CHANGE ch[] = {{1000, VOC_FORMANT, 3},
                         {5000, VOC_BANDS, 33},
                         {9000, VOC_DEPTH, 150},
                         {12000, VOC_LEVEL, -6}};
    const uint32_t blocks[] = {1, 37, 1024};
    uint64_t h[3];
    int first = -1;
    for (int b = 0; b < 3; b++) {
      void *st = inst(set);
      noise(g_x, LEN / 2, 11);
      noise(g_aux, LEN / 2, 13);
      run(st, g_x, g_aux, LEN / 2, ch, 4, blocks[b]);
      h[b] = fnv(g_x, LEN);
      for (int i = 0; b && first < 0 && i < LEN; i++) {
        first = g_x[i] != g_y[i] ? i / 2 : -1;
      }
      memcpy(g_y, g_x, sizeof(float) * LEN);
      free(st);
    }
    DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                    "carrier %d: the same bits at blocks of 1, 37, 1024 "
                    "(first apart: %d)",
                    c, first);
  }
}

/* the panel's readings (its filterbank): a 1 kHz sine's band the loudest,
 * at about its amplitude, a band far from it quiet; the centres as tuned */
static void test_reading(void) {
  float params[VOC_PARAMS] = {0};
  for (uint32_t i = 0; i < T->n_params; i++) {
    params[i] = T->params[i].def;
  }
  float hz[DAW_VOCODER_BANDS];
  const int n = daw_vocoder_band_hz(params, hz);
  DAW_TEST_ASSERT(n == 20 && fabsf(hz[0] - 80.0f) < 0.01f &&
                      fabsf(hz[19] - 12000.0f) < 1.0f,
                  "20 bands from 80 Hz to 12 kHz (%.1f .. %.1f)", (double)hz[0],
                  (double)hz[19]);
  params[VOC_LOW] = 5000.0f;
  params[VOC_HIGH] = 200.0f;
  daw_vocoder_band_hz(params, hz);
  DAW_TEST_ASSERT(fabsf(hz[0] - 200.0f) < 0.01f, "low and high swapped");
  void *st = inst(NULL);
  DAW_VOC_READING r;
  daw_vocoder_read(st, &r);
  DAW_TEST_ASSERT(r.blocks == 0 && r.n == 20, "nothing before it plays");
  sine(g_x, LEN / 4, 1000.0, 0.5f);
  run(st, g_x, NULL, LEN / 4, NULL, 0, 256);
  daw_vocoder_read(st, &r);
  int loud = 0;
  for (int k = 1; k < r.n; k++) {
    loud = r.level[k] > r.level[loud] ? k : loud;
  }
  params[VOC_LOW] = 80.0f;
  params[VOC_HIGH] = 12000.0f;
  daw_vocoder_band_hz(params, hz);
  DAW_TEST_ASSERT(
      r.blocks == (LEN / 4 + 255) / 256 &&
          fabsf(log2f(hz[loud] / 1000.0f)) < 0.3f && r.level[loud] > 0.2f &&
          r.level[loud] < 0.7f && r.level[0] < 0.01f * r.level[loud],
      "a 1 kHz sine: band %d (%.0f Hz) at %.3f, the lowest %.5f", loud,
      (double)hz[loud], (double)r.level[loud], (double)r.level[0]);
  free(st);
}

int main(void) {
  printf("vocoder_test\n");
  test_resynth();
  test_noise_formant();
  test_external();
  test_tracking();
  test_gate_freeze();
  test_unison();
  test_unvoiced();
  test_pass_mix();
  test_swap();
  test_blocks();
  test_reading();
  return daw_test_summary();
}
