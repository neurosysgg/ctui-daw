/* The effects (d2f): daw.eq8 -- its bands against the curve it draws,
 * scale and output, gliding without steps, the same bits at any block
 * size; the dynamics -- the compressor's curve, makeup and mix, a
 * sidechain on its aux bus, listen, lookahead's latency; the gate; the
 * limiter's ceiling; the delay's repeats (ms, synced, ping-pong), the
 * chorus, the saturator's curves, the reverb's tail; the Utility's
 * stages (v1) -- the realtime side under rt_guard throughout. */

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/dynamics.h"
#include "engine/effects.h"
#include "engine/eq8.h"
#include "engine/multiband.h"
#include "engine/updown.h"
#include "engine/utility.h"
#include "rt_guard.h"

#define RATE 48000
#define LEN (RATE / 2)

/* an instance of t at its defaults, then the overrides (index, value
 * pairs, ending at -1) set the UI side's way, before it plays */
static void *inst(const DAW_DEVICE_TYPE *t, const float *set) {
  DAW_SETUP su = {RATE, DAW_MAX_BLOCK, NULL, NULL, NULL, NULL};
  void *st = calloc(1, t->size(&su));
  t->init(st, &su, NULL);
  for (uint32_t i = 0; i < t->n_params; i++) {
    t->set_param(st, i, t->params[i].def);
  }
  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    t->set_param(st, (uint32_t)set[i], set[i + 1]);
  }
  return st;
}

static void drop(const DAW_DEVICE_TYPE *t, void *st) {
  if (t->fini) {
    t->fini(st);
  }
  free(st);
}

typedef struct {
  uint32_t frame, param;
  float value;
} CHANGE;

static DAW_TRANSPORT g_tr = {RATE, 1, 0, 0.0, 120.0, 4, 0, 0,
                             0,    0, 4, 0.0, NULL,  0, 0};

/* io (stereo, in place) in blocks of block, the changes at their frames,
 * under rt_guard; aux (NULL: unrouted) on the sidechain bus */
static void run_aux(const DAW_DEVICE_TYPE *t, void *st, float *io, float *aux,
                    uint32_t frames, const CHANGE *ch, int n, uint32_t block) {
  DAW_PARAM_AT params[64];
  int next = 0;
  for (uint32_t at = 0; at < frames;) {
    uint32_t k = frames - at < block ? frames - at : block;
    uint32_t np = 0;
    for (; next < n && ch[next].frame < at + k; next++) {
      params[np++] =
          (DAW_PARAM_AT){ch[next].frame - at, ch[next].param, ch[next].value};
    }
    float *x = io + 2 * (size_t)at;
    DAW_BUS in[2] = {{x, 2, 1, 0},
                     {aux ? aux + 2 * (size_t)at : NULL, 2, aux != NULL, 0}};
    DAW_BUS out[1] = {{x, 2, 1, 0}};
    DAW_PROCESS p = {x, k, NULL, 0, params, np, &g_tr, in, 2, out, 1, NULL};
    daw_rt_guarded = 1;
    t->process(st, &p);
    daw_rt_guarded = 0;
    at += k;
  }
}

static void run(const DAW_DEVICE_TYPE *t, void *st, float *io, uint32_t frames,
                const CHANGE *ch, int n, uint32_t block) {
  run_aux(t, st, io, NULL, frames, ch, n, block);
}

/* a square wave of amplitude amp, a period of 48 frames: its peak and RMS
 * are amp every frame */
static void square(float *x, uint32_t frames, float amp) {
  for (uint32_t i = 0; i < frames; i++) {
    x[2 * i] = x[2 * i + 1] = (i / 24) % 2 ? amp : -amp;
  }
}

static float from_db(double d) { return (float)pow(10.0, d / 20.0); }

