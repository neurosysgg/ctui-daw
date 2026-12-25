/* daw.convolver (d12): a unit impulse's response is the input at once
 * (no latency: d12b's head and stages), the dry as it came; a dense
 * response the direct sum's across the stages' seams; stereo and true
 * stereo's channels each where they go; the same bits at any block size;
 * pitch and stretch moving a burst's frequency and length; an instance
 * sized by its stretch; the response's knobs -- stretch, the file's
 * rate, start, reverse,
 * decay, attack, tone (inside feedback's loop) -- and the predelay moving its
 * impulse where they say; a file's loudness normalised away; in a plan, its
 * latency reported and a response's knob making a new instance where a live one
 * keeps it; the factory set written (once), a true-stereo one read with its
 * four channels, saved into a project's folder and read back, a missing one
 * kept as it was; the panel's picture of it -- the realtime side under
 * rt_guard throughout. */

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/effects/convolver.h"
#include "engine/effects/irgen.h"
#include "engine/hash.h"
#include "engine/model.h"
#include "engine/plan/plan.h"
#include "import/impulses.h"
#include "import/project.h"
#include "import/sample_load.h"
#include "rt_guard.h"
#include "ui/irview.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define RATE 48000
#define LEN 8192

static float g_in[2 * LEN], g_out[2 * LEN];

/* a response of frames frames, channels channels, at rate: a unit
 * impulse at at[k] in channel k (-1: none), scaled by amp */
static DAW_SAMPLE *ir_of(uint32_t frames, uint32_t channels, uint32_t rate,
                         const int *at, float amp) {
  DAW_SAMPLE *sample = calloc(1, sizeof(*sample));
  sample->frames = calloc((size_t)frames * channels, sizeof(float));
  sample->frame_count = frames;
  sample->channels = channels;
  sample->rate = rate;

  for (uint32_t k = 0; k < channels; k++) {
    if (at[k] >= 0) {
      sample->frames[(size_t)at[k] * channels + k] = amp;
    }
  }

  return sample;
}

static void ir_free(DAW_SAMPLE *sample) {
  free(sample->frames);
  free(sample);
}

static const DAW_DEVICE_TYPE *T = &daw_convolver_type;

/* an instance on ir at its defaults, wet only, then the overrides
 * (index, value pairs ending at -1), prepared */
static void *inst(const DAW_SAMPLE *ir, const float *set) {
  float params[CONV_PARAMS];
  for (uint32_t i = 0; i < T->n_params; i++) {
    params[i] = T->params[i].def;
  }

  params[CONV_MIX] = 100.0f;
  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    params[(uint32_t)set[i]] = set[i + 1];
  }

  DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, T, ir, params};
  void *state = calloc(1, T->size(&setup));

  T->init(state, &setup, ir);
  for (uint32_t i = 0; i < T->n_params; i++) {
    T->set_param(state, i, params[i]);
  }

  T->prepare(state);
  return state;
}

static DAW_TRANSPORT g_tr = {RATE, 1, 0, 0.0, 120.0, 4, 0, 0,
                             0,    0, 4, 0.0, NULL,  0, 0};

