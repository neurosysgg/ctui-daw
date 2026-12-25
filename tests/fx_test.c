/* The effects (d2f): daw.eq8 -- its bands against the curve it draws,
 * scale and output, gliding without steps, the same bits at any block
 * size; the dynamics -- the compressor's curve, makeup and mix, a
 * sidechain on its aux bus, listen, lookahead's latency; the gate; the
 * limiter's ceiling; the delay's repeats (ms, synced, ping-pong), the
 * chorus, the ensemble's voices, the saturator's curves, the reverb's
 * tail; the Utility's
 * stages (v1) -- the realtime side under rt_guard throughout. */

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/effects/bitcrush.h"
#include "engine/effects/duck.h"
#include "engine/effects/dynamics.h"
#include "engine/effects/effects.h"
#include "engine/effects/ensemble.h"
#include "engine/effects/eq3.h"
#include "engine/effects/eq8.h"
#include "engine/effects/graphiceq.h"
#include "engine/effects/imager.h"
#include "engine/effects/maximizer.h"
#include "engine/effects/mbdynamics.h"
#include "engine/effects/multiband.h"
#include "engine/effects/multifx.h"
#include "engine/effects/phaser.h"
#include "engine/effects/pitchshift.h"
#include "engine/effects/receive.h"
#include "engine/effects/reverb.h"
#include "engine/effects/reverser.h"
#include "engine/effects/shifter.h"
#include "engine/effects/transient.h"
#include "engine/effects/updown.h"
#include "engine/effects/utility.h"
#include "engine/effects/vintagecomp.h"
#include "engine/hash.h"
#include "rt_guard.h"

#define RATE 48000
#define LEN (RATE / 2)

/* an instance of `type` at its defaults, then the overrides (index, value
 * pairs, ending at -1) set the UI side's way, before it plays */
static void *inst(const DAW_DEVICE_TYPE *type, const float *set) {
  DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, NULL, NULL, NULL};
  void *state = calloc(1, type->size(&setup));

  type->init(state, &setup, NULL);
  for (uint32_t i = 0; i < type->n_params; i++) {
    type->set_param(state, i, type->params[i].def);
  }

  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    type->set_param(state, (uint32_t)set[i], set[i + 1]);
  }

  return state;
}

static void drop(const DAW_DEVICE_TYPE *type, void *state) {
  if (type->fini) {
    type->fini(state);
  }

  free(state);
}

typedef struct {
  uint32_t frame, param;
  float value;
} CHANGE;

static DAW_TRANSPORT g_tr = {RATE, 1, 0, 0.0, 120.0, 4, 0, 0,
                             0,    0, 4, 0.0, NULL,  0, 0};

/* io (stereo, in place) in blocks of block, the changes at their frames,
 * under rt_guard; aux (NULL: unrouted) on the sidechain bus */
static void run_aux(const DAW_DEVICE_TYPE *type, void *state, float *io,
                    float *aux, uint32_t frames, const CHANGE *change,
                    int count, uint32_t block) {
  DAW_PARAM_AT params[64];
  int next = 0;

  for (uint32_t at = 0; at < frames;) {
    uint32_t part = frames - at < block ? frames - at : block;
    uint32_t param_count = 0;

    for (; next < count && change[next].frame < at + part; next++) {
      params[param_count++] = (DAW_PARAM_AT){
          change[next].frame - at, change[next].param, change[next].value};
    }

    float *x = io + 2 * (size_t)at;
    DAW_BUS in[2] = {{x, 2, 1, 0},
                     {aux ? aux + 2 * (size_t)at : NULL, 2, aux != NULL, 0}};
    DAW_BUS out[1] = {{x, 2, 1, 0}};
    DAW_PROCESS proc = {x, part, NULL, 0,    params, param_count, &g_tr, in,
                        2, out,  1,    NULL, NULL,   0,           NULL};

    daw_rt_guarded = 1;
    type->process(state, &proc);
    daw_rt_guarded = 0;
    at += part;
  }
}