static void sine(float *x, uint32_t frames, double hz, float amp) {
  for (uint32_t i = 0; i < frames; i++) {
    x[2 * i] = x[2 * i + 1] =
        amp * (float)sin(2.0 * 3.141592653589793 * hz * i / RATE);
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

/* the left channel's level over [from, to), as a sine's amplitude */
static double level(const float *x, uint32_t from, uint32_t to) {
  double s = 0.0;
  for (uint32_t i = from; i < to; i++) {
    s += (double)x[2 * i] * x[2 * i];
  }
  return sqrt(2.0 * s / (to - from));
}

static double db(double g) { return 20.0 * log10(g); }

static uint64_t fnv(const float *x, size_t n) {
  uint64_t h = 0xcbf29ce484222325ull;
  const unsigned char *b = (const unsigned char *)x;
  for (size_t i = 0; i < n * sizeof(float); i++) {
    h = (h ^ b[i]) * 0x100000001b3ull;
  }
  return h;
}

/* --- daw.eq8 ----------------------------------------------------------- */

#define EQ_RENDER_HASH 0xd766a33c838ad394ull

static float g_x[LEN * 2], g_y[LEN * 2];

/* a sine at hz through an eq8 set so: its gain in dB, and the curve's */
static double eq_gain(const float *set, double hz, double *curve) {
  const DAW_DEVICE_TYPE *t = &daw_eq8_type;
  void *st = inst(t, set);
  sine(g_x, LEN, hz, 0.25f);
  run(t, st, g_x, LEN, NULL, 0, 512);
  float params[EQ8_PARAMS];
  for (uint32_t i = 0; i < EQ8_PARAMS; i++) {
    params[i] = t->params[i].def;
  }
  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    params[(int)set[i]] = set[i + 1];
  }
  *curve = db(daw_eq8_curve(params, (float)hz, RATE));
  drop(t, st);
  return db(level(g_x, LEN / 2, LEN) / 0.25);
}

static void test_eq_flat(void) {
  const DAW_DEVICE_TYPE *t = &daw_eq8_type;
  void *st = inst(t, NULL);
  noise(g_x, LEN, 9);
  memcpy(g_y, g_x, sizeof(g_x));
  run(t, st, g_x, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(memcmp(g_x, g_y, sizeof(g_x)) == 0,
                  "at its defaults it passes the input as it is, to the bit");
  drop(t, st);
}

static void test_eq_bands(void) {
  double c;
  const float bell[] = {EQ8_BAND(3) + EQ8_FREQ,
                        1000,
                        EQ8_BAND(3) + EQ8_GAIN,
                        12,
                        EQ8_BAND(3) + EQ8_Q,
                        1,
                        -1};
  double g = eq_gain(bell, 1000, &c);
  DAW_TEST_ASSERT(fabs(g - 12.0) < 0.05 && fabs(c - g) < 0.05,
                  "band 4 at +12 dB, 1 kHz: %.2f dB (its curve %.2f)", g, c);
  g = eq_gain(bell, 100, &c);
  DAW_TEST_ASSERT(fabs(g) < 0.3 && fabs(c - g) < 0.05,
                  "  ... and flat-ish at 100 Hz: %.2f dB", g);
  const float flip[] = {EQ8_BAND(3) + EQ8_FREQ,
                        1000,
                        EQ8_BAND(3) + EQ8_GAIN,
                        12,
                        EQ8_SCALE,
                        -100,
                        -1};
  g = eq_gain(flip, 1000, &c);
  DAW_TEST_ASSERT(fabs(g + 12.0) < 0.05 && fabs(c - g) < 0.05,
                  "scale -100 %% turns it into a cut: %.2f dB", g);
  const float off[] = {EQ8_BAND(3) + EQ8_FREQ,
                       1000,
                       EQ8_BAND(3) + EQ8_GAIN,
                       12,
                       EQ8_BAND(3) + EQ8_ON,
                       0,
                       EQ8_OUTPUT,
                       -6,
                       -1};
  g = eq_gain(off, 1000, &c);
  DAW_TEST_ASSERT(fabs(g + 6.0) < 0.01 && fabs(c - g) < 0.01,
                  "the band off, the output at -6 dB: %.2f dB", g);
  const float cut[] = {EQ8_BAND(0) + EQ8_ON, 1, EQ8_BAND(0) + EQ8_FREQ, 200,
                       -1};
  g = eq_gain(cut, 50, &c);
  DAW_TEST_ASSERT(g < -90.0 && fabs(c - g) < 1.0,
                  "band 1's 48 dB cut at 200 Hz: 50 Hz at %.1f dB", g);
  g = eq_gain(cut, 2000, &c);
  DAW_TEST_ASSERT(fabs(g) < 0.01, "  ... 2 kHz untouched: %.3f dB", g);
}

/* the gain moved while it plays: it glides, no step from one frame to
 * the next bigger than the signal's own */
static void test_eq_glide(void) {
  const DAW_DEVICE_TYPE *t = &daw_eq8_type;
  void *st = inst(t, (const float[]){EQ8_BAND(3) + EQ8_FREQ, 100, -1});
  sine(g_x, LEN, 100, 0.25f);
  const CHANGE ch[] = {{RATE / 10, EQ8_BAND(3) + EQ8_GAIN, 15},
                       {RATE / 5, EQ8_OUTPUT, -24}};
  run(t, st, g_x, LEN, ch, 2, 256);
  float worst = 0.0f;
  for (uint32_t i = 1; i < LEN; i++) {
    float d = fabsf(g_x[2 * i] - g_x[2 * i - 2]);
    worst = d > worst ? d : worst;
  }
  /* a 100 Hz sine at 0.25 moves 0.0033 a frame; +15 dB, 5.6x that */
  DAW_TEST_ASSERT(worst < 0.0033f * 5.7f, "no steps: %.4f a frame at most",
                  (double)worst);
  double g = db(level(g_x, LEN - RATE / 10, LEN) / 0.25);
  DAW_TEST_ASSERT(fabs(g - (15.0 - 24.0)) < 0.1,
                  "where it glid to: %.2f dB (+15 - 24)", g);
  drop(t, st);
}

/* every band moving over noise: the same bits in blocks of 1024, 333 and
 * 7 */
static void test_eq_blocks(void) {
  const DAW_DEVICE_TYPE *t = &daw_eq8_type;
  const float set[] = {EQ8_BAND(0) + EQ8_ON,
                       1,
                       EQ8_BAND(7) + EQ8_ON,
                       1,
                       EQ8_BAND(4) + EQ8_GAIN,
                       -6,
                       -1};
  CHANGE ch[EQ8_BANDS * 2 + 1];
  int n = 0;
  for (int b = 0; b < EQ8_BANDS; b++) {
    ch[n++] = (CHANGE){1000u + 1500u * b, EQ8_BAND(b) + EQ8_FREQ,
                       300.0f + 900.0f * b};
    ch[n++] = (CHANGE){1700u + 1500u * b, EQ8_BAND(b) + EQ8_GAIN, 9.0f - b};
  }
  ch[n++] = (CHANGE){20000, EQ8_SCALE, 50};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};
  for (int k = 0; k < 3; k++) {
    void *st = inst(t, set);
    noise(g_x, LEN, 5);
    run(t, st, g_x, LEN, ch, n, blocks[k]);
    h[k] = fnv(g_x, LEN * 2);
    drop(t, st);
  }
  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "blocks of 1024, 333 and 7: the same bits");
  DAW_TEST_ASSERT(h[0] == EQ_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- the dynamics ------------------------------------------------------ */

#define DYN_RENDER_HASH 0x39b07490f57bde12ull

static float g_k[LEN * 2];

/* the level (dB) a compressor set so brings a square at in_db to */
static double comp_out(const float *set, double in_db) {
  const DAW_DEVICE_TYPE *t = &daw_compressor_type;
  void *st = inst(t, set);
  square(g_x, LEN, from_db(in_db));
  run(t, st, g_x, LEN, NULL, 0, 256);
  drop(t, st);
  return db(fabs(g_x[2 * (LEN - 1)]));
}

static void test_comp(void) {
  const float base[] = {COMP_THRESHOLD, -20, COMP_RATIO, 4, COMP_KNEE, 0,
                        COMP_ATTACK,    1,   -1};
  double o = comp_out(base, -8);
  DAW_TEST_ASSERT(fabs(o + 17.0) < 0.02, "4:1 at -20: -8 dB in, %.2f out", o);
  const float up[] = {COMP_THRESHOLD, -20, COMP_RATIO,  4, COMP_KNEE, 0,
                      COMP_ATTACK,    1,   COMP_MAKEUP, 9, -1};
  o = comp_out(up, -8);
  DAW_TEST_ASSERT(fabs(o + 8.0) < 0.02, "makeup +9: back to %.2f", o);
  const float half[] = {COMP_THRESHOLD, -20, COMP_RATIO, 4,  COMP_KNEE, 0,
                        COMP_ATTACK,    1,   COMP_MIX,   50, -1};
  o = comp_out(half, -8);
  const double want = -8.0 + db(0.5 + 0.5 * pow(10.0, -9.0 / 20.0));
  DAW_TEST_ASSERT(fabs(o - want) < 0.02, "mix 50 %%: %.2f (want %.2f)", o,
                  want);
  const float inf[] = {COMP_THRESHOLD, -20, COMP_RATIO, 100, COMP_KNEE, 0,
                       COMP_ATTACK,    1,   -1};
  o = comp_out(inf, -2);
  DAW_TEST_ASSERT(fabs(o + 20.0) < 0.02, "the ratio's top is infinity: %.2f",
                  o);
}

/* a quiet sine, a loud square keying it on the sidechain */
static void test_sidechain(void) {
  const DAW_DEVICE_TYPE *t = &daw_compressor_type;
  const float set[] = {COMP_THRESHOLD, -20, COMP_RATIO, 4, COMP_KNEE, 0,
                       COMP_ATTACK,    1,   -1};
  void *st = inst(t, set);
  sine(g_x, LEN, 440, from_db(-30));
  square(g_k, LEN, 1.0f);
  run_aux(t, st, g_x, g_k, LEN, NULL, 0, 256);
  double o = db(level(g_x, LEN / 2, LEN)) + 30.0;
  DAW_TEST_ASSERT(fabs(o + 15.0) < 0.05,
                  "keyed 20 dB over by the sidechain: %.2f dB", o);
  DAW_TEST_ASSERT(daw_dynamics_reduction(t, st) < -14.9f,
                  "  ... its meter: %.2f dB",
                  (double)daw_dynamics_reduction(t, st));
  drop(t, st);
  st = inst(t, set);
  sine(g_x, LEN, 440, from_db(-30));
  run(t, st, g_x, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(fabs(db(level(g_x, LEN / 2, LEN)) + 30.0) < 0.01,
                  "unrouted, its own input keys it: under the threshold");
  drop(t, st);

  /* listen: the key, through its high pass, instead of the output */
  const float hear[] = {COMP_SC_LISTEN,
                        1,
                        COMP_SC_FILTER,
                        1,
                        COMP_SC_FREQ,
                        2000,
                        COMP_SC_GAIN,
                        -6,
                        -1};
  st = inst(t, hear);
  sine(g_x, LEN, 440, 0.1f);
  sine(g_k, LEN, 100, 0.5f);
  run_aux(t, st, g_x, g_k, LEN, NULL, 0, 256);
  o = db(level(g_x, LEN / 2, LEN) / 0.25);
  DAW_TEST_ASSERT(o < -50.0 && o > -70.0,
                  "listen: the key at -6 dB, 100 Hz under a 2 kHz high pass "
                  "(%.1f dB)",
                  o);
  drop(t, st);

  /* the gate keyed the same way: a hat's pattern opening a pad */
  const DAW_DEVICE_TYPE *gt = &daw_gate_type;
  st = inst(gt, (const float[]){GATE_THRESHOLD, -30, GATE_HOLD, 0, GATE_RELEASE,
                                5, -1});
  sine(g_x, LEN, 440, 0.5f);
  memset(g_k, 0, sizeof(g_k));
  square(g_k, LEN / 4, 0.5f);
  run_aux(gt, st, g_x, g_k, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(fabs(level(g_x, LEN / 8, LEN / 4) - 0.5) < 0.001 &&
                      level(g_x, LEN / 2, LEN) == 0.0,
                  "the gate: open while the key plays, then shut");
  drop(gt, st);
}

static void test_lookahead(void) {
  const DAW_DEVICE_TYPE *t = &daw_compressor_type;
  void *st = inst(t, (const float[]){COMP_LOOKAHEAD, 2, COMP_THRESHOLD, 0, -1});
  DAW_TEST_ASSERT(t->latency(st) == 480,
                  "10 ms of lookahead: 480 frames "
                  "of latency (%u)",
                  t->latency(st));
  noise(g_x, LEN, 3);
  memcpy(g_y, g_x, sizeof(g_x));
  run(t, st, g_x, LEN, NULL, 0, 100);
  DAW_TEST_ASSERT(memcmp(g_x + 960, g_y, (LEN - 480) * 2 * sizeof(float)) == 0,
                  "under its threshold: the input, 480 frames late");
  drop(t, st);

  const DAW_DEVICE_TYPE *lt = &daw_limiter_type;
  st = inst(lt, (const float[]){LIM_GAIN, 12, LIM_CEILING, -1, -1});
  DAW_TEST_ASSERT(lt->latency(st) == 144, "the limiter's 3 ms: 144 frames");
  noise(g_x, LEN, 11);
  run(lt, st, g_x, LEN, NULL, 0, 512);
  float worst = 0.0f;
  for (uint32_t i = 0; i < 2 * LEN; i++) {
    worst = fabsf(g_x[i]) > worst ? fabsf(g_x[i]) : worst;
  }
  DAW_TEST_ASSERT(worst <= from_db(-1) * 1.000001f && worst > from_db(-1.1),
                  "noise +12 dB into a -1 dB ceiling: %.5f at most",
                  (double)worst);
  DAW_TEST_ASSERT(daw_dynamics_reduction(lt, st) < -1.0f,
                  "  ... reducing (%.1f dB)",
                  (double)daw_dynamics_reduction(lt, st));
  drop(lt, st);
}

/* a compressor keyed from a sidechain, every knob moving: the same bits
 * in blocks of 1024, 333 and 7 */
static void test_dyn_blocks(void) {
  const DAW_DEVICE_TYPE *t = &daw_compressor_type;
  const float set[] = {
      COMP_LOOKAHEAD, 1, COMP_SC_FILTER, 1, COMP_DETECTOR, 1, -1};
  const CHANGE ch[] = {{3000, COMP_THRESHOLD, -30}, {5000, COMP_MAKEUP, 6},
                       {9000, COMP_MIX, 60},        {12000, COMP_RATIO, 8},
                       {15000, COMP_SC_FREQ, 400},  {18000, COMP_KNEE, 0}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};
  for (int k = 0; k < 3; k++) {
    void *st = inst(t, set);
    noise(g_x, LEN, 5);
    noise(g_k, LEN, 6);
    run_aux(t, st, g_x, g_k, LEN, ch, 6, blocks[k]);
    h[k] = fnv(g_x, LEN * 2);
    drop(t, st);
  }
  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "keyed, blocks of 1024, 333 and 7: the same bits");
  DAW_TEST_ASSERT(h[0] == DYN_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- delay, chorus, saturator, reverb ----------------------------------- */

#define TIME_RENDER_HASH 0x233b8d578ca33e9cull

static void impulse(float *x, uint32_t frames) {
  memset(x, 0, (size_t)frames * 2 * sizeof(float));
  x[0] = x[1] = 1.0f;
}

static void test_delay(void) {
  const DAW_DEVICE_TYPE *t = &daw_delay_type;
  void *st = inst(t, (const float[]){DLY_SYNC, 0, DLY_MS_L, 100, DLY_FEEDBACK,
                                     50, DLY_FILTER, 0, DLY_MIX, 100, -1});
  impulse(g_x, LEN);
  run(t, st, g_x, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(g_x[0] == 0.0f && g_x[2 * 4800] == 1.0f &&
                      g_x[2 * 4800 + 1] == 1.0f && g_x[2 * 9600] == 0.5f &&
                      g_x[2 * 14400] == 0.25f && g_x[2 * 4801] == 0.0f,
                  "100 ms, feedback 50 %%: 1 at 100 ms, 0.5 at 200, 0.25 at "
                  "300, exactly");
  DAW_TEST_ASSERT(t->tail(st) > 4800 * 10 && t->tail(st) < 4800 * 12,
                  "its tail: the repeats to -60 dB (%u frames)", t->tail(st));
  drop(t, st);

  /* synced: an eighth at 120 BPM is a quarter of a second; the right a
   * dotted sixteenth, unlinked; ping-pong sends the left's repeat right */
  st = inst(t,
            (const float[]){DLY_DIV_L, 5, DLY_LINK, 0, DLY_DIV_R, 3,
                            DLY_FEEDBACK, 0, DLY_FILTER, 0, DLY_MIX, 100, -1});
  impulse(g_x, LEN);
  run(t, st, g_x, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(g_x[2 * 12000] == 1.0f && g_x[2 * 9000 + 1] == 1.0f,
                  "synced at 120: 1/8 left (12000), 1/16. right (9000)");
  drop(t, st);
  st = inst(t,
            (const float[]){DLY_SYNC, 0, DLY_MS_L, 50, DLY_PINGPONG, 1,
                            DLY_FEEDBACK, 50, DLY_FILTER, 0, DLY_MIX, 100, -1});
  impulse(g_x, LEN);
  run(t, st, g_x, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(g_x[2 * 2400] == 1.0f && g_x[2 * 2400 + 1] == 0.0f &&
                      g_x[2 * 4800] == 0.0f && g_x[2 * 4800 + 1] == 0.5f &&
                      g_x[2 * 7200] == 0.25f,
                  "ping-pong: left, then right at half, then left again");
  drop(t, st);

  /* the time moved while it plays: the repeats glide, no jump */
  st = inst(t, (const float[]){DLY_SYNC, 0, DLY_MS_L, 10, DLY_FEEDBACK, 0,
                               DLY_FILTER, 0, DLY_MIX, 100, -1});
  sine(g_x, LEN, 200, 0.5f);
  const CHANGE ch[] = {{RATE / 10, DLY_MS_L, 40}};
  run(t, st, g_x, LEN, ch, 1, 256);
  float worst = 0.0f;
  for (uint32_t i = 2000; i < LEN; i++) {
    float d = fabsf(g_x[2 * i] - g_x[2 * i - 2]);
    worst = d > worst ? d : worst;
  }
  /* 200 Hz at 0.5 moves 0.013 a frame; repitched a little faster */
  DAW_TEST_ASSERT(worst < 0.03f, "its time moved: no jump (%.4f a frame)",
                  (double)worst);
  drop(t, st);
}

static void test_chorus_and_saturator(void) {
  const DAW_DEVICE_TYPE *t = &daw_chorus_type;
  void *st = inst(t, (const float[]){CHO_MODE, 2, CHO_DEPTH, 0, -1});
  impulse(g_x, LEN);
  run(t, st, g_x, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(g_x[2 * 338] == 1.0f && g_x[0] == 0.0f,
                  "vibrato, no depth: the input 7 ms (+ 2 frames) late");
  drop(t, st);
  st = inst(t, NULL);
  noise(g_x, LEN, 4);
  run(t, st, g_x, LEN, NULL, 0, 256);
  double lr = 0.0, ll = 0.0;
  for (uint32_t i = LEN / 2; i < LEN; i++) {
    lr += fabs((double)g_x[2 * i] - g_x[2 * i + 1]);
    ll += fabs((double)g_x[2 * i]);
  }
  DAW_TEST_ASSERT(lr > 0.1 * ll && isfinite(ll),
                  "chorus at full width: left and right differ");
  drop(t, st);

  const DAW_DEVICE_TYPE *sat = &daw_saturator_type;
  st = inst(sat, (const float[]){SAT_DRIVE, 0, -1});
  sine(g_x, LEN, 1000, 0.001f);
  run(sat, st, g_x, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(fabs(level(g_x, LEN / 2, LEN) - 0.001) < 1e-6,
                  "a quiet sine through soft at 0 dB: as it was");
  drop(sat, st);
  st = inst(sat,
            (const float[]){SAT_DRIVE, 12, SAT_CURVE, 1, SAT_OUTPUT, -6, -1});
  sine(g_x, LEN, 1000, 0.5f);
  run(sat, st, g_x, LEN, NULL, 0, 256);
  float top = 0.0f;
  for (uint32_t i = LEN / 2; i < LEN; i++) {
    top = fabsf(g_x[2 * i]) > top ? fabsf(g_x[2 * i]) : top;
  }
  DAW_TEST_ASSERT(fabsf(top - from_db(-6)) < 0.01f,
                  "hard at +12 dB: clipped at 1, then -6 dB (%.3f)",
                  (double)top);
  drop(sat, st);
  st = inst(sat, (const float[]){SAT_DRIVE, 18, SAT_CURVE, 3, -1});
  sine(g_x, LEN, 1000, 0.5f);
  run(sat, st, g_x, LEN, NULL, 0, 256);
  double mean = 0.0;
  for (uint32_t i = LEN / 2; i < LEN; i++) {
    mean += g_x[2 * i];
  }
  mean /= LEN / 2;
  DAW_TEST_ASSERT(fabs(mean) < 0.005, "tube: its offset filtered out (%.4f)",
                  mean);
  drop(sat, st);
  /* root at 0 dB, half wet (an mda Overdrive at a drive of 0.5) */
  st = inst(sat, (const float[]){SAT_DRIVE, 0, SAT_CURVE, 4, SAT_MIX, 50, -1});
  sine(g_x, LEN, 1000, 0.25f);
  run(sat, st, g_x, LEN, NULL, 0, 256);
  top = 0.0f;
  for (uint32_t i = LEN / 2; i < LEN; i++) {
    top = fabsf(g_x[2 * i]) > top ? fabsf(g_x[2 * i]) : top;
  }
  DAW_TEST_ASSERT(fabsf(top - 0.375f) < 0.005f,
                  "root half wet: 0.25 -> (0.25 + sqrt 0.25) / 2 (%.4f)",
                  (double)top);
  drop(sat, st);
}

static void test_reverb(void) {
  const DAW_DEVICE_TYPE *t = &daw_reverb_type;
  void *st = inst(t, (const float[]){REV_MIX, 0, -1});
  noise(g_x, LEN, 8);
  memcpy(g_y, g_x, sizeof(g_x));
  run(t, st, g_x, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(memcmp(g_x, g_y, sizeof(g_x)) == 0,
                  "dry/wet 0: the input as it was");
  drop(t, st);
  st =
      inst(t, (const float[]){REV_MIX, 100, REV_DECAY, 1, REV_PREDELAY, 0, -1});
  impulse(g_x, LEN);
  run(t, st, g_x, LEN, NULL, 0, 256);
  double early = 0.0, late = 0.0;
  for (uint32_t i = RATE / 10; i < RATE / 5; i++) {
    early += (double)g_x[2 * i] * g_x[2 * i];
  }
  for (uint32_t i = RATE * 4 / 10; i < RATE / 2; i++) {
    late += (double)g_x[2 * i] * g_x[2 * i];
  }
  const double drop_db = 10.0 * log10(early / late);
  DAW_TEST_ASSERT(fabs(drop_db - 18.0) < 4.0,
                  "a 1 s decay: about 18 dB over 0.3 s (%.1f)", drop_db);
  DAW_TEST_ASSERT(t->tail(st) == RATE, "its tail: the decay (%u)", t->tail(st));
  drop(t, st);
}

/* delay, chorus, saturator and reverb in a row, every knob moving: the
 * same bits in blocks of 1024, 333 and 7 */
static void test_time_blocks(void) {
  const DAW_DEVICE_TYPE *ts[4] = {&daw_delay_type, &daw_chorus_type,
                                  &daw_saturator_type, &daw_reverb_type};
  const CHANGE ch[4][3] = {
      {{2000, DLY_DIV_L, 3}, {9000, DLY_FREQ, 3000}, {15000, DLY_FEEDBACK, 70}},
      {{3000, CHO_RATE, 3}, {8000, CHO_DEPTH, 5}, {16000, CHO_FEEDBACK, 50}},
      {{4000, SAT_DRIVE, 20}, {9000, SAT_CURVE, 2}, {17000, SAT_MIX, 40}},
      {{5000, REV_SIZE, 150}, {10000, REV_DECAY, 8}, {18000, REV_MIX, 60}}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};
  for (int k = 0; k < 3; k++) {
    noise(g_x, LEN, 12);
    for (int d = 0; d < 4; d++) {
      void *st = inst(ts[d], NULL);
      run(ts[d], st, g_x, LEN, ch[d], 3, blocks[k]);
      drop(ts[d], st);
    }
    h[k] = fnv(g_x, LEN * 2);
  }
  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "four in a row, blocks of 1024, 333 and 7: the same bits");
  DAW_TEST_ASSERT(h[0] == TIME_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* the delay shorter than its chunks (1 ms, 48 frames, gliding to 4 and
 * back), ping-pong, the band on and moving: a chunk shortened to the
 * shortest time, the bits of a frame at a time (the hash: before chunks,
 * session 263) */
#define SHORT_DELAY_HASH 0xbe620ea089fecd51ull

static void test_delay_short(void) {
  const DAW_DEVICE_TYPE *t = &daw_delay_type;
  const CHANGE ch[] = {{3000, DLY_MS_L, 4},
                       {5000, DLY_FREQ, 4000},
                       {9000, DLY_MS_L, 1},
                       {9500, DLY_PINGPONG, 0},
                       {12000, DLY_MS_R, 1.5f}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};
  for (int k = 0; k < 3; k++) {
    noise(g_x, LEN, 5);
    void *st =
        inst(t, (const float[]){DLY_SYNC, 0, DLY_MS_L, 1, DLY_MS_R, 2, DLY_LINK,
                                0, DLY_PINGPONG, 1, DLY_FEEDBACK, 80,
                                DLY_FILTER, 1, DLY_MIX, 70, -1});
    run(t, st, g_x, LEN, ch, 5, blocks[k]);
    drop(t, st);
    h[k] = fnv(g_x, LEN * 2);
  }
  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "shorter than a chunk, gliding: blocks of 1024, 333 and 7 "
                  "the same bits");
  DAW_TEST_ASSERT(h[0] == SHORT_DELAY_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.disperser, daw.multiband (d10b, d10c) ------------------------ */

#define BANDS_RENDER_HASH 0x6084cb10b0b3f67aull

/* the disperser: a sine's level kept at full wet; a click smeared (its
 * energy's centre late, more with more stages); half wet a mix */
static void test_disperser(void) {
  const DAW_DEVICE_TYPE *t = &daw_disperser_type;
  const float set[] = {DIS_AMOUNT, 64, DIS_PINCH, 3, -1};
  void *st = inst(t, set);
  sine(g_x, LEN, 700.0, 0.25f);
  run(t, st, g_x, LEN, NULL, 0, 512);
  drop(t, st);
  const double lv = db(level(g_x, LEN / 2, LEN) / 0.25);
  DAW_TEST_ASSERT(fabs(lv) < 0.01, "64 stages: a sine's level kept (%.4f dB)",
                  lv);
  double centre[2];
  for (int k = 0; k < 2; k++) {
    const float s2[] = {DIS_AMOUNT, k ? 64.0f : 16.0f, DIS_PINCH, 3, -1};
    st = inst(t, s2);
    memset(g_x, 0, sizeof g_x);
    g_x[0] = g_x[1] = 1.0f;
    run(t, st, g_x, LEN, NULL, 0, 512);
    drop(t, st);
    double e = 0.0, m = 0.0;
    for (uint32_t i = 0; i < LEN; i++) {
      e += (double)g_x[2 * i] * g_x[2 * i];
      m += (double)i * g_x[2 * i] * g_x[2 * i];
    }
    centre[k] = m / e;
  }
  DAW_TEST_ASSERT(centre[0] > 20.0 && fabs(centre[1] / centre[0] - 4.0) < 0.2,
                  "a click smeared: its centre %.0f frames late at 16 stages, "
                  "%.0f at 64",
                  centre[0], centre[1]);
  st = inst(t, set);
  const DAW_DEVICE_TYPE *tt = t;
  DAW_TEST_ASSERT(tt->tail(st) > (uint32_t)centre[1],
                  "its tail (%u) past the smear's centre", tt->tail(st));
  drop(t, st);
}

/* a band set to pull a steady level: above -20 at 4:1, below -40 at 4:1 */
static double mb_gain(int band, double hz, float amp) {
  const DAW_DEVICE_TYPE *t = &daw_multiband_type;
  const float set[] = {(float)daw_mb_param(band, MB_ABOVE),
                       -20,
                       (float)daw_mb_param(band, MB_ABOVE_RATIO),
                       4,
                       (float)daw_mb_param(band, MB_BELOW),
                       -40,
                       (float)daw_mb_param(band, MB_BELOW_RATIO),
                       4,
                       MB_DETECTOR,
                       1,
                       -1};
  void *st = inst(t, set);
  sine(g_x, LEN, hz, amp);
  run(t, st, g_x, LEN, NULL, 0, 512);
  drop(t, st);
  return db(level(g_x, LEN / 2, LEN) / amp);
}

static void test_multiband(void) {
  /* at its defaults: nothing but the crossover's phase -- flat */
  double worst = 0.0;
  const double HZ[] = {50, 120, 600, 2500, 9000};
  for (int k = 0; k < 5; k++) {
    void *st = inst(&daw_multiband_type, NULL);
    sine(g_x, LEN, HZ[k], 0.25f);
    run(&daw_multiband_type, st, g_x, LEN, NULL, 0, 512);
    drop(&daw_multiband_type, st);
    const double d = fabs(db(level(g_x, LEN / 2, LEN) / 0.25));
    worst = d > worst ? d : worst;
  }
  DAW_TEST_ASSERT(worst < 0.01, "its defaults: flat (%.4f dB at worst)", worst);
  /* 600 Hz, the middle band set: -10 dBFS pulled down (RMS -13: 7 over
   * at 4:1, -5.25), -50 pulled up (-53 RMS: 13 under, +9.75); the low
   * band set instead: the middle nearly untouched (the sine's leak into
   * the low band, ~-45 dB under, is lifted by its upward ratio) */
  const double down = mb_gain(1, 600.0, from_db(-10)),
               up = mb_gain(1, 600.0, from_db(-50)),
               other = mb_gain(0, 600.0, from_db(-10));
  DAW_TEST_ASSERT(fabs(down + 5.25) < 0.3 && fabs(up - 9.75) < 0.3 &&
                      fabs(other) < 0.3,
                  "the middle: -10 dBFS %.2f dB, -50 %+.2f dB; the low band "
                  "set, the middle %.2f",
                  down, up, other);
  /* amount 0: no effect whatever the ratios */
  const float none[] = {(float)daw_mb_param(1, MB_ABOVE),
                        -40,
                        (float)daw_mb_param(1, MB_ABOVE_RATIO),
                        100,
                        MB_AMOUNT,
                        0,
                        -1};
  void *st = inst(&daw_multiband_type, none);
  sine(g_x, LEN, 600.0, 0.25f);
  run(&daw_multiband_type, st, g_x, LEN, NULL, 0, 512);
  drop(&daw_multiband_type, st);
  DAW_TEST_ASSERT(fabs(db(level(g_x, LEN / 2, LEN) / 0.25)) < 0.01,
                  "amount 0: untouched");
}

/* --- daw.dynamics (v4c) ---------------------------------------------- */

#define UPDOWN_RENDER_HASH 0x62091c318dd1cb92ull

/* a sine of amp at 600 Hz through daw.dynamics set by its (index,
 * value) pairs (RMS, no knee unless they say), its level after vs before
 * (dB) */
static double ud_gain_n(const float *set, size_t n, float amp) {
  const DAW_DEVICE_TYPE *t = &daw_updown_type;
  void *st = inst(t, (const float[]){UD_KNEE, 0, UD_DETECTOR, 1, -1});
  for (size_t i = 0; i + 1 < n; i += 2) {
    t->set_param(st, (uint32_t)set[i], set[i + 1]);
  }
  sine(g_x, LEN, 600.0, amp);
  run(t, st, g_x, LEN, NULL, 0, 512);
  drop(t, st);
  return db(level(g_x, LEN / 2, LEN) / amp);
}
#define UD_GAIN(amp, ...)                                                      \
  ud_gain_n((const float[]){__VA_ARGS__},                                      \
            sizeof((const float[]){__VA_ARGS__}) / sizeof(float), amp)

static void test_updown(void) {
  DAW_TEST_ASSERT(fabs(UD_GAIN(0.25f, UD_IN, 0)) < 1e-4,
                  "its defaults: untouched");
  /* above -20 at 4:1, below -40 at 1:4 (expanding): -10 dBFS (RMS -13, 7
   * over) -5.25, -50 (RMS -53, 13 under, slope 4) -39 */
  const float both[] = {UD_HIGH, -20,          UD_HIGH_RATIO, 4, UD_LOW,
                        -40,     UD_LOW_RATIO, 0.25f,         -1};
  const double down = ud_gain_n(both, sizeof both / sizeof *both, from_db(-10)),
               exp = ud_gain_n(both, sizeof both / sizeof *both, from_db(-50)),
               mid = ud_gain_n(both, sizeof both / sizeof *both, from_db(-27));
  DAW_TEST_ASSERT(
      fabs(down + 5.25) < 0.05 && fabs(exp + 39.0) < 0.1 && fabs(mid) < 0.01,
      "-10 dBFS %.2f dB, -50 %.2f dB, -27 between %.3f", down, exp, mid);
  /* upward below at 4:1: -50 lifted 9.75; at the top (infinity) held at
   * -40 -- +13, the floor of -80 never reached */
  const double up = UD_GAIN(from_db(-50), UD_LOW, -40, UD_LOW_RATIO, 4);
  const double held =
      UD_GAIN(from_db(-50), UD_LOW, -40, UD_LOW_RATIO, DAW_UPDOWN_RATIO_MAX);
  DAW_TEST_ASSERT(fabs(up - 9.75) < 0.05 && fabs(held - 13.0) < 0.05,
                  "upward: %+.2f dB at 4:1, %+.2f at infinity", up, held);
  /* in +6 into the 4:1 above: -16 dBFS keys as -10 (-5.25), out -3 */
  const double gains = UD_GAIN(from_db(-16), UD_HIGH, -20, UD_HIGH_RATIO, 4,
                               UD_IN, 6, UD_OUT, -3);
  DAW_TEST_ASSERT(fabs(gains - (6 - 5.25 - 3)) < 0.05, "in +6, out -3: %.2f dB",
                  gains);
  /* half wet: the dry (the input as it came) with the wet */
  const double half =
      UD_GAIN(from_db(-10), UD_HIGH, -20, UD_HIGH_RATIO, 4, UD_MIX, 50);
  const double want = db(0.5 + 0.5 * from_db(-5.25));
  DAW_TEST_ASSERT(fabs(half - want) < 0.05, "half wet: %.2f dB (%.2f)", half,
                  want);
  /* a 10 dB knee at -20, infinity above: a level at the threshold a
   * quarter of the line's 5 dB down */
  const double knee = UD_GAIN(from_db(-17), UD_HIGH, -20, UD_HIGH_RATIO,
                              DAW_UPDOWN_RATIO_MAX, UD_KNEE, 10);
  DAW_TEST_ASSERT(fabs(knee + 1.25) < 0.05, "the knee: %.2f dB", knee);
}

static void test_updown_blocks(void) {
  const DAW_DEVICE_TYPE *t = &daw_updown_type;
  const float set[] = {
      UD_HIGH, -24,       UD_HIGH_RATIO, 8,          UD_LOW, -36, UD_LOW_RATIO,
      3,       UD_ATTACK, 0.5f,          UD_RELEASE, 40,     -1};
  const CHANGE ch[3] = {
      {3000, UD_IN, 4}, {8000, UD_LOW_RATIO, 0.3f}, {16000, UD_MIX, 60}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};
  for (int k = 0; k < 3; k++) {
    noise(g_x, LEN, 23);
    void *st = inst(t, set);
    run(t, st, g_x, LEN, ch, 3, blocks[k]);
    drop(t, st);
    h[k] = fnv(g_x, LEN * 2);
  }
  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "blocks of 1024, 333 and 7: the same bits");
  DAW_TEST_ASSERT(h[0] == UPDOWN_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

static void test_bands_blocks(void) {
  const DAW_DEVICE_TYPE *ts[2] = {&daw_disperser_type, &daw_multiband_type};
  const CHANGE ch[2][3] = {
      {{2000, DIS_FREQ, 300}, {9000, DIS_AMOUNT, 90}, {15000, DIS_SPREAD, 3}},
      {{3000, MB_LOW_SPLIT, 300},
       {8000, MB_BAND0 + MB_BAND_N + MB_ABOVE, -30},
       {16000, MB_BAND0 + 2 * MB_BAND_N + MB_OUT, 6}}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};
  for (int k = 0; k < 3; k++) {
    noise(g_x, LEN, 21);
    for (int d = 0; d < 2; d++) {
      void *st = inst(ts[d], NULL);
      run(ts[d], st, g_x, LEN, ch[d], 3, blocks[k]);
      drop(ts[d], st);
    }
    h[k] = fnv(g_x, LEN * 2);
  }
  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "both in a row, blocks of 1024, 333 and 7: the same bits");
  DAW_TEST_ASSERT(h[0] == BANDS_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.utility (v1) --------------------------------------------------- */

#define UTILITY_RENDER_HASH 0x245fd0b9d1e8a7beull

/* channel c's level over [from, to), as a sine's amplitude */
static double level_ch(const float *x, int c, uint32_t from, uint32_t to) {
  double s = 0.0;
  for (uint32_t i = from; i < to; i++) {
    s += (double)x[2 * i + c] * x[2 * i + c];
  }
  return sqrt(2.0 * s / (to - from));
}

/* g_x (noise) through a Utility set so, into g_x; g_y keeps the input */
static void ut_noise(const float *set) {
  noise(g_x, LEN, 9);
  memcpy(g_y, g_x, sizeof g_x);
  void *st = inst(&daw_utility_type, set);
  run(&daw_utility_type, st, g_x, LEN, NULL, 0, 512);
  drop(&daw_utility_type, st);
}

/* the largest |out - (cl l + cr r)| on channel c: a stage's matrix */
static double ut_off(int c, float cl, float cr) {
  double worst = 0.0;
  for (uint32_t i = 0; i < LEN; i++) {
    const double want = cl * g_y[2 * i] + cr * g_y[2 * i + 1];
    const double d = fabs(g_x[2 * i + c] - want);
    worst = d > worst ? d : worst;
  }
  return worst;
}

static void test_utility(void) {
  ut_noise(NULL);
  DAW_TEST_ASSERT(memcmp(g_x, g_y, sizeof g_x) == 0,
                  "its defaults: the input to the bit");
  /* the input's channels and phase */
  ut_noise((const float[]){UT_CHANNEL, UT_LEFT, -1});
  DAW_TEST_ASSERT(ut_off(0, 1, 0) == 0 && ut_off(1, 1, 0) == 0,
                  "left: the left on both");
  ut_noise((const float[]){UT_CHANNEL, UT_RIGHT, -1});
  DAW_TEST_ASSERT(ut_off(0, 0, 1) == 0 && ut_off(1, 0, 1) == 0,
                  "right: the right on both");
  ut_noise((const float[]){UT_CHANNEL, UT_SWAP, UT_PHASE_L, 1, -1});
  DAW_TEST_ASSERT(ut_off(0, 0, -1) == 0 && ut_off(1, 1, 0) == 0,
                  "swapped, the left's phase turned: -right, left");
  /* the width */
  ut_noise((const float[]){UT_WIDTH, 0, -1});
  DAW_TEST_ASSERT(ut_off(0, 0.5f, 0.5f) < 1e-7 && ut_off(1, 0.5f, 0.5f) < 1e-7,
                  "width 0: the mid on both");
  ut_noise((const float[]){UT_MONO, 1, UT_WIDTH, 300, -1});
  DAW_TEST_ASSERT(ut_off(0, 0.5f, 0.5f) < 1e-7 && ut_off(1, 0.5f, 0.5f) < 1e-7,
                  "mono, whatever the width");
  ut_noise((const float[]){UT_WIDTH, 200, -1});
  DAW_TEST_ASSERT(ut_off(0, 1.5f, -0.5f) < 1e-6 &&
                      ut_off(1, -0.5f, 1.5f) < 1e-6,
                  "width 200 %%: the side doubled");
  ut_noise((const float[]){UT_WIDTH_MODE, 1, UT_MID_SIDE, 100, -1});
  DAW_TEST_ASSERT(ut_off(0, 0.5f, -0.5f) < 1e-7 &&
                      ut_off(1, -0.5f, 0.5f) < 1e-7,
                  "mid / side at 100: the side alone");
  ut_noise((const float[]){UT_WIDTH_MODE, 1, UT_MID_SIDE, -50, -1});
  DAW_TEST_ASSERT(ut_off(0, 0.75f, 0.25f) < 1e-7 &&
                      ut_off(1, 0.25f, 0.75f) < 1e-7,
                  "mid / side at -50: the side halved");
  /* the output */
  ut_noise((const float[]){UT_GAIN, -6, -1});
  const float g6 = from_db(-6);
  DAW_TEST_ASSERT(ut_off(0, g6, 0) < 1e-6 && ut_off(1, 0, g6) < 1e-6,
                  "gain -6 dB");
  ut_noise((const float[]){UT_BALANCE, 1, -1});
  DAW_TEST_ASSERT(ut_off(0, 0, 0) < 1e-7 && ut_off(1, 0, 1) < 1e-6,
                  "balance right: the left gone, the right unity");
  ut_noise((const float[]){UT_GAIN, DAW_UTILITY_FLOOR_DB, -1});
  DAW_TEST_ASSERT(ut_off(0, 0, 0) == 0 && ut_off(1, 0, 0) == 0,
                  "the gain's floor: silence");
  ut_noise((const float[]){UT_MUTE, 1, UT_GAIN, 12, -1});
  DAW_TEST_ASSERT(ut_off(0, 0, 0) == 0 && ut_off(1, 0, 0) == 0, "muted");
  /* bass mono: a sine on the left alone -- below the frequency both
   * sides carry half of it, above it stays on the left */
  double lo[2] = {0, 0}, hi[2] = {0, 0};
  for (int k = 0; k < 2; k++) {
    void *st = inst(&daw_utility_type, (const float[]){UT_BASS_MONO, 1, -1});
    sine(g_x, LEN, k ? 3000.0 : 40.0, 0.25f);
    for (uint32_t i = 0; i < LEN; i++) {
      g_x[2 * i + 1] = 0.0f;
    }
    run(&daw_utility_type, st, g_x, LEN, NULL, 0, 512);
    drop(&daw_utility_type, st);
    double *d = k ? hi : lo;
    d[0] = db(level_ch(g_x, 0, LEN / 2, LEN) / 0.25);
    d[1] = db(level_ch(g_x, 1, LEN / 2, LEN) / 0.25);
  }
  DAW_TEST_ASSERT(fabs(lo[0] + 6.02) < 0.3 && fabs(lo[1] + 6.02) < 0.3,
                  "bass mono, 40 Hz on the left: %.2f / %.2f dB", lo[0], lo[1]);
  DAW_TEST_ASSERT(fabs(hi[0]) < 0.1 && hi[1] < -40.0,
                  "bass mono, 3 kHz on the left: %.2f / %.2f dB", hi[0], hi[1]);
  /* the DC filter: an offset gone */
  void *st = inst(&daw_utility_type, (const float[]){UT_DC, 1, -1});
  sine(g_x, LEN, 1000.0, 0.25f);
  for (uint32_t i = 0; i < 2 * LEN; i++) {
    g_x[i] += 0.5f;
  }
  run(&daw_utility_type, st, g_x, LEN, NULL, 0, 512);
  drop(&daw_utility_type, st);
  double mean = 0.0;
  uint32_t frames = 0;
  for (uint32_t i = LEN / 2; i < LEN; i++, frames++) {
    mean += g_x[2 * i];
  }
  mean /= frames;
  DAW_TEST_ASSERT(fabs(mean) < 1e-3, "dc: the offset gone (%.5f left)", mean);
  /* a mute and a phase flip automated glide: no step larger than the
   * sine's own */
  const CHANGE flips[2] = {{10000, UT_MUTE, 1}, {20000, UT_PHASE_L, 1}};
  st = inst(&daw_utility_type, NULL);
  sine(g_x, LEN, 100.0, 0.5f);
  run(&daw_utility_type, st, g_x, LEN, flips, 2, 512);
  drop(&daw_utility_type, st);
  double step = 0.0;
  for (uint32_t i = 1; i < LEN; i++) {
    const double d = fabs(g_x[2 * i] - g_x[2 * i - 2]);
    step = d > step ? d : step;
  }
  const double own = 0.5 * 2.0 * 3.141592653589793 * 100.0 / RATE;
  DAW_TEST_ASSERT(step < 1.1 * own,
                  "muted while playing: steps %.5f, the "
                  "sine's %.5f",
                  step, own);
}

static void test_utility_blocks(void) {
  const CHANGE ch[6] = {{1500, UT_WIDTH, 250},     {4000, UT_BASS_MONO, 1},
                        {6000, UT_BASS_FREQ, 400}, {9000, UT_CHANNEL, UT_SWAP},
                        {12000, UT_DC, 1},         {15000, UT_GAIN, -12}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};
  for (int k = 0; k < 3; k++) {
    noise(g_x, LEN, 33);
    void *st = inst(&daw_utility_type, NULL);
    run(&daw_utility_type, st, g_x, LEN, ch, 6, blocks[k]);
    drop(&daw_utility_type, st);
    h[k] = fnv(g_x, LEN * 2);
  }
  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "blocks of 1024, 333 and 7: the same bits");
  DAW_TEST_ASSERT(h[0] == UTILITY_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

int main(void) {
  printf("fx_test\n");
  int before = atomic_load(&daw_rt_violations);
  test_eq_flat();
  test_eq_bands();
  test_eq_glide();
  test_eq_blocks();
  test_comp();
  test_sidechain();
  test_lookahead();
  test_dyn_blocks();
  test_delay();
  test_delay_short();
  test_chorus_and_saturator();
  test_reverb();
  test_time_blocks();
  test_disperser();
  test_multiband();
  test_bands_blocks();
  test_updown();
  test_updown_blocks();
  test_utility();
  test_utility_blocks();
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "the realtime side allocated and locked nothing");
  return daw_test_summary();
}