static void run(void *state, float *io, uint32_t frames, uint32_t block) {
  for (uint32_t at = 0; at < frames; at += block) {
    uint32_t part = frames - at < block ? frames - at : block;
    float *x = io + 2 * (size_t)at;
    DAW_BUS in[1] = {{x, 2, 1, 0}};
    DAW_BUS out[1] = {{x, 2, 1, 0}};
    DAW_PROCESS proc = {x, part, NULL, 0,    NULL, 0, &g_tr, in,
                        1, out,  1,    NULL, NULL, 0, NULL};

    daw_rt_guarded = 1;
    T->process(state, &proc);
    daw_rt_guarded = 0;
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

/* channel ch's largest |value|'s frame */
static int peak_at(const float *y, uint32_t frames, int ch) {
  int at = 0;
  for (uint32_t i = 1; i < frames; i++) {
    at = fabsf(y[2 * i + ch]) > fabsf(y[2 * at + ch]) ? (int)i : at;
  }

  return at;
}

/* the worst |a[i] - b[i - shift]| over channel ch (b zero before 0) */
static float shifted(const float *a, const float *band, uint32_t frames,
                     int shift, int ch) {
  float worst = 0.0f;
  for (uint32_t i = 0; i < frames; i++) {
    float want = (int)i >= shift ? band[2 * (i - shift) + ch] : 0.0f;
    float err = fabsf(a[2 * i + ch] - want);

    worst = err > worst ? err : worst;
  }

  return worst;
}

static void test_impulse(void) {
  /* a mono impulse, loud: normalised to one, the input at once */
  DAW_SAMPLE *ir = ir_of(100, 1, RATE, (int[]){0}, 4.0f);
  void *state = inst(ir, NULL);
  uint32_t layout;
  DAW_TEST_ASSERT(daw_convolver_frames(state, &layout) == 100 && layout == 1,
                  "a mono response of 100 frames");
  DAW_TEST_ASSERT(!T->latency, "no latency");
  noise(g_in, LEN, 7);
  memcpy(g_out, g_in, sizeof g_in);
  run(state, g_out, LEN, 256);
  float err =
      fmaxf(shifted(g_out, g_in, LEN, 0, 0), shifted(g_out, g_in, LEN, 0, 1));

  DAW_TEST_ASSERT(err < 1e-6f, "an impulse: the input at once (%g)",
                  (double)err);
  free(state);
  /* dry only: the input, to the bit */
  state = inst(ir, (const float[]){CONV_MIX, 0, -1});
  memcpy(g_out, g_in, sizeof g_in);
  run(state, g_out, LEN, 300);
  DAW_TEST_ASSERT(!memcmp(g_out, g_in, sizeof g_in), "dry: the same bits");
  free(state);
  ir_free(ir);
}

static void test_stereo(void) {
  /* stereo: the right side's impulse 10 frames later */
  DAW_SAMPLE *ir = ir_of(64, 2, RATE, (int[]){0, 10}, 1.0f);
  void *state = inst(ir, NULL);

  noise(g_in, LEN, 3);
  memcpy(g_out, g_in, sizeof g_in);
  run(state, g_out, LEN, 512);
  float l = shifted(g_out, g_in, LEN, 0, 0);
  float r = shifted(g_out, g_in, LEN, 10, 1);

  DAW_TEST_ASSERT(l < 1e-5f && r < 1e-5f,
                  "stereo: each side its own response (%g, %g)", (double)l,
                  (double)r);
  free(state);
  ir_free(ir);
  /* true stereo: only left to right, 5 frames late -- the left side
   * silent, the right the left input */
  ir = ir_of(64, 4, RATE, (int[]){-1, 5, -1, -1}, 1.0f);
  state = inst(ir, NULL);
  uint32_t layout;
  daw_convolver_frames(state, &layout);
  memcpy(g_out, g_in, sizeof g_in);
  run(state, g_out, LEN, 1024);
  float quiet = 0.0f;

  for (uint32_t i = 0; i < LEN; i++) {
    quiet = fmaxf(quiet, fabsf(g_out[2 * i]));
  }

  float cross = 0.0f;
  for (uint32_t i = 5; i < LEN; i++) {
    cross = fmaxf(cross, fabsf(g_out[2 * i + 1] - g_in[2 * (i - 5)]));
  }

  DAW_TEST_ASSERT(layout == 4 && quiet < 1e-6f && cross < 1e-5f,
                  "true stereo: left in to right out only (%g, %g)",
                  (double)quiet, (double)cross);
  free(state);
  ir_free(ir);
}

/* a dense response of H frames against the sum done directly: the head,
 * the stages and their seams, from the first frame on (3000 taps end in
 * the middle stage, 7000 reach the big one, from 4096) */
static void against_direct(int H, int N) {
  DAW_SAMPLE *ir = ir_of(H, 1, RATE, (int[]){-1}, 1.0f);
  noise(ir->frames, H / 2, 17); /* H mono frames */
  void *state = inst(ir, NULL);
  double gain = 0.0; /* normalised: the response's energy one */

  for (int j = 0; j < H; j++) {
    gain += (double)ir->frames[j] * ir->frames[j];
  }

  gain = 1.0 / sqrt(gain);
  noise(g_in, N, 4);
  memcpy(g_out, g_in, sizeof g_out);
  run(state, g_out, N, 100);
  double worst = 0.0;

  for (int t = 0; t < N; t++) {
    double want = 0.0;
    for (int j = 0; j < H && j <= t; j++) {
      want += (double)ir->frames[j] * gain * g_in[2 * (t - j)];
    }

    const double e = fabs(g_out[2 * t] - want);
    worst = e > worst ? e : worst;
  }

  DAW_TEST_ASSERT(worst < 1e-5,
                  "%d taps from the first frame: the direct "
                  "sum's (worst %g)",
                  H, worst);
  free(state);
  ir_free(ir);
}

static void test_against_direct(void) {
  against_direct(3000, 6000);
  against_direct(7000, LEN);
}

/* a 1 kHz burst's response (0.25 s) to an impulse with stretch and
 * pitch: its frequency and its length */
static void burst(const float *set, double *hz, uint32_t *len) {
  DAW_SAMPLE *ir = ir_of(RATE / 4, 1, RATE, (int[]){-1}, 1.0f);
  for (uint32_t i = 0; i < RATE / 4; i++) {
    ir->frames[i] = (float)sin(2.0 * M_PI * 1000.0 * i / RATE);
  }

  void *state = inst(ir, set);
  static float y[2 * 2 * RATE];

  memset(y, 0, sizeof y);
  y[0] = y[1] = 1.0f;
  run(state, y, 2 * RATE, 512);
  *len = daw_convolver_frames(state, NULL);
  uint32_t first = 0;
  uint32_t last = 0;
  uint32_t count = 0;

  for (uint32_t i = *len / 4; i < 3 * *len / 4; i++) {
    if (y[2 * i] < 0.0f && y[2 * i + 2] >= 0.0f) {
      first = count ? first : i;
      last = i;
      count++;
    }
  }

  *hz = count > 1 ? (double)(count - 1) * RATE / (last - first) : 0.0;
  free(state);
  ir_free(ir);
}

static void test_pitch(void) {
  double hz;
  uint32_t len;
  burst(NULL, &hz, &len);
  DAW_TEST_ASSERT(fabs(hz - 1000.0) < 2.0 && len == RATE / 4,
                  "as it is: 1 kHz, 0.25 s (%.1f, %u)", hz, len);
  burst((const float[]){CONV_PITCH, 12, -1}, &hz, &len);
  DAW_TEST_ASSERT(fabs(hz - 2000.0) < 4.0 && len == RATE / 4,
                  "pitch +12: 2 kHz, as long (%.1f, %u)", hz, len);
  burst((const float[]){CONV_PITCH, -7, -1}, &hz, &len);
  DAW_TEST_ASSERT(fabs(hz - 667.4) < 2.0 && len == RATE / 4,
                  "pitch -7: a fifth down, as long (%.1f, %u)", hz, len);
  burst((const float[]){CONV_STRETCH, 200, -1}, &hz, &len);
  DAW_TEST_ASSERT(fabs(hz - 500.0) < 1.0 && len == RATE / 2,
                  "stretch 200 %%: an octave down, twice as long (%.1f, %u)",
                  hz, len);
  burst((const float[]){CONV_STRETCH, 200, CONV_PITCH, 12, -1}, &hz, &len);
  DAW_TEST_ASSERT(fabs(hz - 1000.0) < 2.0 && len == RATE / 2,
                  "stretch 200 %% and +12: its pitch, twice as long (%.1f, "
                  "%u)",
                  hz, len);
}

/* an instance's size follows its stretch and span; without its
 * parameters, the largest */
static void test_size(void) {
  DAW_SAMPLE *ir = ir_of(RATE, 4, RATE, (int[]){0, 0, 0, 0}, 1.0f);
  float params[CONV_PARAMS];

  for (uint32_t i = 0; i < T->n_params; i++) {
    params[i] = T->params[i].def;
  }

  DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, T, ir, params};
  const size_t def = T->size(&setup);
  params[CONV_STRETCH] = 400.0f;
  const size_t big = T->size(&setup);

  params[CONV_STRETCH] = 100.0f;
  params[CONV_END] = 50.0f;
  const size_t half = T->size(&setup);
  setup.params = NULL;
  const size_t none = T->size(&setup);

  DAW_TEST_ASSERT(big > 3 * def && half < def && none >= big,
                  "sized by stretch and span, without its knobs the largest "
                  "(%zu, %zu, %zu, %zu)",
                  def, big, half, none);
  ir_free(ir);
}

/* fade out: a flat response's last half down to nothing on Kilohearts'
 * curve, exp(-5.36 u^1.657) (1 - u)^0.069 */
static void test_fade_out(void) {
  DAW_SAMPLE *ir = ir_of(100, 1, RATE, (int[]){-1}, 1.0f);
  for (uint32_t i = 0; i < 100; i++) {
    ir->frames[i] = 1.0f;
  }

  void *state = inst(ir, (const float[]){CONV_FADE_OUT, 50, -1});
  memset(g_out, 0, sizeof g_out);
  g_out[0] = g_out[1] = 1.0f;
  run(state, g_out, 256, 256);
  const float a = g_out[0];
  const double mid = exp(-5.36 * pow(0.5, 1.657)) * pow(0.5, 0.069);

  DAW_TEST_ASSERT(a > 0 && fabsf(g_out[2 * 49] - a) < 1e-6f &&
                      fabsf(g_out[2 * 50] - a) < 1e-6f &&
                      fabs(g_out[2 * 75] - mid * a) < 1e-5 &&
                      g_out[2 * 99] < 0.01f * a &&
                      fabsf(g_out[2 * 100]) < 1e-6f,
                  "fade out 50 %%: flat to the middle, then its curve to 0 "
                  "(%.3f at three quarters)",
                  g_out[2 * 75] / a);
  free(state);
  ir_free(ir);
}

/* feedback: a one-frame response fed back through a 1 ms predelay and
 * the loop's 65 frames more (Kilohearts') rings as a comb -- a tap every
 * 113 frames after the predelay's 48, each 0.9 the last (-0.9: the sign
 * turning) -- for as long as it takes to fall 90 dB; full feedback to
 * the cap */
static void test_feedback(void) {
  DAW_SAMPLE *ir = ir_of(1, 1, RATE, (int[]){0}, 1.0f);
  for (int sign = 1; sign >= -1; sign -= 2) {
    void *state = inst(ir, (const float[]){CONV_FEEDBACK, 90.0f * (float)sign,
                                           CONV_PREDELAY, 1, -1});
    const uint32_t frames = daw_convolver_frames(state, NULL);

    memset(g_out, 0, sizeof g_out);
    g_out[0] = g_out[1] = 1.0f;
    run(state, g_out, LEN, 256);
    /* the wet: the response after the predelay, normalised before */
    int comb = 1;

    for (uint32_t i = 0; i < 48 + 20 * 113; i++) {
      const uint32_t part = i >= 48 ? (i - 48) / 113 : 0;
      const double want =
          i >= 48 && (i - 48) % 113 == 0 ? pow(0.9 * sign, (double)part) : 0.0;

      comb &=
          fabs(g_out[2 * i] - want) < 1e-5 && g_out[2 * i] == g_out[2 * i + 1];
    }

    DAW_TEST_ASSERT(frames == 1 + 99 * 114 && comb,
                    "feedback %+d %%: a comb every 113 frames, each %+.1f the "
                    "last, %u frames (-90 dB)",
                    90 * sign, 0.9 * sign, frames);
    free(state);
  }

  float params[CONV_PARAMS];
  for (uint32_t i = 0; i < T->n_params; i++) {
    params[i] = T->params[i].def;
  }

  DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, T, ir, params};
  const size_t none = T->size(&setup);
  params[CONV_FEEDBACK] = 50.0f;
  const size_t some = T->size(&setup);
  void *state =
      inst(ir, (const float[]){CONV_FEEDBACK, 100, CONV_PREDELAY, 250, -1});
  const uint32_t full = daw_convolver_frames(state, NULL);

  DAW_TEST_ASSERT(some > none && full >= CONV_MAX_SECONDS * RATE,
                  "sized for its feedback; 100 %% to the cap (%u frames)",
                  full);
  free(state);
  ir_free(ir);
}