static void run(const DAW_DEVICE_TYPE *type, void *state, float *io,
                uint32_t frames, const CHANGE *change, int count,
                uint32_t block) {
  run_aux(type, state, io, NULL, frames, change, count, block);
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

static double db(double gain) { return 20.0 * log10(gain); }

static uint64_t fnv(const float *x, size_t count) {
  return daw_fnv(DAW_FNV_BASIS, x, count * sizeof(float));
}

/* --- daw.eq8 ----------------------------------------------------------- */

#define EQ_RENDER_HASH 0xd766a33c838ad394ull

static float g_sound[LEN * 2], g_other[LEN * 2];

/* a sine at hz through an eq8 set so: its gain in dB, and the curve's */
static double eq_gain(const float *set, double hz, double *curve) {
  const DAW_DEVICE_TYPE *type = &daw_eq8_type;
  void *state = inst(type, set);

  sine(g_sound, LEN, hz, 0.25f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  float params[EQ8_PARAMS];

  for (uint32_t i = 0; i < EQ8_PARAMS; i++) {
    params[i] = type->params[i].def;
  }

  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    params[(int)set[i]] = set[i + 1];
  }

  *curve = db(daw_eq8_curve(params, (float)hz, RATE));
  drop(type, state);
  return db(level(g_sound, LEN / 2, LEN) / 0.25);
}

static void test_eq_flat(void) {
  const DAW_DEVICE_TYPE *type = &daw_eq8_type;
  void *state = inst(type, NULL);

  noise(g_sound, LEN, 9);
  memcpy(g_other, g_sound, sizeof(g_sound));
  run(type, state, g_sound, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(memcmp(g_sound, g_other, sizeof(g_sound)) == 0,
                  "at its defaults it passes the input as it is, to the bit");
  drop(type, state);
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
  double gain = eq_gain(bell, 1000, &c);

  DAW_TEST_ASSERT(fabs(gain - 12.0) < 0.05 && fabs(c - gain) < 0.05,
                  "band 4 at +12 dB, 1 kHz: %.2f dB (its curve %.2f)", gain, c);
  gain = eq_gain(bell, 100, &c);
  DAW_TEST_ASSERT(fabs(gain) < 0.3 && fabs(c - gain) < 0.05,
                  "  ... and flat-ish at 100 Hz: %.2f dB", gain);
  const float flip[] = {EQ8_BAND(3) + EQ8_FREQ,
                        1000,
                        EQ8_BAND(3) + EQ8_GAIN,
                        12,
                        EQ8_SCALE,
                        -100,
                        -1};

  gain = eq_gain(flip, 1000, &c);
  DAW_TEST_ASSERT(fabs(gain + 12.0) < 0.05 && fabs(c - gain) < 0.05,
                  "scale -100 %% turns it into a cut: %.2f dB", gain);
  const float off[] = {EQ8_BAND(3) + EQ8_FREQ,
                       1000,
                       EQ8_BAND(3) + EQ8_GAIN,
                       12,
                       EQ8_BAND(3) + EQ8_ON,
                       0,
                       EQ8_OUTPUT,
                       -6,
                       -1};

  gain = eq_gain(off, 1000, &c);
  DAW_TEST_ASSERT(fabs(gain + 6.0) < 0.01 && fabs(c - gain) < 0.01,
                  "the band off, the output at -6 dB: %.2f dB", gain);
  const float cut[] = {EQ8_BAND(0) + EQ8_ON, 1, EQ8_BAND(0) + EQ8_FREQ, 200,
                       -1};

  gain = eq_gain(cut, 50, &c);
  DAW_TEST_ASSERT(gain < -90.0 && fabs(c - gain) < 1.0,
                  "band 1's 48 dB cut at 200 Hz: 50 Hz at %.1f dB", gain);
  gain = eq_gain(cut, 2000, &c);
  DAW_TEST_ASSERT(fabs(gain) < 0.01, "  ... 2 kHz untouched: %.3f dB", gain);
}

/* the gain moved while it plays: it glides, no step from one frame to
 * the next bigger than the signal's own */
static void test_eq_glide(void) {
  const DAW_DEVICE_TYPE *type = &daw_eq8_type;
  void *state = inst(type, (const float[]){EQ8_BAND(3) + EQ8_FREQ, 100, -1});
  sine(g_sound, LEN, 100, 0.25f);
  const CHANGE changes[] = {{RATE / 10, EQ8_BAND(3) + EQ8_GAIN, 15},
                            {RATE / 5, EQ8_OUTPUT, -24}};
  run(type, state, g_sound, LEN, changes, 2, 256);
  float worst = 0.0f;

  for (uint32_t i = 1; i < LEN; i++) {
    float diff = fabsf(g_sound[2 * i] - g_sound[2 * i - 2]);
    worst = diff > worst ? diff : worst;
  }

  /* a 100 Hz sine at 0.25 moves 0.0033 a frame; +15 dB, 5.6x that */
  DAW_TEST_ASSERT(worst < 0.0033f * 5.7f, "no steps: %.4f a frame at most",
                  (double)worst);
  double db_at = db(level(g_sound, LEN - RATE / 10, LEN) / 0.25);

  DAW_TEST_ASSERT(fabs(db_at - (15.0 - 24.0)) < 0.1,
                  "where it glid to: %.2f dB (+15 - 24)", db_at);
  drop(type, state);
}

/* every band moving over noise: the same bits in blocks of 1024, 333 and
 * 7 */
static void test_eq_blocks(void) {
  const DAW_DEVICE_TYPE *type = &daw_eq8_type;
  const float set[] = {EQ8_BAND(0) + EQ8_ON,
                       1,
                       EQ8_BAND(7) + EQ8_ON,
                       1,
                       EQ8_BAND(4) + EQ8_GAIN,
                       -6,
                       -1};
  CHANGE changes[EQ8_BANDS * 2 + 1];
  int count = 0;

  for (int b = 0; b < EQ8_BANDS; b++) {
    changes[count++] = (CHANGE){1000u + 1500u * b, EQ8_BAND(b) + EQ8_FREQ,
                                300.0f + 900.0f * b};
    changes[count++] =
        (CHANGE){1700u + 1500u * b, EQ8_BAND(b) + EQ8_GAIN, 9.0f - b};
  }

  changes[count++] = (CHANGE){20000, EQ8_SCALE, 50};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    void *state = inst(type, set);
    noise(g_sound, LEN, 5);
    run(type, state, g_sound, LEN, changes, count, blocks[k]);
    h[k] = fnv(g_sound, LEN * 2);
    drop(type, state);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "blocks of 1024, 333 and 7: the same bits");
  DAW_TEST_ASSERT(h[0] == EQ_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- the dynamics ------------------------------------------------------ */

#define DYN_RENDER_HASH 0x39b07490f57bde12ull

static float g_key[LEN * 2];

/* the level (dB) a compressor set so brings a square at in_db to */
static double comp_out(const float *set, double in_db) {
  const DAW_DEVICE_TYPE *type = &daw_compressor_type;
  void *state = inst(type, set);

  square(g_sound, LEN, from_db(in_db));
  run(type, state, g_sound, LEN, NULL, 0, 256);
  drop(type, state);

  return db(fabs(g_sound[2 * (LEN - 1)]));
}

static void test_comp(void) {
  const float base[] = {COMP_THRESHOLD, -20, COMP_RATIO, 4, COMP_KNEE, 0,
                        COMP_ATTACK,    1,   -1};
  double out = comp_out(base, -8);
  DAW_TEST_ASSERT(fabs(out + 17.0) < 0.02, "4:1 at -20: -8 dB in, %.2f out",
                  out);
  const float up[] = {COMP_THRESHOLD, -20, COMP_RATIO,  4, COMP_KNEE, 0,
                      COMP_ATTACK,    1,   COMP_MAKEUP, 9, -1};

  out = comp_out(up, -8);
  DAW_TEST_ASSERT(fabs(out + 8.0) < 0.02, "makeup +9: back to %.2f", out);
  const float half[] = {COMP_THRESHOLD, -20, COMP_RATIO, 4,  COMP_KNEE, 0,
                        COMP_ATTACK,    1,   COMP_MIX,   50, -1};
  out = comp_out(half, -8);
  const double want = -8.0 + db(0.5 + 0.5 * pow(10.0, -9.0 / 20.0));
  DAW_TEST_ASSERT(fabs(out - want) < 0.02, "mix 50 %%: %.2f (want %.2f)", out,
                  want);
  const float inf[] = {COMP_THRESHOLD, -20, COMP_RATIO, 100, COMP_KNEE, 0,
                       COMP_ATTACK,    1,   -1};

  out = comp_out(inf, -2);
  DAW_TEST_ASSERT(fabs(out + 20.0) < 0.02, "the ratio's top is infinity: %.2f",
                  out);
}

/* a quiet sine, a loud square keying it on the sidechain */
static void test_sidechain(void) {
  const DAW_DEVICE_TYPE *type = &daw_compressor_type;
  const float set[] = {COMP_THRESHOLD, -20, COMP_RATIO, 4, COMP_KNEE, 0,
                       COMP_ATTACK,    1,   -1};
  void *state = inst(type, set);

  sine(g_sound, LEN, 440, from_db(-30));
  square(g_key, LEN, 1.0f);
  run_aux(type, state, g_sound, g_key, LEN, NULL, 0, 256);
  double out = db(level(g_sound, LEN / 2, LEN)) + 30.0;

  DAW_TEST_ASSERT(fabs(out + 15.0) < 0.05,
                  "keyed 20 dB over by the sidechain: %.2f dB", out);
  DAW_TEST_ASSERT(daw_dynamics_reduction(type, state) < -14.9f,
                  "  ... its meter: %.2f dB",
                  (double)daw_dynamics_reduction(type, state));
  drop(type, state);
  state = inst(type, set);
  sine(g_sound, LEN, 440, from_db(-30));
  run(type, state, g_sound, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(fabs(db(level(g_sound, LEN / 2, LEN)) + 30.0) < 0.01,
                  "unrouted, its own input keys it: under the threshold");
  drop(type, state);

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
  state = inst(type, hear);
  sine(g_sound, LEN, 440, 0.1f);
  sine(g_key, LEN, 100, 0.5f);
  run_aux(type, state, g_sound, g_key, LEN, NULL, 0, 256);
  out = db(level(g_sound, LEN / 2, LEN) / 0.25);
  DAW_TEST_ASSERT(out < -50.0 && out > -70.0,
                  "listen: the key at -6 dB, 100 Hz under a 2 kHz high pass "
                  "(%.1f dB)",
                  out);
  drop(type, state);

  /* the gate keyed the same way: a hat's pattern opening a pad */
  const DAW_DEVICE_TYPE *gt = &daw_gate_type;
  state = inst(gt, (const float[]){GATE_THRESHOLD, -30, GATE_HOLD, 0,
                                   GATE_RELEASE, 5, -1});
  sine(g_sound, LEN, 440, 0.5f);
  memset(g_key, 0, sizeof(g_key));
  square(g_key, LEN / 4, 0.5f);
  run_aux(gt, state, g_sound, g_key, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(fabs(level(g_sound, LEN / 8, LEN / 4) - 0.5) < 0.001 &&
                      level(g_sound, LEN / 2, LEN) == 0.0,
                  "the gate: open while the key plays, then shut");
  drop(gt, state);
}

static void test_lookahead(void) {
  const DAW_DEVICE_TYPE *type = &daw_compressor_type;
  void *state =
      inst(type, (const float[]){COMP_LOOKAHEAD, 2, COMP_THRESHOLD, 0, -1});

  DAW_TEST_ASSERT(type->latency(state) == 480,
                  "10 ms of lookahead: 480 frames "
                  "of latency (%u)",
                  type->latency(state));
  noise(g_sound, LEN, 3);
  memcpy(g_other, g_sound, sizeof(g_sound));
  run(type, state, g_sound, LEN, NULL, 0, 100);
  DAW_TEST_ASSERT(
      memcmp(g_sound + 960, g_other, (LEN - 480) * 2 * sizeof(float)) == 0,
      "under its threshold: the input, 480 frames late");
  drop(type, state);

  const DAW_DEVICE_TYPE *lt = &daw_limiter_type;
  state = inst(lt, (const float[]){LIM_GAIN, 12, LIM_CEILING, -1, -1});
  DAW_TEST_ASSERT(lt->latency(state) == 144, "the limiter's 3 ms: 144 frames");
  noise(g_sound, LEN, 11);
  run(lt, state, g_sound, LEN, NULL, 0, 512);
  float worst = 0.0f;

  for (uint32_t i = 0; i < 2 * LEN; i++) {
    worst = fabsf(g_sound[i]) > worst ? fabsf(g_sound[i]) : worst;
  }

  DAW_TEST_ASSERT(worst <= from_db(-1) * 1.000001f && worst > from_db(-1.1),
                  "noise +12 dB into a -1 dB ceiling: %.5f at most",
                  (double)worst);
  DAW_TEST_ASSERT(daw_dynamics_reduction(lt, state) < -1.0f,
                  "  ... reducing (%.1f dB)",
                  (double)daw_dynamics_reduction(lt, state));
  drop(lt, state);

  /* Kilohearts' law (c-µdsp's LEVEL): 2 ms, 95 frames late; under the
   * ceiling the input; over it never past; the same bits in any blocks */
  state = inst(lt, (const float[]){LIM_LOOKAHEAD, 3, LIM_LAW, 1, -1});
  DAW_TEST_ASSERT(lt->latency(state) == 95, "level law, 2 ms: 95 frames late");
  noise(g_sound, LEN, 11);
  memcpy(g_other, g_sound, sizeof(g_sound));

  for (uint32_t i = 0; i < 2 * LEN; i++) {
    g_sound[i] *= 0.5f;
  }

  run(lt, state, g_sound, LEN, NULL, 0, 512);
  int same = 1;

  for (uint32_t i = 0; i < 2 * (LEN - 95); i++) {
    same &= g_sound[i + 190] == 0.5f * g_other[i];
  }

  DAW_TEST_ASSERT(same, "under the ceiling: the input, 95 frames late");
  drop(lt, state);
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};
  const CHANGE changes[] = {{9000, LIM_RELEASE, 5}, {15000, LIM_GAIN, 6}};

  for (int k = 0; k < 3; k++) {
    state = inst(lt, (const float[]){LIM_GAIN, 18, LIM_CEILING, -1,
                                     LIM_LOOKAHEAD, 3, LIM_LAW, 1, -1});
    noise(g_sound, LEN, 11);
    run(lt, state, g_sound, LEN, changes, 2, blocks[k]);
    drop(lt, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  worst = 0.0f;
  for (uint32_t i = 0; i < 2 * LEN; i++) {
    worst = fabsf(g_sound[i]) > worst ? fabsf(g_sound[i]) : worst;
  }

  DAW_TEST_ASSERT(worst <= from_db(-1) * 1.000001f && worst > from_db(-1.1),
                  "level law, noise +18 dB into -1 dB: %.5f at most",
                  (double)worst);
  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "level law, its knobs moving: blocks of 1024, 333, 7 the "
                  "same bits");
}

/* a compressor keyed from a sidechain, every knob moving: the same bits
 * in blocks of 1024, 333 and 7 */
static void test_dyn_blocks(void) {
  const DAW_DEVICE_TYPE *type = &daw_compressor_type;
  const float set[] = {
      COMP_LOOKAHEAD, 1, COMP_SC_FILTER, 1, COMP_DETECTOR, 1, -1};
  const CHANGE changes[] = {{3000, COMP_THRESHOLD, -30}, {5000, COMP_MAKEUP, 6},
                            {9000, COMP_MIX, 60},        {12000, COMP_RATIO, 8},
                            {15000, COMP_SC_FREQ, 400},  {18000, COMP_KNEE, 0}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    void *state = inst(type, set);
    noise(g_sound, LEN, 5);
    noise(g_key, LEN, 6);
    run_aux(type, state, g_sound, g_key, LEN, changes, 6, blocks[k]);
    h[k] = fnv(g_sound, LEN * 2);
    drop(type, state);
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
  const DAW_DEVICE_TYPE *type = &daw_delay_type;
  void *state =
      inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 100, DLY_FEEDBACK, 50,
                                 DLY_FILTER, 0, DLY_MIX, 100, -1});

  impulse(g_sound, LEN);
  run(type, state, g_sound, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(g_sound[0] == 0.0f && g_sound[2 * 4800] == 1.0f &&
                      g_sound[2 * 4800 + 1] == 1.0f &&
                      g_sound[2 * 9600] == 0.5f &&
                      g_sound[2 * 14400] == 0.25f && g_sound[2 * 4801] == 0.0f,
                  "100 ms, feedback 50 %%: 1 at 100 ms, 0.5 at 200, 0.25 at "
                  "300, exactly");
  DAW_TEST_ASSERT(
      type->tail(state) > 4800 * 10 && type->tail(state) < 4800 * 12,
      "its tail: the repeats to -60 dB (%u frames)", type->tail(state));
  drop(type, state);

  /* synced: an eighth at 120 BPM is a quarter of a second; the right a
   * dotted sixteenth, unlinked; ping-pong sends the left's repeat right */
  state = inst(type, (const float[]){DLY_DIV_L, 5, DLY_LINK, 0, DLY_DIV_R, 3,
                                     DLY_FEEDBACK, 0, DLY_FILTER, 0, DLY_MIX,
                                     100, -1});
  impulse(g_sound, LEN);
  run(type, state, g_sound, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(g_sound[2 * 12000] == 1.0f && g_sound[2 * 9000 + 1] == 1.0f,
                  "synced at 120: 1/8 left (12000), 1/16. right (9000)");
  drop(type, state);
  state = inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 50, DLY_PINGPONG, 1,
                                     DLY_FEEDBACK, 50, DLY_FILTER, 0, DLY_MIX,
                                     100, -1});
  impulse(g_sound, LEN);
  run(type, state, g_sound, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(g_sound[2 * 2400] == 1.0f && g_sound[2 * 2400 + 1] == 0.0f &&
                      g_sound[2 * 4800] == 0.0f &&
                      g_sound[2 * 4800 + 1] == 0.5f &&
                      g_sound[2 * 7200] == 0.25f,
                  "ping-pong: left, then right at half, then left again");
  drop(type, state);

  /* the time moved while it plays: the repeats glide, no jump */
  state = inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 10, DLY_FEEDBACK, 0,
                                     DLY_FILTER, 0, DLY_MIX, 100, -1});
  sine(g_sound, LEN, 200, 0.5f);
  const CHANGE change[] = {{RATE / 10, DLY_MS_L, 40}};
  run(type, state, g_sound, LEN, change, 1, 256);
  float worst = 0.0f;

  for (uint32_t i = 2000; i < LEN; i++) {
    float diff = fabsf(g_sound[2 * i] - g_sound[2 * i - 2]);
    worst = diff > worst ? diff : worst;
  }

  /* 200 Hz at 0.5 moves 0.013 a frame; repitched a little faster */
  DAW_TEST_ASSERT(worst < 0.03f, "its time moved: no jump (%.4f a frame)",
                  (double)worst);
  drop(type, state);
}

static void test_chorus_and_saturator(void) {
  const DAW_DEVICE_TYPE *type = &daw_chorus_type;
  void *state = inst(type, (const float[]){CHO_MODE, 2, CHO_DEPTH, 0, -1});

  impulse(g_sound, LEN);
  run(type, state, g_sound, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(g_sound[2 * 338] == 1.0f && g_sound[0] == 0.0f,
                  "vibrato, no depth: the input 7 ms (+ 2 frames) late");
  drop(type, state);
  state = inst(type, NULL);
  noise(g_sound, LEN, 4);
  run(type, state, g_sound, LEN, NULL, 0, 256);
  double lr = 0.0;
  double ll = 0.0;

  for (uint32_t i = LEN / 2; i < LEN; i++) {
    lr += fabs((double)g_sound[2 * i] - g_sound[2 * i + 1]);
    ll += fabs((double)g_sound[2 * i]);
  }

  DAW_TEST_ASSERT(lr > 0.1 * ll && isfinite(ll),
                  "chorus at full width: left and right differ");
  drop(type, state);

  const DAW_DEVICE_TYPE *sat = &daw_saturator_type;
  state = inst(sat, (const float[]){SAT_DRIVE, 0, -1});
  sine(g_sound, LEN, 1000, 0.001f);
  run(sat, state, g_sound, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(fabs(level(g_sound, LEN / 2, LEN) - 0.001) < 1e-6,
                  "a quiet sine through soft at 0 dB: as it was");
  drop(sat, state);
  state = inst(
      sat, (const float[]){SAT_DRIVE, 12, SAT_CURVE, 1, SAT_OUTPUT, -6, -1});
  sine(g_sound, LEN, 1000, 0.5f);
  run(sat, state, g_sound, LEN, NULL, 0, 256);
  float top = 0.0f;

  for (uint32_t i = LEN / 2; i < LEN; i++) {
    top = fabsf(g_sound[2 * i]) > top ? fabsf(g_sound[2 * i]) : top;
  }

  DAW_TEST_ASSERT(fabsf(top - from_db(-6)) < 0.01f,
                  "hard at +12 dB: clipped at 1, then -6 dB (%.3f)",
                  (double)top);
  drop(sat, state);
  state = inst(sat, (const float[]){SAT_DRIVE, 18, SAT_CURVE, 3, -1});
  sine(g_sound, LEN, 1000, 0.5f);
  run(sat, state, g_sound, LEN, NULL, 0, 256);
  double mean = 0.0;

  for (uint32_t i = LEN / 2; i < LEN; i++) {
    mean += g_sound[2 * i];
  }

  mean /= LEN / 2;
  DAW_TEST_ASSERT(fabs(mean) < 0.005, "tube: its offset filtered out (%.4f)",
                  mean);
  drop(sat, state);
  /* root at 0 dB, half wet (an mda Overdrive at a drive of 0.5) */
  state =
      inst(sat, (const float[]){SAT_DRIVE, 0, SAT_CURVE, 4, SAT_MIX, 50, -1});
  sine(g_sound, LEN, 1000, 0.25f);
  run(sat, state, g_sound, LEN, NULL, 0, 256);
  top = 0.0f;

  for (uint32_t i = LEN / 2; i < LEN; i++) {
    top = fabsf(g_sound[2 * i]) > top ? fabsf(g_sound[2 * i]) : top;
  }

  DAW_TEST_ASSERT(fabsf(top - 0.375f) < 0.005f,
                  "root half wet: 0.25 -> (0.25 + sqrt 0.25) / 2 (%.4f)",
                  (double)top);
  drop(sat, state);
}

static double tone(const float *x, int ch, uint32_t from, uint32_t to,
                   double hz);

/* oversampling: its latency by mode; Kilohearts' Distortion's filters
 * (its small-signal response re 1 kHz, measured: -0.5 dB at 10 kHz, -6.6
 * at 20, -31.7 at 22); a hard clip at 4x aliasing far less; any block
 * size's bits */
static void test_saturator_oversampling(void) {
  const DAW_DEVICE_TYPE *type = &daw_saturator_type;
  uint32_t lat[3];

  for (int count = 0; count < 3; count++) {
    void *state =
        inst(type, (const float[]){SAT_OVERSAMPLING, (float)count, -1});
    lat[count] = type->latency(state);
    drop(type, state);
  }

  DAW_TEST_ASSERT(lat[0] == 0 && lat[1] == 5 && lat[2] == 14,
                  "its latency: off 0, 4x 5, Kilohearts 14 (%u %u %u)", lat[0],
                  lat[1], lat[2]);
  static const double hz[] = {1000, 10000, 20000, 22000};
  double db[4];

  for (int k = 0; k < 4; k++) {
    void *state =
        inst(type, (const float[]){SAT_DRIVE, -12, SAT_CURVE, 5, SAT_DC, 2,
                                   SAT_OVERSAMPLING, 2, -1});
    sine(g_sound, LEN, hz[k], 0.001f);
    run(type, state, g_sound, LEN, NULL, 0, 256);
    drop(type, state);
    db[k] = 20.0 * log10(tone(g_sound, 0, LEN / 2, LEN, hz[k]));
  }

  DAW_TEST_ASSERT(fabs(db[0] - 20 * log10(0.001) + 12) < 0.05 &&
                      fabs(db[1] - db[0] + 0.5) < 0.15 &&
                      fabs(db[2] - db[0] + 6.6) < 0.3 &&
                      fabs(db[3] - db[0] + 31.7) < 1.0,
                  "Kilohearts at -12 dB: 1 kHz down 12 dB, 10 kHz %.2f, 20 "
                  "kHz %.2f, 22 kHz %.2f re 1 kHz",
                  db[1] - db[0], db[2] - db[0], db[3] - db[0]);
  double alias[2];

  for (int count = 0; count < 2; count++) {
    void *state =
        inst(type, (const float[]){SAT_DRIVE, 20, SAT_CURVE, 1,
                                   SAT_OVERSAMPLING, (float)count, -1});
    sine(g_sound, LEN, 7000, 0.5f);
    run(type, state, g_sound, LEN, NULL, 0, 256);
    drop(type, state);
    alias[count] = 20.0 * log10(tone(g_sound, 0, LEN / 2, LEN, 13000));
  }

  /* at 4x the 53rd harmonic still folds onto 13 kHz (the plugin's -70) */
  DAW_TEST_ASSERT(alias[0] > -20 && alias[1] < -50,
                  "7 kHz clipped: its fifth harmonic folded to 13 kHz, %.1f "
                  "dB off, %.1f at 4x",
                  alias[0], alias[1]);
  const CHANGE changes[] = {{3000, SAT_DRIVE, 18},
                            {9000, SAT_MIX, 40},
                            {15000, SAT_DYNAMICS, 60},
                            {19000, SAT_BIAS, 0.2f}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int b = 0; b < 3; b++) {
    void *state =
        inst(type, (const float[]){SAT_CURVE, 6, SAT_OVERSAMPLING, 2, -1});
    noise(g_sound, LEN, 5);
    run(type, state, g_sound, LEN, changes, 4, blocks[b]);
    drop(type, state);
    h[b] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "Kilohearts, its knobs moving: blocks of 1024, 333 and 7 "
                  "the same bits");
}

/* Kilohearts' Bitcrush (measured): its latency; the steps (2^-(bits - 1),
 * fractional bits too), quantize the rounding's share; a hold's images at
 * a sine's (the zero-order hold's sinc, the 1 kHz's droop); the ADC
 * keeping a 5 kHz out of a 6 kHz hold; the output filter (-9.4 dB at
 * 19.8 kHz past the hold's own); fully dry the input DAW_BC_DRY late, as
 * it was; any block size's bits */
static void test_bitcrush(void) {
  const DAW_DEVICE_TYPE *type = &daw_bitcrush_type;
  void *state = inst(type, NULL);
  const uint32_t lat_on = type->latency(state);

  drop(type, state);
  state = inst(type, (const float[]){BC_ADC, 0, -1});
  DAW_TEST_ASSERT(lat_on == 11 && type->latency(state) == 10,
                  "its latency: 11, 10 with the ADC off (%u, %u)", lat_on,
                  type->latency(state));
  drop(type, state);
  static const struct {
    float bits, quant, out;
  } dc[] = {{4, 100, 0.25f}, {4, 50, 0.275f}, {3.5f, 100, 0.35355339f}};

  for (int k = 0; k < 3; k++) {
    state = inst(type, (const float[]){BC_RATE, 44100, BC_BITS, dc[k].bits,
                                       BC_QUANTIZE, dc[k].quant, -1});
    for (uint32_t i = 0; i < 2 * LEN; i++) {
      g_sound[i] = 0.3f;
    }

    run(type, state, g_sound, LEN, NULL, 0, 256);
    drop(type, state);
    DAW_TEST_ASSERT(fabsf(g_sound[2 * (LEN - 1)] - dc[k].out) < 1e-4f,
                    "0.3 at %g bits, quantize %g %%: %g (%.5f)",
                    (double)dc[k].bits, (double)dc[k].quant, (double)dc[k].out,
                    (double)g_sound[2 * (LEN - 1)]);
  }

  state = inst(type, (const float[]){BC_RATE, 6000, BC_ADC, 0, -1});
  sine(g_sound, LEN, 1000, 0.5f);
  run(type, state, g_sound, LEN, NULL, 0, 256);
  drop(type, state);
  const double a1 = tone(g_sound, 0, LEN / 2, LEN, 1000);
  const double i5 = 20 * log10(tone(g_sound, 0, LEN / 2, LEN, 5000) / a1);
  const double i7 = 20 * log10(tone(g_sound, 0, LEN / 2, LEN, 7000) / a1);
  DAW_TEST_ASSERT(fabs(20 * log10(a1 / 0.5) + 0.40) < 0.05 &&
                      fabs(i5 + 14.0) < 0.3 && fabs(i7 + 16.9) < 0.3,
                  "a 6 kHz hold: 1 kHz %.2f dB, its images at 5 and 7 kHz "
                  "%.1f and %.1f",
                  20 * log10(a1 / 0.5), i5, i7);
  double alias[2];

  for (int k = 0; k < 2; k++) {
    state = inst(type,
                 (const float[]){BC_RATE, 6000, BC_ADC, k ? 100.0f : 0.0f, -1});
    sine(g_sound, LEN, 5000, 0.5f);
    run(type, state, g_sound, LEN, NULL, 0, 256);
    drop(type, state);
    alias[k] = 20 * log10(tone(g_sound, 0, LEN / 2, LEN, 1000) / 0.5);
  }

  DAW_TEST_ASSERT(alias[0] > -1 && alias[1] < -40,
                  "5 kHz into a 6 kHz hold: its alias at 1 kHz %.1f dB, %.1f "
                  "with the ADC",
                  alias[0], alias[1]);
  state = inst(type, (const float[]){BC_RATE, 20000, BC_ADC, 0, -1});
  sine(g_sound, LEN, 200, 0.5f);
  run(type, state, g_sound, LEN, NULL, 0, 256);
  drop(type, state);
  const double zoh = sin(3.141592653589793 * 19800 / 20000) /
                     (3.141592653589793 * 19800 / 20000) /
                     (sin(3.141592653589793 * 200 / 20000) /
                      (3.141592653589793 * 200 / 20000));
  const double f19 = 20 * log10(tone(g_sound, 0, LEN / 2, LEN, 19800) /
                                tone(g_sound, 0, LEN / 2, LEN, 200) / zoh);

  DAW_TEST_ASSERT(fabs(f19 + 9.44) < 0.3,
                  "the output filter at 19.8 kHz: %.2f dB (the plugin's -9.44)",
                  f19);
  state = inst(type, (const float[]){BC_MIX, 0, BC_BITS, 2, BC_ADC, 100, -1});
  noise(g_sound, LEN, 9);
  memcpy(g_other, g_sound, sizeof(g_sound));
  run(type, state, g_sound, LEN, NULL, 0, 256);
  drop(type, state);
  DAW_TEST_ASSERT(!memcmp(g_sound + 2 * DAW_BC_DRY, g_other,
                          (LEN - DAW_BC_DRY) * 2 * sizeof(float)),
                  "fully dry: the input, %d frames late", DAW_BC_DRY);
  const CHANGE changes[] = {{3000, BC_RATE, 9000},
                            {9000, BC_BITS, 6},
                            {15000, BC_DITHER, 50},
                            {19000, BC_MIX, 40}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int b = 0; b < 3; b++) {
    state = inst(type, NULL);
    noise(g_sound, LEN, 5);
    run(type, state, g_sound, LEN, changes, 4, blocks[b]);
    drop(type, state);
    h[b] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "its knobs moving: blocks of 1024, 333 and 7 the same bits");
}

#define KHS_REVERB_HASH 0xfbe5de6adad072c9ull

static void test_reverb(void) {
  const DAW_DEVICE_TYPE *type = &daw_reverb_type;
  void *state = inst(type, (const float[]){REV_MIX, 0, -1});

  noise(g_sound, LEN, 8);
  memcpy(g_other, g_sound, sizeof(g_sound));
  run(type, state, g_sound, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(memcmp(g_sound, g_other, sizeof(g_sound)) == 0,
                  "dry/wet 0: the input as it was");
  drop(type, state);
  state = inst(
      type, (const float[]){REV_MIX, 100, REV_DECAY, 1, REV_PREDELAY, 0, -1});
  impulse(g_sound, LEN);
  run(type, state, g_sound, LEN, NULL, 0, 256);
  double early = 0.0;
  double late = 0.0;

  for (uint32_t i = RATE / 10; i < RATE / 5; i++) {
    early += (double)g_sound[2 * i] * g_sound[2 * i];
  }

  for (uint32_t i = RATE * 4 / 10; i < RATE / 2; i++) {
    late += (double)g_sound[2 * i] * g_sound[2 * i];
  }

  const double drop_db = 10.0 * log10(early / late);
  DAW_TEST_ASSERT(fabs(drop_db - 18.0) < 4.0,
                  "a 1 s decay: about 18 dB over 0.3 s (%.1f)", drop_db);
  DAW_TEST_ASSERT(type->tail(state) == RATE, "its tail: the decay (%u)",
                  type->tail(state));
  drop(type, state);

  /* Kilohearts' knobs: equal power, half wet the dry at cos 45 degrees;
   * its early reflections where it has them (its size 1, ours 156.1 %),
   * ahead of the tail (the 20 kHz cut on the wet softens a frame's tap) */
  state = inst(type, (const float[]){REV_MIX, 50, REV_LAW, 1, -1});
  impulse(g_sound, LEN);
  run(type, state, g_sound, LEN, NULL, 0, 256);
  drop(type, state);
  DAW_TEST_ASSERT(fabsf(g_sound[0] - 0.70710678f) < 1e-5f,
                  "equal power, half wet: the dry at %.5f", (double)g_sound[0]);
  state = inst(type, (const float[]){REV_MIX, 100, REV_SIZE, 156.1f, REV_EARLY,
                                     100, REV_PREDELAY, 0, REV_LOW_CUT, 20,
                                     REV_HIGH_CUT, 20000, -1});
  memset(g_sound, 0, sizeof(g_sound));
  g_sound[0] = 1.0f;
  run(type, state, g_sound, LEN, NULL, 0, 256);
  drop(type, state);
  uint32_t lo = 0;
  uint32_t hi = 0;

  for (uint32_t i = 0; i < 1500; i++) {
    lo = g_sound[2 * i] < g_sound[2 * lo] ? i : lo;
    hi = g_sound[2 * i + 1] > g_sound[2 * hi + 1] ? i : hi;
  }

  DAW_TEST_ASSERT(lo == 853 && hi == 1423 && g_sound[2 * lo] < -0.1f &&
                      g_sound[2 * hi + 1] > 0.1f,
                  "early reflections: the left's first down at 17.77 ms "
                  "(frame %u), the right's up at 29.65 (%u)",
                  lo, hi);

  /* the shelf and the taps, every knob moving: any block size's bits */
  const CHANGE changes[] = {{3000, REV_SIZE, 120},  {7000, REV_SHELF, 60},
                            {11000, REV_EARLY, 20}, {15000, REV_DIFFUSE, -6},
                            {19000, REV_DECAY, 4},  {21000, REV_WIDTH, 140}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int b = 0; b < 3; b++) {
    state =
        inst(type, (const float[]){REV_DAMP_MODE, 1, REV_SHELF, 20, REV_EARLY,
                                   50, REV_LAW, 1, REV_MODULATION, 0, -1});
    noise(g_sound, LEN, 21);
    run(type, state, g_sound, LEN, changes, 6, blocks[b]);
    drop(type, state);
    h[b] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "Kilohearts' knobs moving: blocks of 1024, 333 and 7 the "
                  "same bits");
  DAW_TEST_ASSERT(h[0] == KHS_REVERB_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* delay, chorus, saturator and reverb in a row, every knob moving: the
 * same bits in blocks of 1024, 333 and 7 */
static void test_time_blocks(void) {
  const DAW_DEVICE_TYPE *ts[4] = {&daw_delay_type, &daw_chorus_type,
                                  &daw_saturator_type, &daw_reverb_type};
  const CHANGE changes[4][3] = {
      {{2000, DLY_DIV_L, 3}, {9000, DLY_FREQ, 3000}, {15000, DLY_FEEDBACK, 70}},
      {{3000, CHO_RATE, 3}, {8000, CHO_DEPTH, 5}, {16000, CHO_FEEDBACK, 50}},
      {{4000, SAT_DRIVE, 20}, {9000, SAT_CURVE, 2}, {17000, SAT_MIX, 40}},
      {{5000, REV_SIZE, 150}, {10000, REV_DECAY, 8}, {18000, REV_MIX, 60}}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    noise(g_sound, LEN, 12);
    for (int d = 0; d < 4; d++) {
      void *state = inst(ts[d], NULL);
      run(ts[d], state, g_sound, LEN, changes[d], 3, blocks[k]);
      drop(ts[d], state);
    }

    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "four in a row, blocks of 1024, 333 and 7: the same bits");
  DAW_TEST_ASSERT(h[0] == TIME_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* the delay shorter than its chunks (1 ms, 48 frames, gliding to 4 and
 * back), ping-pong, the band on and moving: a chunk shortened to the
 * shortest time, the bits of a frame at a time (the hash: before chunks,
 * session 54) */
#define SHORT_DELAY_HASH 0xbe620ea089fecd51ull

static void test_delay_short(void) {
  const DAW_DEVICE_TYPE *type = &daw_delay_type;
  const CHANGE changes[] = {{3000, DLY_MS_L, 4},
                            {5000, DLY_FREQ, 4000},
                            {9000, DLY_MS_L, 1},
                            {9500, DLY_PINGPONG, 0},
                            {12000, DLY_MS_R, 1.5f}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    noise(g_sound, LEN, 5);
    void *state =
        inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 1, DLY_MS_R, 2,
                                   DLY_LINK, 0, DLY_PINGPONG, 1, DLY_FEEDBACK,
                                   80, DLY_FILTER, 1, DLY_MIX, 70, -1});

    run(type, state, g_sound, LEN, changes, 5, blocks[k]);
    drop(type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "shorter than a chunk, gliding: blocks of 1024, 333 and 7 "
                  "the same bits");
  DAW_TEST_ASSERT(h[0] == SHORT_DELAY_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* the duck: under a 50 ms burst a 20 ms echo is pulled down, a 300 ms
 * one comes back (nearly: the release's last dB); the pan on the wet only, the
 * dry kept; moving both, any block size the same bits */
#define DUCK_DELAY_HASH 0x989fcac68f4bf074ull

static void test_delay_duck(void) {
  const DAW_DEVICE_TYPE *type = &daw_delay_type;
  const uint32_t burst = RATE / 20;
  const uint32_t echo = 3 * RATE / 10;
  double under[2];
  double after[2];

  for (int k = 0; k < 2; k++) {
    void *state =
        inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 300, DLY_FEEDBACK, 0,
                                   DLY_FILTER, 0, DLY_MIX, 100, DLY_DUCK,
                                   k ? 100.0f : 0.0f, -1});
    memset(g_sound, 0, sizeof g_sound);
    sine(g_sound, burst, 300, 0.3f);
    run(type, state, g_sound, LEN, NULL, 0, 256);
    drop(type, state);
    /* a 300 ms echo of a 50 ms burst, a 50 ms echo under the same burst */
    after[k] = level(g_sound, echo + 480, echo + burst);
    under[k] = 0.0;

    if (k == 1) {
      state = inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 20,
                                         DLY_FEEDBACK, 0, DLY_FILTER, 0,
                                         DLY_MIX, 100, DLY_DUCK, 100, -1});
      memset(g_sound, 0, sizeof g_sound);
      sine(g_sound, burst, 300, 0.3f);
      run(type, state, g_sound, LEN, NULL, 0, 256);
      drop(type, state);
      under[1] = level(g_sound, RATE / 50 + 480, burst);
    }
  }

  DAW_TEST_ASSERT(db(under[1] / 0.3) < -25, "ducked under the input: %.1f dB",
                  db(under[1] / 0.3));
  DAW_TEST_ASSERT(fabs(db(after[0] / 0.3)) < 0.1 &&
                      db(after[1] / after[0]) > -4,
                  "the echo past the input back (%.2f dB of the plain one)",
                  db(after[1] / after[0]));

  void *state =
      inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 100, DLY_FEEDBACK, 0,
                                 DLY_FILTER, 0, DLY_MIX, 50, DLY_PAN, 1, -1});
  impulse(g_sound, LEN);
  run(type, state, g_sound, LEN, NULL, 0, 256);
  drop(type, state);
  DAW_TEST_ASSERT(g_sound[0] == 0.5f && g_sound[1] == 0.5f &&
                      fabsf(g_sound[2 * 4800]) < 1e-6f &&
                      g_sound[2 * 4800 + 1] == 0.5f,
                  "panned right: the wet's left gone, the dry as it was");

  const CHANGE changes[] = {{3000, DLY_DUCK, 60},
                            {7000, DLY_PAN, -0.5f},
                            {11000, DLY_DUCK, 0},
                            {15000, DLY_PAN, 0}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    noise(g_sound, LEN, 7);
    for (uint32_t i = 0; i < LEN; i += 4000) {
      for (uint32_t j = i; j < i + 2000 && j < LEN; j++) {
        g_sound[2 * j] = g_sound[2 * j + 1] =
            0.0f; /* gaps for it to come back */
      }
    }

    state = inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 30, DLY_FEEDBACK,
                                       60, DLY_MIX, 50, DLY_DUCK, 100, -1});
    run(type, state, g_sound, LEN, changes, 4, blocks[k]);
    drop(type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "ducked and panned, moving: blocks of 1024, 333 and 7 the "
                  "same bits");
  DAW_TEST_ASSERT(h[0] == DUCK_DELAY_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* Kilohearts' Delay's ping pong (crossed) and tone, as measured through the
 * plugin: an impulse on the left heard on the right after one time, on the
 * left after two (times the feedback); the tone's shelves on every pass,
 * 48-49 dB a second of delay -- a 10 kHz echo of 100 ms 4.8 dB down at
 * -100 %, a 50 Hz one 4.9 dB down at +100 %, the other end untouched;
 * moving, any block size the same bits */
#define KHS_DELAY_HASH 0xfaa2f388a25afcafull

static double echo_db(float tone, double hz) {
  const DAW_DEVICE_TYPE *type = &daw_delay_type;
  void *state = inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 100,
                                           DLY_FEEDBACK, 0, DLY_FILTER, 0,
                                           DLY_MIX, 100, DLY_TONE, tone, -1});

  memset(g_sound, 0, sizeof g_sound);
  sine(g_sound, RATE / 10, hz, 0.5f);
  const double in = level(g_sound, 1200, RATE / 10 - 1200);

  run(type, state, g_sound, LEN, NULL, 0, 256);
  drop(type, state);
  /* the echo's middle against the input's */
  return db(level(g_sound, RATE / 10 + 1200, RATE / 5 - 1200) / in);
}

static void test_delay_khs(void) {
  const DAW_DEVICE_TYPE *type = &daw_delay_type;
  void *state = inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 100,
                                           DLY_FEEDBACK, 50, DLY_FILTER, 0,
                                           DLY_MIX, 100, DLY_PINGPONG, 2, -1});

  memset(g_sound, 0, sizeof g_sound);
  g_sound[0] = 1.0f;
  run(type, state, g_sound, LEN, NULL, 0, 256);
  drop(type, state);
  const uint32_t d = RATE / 10;

  DAW_TEST_ASSERT(g_sound[2 * d] == 0.0f && g_sound[2 * d + 1] == 1.0f &&
                      g_sound[4 * d] == 0.5f && g_sound[4 * d + 1] == 0.0f &&
                      g_sound[6 * d + 1] == 0.25f,
                  "crossed: the left heard right (1), then left (0.5), then "
                  "right (0.25)");
  /* the pan into the lines (the plugin's: pan -0.5, bounce on -- the
   * left impulse's first echo right at 0.5412, the right's left at
   * 1.3066, their next on their own side at half that; the dry as it was) */
  state =
      inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 100, DLY_FEEDBACK, 50,
                                 DLY_FILTER, 0, DLY_MIX, 50, DLY_PINGPONG, 2,
                                 DLY_PAN, -0.5f, DLY_PAN_LAW, 1, -1});
  memset(g_sound, 0, sizeof g_sound);
  g_sound[0] = 1.0f;
  g_sound[2 * 1000 + 1] = 1.0f;
  run(type, state, g_sound, LEN, NULL, 0, 256);
  drop(type, state);
  DAW_TEST_ASSERT(g_sound[0] == 0.5f && g_sound[1] == 0.0f &&
                      g_sound[2 * 1000 + 1] == 0.5f &&
                      fabsf(g_sound[2 * d + 1] - 0.5f * 0.5412f) < 1e-4f &&
                      g_sound[2 * d] == 0.0f &&
                      fabsf(g_sound[2 * (d + 1000)] - 0.5f * 1.3066f) < 1e-4f &&
                      fabsf(g_sound[4 * d] - 0.25f * 0.5412f) < 1e-4f &&
                      fabsf(g_sound[2 * (2 * d + 1000) + 1] - 0.25f * 1.3066f) <
                          1e-4f,
                  "pan into the lines, -0.5: echoes %.4f / %.4f (0.2706, "
                  "0.6533), the dry 0.5",
                  g_sound[2 * d + 1], g_sound[2 * (d + 1000)]);
  const double hi = echo_db(-100, 10000);
  const double lo = echo_db(-100, 100);
  const double db = echo_db(100, 50);
  const double hi2 = echo_db(100, 10000);

  DAW_TEST_ASSERT(fabs(hi + 4.75) < 0.15 && fabs(lo) < 0.15 &&
                      fabs(db + 4.85) < 0.2 && fabs(hi2) < 0.1,
                  "tone -100 %%: 10 kHz %.2f dB, 100 Hz %.2f; +100 %%: 50 Hz "
                  "%.2f, 10 kHz %.2f",
                  hi, lo, db, hi2);
  DAW_TEST_ASSERT(fabs(echo_db(0, 10000)) < 0.01, "tone 0: nothing");

  /* the crossfade: a steady input at 0.25 rms (duck 50 %%: 10 * 0.25 *
   * 0.25 = 0.625 of the mix to the dry), its 100 ms echo's share 0.375 */
  state = inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 100, DLY_FEEDBACK,
                                     0, DLY_FILTER, 0, DLY_MIX, 100, DLY_DUCK,
                                     50, DLY_DUCK_MODE, 1, -1});
  static float in[LEN * 2];
  noise(in, LEN, 21);
  double ms = 0.0;

  for (uint32_t i = 0; i < 2 * LEN; i++) {
    ms += (double)in[i] * in[i];
  }

  const uint32_t count = 2 * LEN;
  const float scale = (float)(0.25 / sqrt(ms / count));

  for (uint32_t i = 0; i < 2 * LEN; i++) {
    in[i] *= scale;
  }

  memcpy(g_sound, in, sizeof in);
  run(type, state, g_sound, LEN, NULL, 0, 256);
  drop(type, state);
  double xy = 0.0;
  double xx = 0.0;
  double dy = 0.0;
  double dd = 0.0;

  for (uint32_t i = RATE / 5; i < LEN; i++) {
    const double w = in[2 * (i - RATE / 10)];
    const double x = in[2 * i];

    xy += w * g_sound[2 * i];
    xx += w * w;
    dy += x * g_sound[2 * i];
    dd += x * x;
  }

  DAW_TEST_ASSERT(fabs(xy / xx - 0.375) < 0.02 && fabs(dy / dd - 0.625) < 0.02,
                  "crossfade: the echo's share %.3f, the dry's %.3f (0.375, "
                  "0.625)",
                  xy / xx, dy / dd);

  const CHANGE changes[] = {{3000, DLY_TONE, -60},
                            {7000, DLY_TONE, 80},
                            {11000, DLY_PINGPONG, 1},
                            {15000, DLY_TONE, 0}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    noise(g_sound, LEN, 9);
    state = inst(type, (const float[]){DLY_SYNC, 0, DLY_MS_L, 30, DLY_FEEDBACK,
                                       60, DLY_MIX, 50, DLY_PINGPONG, 2, -1});
    run(type, state, g_sound, LEN, changes, 4, blocks[k]);
    drop(type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "crossed, its tone moving: blocks of 1024, 333 and 7 the "
                  "same bits");
  DAW_TEST_ASSERT(h[0] == KHS_DELAY_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.eq3 (v4d2) ---------------------------------------------------- */

#define EQ3_RENDER_HASH 0x30a690256ad73fecull

/* a band's sine at the bands' gains, its level after (dB) */
static double eq3_level(const float *set, double hz) {
  const DAW_DEVICE_TYPE *type = &daw_eq3_type;
  void *state = inst(type, set);

  sine(g_sound, LEN, hz, 0.25f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);

  return db(level(g_sound, LEN / 2, LEN) / 0.25);
}

static void test_eq3(void) {
  const float flat[] = {-1};
  const double frame[3] = {eq3_level(flat, 60), eq3_level(flat, 1000),
                           eq3_level(flat, 9000)};
  DAW_TEST_ASSERT(fabs(frame[0]) < 0.01 && fabs(frame[1]) < 0.01 &&
                      fabs(frame[2]) < 0.01,
                  "flat: 60 Hz, 1 kHz, 9 kHz kept (%.4f %.4f %.4f dB)",
                  frame[0], frame[1], frame[2]);
  const float set[] = {EQ3_LOW, -12, EQ3_HIGH, 6, -1};
  const double gains[3] = {eq3_level(set, 40), eq3_level(set, 1000),
                           eq3_level(set, 14000)};
  DAW_TEST_ASSERT(fabs(gains[0] + 12) < 0.3 && fabs(gains[1]) < 0.3 &&
                      fabs(gains[2] - 6) < 0.3,
                  "low -12, high +6: 40 Hz %.2f, 1 kHz %.2f, 14 kHz %.2f dB",
                  gains[0], gains[1], gains[2]);
  const float kill[] = {EQ3_MID_ON, 0, -1};
  const float floor_[] = {EQ3_MID, DAW_EQ3_FLOOR_DB, -1};
  const double level = eq3_level(kill, 1000);
  const double level_at = eq3_level(floor_, 1000);
  /* 24 dB an octave: 1 kHz between splits at 250 and 2500 Hz leaks
   * through the low and the high band's slopes */
  DAW_TEST_ASSERT(level < -25 && level_at < -25 &&
                      fabs(eq3_level(kill, 60)) < 0.3,
                  "the mid killed or at its floor: 1 kHz down to the slopes' "
                  "leak (%.1f, %.1f dB), 60 Hz kept",
                  level, level_at);
  const float split[] = {EQ3_FREQ_LOW, 2000, EQ3_LOW, -24, -1};
  DAW_TEST_ASSERT(eq3_level(split, 500) < -20,
                  "the low split at 2 kHz: 500 Hz in the low band");

  const DAW_DEVICE_TYPE *type = &daw_eq3_type;
  const CHANGE changes[] = {
      {3000, EQ3_FREQ_LOW, 800},  {6000, EQ3_HIGH, -9},
      {9000, EQ3_LOW_ON, 0},      {12000, EQ3_FREQ_HIGH, 400},
      {15000, EQ3_FREQ_LOW, 120}, {18000, EQ3_LOW_ON, 1}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int b = 0; b < 3; b++) {
    void *state = inst(type, flat);
    noise(g_sound, LEN, 9);
    run(type, state, g_sound, LEN, changes, 6, blocks[b]);
    drop(type, state);
    h[b] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == EQ3_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

#define EQ3_SHELVES_HASH 0x3b3105ec857b5d8eull

/* shaped as shelves (Kilohearts' 3-Band EQ): the plugin's own levels
 * (through vst3host: notes/render-tests.md) -- the low +12 at
 * 220 Hz, the mid +12 over the shelves pulled back, all three set */
static void test_eq3_shelves(void) {
  const float lo[] = {
      EQ3_SHAPE, DAW_EQ3_SHELVES, EQ3_FREQ_LOW, 220, EQ3_FREQ_HIGH,
      2200,      EQ3_LOW,         12,           -1};
  const double l[3] = {eq3_level(lo, 20), eq3_level(lo, 220),
                       eq3_level(lo, 1000)};
  DAW_TEST_ASSERT(fabs(l[0] - 11.96) < 0.02 && fabs(l[1] - 6.00) < 0.02 &&
                      fabs(l[2] - 0.27) < 0.02,
                  "the low +12: 20 Hz %.2f (11.96), at its split %.2f (6.00), "
                  "1 kHz %.2f (0.27) dB",
                  l[0], l[1], l[2]);
  const float mid[] = {
      EQ3_SHAPE, DAW_EQ3_SHELVES, EQ3_FREQ_LOW, 220, EQ3_FREQ_HIGH,
      2200,      EQ3_MID,         12,           -1};
  const float all[] = {EQ3_SHAPE,
                       DAW_EQ3_SHELVES,
                       EQ3_FREQ_LOW,
                       220,
                       EQ3_FREQ_HIGH,
                       2200,
                       EQ3_LOW,
                       6,
                       EQ3_MID,
                       -6,
                       EQ3_HIGH,
                       6,
                       -1};
  const double m = eq3_level(mid, 1000);
  const double a = eq3_level(all, 500);
  const double a20 = eq3_level(all, 20);
  DAW_TEST_ASSERT(fabs(m - 10.39) < 0.02 && fabs(a + 4.46) < 0.02 &&
                      fabs(a20 - 5.96) < 0.02,
                  "the mid +12: 1 kHz %.2f (10.39); 6 / -6 / 6: 500 Hz %.2f "
                  "(-4.46), 20 Hz %.2f (5.96) dB",
                  m, a, a20);
  const DAW_DEVICE_TYPE *type = &daw_eq3_type;
  const float shelves[] = {EQ3_SHAPE, DAW_EQ3_SHELVES, -1};
  const CHANGE changes[] = {
      {3000, EQ3_FREQ_LOW, 800}, {6000, EQ3_HIGH, -9},
      {9000, EQ3_MID, 5},        {12000, EQ3_FREQ_HIGH, 400},
      {15000, EQ3_LOW_ON, 0},    {18000, EQ3_MID, -3}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int b = 0; b < 3; b++) {
    void *state = inst(type, shelves);
    noise(g_sound, LEN, 9);
    run(type, state, g_sound, LEN, changes, 6, blocks[b]);
    drop(type, state);
    h[b] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "shelves moving: blocks of 1024, 333 and 7 the same bits");
  /* libm's: glibc before 2.41 (Ubuntu 24.04's 2.39) rounds other bits */
#if defined(__GLIBC__) && (__GLIBC__ > 2 || __GLIBC_MINOR__ >= 41)
  DAW_TEST_ASSERT(h[0] == EQ3_SHELVES_HASH, "the shelves' hash: %016llx",
                  (unsigned long long)h[0]);
#endif
}

/* --- daw.graphiceq (Kilohearts' Carve EQ) --------------------------------- */

#define GEQ_RENDER_HASH 0xf7f9ed509f084d91ull

/* a sine at hz through the curves set, each channel's level after (dB);
 * left alone with left_only */
static void geq_levels(const float *set, double hz, int left_only,
                       double out[2]) {
  const DAW_DEVICE_TYPE *type = &daw_graphiceq_type;
  void *state = inst(type, set);

  sine(g_sound, LEN, hz, 0.25f);
  for (uint32_t i = 0; left_only && i < LEN; i++) {
    g_sound[2 * i + 1] = 0.0f;
  }

  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);

  for (int c = 0; c < 2; c++) {
    double s = 0.0;
    for (uint32_t i = LEN / 2; i < LEN; i++) {
      s += (double)g_sound[2 * i + c] * g_sound[2 * i + c];
    }

    out[c] = db(sqrt(8.0 * s / RATE) / 0.25); /* half of LEN */
  }
}

/* the largest step between neighbouring frames of either channel */
static double geq_step(const float *x, uint32_t from, uint32_t to) {
  double m = 0.0;
  for (uint32_t i = from + 1; i < to; i++) {
    for (int c = 0; c < 2; c++) {
      m = fmax(m, fabs((double)x[2 * i + c] - x[2 * (i - 1) + c]));
    }
  }

  return m;
}

/* flat, the input's bits; a band's gain at its centre, the amount
 * scaling it in dB, the output; curve A alone on the left (L / R) or the
 * mid (M / S); parting, joining and a mode switch without a click; any
 * block size the same bits */
static void test_graphiceq(void) {
  const DAW_DEVICE_TYPE *type = &daw_graphiceq_type;
  void *state = inst(type, NULL);

  noise(g_sound, LEN, 5);
  memcpy(g_key, g_sound, sizeof(float) * 2 * LEN);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  DAW_TEST_ASSERT(!memcmp(g_sound, g_key, sizeof(float) * 2 * LEN),
                  "flat: the input's bits");
  double l[2];
  double h[2];
  double o[2];
  const float six[] = {GEQ_A0 + 17, 6, GEQ_B0 + 17, 6, -1};
  const float half[] = {GEQ_A0 + 17, 6, GEQ_B0 + 17, 6, GEQ_AMOUNT, 50, -1};
  const float out[] = {GEQ_OUTPUT, -6, -1};

  geq_levels(six, 1000, 0, l);
  geq_levels(half, 1000, 0, h);
  geq_levels(out, 1000, 0, o);
  DAW_TEST_ASSERT(fabs(l[0] - 6) < 0.02 && fabs(l[1] - 6) < 0.02 &&
                      fabs(h[0] - 3) < 0.02 && fabs(o[0] + 6) < 0.01,
                  "1 kHz +6: %.3f / %.3f dB, at 50 %% %.3f, the output -6 "
                  "%.3f",
                  l[0], l[1], h[0], o[0]);
  const float lr[] = {GEQ_A0 + 17, 6, GEQ_MODE, 0, -1};
  const float ms[] = {GEQ_A0 + 17, 6, -1};

  geq_levels(lr, 1000, 0, l);
  geq_levels(ms, 1000, 1, h);
  /* mid +6 (x g), side flat: left (g + 1) / 2, right (g - 1) / 2 */
  const double g6 = pow(10.0, 6.0 / 20.0);
  DAW_TEST_ASSERT(fabs(l[0] - 6) < 0.02 && fabs(l[1]) < 0.02 &&
                      fabs(h[0] - db((g6 + 1) / 2)) < 0.02 &&
                      fabs(h[1] - db((g6 - 1) / 2)) < 0.02,
                  "A alone: L / R left %.3f right %.3f dB; M / S a left "
                  "sine's left %.3f right %.3f",
                  l[0], l[1], h[0], h[1]);
  /* B parts from A, joins it again, the mode switches: the steps no
   * bigger than the sine's own */
  const CHANGE changes[] = {{4000, GEQ_A0 + 17, 9},   {4000, GEQ_B0 + 17, 9},
                            {8000, GEQ_B0 + 17, -6},  {12000, GEQ_MODE, 0},
                            {16000, GEQ_B0 + 17, 9},  {19000, GEQ_AMOUNT, 40},
                            {21000, GEQ_A0 + 3, -12}, {21000, GEQ_B0 + 3, -12}};
  uint64_t hs[3];
  const uint32_t blocks[3] = {1024, 333, 7};
  double step = 0.0;

  for (int b = 0; b < 3; b++) {
    state = inst(type, NULL);
    sine(g_sound, LEN, 1000, 0.25f);
    run(type, state, g_sound, LEN, changes, 8, blocks[b]);
    drop(type, state);
    hs[b] = fnv(g_sound, LEN * 2);
    step = fmax(step, geq_step(g_sound, 0, LEN));
  }

  sine(g_key, LEN, 1000, 0.25f);
  const double own = geq_step(g_key, 0, LEN) * 2.82; /* +9 dB */

  DAW_TEST_ASSERT(step < own * 1.02,
                  "parting, joining, the mode: steps within the sine's own "
                  "(%.4f, %.4f)",
                  step, own);
  DAW_TEST_ASSERT(hs[0] == hs[1] && hs[1] == hs[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(hs[0] == GEQ_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)hs[0]);
}

/* --- daw.imager (Ozone 11 Imager) --------------------------------------- */

#define IMAGER_RENDER_HASH 0xbb50e4c442b38a83ull

/* an instance made with its parameters (the rebuild ones in the setup, as
 * the plan makes it), prepared */
static void *im_inst(const float *set) {
  const DAW_DEVICE_TYPE *type = &daw_imager_type;
  float params[IM_PARAMS];

  for (uint32_t i = 0; i < IM_PARAMS; i++) {
    params[i] = type->params[i].def;
  }

  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    params[(uint32_t)set[i]] = set[i + 1];
  }

  DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, type, NULL, params};
  void *state = calloc(1, type->size(&setup));

  type->init(state, &setup, NULL);
  for (uint32_t i = 0; i < IM_PARAMS; i++) {
    type->set_param(state, i, params[i]);
  }

  type->prepare(state);
  return state;
}

/* the mid's or the side's level at hz out of a sine on the side (or the
 * mid) in, past the latency */
static double im_level(const float *set, double hz, int side_in, int side_out) {
  const DAW_DEVICE_TYPE *type = &daw_imager_type;
  void *state = im_inst(set);

  sine(g_sound, LEN, hz, 0.25f);
  for (uint32_t i = 0; side_in && i < LEN; i++) {
    g_sound[2 * i + 1] = -g_sound[2 * i];
  }

  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  double sum = 0.0;

  for (uint32_t i = LEN / 2; i < LEN; i++) {
    const double value =
        (g_sound[2 * i] + (side_out ? -1 : 1) * g_sound[2 * i + 1]) * 0.5;
    sum += value * value;
  }

  return db(sqrt(8.0 * sum / RATE) / 0.25); /* half of LEN */
}

/* flat: the input late by its latency (8 ms; 25.5 with recover); a band
 * at -100 %: its side gone, the others' kept, the mid untouched; +100 %
 * with stereoize: the band's mid on the side; recover: what -100 % takes
 * off the side in the mid at its gain; moving, any block size the same
 * bits */
static void test_imager(void) {
  const DAW_DEVICE_TYPE *type = &daw_imager_type;
  void *state = im_inst(NULL);
  const uint32_t lat = type->latency(state);

  noise(g_sound, LEN, 3);
  memcpy(g_key, g_sound, sizeof(float) * 2 * LEN);
  run(type, state, g_sound, LEN, NULL, 0, 333);
  drop(type, state);
  double worst = 0.0;

  for (uint32_t i = lat; i < LEN; i++) {
    for (int c = 0; c < 2; c++) {
      worst = fmax(worst, fabs(g_sound[2 * i + c] - g_key[2 * (i - lat) + c]));
    }
  }

  state = im_inst((const float[]){IM_RECOVER, 1, -1});
  const uint32_t lat_rec = type->latency(state);

  drop(type, state);
  DAW_TEST_ASSERT(lat == 384 && lat_rec == 1225 && worst < 1e-6,
                  "flat: the input %u frames late (%.1e off), %u with "
                  "recover",
                  lat, worst, lat_rec);
  const float narrow[] = {IM_N_BANDS, 2, IM_SPLIT, 1000, IM_WIDTH, -100, -1};
  const double lo = im_level(narrow, 100, 1, 1);
  const double hi = im_level(narrow, 10000, 1, 1);
  const double mid = im_level(narrow, 100, 0, 0);
  DAW_TEST_ASSERT(lo < -60 && fabs(hi) < 0.01 && fabs(mid) < 0.01,
                  "the low band at -100 %%: a 100 Hz side %.1f dB, 10 kHz "
                  "%.3f, a 100 Hz mid %.3f",
                  lo, hi, mid);
  const float wide[] = {
      IM_N_BANDS,   2, IM_SPLIT, 1000, IM_WIDTH + 1, 100, IM_STEREOIZE,
      UT_STZ_DELAY, -1};
  const double stz = im_level(wide, 5000, 0, 1);
  const double none = im_level(wide, 100, 0, 1);
  DAW_TEST_ASSERT(fabs(stz) < 0.05 && none < -60,
                  "the high band at +100 %% stereoized: a 5 kHz mid's whole "
                  "on the side (%.3f dB), 100 Hz's not (%.1f)",
                  stz, none);
  const float rec[] = {IM_N_BANDS,      1,  IM_WIDTH, -100, IM_RECOVER, 1,
                       IM_RECOVER_GAIN, -6, -1};
  const double r = im_level(rec, 300, 1, 0);
  DAW_TEST_ASSERT(fabs(r + 6) < 0.05,
                  "recover at -6 dB: a side taken off whole, in the mid "
                  "%.3f dB",
                  r);
  const CHANGE changes[] = {
      {3000, IM_WIDTH, -50},         {6000, IM_WIDTH + 2, 70},
      {9000, IM_STEREOIZE, 2},       {12000, IM_STZ_TIME, 9},
      {15000, IM_RECOVER_GAIN, -20}, {18000, IM_STEREOIZE, 1}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int b = 0; b < 3; b++) {
    state = im_inst((const float[]){IM_RECOVER, 1, -1});
    noise(g_sound, LEN, 9);
    run(type, state, g_sound, LEN, changes, 6, blocks[b]);
    drop(type, state);
    h[b] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == IMAGER_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.mbdynamics (Ozone 11's Dynamics) ------------------------------- */

#define MBDYN_RENDER_HASH 0xff045f7dc7c0f907ull

static void *mb_inst(const float *set) {
  const DAW_DEVICE_TYPE *type = &daw_mbdynamics_type;
  float params[MBD_PARAMS];

  for (uint32_t i = 0; i < MBD_PARAMS; i++) {
    params[i] = type->params[i].def;
  }

  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    params[(uint32_t)set[i]] = set[i + 1];
  }

  DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, type, NULL, params};
  void *state = calloc(1, type->size(&setup));

  type->init(state, &setup, NULL);
  for (uint32_t i = 0; i < MBD_PARAMS; i++) {
    type->set_param(state, i, params[i]);
  }

  type->prepare(state);
  return state;
}

/* a 50 Hz sine at -6 dBFS through, its level (dB) over the second half */
static double mb_level(const float *set) {
  const DAW_DEVICE_TYPE *type = &daw_mbdynamics_type;
  void *state = mb_inst(set);

  sine(g_sound, LEN, 50, 0.5f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);

  return db(level(g_sound, LEN / 2, LEN) / 0.5);
}

/* under its thresholds: the input late by its latency (8 ms); a 50 Hz
 * sine 14 dB over the low band's -20 at 4:1 down 10.5 dB, held through
 * the waveform (the peak's window and hold), the band's mix 0 passing it;
 * the "Lim" stage alone (the compressor at 1:1) 14 dB over at 10:1 down
 * 12.6; moving, any block size the same bits */
static void test_mbdynamics(void) {
  const DAW_DEVICE_TYPE *type = &daw_mbdynamics_type;
  void *state = mb_inst(NULL);
  const uint32_t lat = type->latency(state);

  noise(g_sound, LEN, 3);
  memcpy(g_key, g_sound, sizeof(float) * 2 * LEN);
  run(type, state, g_sound, LEN, NULL, 0, 333);
  drop(type, state);
  double worst = 0.0;

  for (uint32_t i = lat; i < LEN; i++) {
    for (int c = 0; c < 2; c++) {
      worst = fmax(worst, fabs(g_sound[2 * i + c] - g_key[2 * (i - lat) + c]));
    }
  }

  DAW_TEST_ASSERT(lat == 384 && worst < 1e-5,
                  "under its thresholds: the input %u frames late (%.1e off)",
                  lat, worst);
  const float b1 = (float)MBD_BAND(0);
  /* a release of 1 s: its peak held over 33 ms, past a 50 Hz trough */
  const float comp[] = {MBD_SPLIT,
                        1000,
                        b1 + MBD_THRESHOLD,
                        -20,
                        b1 + MBD_RATIO,
                        4,
                        b1 + MBD_RELEASE,
                        1000,
                        -1};
  const float dry[] = {MBD_SPLIT,
                       1000,
                       b1 + MBD_THRESHOLD,
                       -20,
                       b1 + MBD_RATIO,
                       4,
                       b1 + MBD_RELEASE,
                       1000,
                       b1 + MBD_BAND_MIX,
                       0,
                       -1};
  const float lim[] = {MBD_SPLIT,
                       1000,
                       b1 + MBD_RATIO,
                       1,
                       b1 + MBD_LIM_ON,
                       1,
                       b1 + MBD_LIM_THRESHOLD,
                       -20,
                       b1 + MBD_LIM_RATIO,
                       10,
                       b1 + MBD_RELEASE,
                       1000,
                       -1};
  const double c = mb_level(comp);
  const double d = mb_level(dry);
  const double l = mb_level(lim);
  DAW_TEST_ASSERT(fabs(c + 10.5) < 0.2 && fabs(d) < 0.01 &&
                      fabs(l + 12.6) < 0.2,
                  "a 50 Hz sine 14 dB over: 4:1 %.2f dB, its mix 0 %.3f, the "
                  "lim stage at 10:1 %.2f",
                  c, d, l);
  const CHANGE changes[] = {{3000, MBD_BAND(0) + MBD_THRESHOLD, -30},
                            {6000, MBD_BAND(1) + MBD_RATIO, 8},
                            {9000, MBD_BAND(2) + MBD_LIM_ON, 1},
                            {12000, MBD_DETECTOR, 1},
                            {15000, MBD_MIX, 60},
                            {18000, MBD_BAND(3) + MBD_GAIN, -6}};
  const float loud[] = {MBD_BAND(1) + MBD_THRESHOLD, -30,
                        MBD_BAND(2) + MBD_THRESHOLD, -30, -1};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int b = 0; b < 3; b++) {
    state = mb_inst(loud);
    noise(g_sound, LEN, 9);
    run(type, state, g_sound, LEN, changes, 6, blocks[b]);
    drop(type, state);
    h[b] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == MBDYN_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* g2: what its panel shows -- a 50 Hz sine at -6 dBFS in the low band,
 * 14 dB over its -20 at 4:1: its level read as the sine's peak, its gain
 * the 10.5 dB down it's heard at; half its band mix, half the gain; the
 * others nearly silent and untouched; two bands, the two past read
 * nothing; a reading a process() that made a block of its own (128) */
static void test_mbdynamics_reading(void) {
  const DAW_DEVICE_TYPE *type = &daw_mbdynamics_type;
  const float b1 = (float)MBD_BAND(0);
  float set[] = {MBD_SPLIT,
                 1000,
                 b1 + MBD_THRESHOLD,
                 -20,
                 b1 + MBD_RATIO,
                 4,
                 b1 + MBD_RELEASE,
                 1000,
                 b1 + MBD_BAND_MIX,
                 100,
                 MBD_N_BANDS,
                 4,
                 -1};
  void *state = mb_inst(set);
  DAW_MBD_READING reading;
  daw_mbdynamics_read(state, &reading);
  DAW_TEST_ASSERT(reading.blocks == 0 && reading.gain[0] == 1.0f &&
                      reading.level[0] == 0.0f,
                  "before it plays: no level, no gain");
  sine(g_sound, LEN, 50, 0.5f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  daw_mbdynamics_read(state, &reading);
  drop(type, state);
  DAW_TEST_ASSERT(fabs(db(reading.level[0]) + 6.0) < 0.3 &&
                      fabs(db(reading.gain[0]) + 10.5) < 0.3,
                  "the low band: its level %.2f dB, its gain %.2f dB",
                  db(reading.level[0]), db(reading.gain[0]));
  DAW_TEST_ASSERT(
      db(reading.level[1]) < -30.0 && db(reading.level[3]) < -30.0 &&
          fabs(db(reading.gain[1])) < 0.01 && fabs(db(reading.gain[3])) < 0.01,
      "the others: %.1f and %.1f dB, untouched", db(reading.level[1]),
      db(reading.level[3]));
  DAW_TEST_ASSERT(reading.blocks == (LEN + 511) / 512,
                  "a reading a process (%u)", reading.blocks);
  const double full = reading.gain[0];

  set[9] = 50; /* its band mix */
  set[11] = 2; /* two bands */
  state = mb_inst(set);
  sine(g_sound, LEN, 50, 0.5f);
  run(type, state, g_sound, LEN, NULL, 0, 7);
  daw_mbdynamics_read(state, &reading);
  drop(type, state);
  DAW_TEST_ASSERT(fabs(reading.gain[0] - (0.5 + 0.5 * full)) < 0.01,
                  "its band mix at half: the gain half way (%.3f of %.3f)",
                  (double)reading.gain[0], full);
  DAW_TEST_ASSERT(reading.level[2] == 0.0f && reading.gain[2] == 1.0f &&
                      reading.level[3] == 0.0f && reading.gain[3] == 1.0f,
                  "two bands: the two past them read nothing");
  DAW_TEST_ASSERT(reading.blocks == LEN / 128,
                  "blocks of 7: a reading a block it made (%u)",
                  reading.blocks);
}

/* --- daw.vintagecomp (Ozone 11's Vintage Compressor) ------------------ */

#define VCOMP_RENDER_HASH 0xaa07f956aa363afdull

/* a square (1 kHz) of amp dB through `count` halves of a second, the last's
 * second half's level against the input's (dB) */
static double vc_level(const float *set, double amp, int count) {
  const DAW_DEVICE_TYPE *type = &daw_vintagecomp_type;
  void *state = inst(type, set);

  for (int k = 0; k < count; k++) {
    square(g_sound, LEN, from_db(amp));
    run(type, state, g_sound, LEN, NULL, 0, 512);
  }

  drop(type, state);
  return db(level(g_sound, LEN / 2, LEN) / (sqrt(2.0) * from_db(amp)));
}

/* under its threshold: untouched; sharp, 4:1, 12 dB over: 9 dB down (the
 * feedback's static curve, the shortest attack's shortfall nothing; the
 * key's 20 Hz high pass lifts the square's edges ~0.2 dB more); the
 * auto gain bringing it back up; smooth far gentler; a bell on the key
 * at the square's fundamental: more; moving, any block size the same
 * bits */
static void test_vintagecomp(void) {
  const double quiet = vc_level(NULL, -30, 1);
  DAW_TEST_ASSERT(fabs(quiet) < 1e-4, "under its threshold: untouched (%.5f)",
                  quiet);
  const float sharp[] = {VC_THRESHOLD, -20,        VC_RATIO, 4,       VC_ATTACK,
                         0.1f,         VC_RELEASE, 150,      VC_MODE, VC_SHARP,
                         VC_AUTO_GAIN, 0,          -1};
  const float autog[] = {VC_THRESHOLD, -20, VC_RATIO, 4,        VC_ATTACK, 0.1f,
                         VC_RELEASE,   150, VC_MODE,  VC_SHARP, -1};
  const float smooth[] = {
      VC_THRESHOLD, -20,        VC_RATIO, 4,       VC_ATTACK,
      0.1f,         VC_RELEASE, 150,      VC_MODE, VC_SMOOTH,
      VC_AUTO_GAIN, 0,          -1};
  const float bell[] = {VC_THRESHOLD,
                        -20,
                        VC_RATIO,
                        4,
                        VC_ATTACK,
                        0.1f,
                        VC_RELEASE,
                        150,
                        VC_MODE,
                        VC_SHARP,
                        VC_AUTO_GAIN,
                        0,
                        VC_SC_BELL_FREQ,
                        1000,
                        VC_SC_BELL_GAIN,
                        8,
                        VC_SC_BELL_Q,
                        2,
                        -1};
  const double s = vc_level(sharp, -8, 2);
  const double a = vc_level(autog, -8, 6);
  const double m = vc_level(smooth, -8, 2);
  const double b = vc_level(bell, -8, 2);
  DAW_TEST_ASSERT(fabs(s + 9.2) < 0.1 && fabs(a) < 0.05 && m > s + 3.0 &&
                      b < s - 2.0,
                  "12 dB over at 4:1: sharp %.2f dB, auto gain %.3f, smooth "
                  "%.2f, a +8 dB bell on the key %.2f",
                  s, a, m, b);
  const DAW_DEVICE_TYPE *type = &daw_vintagecomp_type;
  const CHANGE changes[] = {
      {3000, VC_THRESHOLD, -30},    {6000, VC_RATIO, 8},
      {9000, VC_MODE, VC_BALANCED}, {12000, VC_SC_SHELF_GAIN, 6},
      {15000, VC_AUTO_GAIN, 0},     {18000, VC_OUTPUT, -6}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    void *state = inst(type, NULL);
    noise(g_sound, LEN, 9);
    run(type, state, g_sound, LEN, changes, 6, blocks[k]);
    drop(type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == VCOMP_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.maximizer (Ozone 11's Maximizer, IRC IV as a model) ---------- */

#define MAXIM_RENDER_HASH 0x03ff2a919c44b83cull

/* quiet: the input up by its gain, its latency late; loud noise 12 dB
 * up: nothing past its ceiling, and close to it; moving, any block size
 * the same bits */
static void test_maximizer(void) {
  const DAW_DEVICE_TYPE *type = &daw_maximizer_type;
  const float quiet[] = {MX_GAIN, 6, MX_CEILING, 0, -1};
  void *state = inst(type, quiet);
  const uint32_t late = type->latency(state);

  noise(g_sound, LEN, 3);
  for (uint32_t i = 0; i < 2 * LEN; i++) {
    g_sound[i] *= 0.2f;
  }

  static float x[2 * LEN];
  memcpy(x, g_sound, sizeof(x));
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  double worst = 0.0;

  for (uint32_t i = 0; i < 2 * (LEN - late); i++) {
    const double e = fabs(g_sound[i + 2 * late] - from_db(6) * x[i]);
    worst = e > worst ? e : worst;
  }

  DAW_TEST_ASSERT(late > 0 && late < 64 && worst < 1e-5,
                  "quiet: up 6 dB, %u frames late (%.2g off)", late, worst);
  const float loud[] = {MX_GAIN, 12, MX_CEILING, -1, -1};

  state = inst(type, loud);
  noise(g_sound, LEN, 5);
  run(type, state, g_sound, LEN, NULL, 0, 333);
  drop(type, state);
  float top = 0.0f;

  for (uint32_t i = 0; i < 2 * LEN; i++) {
    top = fabsf(g_sound[i]) > top ? fabsf(g_sound[i]) : top;
  }

  DAW_TEST_ASSERT(top <= from_db(-1) * (1.0f + 1e-6f) && top > from_db(-1.3),
                  "loud: held under its -1 dB ceiling (%.2f dB)", db(top));
  const CHANGE changes[] = {{6000, MX_GAIN, 9}, {12000, MX_CEILING, -3}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    state = inst(type, NULL);
    noise(g_sound, LEN, 9);
    run(type, state, g_sound, LEN, changes, 2, blocks[k]);
    drop(type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == MAXIM_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.serumfx (Serum 1 FX, measured) --------------------------------- */

#define SERUMFX_RENDER_HASH 0x28e7364a26456bfdull

static float peak(const float *x, uint32_t from, uint32_t to) {
  float peak = 0.0f;
  for (uint32_t i = 2 * from; i < 2 * to; i++) {
    peak = fabsf(x[i]) > peak ? fabsf(x[i]) : peak;
  }

  return peak;
}

/* the Downsample's hold (the first one a frame short, Serum's start),
 * Serum's mix law, the Flg + comb's two taps, the bank's band-passes
 * summed, the EQ's shelf and its +-4 hold, the output; the same bits in
 * any blocks */
static void test_serumfx(void) {
  const DAW_DEVICE_TYPE *type = &daw_multifx_type;
  float ramp[32];

  for (uint32_t i = 0; i < 32; i++) {
    ramp[i] = g_sound[2 * i] = g_sound[2 * i + 1] = (float)i * 1e-4f;
  }

  const float hold[] = {SFX_DIST_ON, 1, SFX_HOLD, 4, SFX_DIST_MIX, 100, -1};
  void *state = inst(type, hold);

  run(type, state, g_sound, 32, NULL, 0, 7);
  drop(type, state);
  DAW_TEST_ASSERT(g_sound[2 * 2] == 0.0f && g_sound[2 * 3] == ramp[3] &&
                      g_sound[2 * 6] == ramp[3] && g_sound[2 * 7] == ramp[7],
                  "the hold: frame 0 to 2, then 3 to 6, then 7 on");

  for (uint32_t i = 0; i < 64; i++) {
    g_sound[2 * i] = g_sound[2 * i + 1] = 0.1f;
  }

  const float half[] = {SFX_DIST_ON, 1, SFX_DIST_MIX, 50, -1};
  state = inst(type, half);
  run(type, state, g_sound, 64, NULL, 0, 64);
  drop(type, state);
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 63] - 0.125f) < 1e-6f,
                  "a mix of 50 %%: wet 1/2, dry 3/4 (%.6f)", g_sound[2 * 63]);
  impulse(g_sound, 400);
  const float comb[] = {SFX_FIL_ON,    1,   SFX_FIL_MIX, 100,
                        SFX_COMB_FREQ, 480, -1};

  state = inst(type, comb);
  run(type, state, g_sound, 400, NULL, 0, 128);
  drop(type, state);
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 1] - 0.5f) < 1e-6f &&
                      fabsf(g_sound[2 * 101] - 0.5f) < 1e-6f &&
                      fabsf(g_sound[0]) < 1e-6f &&
                      fabsf(g_sound[2 * 50]) < 1e-6f,
                  "Flg +: half a frame late, half a period (100 frames) after");
  const float bank[] = {SFX_FIL_ON,
                        1,
                        SFX_FIL_TYPE,
                        SFX_BANK,
                        SFX_FIL_MIX,
                        100,
                        SFX_FORMANT,
                        1000,
                        SFX_FORMANT + 2,
                        1000,
                        SFX_FORMANT + 4,
                        1000,
                        SFX_FORMANT + 6,
                        1000,
                        SFX_FORMANT + 8,
                        1000,
                        -1};

  state = inst(type, bank);
  sine(g_sound, LEN, 1000, 0.1f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  const double five = db(level(g_sound, LEN / 2, LEN) / 0.1);
  DAW_TEST_ASSERT(fabs(five - db(5)) < 0.05,
                  "five band-passes at the sine's frequency: 5x (%.2f dB)",
                  five);
  const float shelf[] = {SFX_EQ_ON, 1, SFX_LO_FREQ, 200, SFX_LO_GAIN, 12, -1};

  state = inst(type, shelf);
  sine(g_sound, LEN, 30, 0.1f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  const double lo = db(level(g_sound, LEN / 2, LEN) / 0.1);

  state = inst(type, shelf);
  sine(g_sound, LEN, 30, 2.0f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  const float top = peak(g_sound, LEN / 2, LEN);
  DAW_TEST_ASSERT(lo > 11.0 && lo < 12.0 && top == 4.0f,
                  "the EQ's low shelf +12 dB below it (%.2f dB), its output "
                  "held to 4 (%.3f)",
                  lo, top);
  const float out[] = {SFX_OUTPUT, -6, -1};

  state = inst(type, out);
  sine(g_sound, LEN, 440, 0.1f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  DAW_TEST_ASSERT(fabs(db(level(g_sound, LEN / 2, LEN) / 0.1) + 6) < 0.01,
                  "the output -6 dB");
  const float all[] = {SFX_DIST_ON, 1, SFX_HOLD,    44,   SFX_DIST_MIX, 14,
                       SFX_EQ_ON,   1, SFX_LO_GAIN, 5.7f, SFX_FIL_ON,   1,
                       SFX_FIL_MIX, 5, -1};
  const CHANGE changes[] = {{6000, SFX_FIL_MIX, 40},
                            {12000, SFX_COMB_FREQ, 900}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    state = inst(type, all);
    noise(g_sound, LEN, 11);
    run(type, state, g_sound, LEN, changes, 2, blocks[k]);
    drop(type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == SERUMFX_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.phaser (v4d3) ------------------------------------------------- */

#define PHASER_KHS_HASH 0x0535149b5bf4e305ull
#define PHASER_RENDER_HASH 0xc97a7575524027cdull

static double ph_level(const float *set, double hz) {
  const DAW_DEVICE_TYPE *type = &daw_phaser_type;
  void *state = inst(type, set);

  sine(g_sound, LEN, hz, 0.25f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);

  return db(level(g_sound, LEN / 2, LEN) / 0.25);
}

/* still (no sweep): a notch at the phaser's frequency, the flanger's
 * comb at 1 / (2 time); dry/wet 0 the input's bits; the barberpole's
 * taps fading in and out, no step */
static void test_phaser(void) {
  const float ph[] = {PH_NOTCHES, 1, PH_FREQ, 800, PH_AMOUNT, 0, -1};
  const double at = ph_level(ph, 800);
  const double off = ph_level(ph, 60);
  DAW_TEST_ASSERT(at < -40 && off > -0.5,
                  "a phaser's notch at 800 Hz still: %.1f dB, 60 Hz %.2f", at,
                  off);
  /* four stages turn 800 Hz a whole turn: in phase there, its notches
   * either side (where they're -180 and -540 degrees) */
  const float ph2[] = {PH_NOTCHES, 2, PH_FREQ, 800, PH_AMOUNT, 0, -1};
  const double mid = ph_level(ph2, 800);
  DAW_TEST_ASSERT(fabs(mid) < 0.01 && ph_level(ph2, 800 * 0.4142) < -40,
                  "two notches: 800 Hz kept (%.3f dB), one at 331 Hz", mid);
  const float fl[] = {PH_MODE, 1, PH_TIME, 1, PH_DEPTH, 0, -1};
  const double comb = ph_level(fl, 500);
  const double peak = ph_level(fl, 1000);
  DAW_TEST_ASSERT(comb < -40 && fabs(peak) < 0.1,
                  "a flanger at 1 ms still: 500 Hz %.1f dB, 1 kHz %.2f", comb,
                  peak);
  const DAW_DEVICE_TYPE *type = &daw_phaser_type;
  void *state = inst(type, (const float[]){PH_MIX, 0, -1});

  noise(g_sound, LEN, 3);
  memcpy(g_key, g_sound, sizeof(float) * 2 * LEN);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  DAW_TEST_ASSERT(!memcmp(g_sound, g_key, sizeof(float) * 2 * LEN),
                  "dry/wet 0: the input's bits");
  state = inst(type, (const float[]){PH_MODE, 1, PH_BARBERPOLE, 1, PH_TIME, 5,
                                     PH_DEPTH, 0, PH_SCROLL, 2, -1});
  sine(g_sound, LEN, 300, 0.5f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  float worst = 0.0f;

  for (uint32_t i = 1; i < LEN; i++) {
    const float diff = fabsf(g_sound[2 * i] - g_sound[2 * i - 2]);
    worst = diff > worst ? diff : worst;
  }

  /* 300 Hz at 0.5 moves 0.0196 a frame at most */
  DAW_TEST_ASSERT(worst < 0.025f,
                  "a barberpole scrolling at 2 Hz: no step (%.4f a frame)",
                  worst);

  const CHANGE changes[] = {{3000, PH_FEEDBACK, 70}, {6000, PH_AMOUNT, 90},
                            {9000, PH_MODE, 1},      {12000, PH_BARBERPOLE, 1},
                            {15000, PH_SCROLL, -1},  {18000, PH_PHASE, 90}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int b = 0; b < 3; b++) {
    state = inst(type, (const float[]){PH_RATE, 3, PH_NOTCHES, 6, -1});
    noise(g_sound, LEN, 11);
    run(type, state, g_sound, LEN, changes, 6, blocks[b]);
    drop(type, state);
    h[b] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == PHASER_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.ensemble (Kilohearts' Ensemble) -------------------------------- */

#define ENSEMBLE_RENDER_HASH 0x40450f731988cae0ull

/* the frame of the left (ch 0) or right channel's loudest sample */
static uint32_t loudest(const float *x, uint32_t frames, int ch) {
  uint32_t at = 0;
  for (uint32_t i = 0; i < frames; i++) {
    if (fabsf(x[2 * i + ch]) > fabsf(x[2 * at + ch])) {
      at = i;
    }
  }

  return at;
}

/* its latency the centre (784 frames at 48k), dry/wet 0 the input that
 * late to the bit; an impulse's voices all within the span around it,
 * a channel's never in the other; two voices one the other's mirror;
 * noise through six as loud as it came (the gains' squares sum to 1;
 * smoothed, the line's cubic droops in the top octave) */
static void test_ensemble(void) {
  const DAW_DEVICE_TYPE *type = &daw_ensemble_type;
  void *state = inst(type, (const float[]){ENS_MIX, 0, -1});
  const uint32_t latency = type->latency(state);
  const uint32_t span = 576;

  DAW_TEST_ASSERT(latency == 784 && type->tail(state) == latency + span + 4,
                  "a latency of %u frames, a tail of %u", latency,
                  type->tail(state));
  noise(g_sound, LEN, 5);
  memcpy(g_key, g_sound, sizeof(float) * 2 * LEN);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  int same = 1;

  for (uint32_t i = 0; i < 2 * LEN; i++) {
    same &= g_sound[i] == (i < 2 * latency ? 0.0f : g_key[i - 2 * latency]);
  }

  DAW_TEST_ASSERT(same, "dry/wet 0: the input 784 frames late, its bits");

  state = inst(type, (const float[]){ENS_VOICES, 16, ENS_SPREAD, 100, -1});
  memset(g_sound, 0, sizeof(float) * 2 * LEN);
  g_sound[0] = 1.0f;
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  double inside = 0.0;
  double outside = 0.0;
  double right = 0.0;

  for (uint32_t i = 0; i < LEN; i++) {
    const double e = (double)g_sound[2 * i] * g_sound[2 * i];
    if (i + 4 >= latency - span && i <= latency + span + 4) {
      inside += e;
    }

    else {
      outside += e;
    }

    right += (double)g_sound[2 * i + 1] * g_sound[2 * i + 1];
  }

  DAW_TEST_ASSERT(outside < 1e-12 && right == 0.0 && inside > 0.5,
                  "an impulse on the left: 16 voices within 12 ms of the "
                  "centre (%.3g outside), none on the right",
                  outside);

  state = inst(type, (const float[]){ENS_VOICES, 2, ENS_SPREAD, 100, -1});
  memset(g_sound, 0, sizeof(float) * 2 * LEN);
  g_sound[0] = g_sound[1] = 1.0f;
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  const uint32_t count = loudest(g_sound, LEN, 0);
  const uint32_t r = loudest(g_sound, LEN, 1);

  DAW_TEST_ASSERT(count != r && count + r >= 2 * latency - 1 &&
                      count + r <= 2 * latency + 1,
                  "two voices: the left's at %u, the right's at %u, mirrored "
                  "round %u",
                  count, r, latency);

  state = inst(type, (const float[]){ENS_SPREAD, 38, -1});
  noise(g_sound, LEN, 9);

  for (int pass = 0; pass < 4; pass++) {
    for (uint32_t i = 2 * LEN - 1; i >= 2; i--) {
      g_sound[i] = 0.5f * (g_sound[i] + g_sound[i - 2]);
    }
  }

  const double in = level(g_sound, LEN / 4, LEN - latency);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  const double out = level(g_sound, LEN / 4 + latency, LEN);
  DAW_TEST_ASSERT(fabs(db(out / in)) < 0.5,
                  "noise through six voices: %+.2f dB", db(out / in));

  const CHANGE changes[] = {{3000, ENS_DETUNE, 100}, {6000, ENS_SPREAD, 0},
                            {9000, ENS_VOICES, 7},   {12000, ENS_MOTION, 1},
                            {15000, ENS_MIX, 40},    {18000, ENS_VOICES, 16}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int b = 0; b < 3; b++) {
    state = inst(type, NULL);
    noise(g_sound, LEN, 13);
    run(type, state, g_sound, LEN, changes, 6, blocks[b]);
    drop(type, state);
    h[b] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == ENSEMBLE_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* Kilohearts' modes: second-order stages, a notch each where the
 * analog prototype puts them (order 2 at 1 kHz: 0.5176 and 1.932 of it,
 * in phase at 1 kHz); the triangle from its bottom (four octaves under:
 * a notch at 62.5 Hz at once); the shifted barberpole -- dry/wet 0 one
 * line (the input shifted: its level flat), 100 % two a scroll apart
 * (the level beating at it) */
static double env_range(const float *x, uint32_t from, uint32_t to) {
  float lo = 1e9f;
  float hi = 0.0f;

  for (uint32_t a = from; a + 480 <= to; a += 480) {
    float peak = 0.0f;
    for (uint32_t i = a; i < a + 480; i++) {
      peak = fmaxf(peak, fabsf(x[2 * i]));
    }

    lo = fminf(lo, peak);
    hi = fmaxf(hi, peak);
  }

  return db(hi / lo);
}

static void test_phaser_khs(void) {
  const float two[] = {PH_STAGE_KIND, 1,         PH_NOTCHES, 2, PH_FREQ,
                       1000,          PH_AMOUNT, 0,          -1};
  const double level = ph_level(two, 517.6);
  const double level_at = ph_level(two, 1931.9);
  const double mid = ph_level(two, 1000);
  DAW_TEST_ASSERT(level < -30 && level_at < -30 && fabs(mid) < 0.05,
                  "second order, two stages at 1 kHz: notches at 517.6 Hz "
                  "(%.1f dB) and 1931.9 (%.1f), 1 kHz %.2f",
                  level, level_at, mid);
  const float tri[] = {PH_STAGE_KIND, 1,         PH_NOTCHES, 1,        PH_FREQ,
                       1000,          PH_AMOUNT, 80,         PH_SHAPE, 1,
                       PH_RATE,       0.01f,     -1};
  const double bottom = ph_level(tri, 62.5);
  DAW_TEST_ASSERT(bottom < -20,
                  "a triangle from its bottom: 4 octaves under 1 kHz at "
                  "once (%.1f dB)",
                  bottom);
  const DAW_DEVICE_TYPE *type = &daw_phaser_type;
  double range[2];
  const float wet[2] = {0, 100};

  for (int k = 0; k < 2; k++) {
    void *state =
        inst(type, (const float[]){PH_MODE, 1, PH_BARBERPOLE, 1, PH_SCROLL_MODE,
                                   1, PH_SCROLL, 2, PH_TIME, 0.9f, PH_DEPTH, 0,
                                   PH_MIX, wet[k], -1});
    sine(g_sound, LEN, 1000, 0.5f);
    run(type, state, g_sound, LEN, NULL, 0, 512);
    drop(type, state);
    range[k] = env_range(g_sound, LEN / 10, LEN);
  }

  DAW_TEST_ASSERT(range[0] < 0.3 && range[1] > 10,
                  "the shift: wet 0 one shifted line (%.2f dB of beating), "
                  "100 %% two (%.1f dB)",
                  range[0], range[1]);
  const CHANGE changes[] = {{3000, PH_NOTCHES, 6},  {6000, PH_AMOUNT, 90},
                            {9000, PH_MODE, 1},     {12000, PH_BARBERPOLE, 1},
                            {15000, PH_SCROLL, -1}, {18000, PH_PHASE, 90}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int b = 0; b < 3; b++) {
    void *state =
        inst(type, (const float[]){PH_RATE, 3, PH_STAGE_KIND, 1, PH_SHAPE, 1,
                                   PH_SCROLL_MODE, 1, -1});
    noise(g_sound, LEN, 17);
    run(type, state, g_sound, LEN, changes, 6, blocks[b]);
    drop(type, state);
    h[b] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "Kilohearts' modes moving: blocks of 1024, 333 and 7 the "
                  "same bits");
  DAW_TEST_ASSERT(h[0] == PHASER_KHS_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.reverser (v4d4) ----------------------------------------------- */

#define REVERSER_RENDER_HASH 0xf99c76865c24ea11ull

static void ramp(float *x, uint32_t frames) {
  for (uint32_t i = 0; i < frames; i++) {
    x[2 * i] = x[2 * i + 1] = (float)i / (float)frames;
  }
}

/* a rising ramp comes out falling: each slice the one before it,
 * backwards (exactly, between the fades); synced to the tempo; a sine
 * across the turns without a step; dry/wet 0 the input's bits */
static void test_reverser(void) {
  const DAW_DEVICE_TYPE *type = &daw_reverser_type;
  void *state =
      inst(type, (const float[]){RVS_SYNC, 0, RVS_TIME, 100, RVS_FADE, 0, -1});

  ramp(g_sound, LEN);
  memcpy(g_key, g_sound, sizeof(float) * 2 * LEN);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  int exact = 1;

  for (uint32_t count = 200; count < 4600; count++) {
    exact &=
        g_sound[2 * (2 * 4800 + count)] == g_key[2 * (2 * 4800 - 1 - count)];
  }

  DAW_TEST_ASSERT(exact && g_sound[2 * (2 * 4800 + 1000)] <
                               g_sound[2 * (2 * 4800 + 200)],
                  "100 ms slices: the third the second backwards, exactly");
  state = inst(type, (const float[]){RVS_DIV, 2, -1});
  ramp(g_sound, LEN);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  DAW_TEST_ASSERT(g_sound[2 * (6000 + 3000)] == g_key[2 * 2999],
                  "a synced 1/16 at 120: 6000 frames a slice");
  state =
      inst(type, (const float[]){RVS_SYNC, 0, RVS_TIME, 50, RVS_FADE, 30, -1});
  sine(g_sound, LEN, 200, 0.5f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  float worst = 0.0f;

  for (uint32_t i = 1; i < LEN; i++) {
    const float diff = fabsf(g_sound[2 * i] - g_sound[2 * i - 2]);
    worst = diff > worst ? diff : worst;
  }

  /* 200 Hz at 0.5 moves 0.0131 a frame at most */
  DAW_TEST_ASSERT(worst < 0.02f, "a sine across the slices: no step (%.4f)",
                  worst);
  state = inst(type, (const float[]){RVS_MIX, 0, -1});
  noise(g_sound, LEN, 4);
  memcpy(g_key, g_sound, sizeof(float) * 2 * LEN);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  DAW_TEST_ASSERT(!memcmp(g_sound, g_key, sizeof(float) * 2 * LEN),
                  "dry/wet 0: the input's bits");

  const CHANGE changes[] = {{3000, RVS_FADE, 80},
                            {7000, RVS_SYNC, 0},
                            {9000, RVS_TIME, 20},
                            {15000, RVS_MIX, 40},
                            {19000, RVS_SYNC, 1}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int b = 0; b < 3; b++) {
    state = inst(type, (const float[]){RVS_DIV, 0, -1});
    noise(g_sound, LEN, 12);
    run(type, state, g_sound, LEN, changes, 5, blocks[b]);
    drop(type, state);
    h[b] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == REVERSER_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.shifter (v4d5) ------------------------------------------------ */

#define SHIFTER_RENDER_HASH 0x0c5a406b354fcb46ull

/* channel ch's amplitude at hz over [from, to): a Hann-windowed DFT bin */
static double tone(const float *x, int ch, uint32_t from, uint32_t to,
                   double hz) {
  double re = 0.0;
  double im = 0.0;
  double wsum = 0.0;

  for (uint32_t i = from; i < to; i++) {
    const double w =
        0.5 - 0.5 * cos(2.0 * 3.141592653589793 * (i - from) / (to - from));
    const double a = 2.0 * 3.141592653589793 * hz * i / RATE;

    re += w * x[2 * i + ch] * cos(a);
    im += w * x[2 * i + ch] * sin(a);
    wsum += w;
  }

  return 2.0 * sqrt(re * re + im * im) / wsum;
}

static void shifted_at(const float *set, double hz) {
  const DAW_DEVICE_TYPE *type = &daw_shifter_type;
  void *state = inst(type, set);

  sine(g_sound, LEN, hz, 0.25f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
}

static void shifted(const float *set) { shifted_at(set, 1000); }

/* 1 kHz moved 300 Hz up, down, both ways (ring), the right side the
 * other way (wide) */
static void test_shifter(void) {
  shifted((const float[]){SH_SHIFT, 300, -1});
  const double up = db(tone(g_sound, 0, LEN / 2, LEN, 1300) / 0.25);
  const double mirror = db(tone(g_sound, 0, LEN / 2, LEN, 700) / 0.25);
  const double left = db(tone(g_sound, 0, LEN / 2, LEN, 1000) / 0.25);

  DAW_TEST_ASSERT(fabs(up) < 0.1 && mirror < -40 && left < -40,
                  "+300 Hz: 1300 Hz %.2f dB, 700 Hz %.1f, 1 kHz %.1f", up,
                  mirror, left);
  shifted((const float[]){SH_SHIFT, -300, -1});
  const double down = db(tone(g_sound, 0, LEN / 2, LEN, 700) / 0.25);

  DAW_TEST_ASSERT(fabs(down) < 0.1 &&
                      db(tone(g_sound, 0, LEN / 2, LEN, 1300) / 0.25) < -40,
                  "-300 Hz: 700 Hz %.2f dB", down);
  /* down past 0 Hz: gone, not folded back up; near 0 Hz the plugin's
   * low cut, its corner going with the shift (Kilohearts' Frequency
   * Shifter: -4.4 dB at 80 Hz shifting -769, -3.7 at 300 shifting
   * -3000); shifting up, none */
  shifted((const float[]){SH_SHIFT, -1100, -1});
  const double folded = db(tone(g_sound, 0, LEN / 2, LEN, 100) / 0.25);
  shifted_at((const float[]){SH_SHIFT, -768.9f, -1}, 848.9);
  const double low = db(tone(g_sound, 0, LEN / 2, LEN, 80) / 0.25);
  shifted_at((const float[]){SH_SHIFT, -3000, -1}, 3300);
  const double far = db(tone(g_sound, 0, LEN / 2, LEN, 300) / 0.25);
  shifted((const float[]){SH_SHIFT, 20, -1});
  const double up20 = db(tone(g_sound, 0, LEN / 2, LEN, 1020) / 0.25);

  DAW_TEST_ASSERT(folded < -40 && fabs(low + 4.4) < 0.6 &&
                      fabs(far + 3.7) < 1.2 && fabs(up20) < 0.1,
                  "-1100 Hz: 100 Hz %.1f dB (not folded); -769: 80 Hz "
                  "%.2f; -3000: 300 Hz %.2f; +20: 1020 Hz %.2f",
                  folded, low, far, up20);
  shifted((const float[]){SH_MODE, 1, SH_SHIFT, 300, -1});
  const double a = db(tone(g_sound, 0, LEN / 2, LEN, 700) / 0.25);
  const double b = db(tone(g_sound, 0, LEN / 2, LEN, 1300) / 0.25);

  DAW_TEST_ASSERT(fabs(a + 6.02) < 0.1 && fabs(b + 6.02) < 0.1,
                  "ring: both sidebands at -6 dB (%.2f, %.2f)", a, b);
  shifted((const float[]){SH_SHIFT, 300, SH_WIDE, 1, -1});
  DAW_TEST_ASSERT(fabs(db(tone(g_sound, 0, LEN / 2, LEN, 1300) / 0.25)) < 0.1 &&
                      fabs(db(tone(g_sound, 1, LEN / 2, LEN, 700) / 0.25)) <
                          0.1,
                  "wide: the left up, the right down");

  const DAW_DEVICE_TYPE *type = &daw_shifter_type;
  const CHANGE changes[] = {{3000, SH_SHIFT, -40},
                            {7000, SH_WIDE, 1},
                            {11000, SH_MODE, 1},
                            {15000, SH_MIX, 30}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    void *state = inst(type, (const float[]){SH_SHIFT, 1131, -1});
    noise(g_sound, LEN, 13);
    run(type, state, g_sound, LEN, changes, 4, blocks[k]);
    drop(type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == SHIFTER_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.transient (v4d6; measured in session 75) ---------------------- */

#define TRANSIENT_RENDER_HASH 0xf3aecbb12e7e168dull

/* 100 ms of silence, then a 220 Hz sine halving every 30 ms */
static void pluck(float *x, uint32_t frames) {
  memset(x, 0, (size_t)frames * 2 * sizeof(float));
  const uint32_t start = RATE / 10;

  for (uint32_t i = start; i < frames; i++) {
    const double t = (double)(i - start) / RATE;
    x[2 * i] = x[2 * i + 1] = (float)(0.5 * pow(0.5, t / 0.03) *
                                      sin(2 * 3.141592653589793 * 220 * t));
  }
}

/* g_y: the gain (dB) a level of -40 dB held half a second, then up by
 * `up` dB at frame 0 of a second half second, gets -- what the measures
 * were made of (Kilohearts' plugin's steps, notes/vst-replace.md) */
static double g_gain[LEN], g_held;

static void stepped(const float *set, double from, double up) {
  const DAW_DEVICE_TYPE *type = &daw_transient_type;
  void *state = inst(type, set);

  for (uint32_t i = 0; i < 2 * LEN; i++) {
    g_sound[i] = from_db(from);
  }

  run(type, state, g_sound, LEN, NULL, 0, 512);
  g_held = db(g_sound[2 * (LEN - 1)] / from_db(from));

  for (uint32_t i = 0; i < 2 * LEN; i++) {
    g_sound[i] = from_db(from + up);
  }

  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);

  for (uint32_t i = 0; i < LEN; i++) {
    g_gain[i] = db(g_sound[2 * i] / from_db(from + up));
  }
}

static double at_ms(double ms) { return g_gain[(uint32_t)(ms * RATE / 1000)]; }

/* the deepest point after the step, its dB and ms */
static double dip(double *ms) {
  uint32_t idx = 0;
  for (uint32_t i = 0; i < LEN; i++) {
    idx = g_gain[i] < g_gain[idx] ? i : idx;
  }

  *ms = 1000.0 * idx / RATE;
  return g_gain[idx];
}

static void test_transient(void) {
  const DAW_DEVICE_TYPE *type = &daw_transient_type;
  void *state = inst(type, (const float[]){-1});

  noise(g_sound, LEN, 6);
  memcpy(g_key, g_sound, sizeof(float) * 2 * LEN);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  DAW_TEST_ASSERT(!memcmp(g_sound, g_key, sizeof(float) * 2 * LEN),
                  "at its defaults: the input's bits");
  /* the plugin, attack 1, a 20 dB step: +0.26 held, 18.04 at 1 ms, 12.55
   * 20 ms on, 8.01 at 40; ours within 0.6, 1.0 and 0.8 (the model's
   * misses on a step: its steady ramps and the corpus' drums sit closer) */
  stepped((const float[]){TS_ATTACK, 100, -1}, -40, 20);
  DAW_TEST_ASSERT(fabs(g_held - 0.26) < 0.01 && fabs(at_ms(1) - 18.04) < 0.7 &&
                      fabs(at_ms(20) - 12.55) < 1.0 &&
                      fabs(at_ms(40) - 8.01) < 0.8,
                  "attack +100, 20 dB up: %.2f held, %.2f at 1 ms, %.2f at 20, "
                  "%.2f at 40",
                  g_held, at_ms(1), at_ms(20), at_ms(40));
  /* the plugin's onsets start past 6 dB; ours a little before (+0.9 dB at
   * 6) */
  stepped((const float[]){TS_ATTACK, 100, -1}, -40, 5);
  double top = -99;

  for (uint32_t i = 0; i < LEN; i++) {
    top = g_gain[i] > top ? g_gain[i] : top;
  }

  DAW_TEST_ASSERT(top < 0.27, "5 dB up: no onset (%.3f dB at most)", top);
  stepped((const float[]){TS_ATTACK, -50, -1}, -40, 20);
  DAW_TEST_ASSERT(fabs(at_ms(1) + 9.02) < 0.4,
                  "attack -50: the onset's half, down (%.2f dB; the plugin's "
                  "-9.02)",
                  at_ms(1));
  /* under -50 dB nothing counts as an onset */
  stepped((const float[]){TS_ATTACK, 100, -1}, -70, 10);
  top = -99;

  for (uint32_t i = 0; i < LEN; i++) {
    top = g_gain[i] > top ? g_gain[i] : top;
  }

  DAW_TEST_ASSERT(top < 0.27, "-70 to -60 dB: under the gate (%.3f)", top);
  /* sustain 1: +17.93 on a held level, 0.04 at the onset, back to
   * 15.64 300 ms on (ours within 1.5 at the onset: the followers refitted
   * on tones and a snare too take the step's first ms a little later,
   * the steps' traces 0.33 dB rms off over all, 0.35 before) */
  stepped((const float[]){TS_SUSTAIN, 100, -1}, -40, 20);
  DAW_TEST_ASSERT(fabs(at_ms(1)) < 1.5 && fabs(at_ms(300) - 15.64) < 0.5,
                  "sustain +100: %.2f dB at the onset, %.2f 300 ms on",
                  at_ms(1), at_ms(300));
  /* a second on, the start's own onset nearly let go */
  stepped((const float[]){TS_SUSTAIN, 100, -1}, -40, 0);
  DAW_TEST_ASSERT(fabs(g_gain[LEN - 1] - 17.93) < 0.1,
                  "sustain +100, a held level: %.2f dB", g_gain[LEN - 1]);
  /* pump 1: nothing at the onset, its dip -16.7 dB at 69 ms; speed 2
   * halves the time (36 ms) */
  double ms;
  stepped((const float[]){TS_PUMP, 100, -1}, -40, 40);
  double low = dip(&ms);

  DAW_TEST_ASSERT(fabs(at_ms(0.5)) < 0.1 && fabs(low + 16.97) < 0.7 &&
                      fabs(ms - 69) < 6,
                  "pump 100: %.2f dB at the onset, down to %.2f at %.1f ms",
                  at_ms(0.5), low, ms);
  stepped((const float[]){TS_PUMP, 100, TS_SPEED, 2, -1}, -40, 40);
  low = dip(&ms);
  DAW_TEST_ASSERT(fabs(ms - 36) < 4 && fabs(low + 16.96) < 0.7,
                  "speed 2: the dip at %.1f ms, %.2f dB", ms, low);
  state = inst(type, (const float[]){TS_CLIP, 1, -1});
  const float in[6] = {0.5f, 0.5f, 1.0f, -1.0f, 2.0f, -8.0f};

  memcpy(g_sound, in, sizeof in);
  run(type, state, g_sound, 3, NULL, 0, 512);
  drop(type, state);
  /* the plugin's: 0.96667 at 1, 0.99925 at 2, 0.99998 at 8 */
  DAW_TEST_ASSERT(g_sound[0] == 0.5f && fabsf(g_sound[2] - 0.96667f) < 1e-4f &&
                      fabsf(g_sound[3] + 0.96667f) < 1e-4f &&
                      fabsf(g_sound[4] - 0.99925f) < 1e-4f &&
                      fabsf(g_sound[5] + 0.99998f) < 1e-4f,
                  "clip: 0.5 through, 1 -> %.5f, 2 -> %.5f, -8 -> %.5f",
                  g_sound[2], g_sound[4], g_sound[5]);

  const CHANGE changes[] = {{3000, TS_ATTACK, 80},  {6000, TS_SUSTAIN, -60},
                            {9000, TS_SPEED, 2.5f}, {12000, TS_PUMP, 50},
                            {15000, TS_CLIP, 1},    {18000, TS_MIX, 60}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    state = inst(type, (const float[]){TS_OUTPUT, 3, -1});
    pluck(g_sound, LEN);
    run(type, state, g_sound, LEN, changes, 6, blocks[k]);
    drop(type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == TRANSIENT_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.pitchshift (v4d7) --------------------------------------------- */

#define PITCHSHIFT_RENDER_HASH 0xb889329692db1833ull

static void pitched(const float *set) {
  const DAW_DEVICE_TYPE *type = &daw_pitchshift_type;
  void *state = inst(type, set);

  sine(g_sound, LEN, 440, 0.25f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
}

/* 440 Hz an octave down and up; at 0 semitones half a grain late */
static void test_pitchshift(void) {
  pitched((const float[]){PS_PITCH, -12, -1});
  const double down = db(tone(g_sound, 0, LEN / 2, LEN, 220) / 0.25);
  const double was = db(tone(g_sound, 0, LEN / 2, LEN, 440) / 0.25);

  DAW_TEST_ASSERT(down > -3 && was < -20, "-12: 220 Hz at %.2f dB, 440 Hz %.1f",
                  down, was);
  pitched((const float[]){PS_PITCH, 12, -1});
  const double up = db(tone(g_sound, 0, LEN / 2, LEN, 880) / 0.25);
  DAW_TEST_ASSERT(up > -3 &&
                      db(tone(g_sound, 0, LEN / 2, LEN, 440) / 0.25) < -20,
                  "+12: 880 Hz at %.2f dB", up);
  const DAW_DEVICE_TYPE *type = &daw_pitchshift_type;
  void *state = inst(type, (const float[]){PS_GRAIN, 50, -1});

  noise(g_sound, LEN, 8);
  memcpy(g_key, g_sound, sizeof(float) * 2 * LEN);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  float worst = 0.0f;

  for (uint32_t i = 1202; i < LEN; i++) {
    const float err = fabsf(g_sound[2 * i] - g_key[2 * (i - 1202)]);
    worst = err > worst ? err : worst;
  }

  /* the fade at its top: c-µdsp's sine a few ulps under 1 */
  DAW_TEST_ASSERT(worst < 1e-5f,
                  "0 semitones: the input 1202 frames late (half of 50 ms "
                  "and 2; %.2g off)",
                  worst);
  /* dry / wet at equal power (the plugin's, measured): noise and itself
   * 1202 frames late at 50 % keep the level, where a straight blend
   * would lose 3 dB */
  state = inst(type, (const float[]){PS_GRAIN, 50, PS_MIX, 50, -1});
  noise(g_sound, LEN, 8);
  double in_e = 0.0;
  double out_e = 0.0;

  for (uint32_t i = LEN / 2; i < LEN; i++) {
    in_e += (double)g_sound[2 * i] * g_sound[2 * i];
  }

  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);

  for (uint32_t i = LEN / 2; i < LEN; i++) {
    out_e += (double)g_sound[2 * i] * g_sound[2 * i];
  }

  const double half = 10.0 * log10(out_e / in_e);
  DAW_TEST_ASSERT(fabs(half) < 0.3, "50 %% on noise: %.2f dB (equal power)",
                  half);

  const CHANGE changes[] = {{3000, PS_PITCH, -12},
                            {7000, PS_JITTER, 40},
                            {11000, PS_GRAIN, 20},
                            {15000, PS_PITCH, 7},
                            {19000, PS_MIX, 25}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    state = inst(type, (const float[]){PS_PITCH, -2, -1});
    noise(g_sound, LEN, 14);
    run(type, state, g_sound, LEN, changes, 5, blocks[k]);
    drop(type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "moving: blocks of 1024, 333 and 7 the same bits");
  DAW_TEST_ASSERT(h[0] == PITCHSHIFT_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* --- daw.disperser, daw.multiband (d10b, d10c) ------------------------ */

#define BANDS_RENDER_HASH 0x6084cb10b0b3f67aull

/* the disperser: a sine's level kept at full wet; a click smeared (its
 * energy's centre late, more with more stages); half wet a mix */
static void test_disperser(void) {
  const DAW_DEVICE_TYPE *type = &daw_disperser_type;
  const float set[] = {DIS_AMOUNT, 64, DIS_PINCH, 3, -1};
  void *state = inst(type, set);

  sine(g_sound, LEN, 700.0, 0.25f);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);
  const double lv = db(level(g_sound, LEN / 2, LEN) / 0.25);
  DAW_TEST_ASSERT(fabs(lv) < 0.01, "64 stages: a sine's level kept (%.4f dB)",
                  lv);
  double centre[2];

  for (int k = 0; k < 2; k++) {
    const float s2[] = {DIS_AMOUNT, k ? 64.0f : 16.0f, DIS_PINCH, 3, -1};
    state = inst(type, s2);
    memset(g_sound, 0, sizeof g_sound);
    g_sound[0] = g_sound[1] = 1.0f;
    run(type, state, g_sound, LEN, NULL, 0, 512);
    drop(type, state);
    double e = 0.0;
    double m = 0.0;

    for (uint32_t i = 0; i < LEN; i++) {
      e += (double)g_sound[2 * i] * g_sound[2 * i];
      m += (double)i * g_sound[2 * i] * g_sound[2 * i];
    }

    centre[k] = m / e;
  }

  DAW_TEST_ASSERT(centre[0] > 20.0 && fabs(centre[1] / centre[0] - 4.0) < 0.2,
                  "a click smeared: its centre %.0f frames late at 16 stages, "
                  "%.0f at 64",
                  centre[0], centre[1]);
  state = inst(type, set);
  const DAW_DEVICE_TYPE *device_type = type;

  DAW_TEST_ASSERT(device_type->tail(state) > (uint32_t)centre[1],
                  "its tail (%u) past the smear's centre",
                  device_type->tail(state));
  drop(type, state);
}

/* a band set to pull a steady level: above -20 at 4:1, below -40 at 4:1 */
static double mb_gain(int band, double hz, float amp) {
  const DAW_DEVICE_TYPE *type = &daw_multiband_type;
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
  void *state = inst(type, set);

  sine(g_sound, LEN, hz, amp);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);

  return db(level(g_sound, LEN / 2, LEN) / amp);
}

/* g2: what its panel shows -- a -10 dBFS sine in the middle band, pulled
 * down there (as mb_gain's): its level read as the sine's peak, its gain
 * the pull; the other bands nearly silent and untouched; every block
 * published */
static void test_multiband_reading(void) {
  const DAW_DEVICE_TYPE *type = &daw_multiband_type;
  const float set[] = {(float)daw_mb_param(1, MB_ABOVE),
                       -20,
                       (float)daw_mb_param(1, MB_ABOVE_RATIO),
                       4,
                       MB_DETECTOR,
                       1,
                       -1};
  void *state = inst(type, set);
  DAW_MB_READING reading;
  daw_multiband_read(state, &reading);
  DAW_TEST_ASSERT(reading.blocks == 0 && reading.gain[1] == 1.0f &&
                      reading.level[1] == 0.0f,
                  "before it plays: no level, no gain");
  sine(g_sound, LEN, 600.0, from_db(-10));
  run(type, state, g_sound, LEN, NULL, 0, 512);
  daw_multiband_read(state, &reading);
  drop(type, state);
  const double level = db(reading.level[1]);
  const double db_at = db(reading.gain[1]);

  DAW_TEST_ASSERT(fabs(level + 10.0) < 0.5 && fabs(db_at + 5.25) < 0.3,
                  "the middle band: its level %.2f dB, its gain %.2f dB", level,
                  db_at);
  DAW_TEST_ASSERT(
      db(reading.level[0]) < -30.0 && db(reading.level[2]) < -30.0 &&
          fabs(db(reading.gain[0])) < 0.01 && fabs(db(reading.gain[2])) < 0.01,
      "the others: %.1f and %.1f dB, untouched", db(reading.level[0]),
      db(reading.level[2]));
  DAW_TEST_ASSERT(reading.blocks == (LEN + 511) / 512, "a reading a block (%u)",
                  reading.blocks);
}

static void test_multiband(void) {
  /* at its defaults: nothing but the crossover's phase -- flat */
  double worst = 0.0;
  const double HZ[] = {50, 120, 600, 2500, 9000};

  for (int k = 0; k < 5; k++) {
    void *state = inst(&daw_multiband_type, NULL);
    sine(g_sound, LEN, HZ[k], 0.25f);
    run(&daw_multiband_type, state, g_sound, LEN, NULL, 0, 512);
    drop(&daw_multiband_type, state);
    const double d = fabs(db(level(g_sound, LEN / 2, LEN) / 0.25));

    worst = d > worst ? d : worst;
  }

  DAW_TEST_ASSERT(worst < 0.01, "its defaults: flat (%.4f dB at worst)", worst);
  /* 600 Hz, the middle band set: -10 dBFS pulled down (RMS -13: 7 over
   * at 4:1, -5.25), -50 pulled up (-53 RMS: 13 under, +9.75); the low
   * band set instead: the middle nearly untouched (the sine's leak into
   * the low band, ~-45 dB under, is lifted by its upward ratio) */
  const double down = mb_gain(1, 600.0, from_db(-10));
  const double up = mb_gain(1, 600.0, from_db(-50));
  const double other = mb_gain(0, 600.0, from_db(-10));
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
  void *state = inst(&daw_multiband_type, none);

  sine(g_sound, LEN, 600.0, 0.25f);
  run(&daw_multiband_type, state, g_sound, LEN, NULL, 0, 512);
  drop(&daw_multiband_type, state);
  DAW_TEST_ASSERT(fabs(db(level(g_sound, LEN / 2, LEN) / 0.25)) < 0.01,
                  "amount 0: untouched");
  /* the up max and the floor (v5, OTT's): a -100 dBFS sine in the middle
   * band, pulled up from -40 at infinity -- none under the -80 floor; no
   * floor: +30 at the default up max, +45 at 45 (a little under: some of
   * the sine is in the other bands, not lifted) */
  float lift[] = {(float)daw_mb_param(1, MB_BELOW),
                  -40,
                  (float)daw_mb_param(1, MB_BELOW_RATIO),
                  100,
                  MB_DETECTOR,
                  1,
                  MB_FLOOR,
                  -80,
                  MB_UP_MAX,
                  30,
                  -1};
  double got[3];

  for (int k = 0; k < 3; k++) {
    lift[7] = k ? MB_FLOOR_NONE : -80;
    lift[9] = k == 2 ? 45 : 30;
    state = inst(&daw_multiband_type, lift);
    sine(g_sound, LEN, 600.0, from_db(-100));
    run(&daw_multiband_type, state, g_sound, LEN, NULL, 0, 512);
    drop(&daw_multiband_type, state);
    got[k] = db(level(g_sound, LEN * 3 / 4, LEN) / from_db(-100));
  }

  DAW_TEST_ASSERT(fabs(got[0]) < 0.3 && fabs(got[1] - 29.5) < 0.5 &&
                      fabs(got[2] - 44.5) < 0.5,
                  "under the floor: none (%+.2f dB); no floor: the up max "
                  "(%+.2f at 30, %+.2f at 45)",
                  got[0], got[1], got[2]);
}

/* --- daw.dynamics (v4c) ---------------------------------------------- */

#define UPDOWN_RENDER_HASH 0x62091c318dd1cb92ull

/* a sine of amp at 600 Hz through daw.dynamics set by its (index,
 * value) pairs (RMS, no knee unless they say), its level after vs before
 * (dB) */
static double ud_gain_n(const float *set, size_t count, float amp) {
  const DAW_DEVICE_TYPE *type = &daw_updown_type;
  void *state = inst(type, (const float[]){UD_KNEE, 0, UD_DETECTOR, 1, -1});

  for (size_t i = 0; i + 1 < count; i += 2) {
    type->set_param(state, (uint32_t)set[i], set[i + 1]);
  }

  sine(g_sound, LEN, 600.0, amp);
  run(type, state, g_sound, LEN, NULL, 0, 512);
  drop(type, state);

  return db(level(g_sound, LEN / 2, LEN) / amp);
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
  const double down = ud_gain_n(both, sizeof both / sizeof *both, from_db(-10));
  const double count =
      ud_gain_n(both, sizeof both / sizeof *both, from_db(-50));
  const double mid = ud_gain_n(both, sizeof both / sizeof *both, from_db(-27));
  DAW_TEST_ASSERT(
      fabs(down + 5.25) < 0.05 && fabs(count + 39.0) < 0.1 && fabs(mid) < 0.01,
      "-10 dBFS %.2f dB, -50 %.2f dB, -27 between %.3f", down, count, mid);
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

static double level_ch(const float *x, int c, uint32_t from, uint32_t to);

/* the power detector and the lookahead (Kilohearts' Dynamics'): a sine
 * on the left alone keys 3 dB under the same on both (the channels' mean
 * square); a lookahead is the device's latency, the audio that late and
 * otherwise untouched where nothing's over a threshold */
static void test_updown_power(void) {
  const DAW_DEVICE_TYPE *type = &daw_updown_type;
  double got[2];

  for (int one = 0; one < 2; one++) {
    void *state =
        inst(type, (const float[]){UD_KNEE, 0, UD_DETECTOR, UD_POWER, UD_HIGH,
                                   -20, UD_HIGH_RATIO, 4, -1});
    sine(g_sound, LEN, 600.0, from_db(-10));

    for (uint32_t i = 0; one && i < LEN; i++) {
      g_sound[2 * i + 1] = 0.0f;
    }

    run(type, state, g_sound, LEN, NULL, 0, 512);
    drop(type, state);
    got[one] = db(level_ch(g_sound, 0, LEN / 2, LEN) / from_db(-10));
  }

  /* RMS -13 (Kilohearts' 0.16 dB hotter): 7.16 over at 4:1, -5.37; the
   * left alone -16, 4.16 over, -3.12 */
  DAW_TEST_ASSERT(fabs(got[0] + 5.37) < 0.05 && fabs(got[1] + 3.12) < 0.05,
                  "power: both %.2f dB, the left alone %.2f", got[0], got[1]);
  void *state = inst(type, (const float[]){UD_LOOKAHEAD, 2.8958f, -1});

  noise(g_sound, LEN, 3);
  memcpy(g_other, g_sound, sizeof g_sound);
  run(type, state, g_sound, LEN, NULL, 0, 333);
  const uint32_t lat = type->latency(state);
  drop(type, state);
  int late = lat == 139;

  for (uint32_t i = 0; late && i + lat < LEN; i++) {
    late = g_sound[2 * (i + lat)] == g_other[2 * i] &&
           g_sound[2 * (i + lat) + 1] == g_other[2 * i + 1];
  }

  DAW_TEST_ASSERT(late,
                  "a 2.9 ms lookahead: its latency %u frames, the "
                  "audio that late to the bit",
                  lat);
}

static void test_updown_blocks(void) {
  const DAW_DEVICE_TYPE *type = &daw_updown_type;
  const float set[] = {
      UD_HIGH, -24,       UD_HIGH_RATIO, 8,          UD_LOW, -36, UD_LOW_RATIO,
      3,       UD_ATTACK, 0.5f,          UD_RELEASE, 40,     -1};
  const CHANGE changes[3] = {
      {3000, UD_IN, 4}, {8000, UD_LOW_RATIO, 0.3f}, {16000, UD_MIX, 60}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    noise(g_sound, LEN, 23);
    void *state = inst(type, set);

    run(type, state, g_sound, LEN, changes, 3, blocks[k]);
    drop(type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "blocks of 1024, 333 and 7: the same bits");
  DAW_TEST_ASSERT(h[0] == UPDOWN_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

static void test_bands_blocks(void) {
  const DAW_DEVICE_TYPE *ts[2] = {&daw_disperser_type, &daw_multiband_type};
  const CHANGE changes[2][3] = {
      {{2000, DIS_FREQ, 300}, {9000, DIS_AMOUNT, 90}, {15000, DIS_SPREAD, 3}},
      {{3000, MB_LOW_SPLIT, 300},
       {8000, MB_BAND0 + MB_BAND_N + MB_ABOVE, -30},
       {16000, MB_BAND0 + 2 * MB_BAND_N + MB_OUT, 6}}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    noise(g_sound, LEN, 21);
    for (int d = 0; d < 2; d++) {
      void *state = inst(ts[d], NULL);
      run(ts[d], state, g_sound, LEN, changes[d], 3, blocks[k]);
      drop(ts[d], state);
    }

    h[k] = fnv(g_sound, LEN * 2);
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
  noise(g_sound, LEN, 9);
  memcpy(g_other, g_sound, sizeof g_sound);
  void *state = inst(&daw_utility_type, set);

  run(&daw_utility_type, state, g_sound, LEN, NULL, 0, 512);
  drop(&daw_utility_type, state);
}

/* the largest |out - (cl l + cr r)| on channel c: a stage's matrix */
static double ut_off(int c, float cl, float cr) {
  double worst = 0.0;
  for (uint32_t i = 0; i < LEN; i++) {
    const double want = cl * g_other[2 * i] + cr * g_other[2 * i + 1];
    const double d = fabs(g_sound[2 * i + c] - want);

    worst = d > worst ? d : worst;
  }

  return worst;
}

static void test_utility(void) {
  ut_noise(NULL);
  DAW_TEST_ASSERT(memcmp(g_sound, g_other, sizeof g_sound) == 0,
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
  const float db_at = from_db(-6);

  DAW_TEST_ASSERT(ut_off(0, db_at, 0) < 1e-6 && ut_off(1, 0, db_at) < 1e-6,
                  "gain -6 dB");
  ut_noise((const float[]){UT_BALANCE, 1, -1});
  DAW_TEST_ASSERT(ut_off(0, 0, 0) < 1e-7 && ut_off(1, 0, 1) < 1e-6,
                  "balance right: the left gone, the right unity");
  ut_noise((const float[]){UT_GAIN, DAW_UTILITY_FLOOR_DB, -1});
  DAW_TEST_ASSERT(ut_off(0, 0, 0) == 0 && ut_off(1, 0, 0) == 0,
                  "the gain's floor: silence");
  ut_noise((const float[]){UT_MUTE, 1, UT_GAIN, 12, -1});
  DAW_TEST_ASSERT(ut_off(0, 0, 0) == 0 && ut_off(1, 0, 0) == 0, "muted");
  ut_noise((const float[]){UT_LEVEL, 50, UT_GAIN, -6, -1});
  DAW_TEST_ASSERT(ut_off(0, 0.5f * db_at, 0) < 1e-6 &&
                      ut_off(1, 0, 0.5f * db_at) < 1e-6,
                  "level 50 %%: half, linear, after the gain");
  /* the pan: LFOTool's law, measured -- +50 % its 0.5736 / 1.2801, full
   * right 0 / 1.4130 (within 0.003 of the plugin's) */
  ut_noise((const float[]){UT_PAN, 50, -1});
  DAW_TEST_ASSERT(ut_off(0, 0.5736f, 0) < 3e-3 && ut_off(1, 0, 1.2801f) < 3e-3,
                  "pan +50 %%: LFOTool's 0.574 / 1.280");
  ut_noise((const float[]){UT_PAN, 100, UT_LEVEL, 50, -1});
  DAW_TEST_ASSERT(ut_off(0, 0, 0) < 1e-7 &&
                      ut_off(1, 0, 0.5f * 1.41421f) < 3e-3,
                  "pan right at level 50 %%: the left gone, the right +3 dB "
                  "halved");
  /* bass mono: a sine on the left alone -- below the frequency both
   * sides carry half of it, above it stays on the left */
  double lo[2] = {0, 0};
  double hi[2] = {0, 0};

  for (int k = 0; k < 2; k++) {
    void *state = inst(&daw_utility_type, (const float[]){UT_BASS_MONO, 1, -1});
    sine(g_sound, LEN, k ? 3000.0 : 40.0, 0.25f);

    for (uint32_t i = 0; i < LEN; i++) {
      g_sound[2 * i + 1] = 0.0f;
    }

    run(&daw_utility_type, state, g_sound, LEN, NULL, 0, 512);
    drop(&daw_utility_type, state);
    double *data = k ? hi : lo;

    data[0] = db(level_ch(g_sound, 0, LEN / 2, LEN) / 0.25);
    data[1] = db(level_ch(g_sound, 1, LEN / 2, LEN) / 0.25);
  }

  DAW_TEST_ASSERT(fabs(lo[0] + 6.02) < 0.3 && fabs(lo[1] + 6.02) < 0.3,
                  "bass mono, 40 Hz on the left: %.2f / %.2f dB", lo[0], lo[1]);
  DAW_TEST_ASSERT(fabs(hi[0]) < 0.1 && hi[1] < -40.0,
                  "bass mono, 3 kHz on the left: %.2f / %.2f dB", hi[0], hi[1]);
  /* the DC filter: an offset gone */
  void *state = inst(&daw_utility_type, (const float[]){UT_DC, 1, -1});

  sine(g_sound, LEN, 1000.0, 0.25f);
  for (uint32_t i = 0; i < 2 * LEN; i++) {
    g_sound[i] += 0.5f;
  }

  run(&daw_utility_type, state, g_sound, LEN, NULL, 0, 512);
  drop(&daw_utility_type, state);
  double mean = 0.0;
  uint32_t frames = 0;

  for (uint32_t i = LEN / 2; i < LEN; i++, frames++) {
    mean += g_sound[2 * i];
  }

  mean /= frames;
  DAW_TEST_ASSERT(fabs(mean) < 1e-3, "dc: the offset gone (%.5f left)", mean);
  /* a mute and a phase flip automated glide: no step larger than the
   * sine's own */
  const CHANGE flips[2] = {{10000, UT_MUTE, 1}, {20000, UT_PHASE_L, 1}};

  state = inst(&daw_utility_type, NULL);
  sine(g_sound, LEN, 100.0, 0.5f);
  run(&daw_utility_type, state, g_sound, LEN, flips, 2, 512);
  drop(&daw_utility_type, state);
  double step = 0.0;

  for (uint32_t i = 1; i < LEN; i++) {
    const double d = fabs(g_sound[2 * i] - g_sound[2 * i - 2]);
    step = d > step ? d : step;
  }

  const double own = 0.5 * 2.0 * 3.141592653589793 * 100.0 / RATE;
  DAW_TEST_ASSERT(step < 1.1 * own,
                  "muted while playing: steps %.5f, the "
                  "sine's %.5f",
                  step, own);
}

static void test_utility_blocks(void) {
  const CHANGE changes[6] = {
      {1500, UT_WIDTH, 250},     {4000, UT_BASS_MONO, 1},
      {6000, UT_BASS_FREQ, 400}, {9000, UT_CHANNEL, UT_SWAP},
      {12000, UT_DC, 1},         {15000, UT_GAIN, -12}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    noise(g_sound, LEN, 33);
    void *state = inst(&daw_utility_type, NULL);

    run(&daw_utility_type, state, g_sound, LEN, changes, 6, blocks[k]);
    drop(&daw_utility_type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "blocks of 1024, 333 and 7: the same bits");
  DAW_TEST_ASSERT(h[0] == UTILITY_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h[0]);
}

/* an impulse on both sides at frame 100 through a Utility set so, into
 * g_x */
static void ut_impulse(const float *set) {
  memset(g_sound, 0, sizeof g_sound);
  g_sound[200] = g_sound[201] = 1.0f;
  void *state = inst(&daw_utility_type, set);

  run(&daw_utility_type, state, g_sound, LEN, NULL, 0, 512);
  drop(&daw_utility_type, state);
}

/* the side (l - r) / 2 from the impulse on (a tap at 0 on it): its taps
 * and energy */
static int ut_side(double *energy) {
  int taps = 0;
  *energy = 0.0;

  for (uint32_t i = 100; i < LEN; i++) {
    const double s = (g_sound[2 * i] - g_sound[2 * i + 1]) * 0.5;
    taps += s != 0.0;
    *energy += s * s;
  }

  return taps;
}

/* stereoize, Ozone Imager 2's (notes/vst-replace.md v6b): the mid into
 * the side as much as the width is past 100 % */
static void test_utility_stereoize(void) {
  ut_impulse((const float[]){UT_STEREOIZE, UT_STZ_DELAY, UT_WIDTH, 200, -1});
  double e;
  DAW_TEST_ASSERT(g_sound[200] == 1.0f && g_sound[201] == 1.0f &&
                      g_sound[2 * 388] == 1.0f &&
                      g_sound[2 * 388 + 1] == -1.0f && ut_side(&e) == 1,
                  "delay, 6 ms, width 200 %%: the mid on the side 288 "
                  "frames on, whole");
  ut_impulse((const float[]){UT_STEREOIZE, UT_STZ_DELAY, UT_WIDTH, 150,
                             UT_STZ_TIME, 1, -1});
  DAW_TEST_ASSERT(g_sound[2 * 148] == 0.5f && g_sound[2 * 148 + 1] == -0.5f &&
                      ut_side(&e) == 1,
                  "delay, 1 ms, width 150 %%: half, 48 frames on");
  static const float MS[3] = {1, 6, 20};
  static const int TAPS[3] = {2, 12, 42};
  static const double ENERGY[3] = {0.0528125, 0.22265, 0.7950};

  for (int k = 0; k < 3; k++) {
    ut_impulse((const float[]){UT_STEREOIZE, UT_STZ_DIFFUSE, UT_WIDTH, 200,
                               UT_STZ_TIME, MS[k], -1});
    const int taps = ut_side(&e);

    DAW_TEST_ASSERT(taps == TAPS[k] && fabs(e - ENERGY[k]) < 1e-4,
                    "diffuse, %g ms: %d taps (Ozone's %d), the energy %.4f "
                    "(its %.4f)",
                    (double)MS[k], taps, TAPS[k], e, ENERGY[k]);
  }

  ut_noise((const float[]){UT_STEREOIZE, UT_STZ_DIFFUSE, -1});
  DAW_TEST_ASSERT(memcmp(g_sound, g_other, sizeof g_sound) == 0,
                  "width 100 %%, stereoize on: the input to the bit");
  ut_noise((const float[]){UT_STEREOIZE, UT_STZ_DELAY, UT_WIDTH_MODE, 1,
                           UT_MID_SIDE, -50, -1});
  DAW_TEST_ASSERT(ut_off(0, 0.75f, 0.25f) < 1e-7 &&
                      ut_off(1, 0.25f, 0.75f) < 1e-7,
                  "mid / side mode: no stereoize");
  ut_noise((const float[]){UT_STEREOIZE, UT_STZ_DIFFUSE, UT_WIDTH, 300, UT_MONO,
                           1, -1});
  DAW_TEST_ASSERT(ut_off(0, 0.5f, 0.5f) < 1e-7 && ut_off(1, 0.5f, 0.5f) < 1e-7,
                  "mono: no stereoize");
  /* switched, its time stepped, the width moved: the same bits at any
   * block size */
  const CHANGE changes[6] = {{1000, UT_STEREOIZE, UT_STZ_DELAY},
                             {1500, UT_WIDTH, 250},
                             {5000, UT_STEREOIZE, UT_STZ_DIFFUSE},
                             {8000, UT_STZ_TIME, 13},
                             {11000, UT_WIDTH, 120},
                             {14000, UT_STEREOIZE, UT_STZ_OFF}};
  uint64_t h[3];
  const uint32_t blocks[3] = {1024, 333, 7};

  for (int k = 0; k < 3; k++) {
    noise(g_sound, LEN, 34);
    void *state = inst(&daw_utility_type, NULL);

    run(&daw_utility_type, state, g_sound, LEN, changes, 6, blocks[k]);
    drop(&daw_utility_type, state);
    h[k] = fnv(g_sound, LEN * 2);
  }

  DAW_TEST_ASSERT(h[0] == h[1] && h[1] == h[2],
                  "stereoize switched and moved, blocks of 1024, 333 and 7: "
                  "the same bits");
}

/* daw.duck (session 91): ones through it, the key a burst at two frames:
 * each burst plays the curve once from its frame, unity before the
 * first and after a cycle; a 1/4 at 120 BPM is half a second */
static void test_duck(void) {
  static float io[2 * LEN];
  static float key[2 * LEN];
  static float first[2 * LEN];
  const uint32_t at[2] = {4800, 4800 + 12000}; /* 0.1 s, then 0.25 s on */
  _Static_assert(4800 + 12000 + 4800 < LEN, "both cycles in the buffer");
  const uint32_t blocks[] = {256, 1, 333};

  for (int b = 0; b < 3; b++) {
    memset(key, 0, sizeof key);
    for (int k = 0; k < 2; k++) {
      for (uint32_t i = at[k]; i < at[k] + 240; i++) {
        key[2 * i] = key[2 * i + 1] = (i / 12) % 2 ? 0.8f : -0.8f;
      }
    }

    for (uint32_t i = 0; i < 2 * LEN; i++) {
      io[i] = 1.0f;
    }

    /* the built-in curve, 100 ms: a cycle of 4800 frames */
    const float set[] = {DUCK_SYNC, 0, DUCK_LENGTH, 100, -1};
    void *state = inst(&daw_duck_type, set);

    run_aux(&daw_duck_type, state, io, key, LEN, NULL, 0, blocks[b]);
    drop(&daw_duck_type, state);

    if (b == 0) {
      memcpy(first, io, sizeof first);
      DAW_TEST_ASSERT(io[2 * (at[0] - 1)] == 1.0f && io[2 * at[0]] == 0.0f,
                      "unity before the first burst, silent on its frame");
      DAW_TEST_ASSERT(fabsf(io[2 * (at[0] + 2400)] - 0.875f) < 1e-3f &&
                          io[2 * (at[0] + 4800)] == 1.0f &&
                          io[2 * (at[1] - 1)] == 1.0f && io[2 * at[1]] == 0.0f,
                      "back up along the curve (1 - (1 - t)^3: 0.875 half "
                      "way), unity once it's over, again at the next");
      DAW_TEST_ASSERT(io[2 * (LEN - 1)] == 1.0f,
                      "no key past the last: unity, nothing pumping on");
    }

    else {
      DAW_TEST_ASSERT(!memcmp(io, first, sizeof first),
                      "blocks of %u: the same bits", blocks[b]);
    }
  }

  /* synced: a 1/8 at 120 BPM (12000 frames), its depth 50 %; no key: as
   * it came */
  for (uint32_t i = 0; i < 2 * LEN; i++) {
    io[i] = 1.0f;
  }

  const float set[] = {DUCK_DEPTH, 50, DUCK_DIV, 4, -1};
  void *state = inst(&daw_duck_type, set);

  memset(key, 0, sizeof key);
  key[2 * 100] = key[2 * 100 + 1] = 1.0f;
  run_aux(&daw_duck_type, state, io, key, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(io[2 * 100] == 0.5f &&
                      fabsf(io[2 * (100 + 6000)] - (1.0f - 0.5f * 0.125f)) <
                          1e-3f &&
                      io[2 * (100 + 12000) + 2] == 1.0f,
                  "synced to a 1/8 (12000 frames), half the depth");
  drop(&daw_duck_type, state);

  for (uint32_t i = 0; i < 2 * LEN; i++) {
    io[i] = 1.0f;
  }

  state = inst(&daw_duck_type, NULL);
  run(&daw_duck_type, state, io, LEN, NULL, 0, 256);
  DAW_TEST_ASSERT(io[0] == 1.0f && io[2 * (LEN - 1)] == 1.0f,
                  "unkeyed: as it came");
  drop(&daw_duck_type, state);
}

/* the dynamics' static curves (the panel's transfer curve) against what
 * each renders for a steady square, and their meters: the square's level
 * and the gain at the end */
static void dyn_steady(const DAW_DEVICE_TYPE *type, const float *set, double in,
                       double tolerance) {
  void *state = inst(type, set);
  float params[32];

  for (uint32_t i = 0; i < type->n_params; i++) {
    params[i] = type->params[i].def;
  }

  for (int k = 0; set[k] >= 0; k += 2) {
    params[(int)set[k]] = set[k + 1];
  }

  square(g_sound, LEN, from_db(in));
  run(type, state, g_sound, LEN, NULL, 0, 256);
  const double out = db(fabs(g_sound[2 * (LEN - 1)]));
  const double want = daw_dynamics_curve(type, params, (float)in);
  DAW_TEST_ASSERT(fabs(out - want) < tolerance,
                  "%s at %.0f dB in: %.2f out, %.2f "
                  "its curve",
                  type->name, in, out, want);
  DAW_DYN_READING reading;
  DAW_TEST_ASSERT(daw_dynamics_read(type, state, &reading) &&
                      reading.blocks > 0,
                  "  ... read: %u blocks", reading.blocks);
  DAW_TEST_ASSERT(fabs(db(reading.level) - in) < 0.01,
                  "  ... its level %.2f dB", db(reading.level));
  drop(type, state);
}

static void test_dynamics_curves(void) {
  const float comp[] = {
      COMP_THRESHOLD, -20, COMP_RATIO, 4,  COMP_KNEE, 0, COMP_ATTACK, 1,
      COMP_MAKEUP,    3,   COMP_MIX,   70, -1};
  dyn_steady(&daw_compressor_type, comp, -8, 0.02);
  dyn_steady(&daw_compressor_type, comp, -30, 0.02);
  float params[COMP_PARAMS];

  for (int i = 0; i < COMP_PARAMS; i++) {
    params[i] = daw_compressor_type.params[i].def;
  }

  params[COMP_THRESHOLD] = -20;
  params[COMP_KNEE] = 0;
  params[COMP_MIX] = 100;
  const float out = daw_dynamics_curve(&daw_compressor_type, params, -8);
  DAW_TEST_ASSERT(fabsf(out + 17.0f) < 0.01f, "4:1 at -20: -8 in, %.2f", out);
  const float gate[] = {GATE_THRESHOLD, -30, GATE_FLOOR, -40, -1};

  dyn_steady(&daw_gate_type, gate, -20, 0.02);
  dyn_steady(&daw_gate_type, gate, -50, 0.02);
  const float lim[] = {LIM_GAIN, 6, LIM_CEILING, -3, -1};

  dyn_steady(&daw_limiter_type, lim, -20, 0.02);
  dyn_steady(&daw_limiter_type, lim, -4, 0.05);
  const float ud[] = {UD_HIGH,      -20,  UD_HIGH_RATIO, 2,  UD_LOW, -50,
                      UD_LOW_RATIO, 0.5f, UD_KNEE,       0,  UD_IN,  2,
                      UD_OUT,       -1,   UD_MIX,        80, -1};

  dyn_steady(&daw_updown_type, ud, -6, 0.05);
  dyn_steady(&daw_updown_type, ud, -35, 0.05);
  dyn_steady(&daw_updown_type, ud, -60, 0.05);
  const float vc[] = {VC_THRESHOLD, -24, VC_RATIO,  4, VC_MODE, VC_SHARP,
                      VC_AUTO_GAIN, 0,   VC_OUTPUT, 2, -1};

  dyn_steady(&daw_vintagecomp_type, vc, -6, 0.05);
  dyn_steady(&daw_vintagecomp_type, vc, -40, 0.05);
  const float mx[] = {MX_GAIN, 8, MX_CEILING, -1, -1};

  dyn_steady(&daw_maximizer_type, mx, -20, 0.05);
  dyn_steady(&daw_maximizer_type, mx, -3, 0.05);
  /* the gain read: the reduction at the end, makeup not in it */
  void *state = inst(&daw_compressor_type, comp);

  square(g_sound, LEN, from_db(-8));
  run(&daw_compressor_type, state, g_sound, LEN, NULL, 0, 256);
  DAW_DYN_READING reading;
  daw_dynamics_read(&daw_compressor_type, state, &reading);
  DAW_TEST_ASSERT(fabs(db(reading.gain) + 9.0) < 0.02, "its gain read %.2f dB",
                  db(reading.gain));
  drop(&daw_compressor_type, state);
  DAW_TEST_ASSERT(!daw_dynamics_has(&daw_eq8_type) &&
                      daw_dynamics_has(&daw_maximizer_type),
                  "the family");
}

/* the Saturation's curve (its panel's) against what it renders for a ramp
 * (no dynamics: each frame on it) and a steady square (its dynamics'
 * follower settled), its DC filter off; its reading the input's peak */
static void test_saturator_curve(void) {
  const float set[] = {SAT_CURVE,  3,          SAT_DRIVE, 12,      SAT_BIAS,
                       0.2f,       SAT_SPREAD, 0.1f,      SAT_MIX, 70,
                       SAT_OUTPUT, -3,         SAT_DC,    2,       -1};
  float params[SAT_PARAMS];

  for (int i = 0; i < SAT_PARAMS; i++) {
    params[i] = daw_saturator_type.params[i].def;
  }

  for (int k = 0; set[k] >= 0; k += 2) {
    params[(int)set[k]] = set[k + 1];
  }

  void *state = inst(&daw_saturator_type, set);
  const uint32_t len = LEN;
  const float last = (float)(len - 1);

  for (uint32_t i = 0; i < len; i++) {
    g_sound[2 * i] = g_sound[2 * i + 1] = -1.0f + 2.0f * (float)i / last;
  }

  run(&daw_saturator_type, state, g_sound, LEN, NULL, 0, 256);
  double worst = 0.0;

  for (uint32_t i = 0; i < len; i++) {
    const float x = -1.0f + 2.0f * (float)i / last;
    for (int c = 0; c < 2; c++) {
      const double e =
          fabs(g_sound[2 * i + c] - daw_saturator_curve(params, x, c));
      worst = e > worst ? e : worst;
    }
  }

  DAW_TEST_ASSERT(worst < 1e-6,
                  "a ramp through it on its curve, both "
                  "channels: %.2g off at worst",
                  worst);
  DAW_SAT_READING reading;
  daw_saturator_read(state, &reading);
  DAW_TEST_ASSERT(reading.blocks > 0 && fabsf(reading.level - 1.0f) < 1e-6f,
                  "its reading the input's peak: %.3f, %u blocks",
                  (double)reading.level, reading.blocks);
  drop(&daw_saturator_type, state);
  const float dyn[] = {SAT_CURVE, 1,      SAT_DRIVE, 18, SAT_DYNAMICS,
                       60,        SAT_DC, 2,         -1};

  for (int i = 0; i < SAT_PARAMS; i++) {
    params[i] = daw_saturator_type.params[i].def;
  }

  for (int k = 0; dyn[k] >= 0; k += 2) {
    params[(int)dyn[k]] = dyn[k + 1];
  }

  state = inst(&daw_saturator_type, dyn);
  square(g_sound, LEN, 0.4f);
  run(&daw_saturator_type, state, g_sound, LEN, NULL, 0, 256);
  /* (the hard curve's odd: the square's either half the same size) */
  const float want = daw_saturator_curve(params, 0.4f, 0);

  DAW_TEST_ASSERT(fabsf(fabsf(g_sound[2 * (LEN - 1)]) - want) < 1e-3f,
                  "a steady 0.4 at 60 %% dynamics: %.4f out, %.4f its curve",
                  (double)fabsf(g_sound[2 * (LEN - 1)]), (double)want);
  drop(&daw_saturator_type, state);
}

/* the Gain Tool's levels (its panel's meters): none unwatched; watched,
 * its input's peaks and its output's after the gain and balance, as long
 * as the watch lasts; the output the same bits either way */
static void test_utility_levels(void) {
  const float set[] = {UT_GAIN, -6, UT_BALANCE, 0.5f, -1};
  void *state = inst(&daw_utility_type, set);
  void *state2 = inst(&daw_utility_type, set);
  DAW_FX_LEVELS *levels = daw_utility_levels(state);

  square(g_sound, 4096, 0.5f);
  memcpy(g_other, g_sound, 2 * 4096 * sizeof *g_sound);
  run(&daw_utility_type, state, g_sound, 2048, NULL, 0, 256);
  float l[DAW_FX_LEVELS_N];
  uint32_t blocks;
  daw_fx_levels_read(levels, l, &blocks);
  DAW_TEST_ASSERT(blocks == 0 && l[DAW_FX_OUT_L] == 0.0f,
                  "unwatched: nothing taken");
  daw_fx_levels_watch(levels, 1000);
  run(&daw_utility_type, state, g_sound + 2 * 2048, 2048, NULL, 0, 256);
  daw_fx_levels_read(levels, l, &blocks);
  DAW_TEST_ASSERT(
      blocks == 4 && l[DAW_FX_IN_L] == 0.5f && l[DAW_FX_IN_R] == 0.5f &&
          fabsf(l[DAW_FX_OUT_R] - 0.5f * daw_fx_db(-6.0f)) < 1e-4f &&
          l[DAW_FX_OUT_L] < l[DAW_FX_OUT_R],
      "watched for 1000 frames: four blocks of 256, the input "
      "0.5 both sides, the output at -6 dB, its left lower "
      "(balance right): %.3f %.3f",
      (double)l[DAW_FX_OUT_L], (double)l[DAW_FX_OUT_R]);
  run(&daw_utility_type, state2, g_other, 4096, NULL, 0, 256);
  DAW_TEST_ASSERT(!memcmp(g_sound, g_other, 2 * 4096 * sizeof *g_sound),
                  "the same bits watched or not");
  drop(&daw_utility_type, state);
  drop(&daw_utility_type, state2);
}

/* the Transient Shaper's panel: its response to a hit (flat at its
 * defaults; raised at the onset by attack, the tail cut by sustain), and
 * its trace, written only while watched, the output the same bits */
static void test_transient_panel(void) {
  float params[TS_PARAMS];
  for (int i = 0; i < TS_PARAMS; i++) {
    params[i] = daw_transient_type.params[i].def;
  }

  enum { NP = 80 };
  float hit[NP];
  float shaped[NP];

  DAW_TEST_ASSERT(
      daw_transient_response(params, 48000, NP, 400.0f, hit, shaped) &&
          fabsf(hit[0] + 6.02f) < 0.01f && fabsf(hit[NP - 1] + 30.0f) < 0.4f &&
          fabsf(shaped[NP / 2] - hit[NP / 2]) < 1e-4f,
      "a hit at -6 dB falling to %.1f over 0.4 s; flat at its "
      "defaults",
      (double)hit[NP - 1]);
  params[TS_ATTACK] = 100.0f;
  daw_transient_response(params, 48000, NP, 400.0f, hit, shaped);
  const float raised = shaped[0] - hit[0];

  params[TS_ATTACK] = 0.0f;
  params[TS_SUSTAIN] = -100.0f;
  daw_transient_response(params, 48000, NP, 400.0f, hit, shaped);
  DAW_TEST_ASSERT(raised > 10.0f && shaped[NP - 1] - hit[NP - 1] < -12.0f &&
                      shaped[1] - hit[1] > -3.0f,
                  "attack +100: the onset %.1f dB up; sustain -100: the tail "
                  "%.1f dB down, just after the onset barely",
                  (double)raised, (double)(shaped[NP - 1] - hit[NP - 1]));
  const float set[] = {TS_ATTACK, 80, TS_SUSTAIN, -40, -1};
  void *state = inst(&daw_transient_type, set);
  void *state2 = inst(&daw_transient_type, set);
  DAW_TS_TRACE_RING *trace = daw_transient_trace(state);

  square(g_sound, 8192, 0.25f);
  for (uint32_t i = 2048; i < 8192; i++) {
    g_sound[2 * i] = g_sound[2 * i + 1] = i % 2048 < 64 ? 0.9f : 0.05f;
  }

  memcpy(g_other, g_sound, 2 * 8192 * sizeof *g_sound);
  run(&daw_transient_type, state, g_sound, 4096, NULL, 0, 256);
  float lv[DAW_TS_TRACE];
  float gn[DAW_TS_TRACE];

  DAW_TEST_ASSERT(daw_transient_trace_read(trace, lv, gn, DAW_TS_TRACE) == 0,
                  "unwatched: no trace");
  daw_transient_watch(trace, 4096);
  run(&daw_transient_type, state, g_sound + 2 * 4096, 4096, NULL, 0, 256);
  const uint32_t w = daw_transient_trace_read(trace, lv, gn, DAW_TS_TRACE);

  DAW_TEST_ASSERT(w == 16 && gn[DAW_TS_TRACE - 8] > 10.0f &&
                      gn[DAW_TS_TRACE - 8] > gn[DAW_TS_TRACE - 2] &&
                      fabsf(lv[DAW_TS_TRACE - 8] - 0.9f) < 0.05f &&
                      fabsf(lv[DAW_TS_TRACE - 2] - 0.05f) < 0.01f,
                  "watched for 4096 frames: 16 entries, an onset's raised "
                  "%.1f dB, falling after (%.1f); the levels 0.9 and 0.05",
                  (double)gn[DAW_TS_TRACE - 8], (double)gn[DAW_TS_TRACE - 2]);
  run(&daw_transient_type, state2, g_other, 8192, NULL, 0, 256);
  DAW_TEST_ASSERT(!memcmp(g_sound, g_other, 2 * 8192 * sizeof *g_sound),
                  "the same bits watched or not");
  drop(&daw_transient_type, state);
  drop(&daw_transient_type, state2);
}

/* the Delay's repeats (its panel's): free at 250 ms and 400, unlinked, half
 * fed back, no band: each side's repeats where its time puts them, each
 * half the last; synced at 120 BPM, a 1/4 at 500 ms */
static void test_delay_response(void) {
  float params[DLY_PARAMS];
  for (int i = 0; i < DLY_PARAMS; i++) {
    params[i] = daw_delay_type.params[i].def;
  }

  params[DLY_SYNC] = 0;
  params[DLY_LINK] = 0;
  params[DLY_MS_L] = 250;
  params[DLY_MS_R] = 400;
  params[DLY_FEEDBACK] = 50;
  params[DLY_FILTER] = 0;
  enum { NP = 200 }; /* 10 ms a point */
  float l[NP];
  float r[NP];

  DAW_TEST_ASSERT(daw_delay_response(params, 48000, 120.0, NP, 2000.0f, l, r),
                  "its response");
  DAW_TEST_ASSERT(fabsf(l[25] - 1.0f) < 0.01f && fabsf(l[50] - 0.5f) < 0.01f &&
                      l[10] < 1e-6f && fabsf(r[40] - 1.0f) < 0.01f &&
                      fabsf(r[80] - 0.5f) < 0.01f && r[25] < 1e-6f,
                  "the left's at 250 ms (%.2f), 500 (%.2f); the right's at "
                  "400 (%.2f), 800 (%.2f)",
                  (double)l[25], (double)l[50], (double)r[40], (double)r[80]);
  params[DLY_SYNC] = 1;
  params[DLY_DIV_L] = 8; /* 1/4 */
  params[DLY_LINK] = 1;
  daw_delay_response(params, 48000, 120.0, NP, 2000.0f, l, r);
  DAW_TEST_ASSERT(fabsf(l[50] - 1.0f) < 0.01f && fabsf(r[50] - 1.0f) < 0.01f &&
                      l[25] < 1e-6f,
                  "synced and linked: a 1/4 at 120 BPM, 500 ms, both sides");
}

/* the Reverb's decay (its panel's): nothing before its predelay; its
 * energy falling 60 dB a decay; its highs faster, damped */
static void test_reverb_response(void) {
  float params[REV_PARAMS];
  for (int i = 0; i < REV_PARAMS; i++) {
    params[i] = daw_reverb_type.params[i].def;
  }

  params[REV_PREDELAY] = 100;
  params[REV_DECAY] = 2;
  params[REV_DAMPING] = 20000;
  enum { NP = 240 };
  float whole[NP];
  float highs[NP];
  float worked = 0.0f;
  DAW_TEST_ASSERT(daw_reverb_response(params, 48000, NP, 1.0f, 60000.0f, whole,
                                      highs, &worked) &&
                      fabsf(worked - 2500.0f) < 0.5f,
                  "its decay, worked out to %.0f ms (its predelay and 1.2 "
                  "decays)",
                  (double)worked);
  /* point i's stretch ends at 1 ms x 60000^((i + 1) / NP) */
#define AT(ms) (int)(log((ms) / 1.0) / log(60000.0) * NP)
  const int before = AT(80.0);
  const int a = AT(500.0);
  const int b = AT(1500.0);
#undef AT
  const float fall = whole[a] - whole[b];
  const float hfall = highs[a] - highs[b];

  DAW_TEST_ASSERT(!isfinite(whole[before]) || whole[before] < -90.0f,
                  "nothing at 80 ms, before its predelay");
  params[REV_DAMPING] = 2000;
  daw_reverb_response(params, 48000, NP, 1.0f, 60000.0f, whole, highs, &worked);
  const float damped = highs[a] - highs[b];

  DAW_TEST_ASSERT(fabsf(fall - 30.0f) < 3.0f && damped > hfall + 4.0f,
                  "undamped, from 0.5 s to 1.5 s it falls %.1f dB (60 a 2 s "
                  "decay), its highs %.1f; damped at 2 kHz, its highs %.1f",
                  (double)fall, (double)hfall, (double)damped);
}

/* Multi FX's response (its panel's): flat with its modules off; a low shelf
 * of +12 dB under 100 Hz; the comb's notch half way to its frequency */
static void test_multifx_response(void) {
  float params[SFX_PARAMS];
  for (int i = 0; i < SFX_PARAMS; i++) {
    params[i] = daw_multifx_type.params[i].def;
  }

  enum { NP = 300 };
  float db[NP];
  /* point k's stretch: 20 Hz x 1000^(k / NP) on */
#define AT(hz) (int)(log((hz) / 20.0) / log(1000.0) * NP)
  DAW_TEST_ASSERT(
      daw_multifx_response(params, 48000, NP, 20.0f, 20000.0f, db) &&
          fabsf(db[AT(50.0)]) < 0.01f && fabsf(db[AT(5000.0)]) < 0.01f,
      "its modules off: flat (%.3f, %.3f dB)", (double)db[AT(50.0)],
      (double)db[AT(5000.0)]);
  params[SFX_EQ_ON] = 1;
  params[SFX_LO_FREQ] = 100;
  params[SFX_LO_GAIN] = 12;
  params[SFX_LO_Q] = 0.7071f;
  daw_multifx_response(params, 48000, NP, 20.0f, 20000.0f, db);
  DAW_TEST_ASSERT(fabsf(db[AT(25.0)] - 12.0f) < 1.0f &&
                      fabsf(db[AT(8000.0)]) < 0.2f,
                  "a +12 dB low shelf at 100 Hz: %.2f dB at 25 Hz, %.2f at "
                  "8 kHz",
                  (double)db[AT(25.0)], (double)db[AT(8000.0)]);
  params[SFX_EQ_ON] = 0;
  params[SFX_FIL_ON] = 1;
  params[SFX_COMB_FREQ] = 1000;
  daw_multifx_response(params, 48000, NP, 20.0f, 20000.0f, db);
  DAW_TEST_ASSERT(db[AT(500.0)] < -20.0f && fabsf(db[AT(1000.0)]) < 1.0f,
                  "the comb at 1 kHz: %.1f dB at 500 Hz, %.2f at 1 kHz",
                  (double)db[AT(500.0)], (double)db[AT(1000.0)]);
#undef AT
}

int main(void) {
  printf("fx_test\n");
  test_duck();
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
  test_delay_duck();
  test_delay_khs();
  test_eq3();
  test_eq3_shelves();
  test_graphiceq();
  test_imager();
  test_mbdynamics();
  test_mbdynamics_reading();
  test_vintagecomp();
  test_maximizer();
  test_serumfx();
  test_phaser();
  test_phaser_khs();
  test_ensemble();
  test_reverser();
  test_shifter();
  test_transient();
  test_pitchshift();
  test_chorus_and_saturator();
  test_saturator_oversampling();
  test_bitcrush();
  test_reverb();
  test_time_blocks();
  test_disperser();
  test_multiband();
  test_multiband_reading();
  test_dynamics_curves();
  test_saturator_curve();
  test_utility_levels();
  test_transient_panel();
  test_delay_response();
  test_reverb_response();
  test_multifx_response();
  test_bands_blocks();
  test_updown();
  test_updown_power();
  test_updown_blocks();
  test_utility();
  test_utility_blocks();
  test_utility_stereoize();
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "the realtime side allocated and locked nothing");

  return daw_test_summary();
}