/* channel 0's level in dB at hz over frames frames (a DFT's bin) */
static double level_db(const float *y, uint32_t frames, double hz) {
  double re = 0.0;
  double im = 0.0;

  for (uint32_t i = 0; i < frames; i++) {
    const double w = 2.0 * M_PI * hz * i / RATE;
    re += y[2 * i] * cos(w);
    im -= y[2 * i] * sin(w);
  }

  return 10.0 * log10(re * re + im * im + 1e-30);
}

/* tone: a unit response tilted -- 10 kHz over 200 Hz +-22.6 dB at
 * +-100 %, 4 dB an octave -- and, with feedback, the tilt outside the
 * loop (Kilohearts'): a comb's teeth (every 200 Hz: 175 frames of
 * predelay and the loop's 65) tilted the same */
static void test_tone(void) {
  DAW_SAMPLE *ir = ir_of(1, 1, RATE, (int[]){0}, 1.0f);
  double tilt[2];
  double looped[2];

  for (int j = 0; j < 2; j++) {
    const float tone = j ? -100.0f : 100.0f;
    for (int fb = 0; fb < 2; fb++) {
      void *state = inst(ir, (const float[]){CONV_TONE, tone, CONV_FEEDBACK,
                                             fb ? 90.0f : 0.0f, CONV_PREDELAY,
                                             175.0f / 48.0f, -1});
      memset(g_out, 0, sizeof g_out);
      g_out[0] = g_out[1] = 1.0f;
      run(state, g_out, LEN, 256);
      const double d =
          level_db(g_out, LEN, 10000.0) - level_db(g_out, LEN, 200.0);

      *(fb ? &looped[j] : &tilt[j]) = d;
      free(state);
    }
  }

  DAW_TEST_ASSERT(fabs(tilt[0] - 22.6) < 0.3 && fabs(tilt[1] + 22.6) < 0.3,
                  "tone +-100 %%: 10 kHz over 200 Hz %+.1f / %+.1f dB", tilt[0],
                  tilt[1]);
  DAW_TEST_ASSERT(fabs(looped[0] - tilt[0]) < 1.0 &&
                      fabs(looped[1] - tilt[1]) < 1.0,
                  "tone outside the feedback's loop: %+.1f / %+.1f dB",
                  looped[0], looped[1]);
  ir_free(ir);
}

/* a long response, its knobs live: the same bits however it's cut */
static void test_blocks(void) {
  DAW_SAMPLE *ir = ir_of(RATE / 4, 2, 44100, (int[]){0, 0}, 1.0f);
  noise(ir->frames, ir->frame_count, 11);
  static float ref[2 * LEN];
  static const uint32_t BLOCKS[] = {1024, 333, 64, 1};
  int same = 1;

  for (size_t b = 0; b < sizeof BLOCKS / sizeof *BLOCKS; b++) {
    void *state = inst(ir, (const float[]){CONV_PREDELAY, 3, CONV_WIDTH, 150,
                                           CONV_LOW_CUT, 200, CONV_PITCH, 3,
                                           CONV_MIX, 50, -1});
    noise(g_out, LEN, 5);
    run(state, g_out, LEN, BLOCKS[b]);

    if (b == 0) {
      memcpy(ref, g_out, sizeof ref);
    }

    else {
      same = same && !memcmp(ref, g_out, sizeof ref);
    }

    free(state);
  }

  /* its hash: the same in every build (-march=x86-64-v3, clang, scalar) */
  const uint64_t hash = daw_fnv(DAW_FNV_BASIS, ref, sizeof ref);
  DAW_TEST_ASSERT(same,
                  "blocks of 1024, 333, 64 and 1: the same bits (%016llx)",
                  (unsigned long long)hash);
  ir_free(ir);
}

/* where a 1000-frame response's impulse (at 100) lands in the output,
 * with the knobs set */
static int lands(uint32_t rate, const float *set) {
  DAW_SAMPLE *ir = ir_of(1000, 1, rate, (int[]){100}, 1.0f);
  void *state = inst(ir, set);

  memset(g_out, 0, sizeof g_out);
  g_out[0] = g_out[1] = 1.0f;
  run(state, g_out, LEN, 256);
  free(state);
  ir_free(ir);
  const int at = peak_at(g_out, LEN, 0);

  return g_out[2 * at] != 0.0f ? at : -1;
}

static void test_shape(void) {
  DAW_TEST_ASSERT(lands(RATE, NULL) == 100, "at its own place (%d)",
                  lands(RATE, NULL));
  int at = lands(RATE, (const float[]){CONV_STRETCH, 200, -1});

  DAW_TEST_ASSERT(at == 200, "stretch 200 %%: twice as far (%d)", at);
  at = lands(RATE, (const float[]){CONV_STRETCH, 400, -1});
  DAW_TEST_ASSERT(at == 400, "stretch 400 %%: four times (%d)", at);
  at = lands(RATE, (const float[]){CONV_STRETCH, 25, -1});
  DAW_TEST_ASSERT(at == 25, "stretch 25 %%: a quarter (%d)", at);
  at = lands(24000, NULL);
  DAW_TEST_ASSERT(at == 200, "a file at 24 kHz read at 48 (%d)", at);
  at = lands(RATE, (const float[]){CONV_START, 5, -1});
  DAW_TEST_ASSERT(at == 50, "start at 5 %%: 50 frames cut (%d)", at);
  at = lands(RATE, (const float[]){CONV_REVERSE, 1, -1});
  DAW_TEST_ASSERT(at == 899, "reversed: from the end (%d)", at);
  at = lands(RATE, (const float[]){CONV_PREDELAY, 10, -1});
  DAW_TEST_ASSERT(at == 580, "10 ms of predelay: 480 frames later (%d)", at);
  at = lands(RATE, (const float[]){CONV_END, 5, -1});
  DAW_TEST_ASSERT(at < 0, "an end before it: the impulse gone (%d)", at);
}

/* the tail's share of a noise response's energy, decay and attack set */
static double tail_share(const float *set) {
  DAW_SAMPLE *ir = ir_of(RATE, 1, RATE, (int[]){-1}, 1.0f);
  for (uint32_t i = 0; i < RATE; i++) {
    ir->frames[i] = (float)((i * 2654435761u >> 16) & 0xff) / 128.0f - 1.0f;
  }

  void *state = inst(ir, set);
  static float y[2 * 2 * RATE];

  memset(y, 0, sizeof y);
  y[0] = y[1] = 1.0f;
  run(state, y, 2 * RATE, 1024);
  double head = 0.0;
  double tail = 0.0;
  double first = 0.0;

  for (uint32_t i = 0; i < RATE; i++) {
    double value = (double)y[2 * i] * y[2 * i];
    *(i < RATE / 2 ? &head : &tail) += value;
    first += i < 480 ? value : 0.0;
  }

  free(state);
  ir_free(ir);
  return set && set[0] == CONV_ATTACK ? first / (head + tail)
                                      : tail / (head + tail);
}

static void test_envelope(void) {
  double full = tail_share(NULL);
  double half = tail_share((const float[]){CONV_DECAY, 50, -1});
  DAW_TEST_ASSERT(full > 0.45 && half < 0.01,
                  "decay 50 %%: the second half ~30 dB down (%.3f, %.5f)", full,
                  half);
  double attack = tail_share((const float[]){CONV_ATTACK, 100, -1});

  DAW_TEST_ASSERT(attack < 0.001,
                  "a 100 ms attack: its first 10 ms quiet (%.5f)", attack);
}

/* noise through a noise response at two levels: the same loudness */
static void test_normalised(void) {
  double rms[2];
  for (int k = 0; k < 2; k++) {
    DAW_SAMPLE *ir = ir_of(2000, 1, RATE, (int[]){-1}, 1.0f);
    noise(ir->frames, 1000, 9); /* 2000 mono frames */

    for (uint32_t i = 0; i < 2000; i++) {
      ir->frames[i] *= k ? 0.01f : 3.0f;
    }

    void *state = inst(ir, NULL);
    noise(g_out, LEN, 21);
    run(state, g_out, LEN, 512);
    double s = 0.0;

    for (uint32_t i = 4096; i < LEN; i++) {
      s += (double)g_out[2 * i] * g_out[2 * i];
    }

    rms[k] = sqrt(s / (LEN - 4096));
    free(state);
    ir_free(ir);
  }

  noise(g_in, LEN, 21);
  double in = 0.0;

  for (uint32_t i = 4096; i < LEN; i++) {
    in += (double)g_in[2 * i] * g_in[2 * i];
  }

  in = sqrt(in / (LEN - 4096));
  DAW_TEST_ASSERT(
      fabs(rms[0] / rms[1] - 1.0) < 1e-4 && fabs(rms[0] / in - 1.0) < 0.15,
      "x3 and x0.01 the same loudness, about the input's (%.4f %.4f "
      "%.4f)",
      rms[0], rms[1], in);
}

/* no response (none given, or an empty file): the wet silent */
static void test_none(void) {
  void *state = inst(NULL, NULL);
  noise(g_out, LEN, 1);
  run(state, g_out, LEN, 512);
  float top = 0.0f;

  for (uint32_t i = 0; i < 2 * LEN; i++) {
    top = fmaxf(top, fabsf(g_out[i]));
  }

  DAW_TEST_ASSERT(top == 0.0f && daw_convolver_frames(state, NULL) == 0,
                  "no response: silence wet");
  free(state);
}

/* in a plan: its latency, a response's knob a new instance, a live knob
 * the same one */
static void test_plan(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *audio_track = daw_track_add(project, "audio", DAW_TRACK_AUDIO, -1);
  DAW_SAMPLE *ir = ir_of(5000, 2, RATE, (int[]){0, 0}, 1.0f);
  DAW_SAMPLE *sample =
      daw_sample_add(project, "ir.wav", ir->frames, ir->frame_count, RATE, 2);
  free(ir);
  DAW_DEVICE *convolver = daw_chain_add(&audio_track->chain, "daw.convolver");
  convolver->data = sample;
  char err[256];
  DAW_PLAN *a = daw_plan_build(project, NULL, err, sizeof err);

  DAW_TEST_ASSERT(a && daw_plan_device_latency(a, convolver->id) == 0,
                  "a plan: no latency");
  convolver->params[CONV_MIX] = 80.0f;
  DAW_PLAN *b = daw_plan_build(project, a, err, sizeof err);

  DAW_TEST_ASSERT(b && daw_plan_kept(b) == 1, "dry / wet moved: kept");
  convolver->params[CONV_STRETCH] = 150.0f;
  DAW_PLAN *c = daw_plan_build(project, b, err, sizeof err);

  DAW_TEST_ASSERT(c && daw_plan_kept(c) == 0, "stretch moved: a new instance");
  /* in the order the realtime side hands them back */
  daw_plan_free(a);
  daw_plan_free(b);
  daw_plan_free(c);
  daw_project_free(project);
}

/* the factory set into a scratch folder, a file of it on a convolver in
 * a project saved and read back; then the file gone */
static void test_files(void) {
  char tmp[] = "/tmp/daw-conv-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }

  char dir[512];
  char err[512];
  char warn[1024] = "";
  char path[1024];
  char song[600];
  snprintf(dir, sizeof dir, "%s/Impulses", tmp);
  int made = daw_impulses_make(dir, err, sizeof err);
  int again = daw_impulses_make(dir, err, sizeof err);

  DAW_TEST_ASSERT(made == (int)daw_irgen_count() && again == 0,
                  "the factory set written, then nothing (%d, %d)", made,
                  again);
  snprintf(path, sizeof path, "%s/Factory/Halls/Large Hall TS.flac", dir);
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_SAMPLE *ir = daw_sample_load_ir(project, path, err, sizeof err);
  DAW_TEST_ASSERT(ir && ir->channels == 4 && ir->rate == RATE &&
                      ir->frame_count == RATE * 9 / 2 &&
                      daw_sample_load_ir(project, path, err, sizeof err) == ir,
                  "true stereo read with its four channels, once");
  DAW_TRACK *audio_track = daw_track_add(project, "audio", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *convolver = daw_chain_add(&audio_track->chain, "daw.convolver");

  convolver->data = ir;
  convolver->params[CONV_STRETCH] = 80.0f;
  convolver->params[CONV_PITCH] = -5.5f;
  snprintf(song, sizeof song, "%s/Song", tmp);
  int saved = daw_project_save(project, song, err, sizeof err);
  snprintf(song, sizeof song, "%s/Song", tmp);
  DAW_PROJECT *reloaded =
      saved ? daw_project_load(song, 0, err, sizeof err, warn, sizeof warn)
            : NULL;
  const DAW_DEVICE *device =
      reloaded ? reloaded->tracks[0]->chain.devices[0] : NULL;
  const DAW_SAMPLE *back = device ? device->data : NULL;
  char want[700];

  snprintf(want, sizeof want, "%s/Song/samples/Large Hall TS.flac", tmp);
  DAW_TEST_ASSERT(back && back->channels == 4 && !strcmp(back->path, want) &&
                      device->params[CONV_STRETCH] == 80.0f &&
                      device->params[CONV_PITCH] == -5.5f,
                  "saved into the project's samples and read back (%s)",
                  back ? back->path : err);
  /* the copy gone: a line in warn, the device silent, its path kept */
  remove(want);
  warn[0] = '\0';
  DAW_PROJECT *other =
      daw_project_load(song, 0, err, sizeof err, warn, sizeof warn);
  const DAW_DEVICE *track = other ? other->tracks[0]->chain.devices[0] : NULL;
  const DAW_SAMPLE *gone = track ? track->data : NULL;
  char *text = other ? daw_project_text(other, NULL, err, sizeof err) : NULL;

  DAW_TEST_ASSERT(gone && !gone->frame_count && warn[0] && text &&
                      strstr(text, "samples/Large Hall TS.flac"),
                  "missing: warned, kept as it was (%s)", warn);
  free(text);
  daw_project_free(other);
  daw_project_free(reloaded);
  daw_project_free(project);
  DAW_TEST_ASSERT(daw_test_rm_rf(tmp) == 0, "the scratch folder removed");
}

/* the panel's picture: an impulse at the start, at the end reversed */
static void test_picture(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *audio_track = daw_track_add(project, "audio", DAW_TRACK_AUDIO, -1);
  DAW_SAMPLE *ir = ir_of(1000, 1, RATE, (int[]){0}, 0.5f);
  DAW_SAMPLE *sample =
      daw_sample_add(project, "/x/Plate.wav", ir->frames, 1000, RATE, 1);
  free(ir);
  DAW_DEVICE *convolver = daw_chain_add(&audio_track->chain, "daw.convolver");
  float y[16];
  char name[64];
  char what[32];

  daw_ui_ir_name(convolver, name, sizeof name);
  daw_ui_ir_what(convolver, what, sizeof what);
  DAW_TEST_ASSERT(!daw_ui_ir_levels(convolver, y, 16) && !strcmp(name, "No IR"),
                  "none: no picture, \"No IR\"");
  convolver->data = sample;
  daw_ui_ir_name(convolver, name, sizeof name);
  daw_ui_ir_what(convolver, what, sizeof what);
  int ok = daw_ui_ir_levels(convolver, y, 16);

  DAW_TEST_ASSERT(ok && y[0] == 1.0f && y[15] == 0.0f &&
                      !strcmp(name, "Plate") && !strcmp(what, "0.0s mono"),
                  "the impulse at the start, its loudest (%s, %s)", name, what);
  convolver->params[CONV_REVERSE] = 1.0f;
  convolver->params[CONV_STRETCH] = 200.0f;
  ok = daw_ui_ir_levels(convolver, y, 16);
  daw_ui_ir_what(convolver, what, sizeof what);
  DAW_TEST_ASSERT(ok && y[0] == 0.0f && y[15] == 1.0f &&
                      !strcmp(what, "0.0s mono"),
                  "reversed: at the end (%s)", what);
  daw_project_free(project);
}

int main(void) {
  printf("convolver_test\n");
  int before = atomic_load(&daw_rt_violations);

  test_impulse();
  test_stereo();
  test_against_direct();
  test_blocks();
  test_pitch();
  test_size();
  test_feedback();
  test_fade_out();
  test_tone();
  test_shape();
  test_envelope();
  test_normalised();
  test_none();
  test_plan();
  test_files();
  test_picture();
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked on the realtime side");

  return daw_test_summary();
}
