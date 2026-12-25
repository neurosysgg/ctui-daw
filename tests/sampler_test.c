/* daw.sampler (sampler_device.c): pitch from a region's root (key
 * tracking, the sample's rate, the knobs, the bend), key and velocity
 * zones, round robins, random layers, one-shots and note offs, loops
 * (continuous, sustain), chokes, release triggers, the voices knob, the
 * same bits at any block size -- the realtime side under rt_guard
 * throughout. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/hash.h"
#include "engine/instruments/sampler_device.h"
#include "engine/model.h"
#include "rt_guard.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define RATE 48000
#define LEN (RATE * 2)

/* sampler_test's render (FNV-1a of its floats), as the synth's */
#define SAMPLER_RENDER_HASH 0x2f066a79868bdacaull

static const DAW_DEVICE_TYPE *T;
static DAW_PROJECT *P;
static float *g_sound;

/* a mono sample of `count` frames at rate: a sine at hz, or a constant level
 * (hz 0) -- a region told apart by its level */
static DAW_SAMPLE *sample(uint32_t count, uint32_t rate, double hz,
                          float level) {
  float *frame = malloc(count * sizeof(float));
  for (uint32_t i = 0; i < count; i++) {
    frame[i] =
        hz > 0.0 ? level * (float)sin(2.0 * M_PI * hz * i / rate) : level;
  }

  return daw_sample_add(P, "test", frame, count, rate, 1);
}

static void *sampler(const DAW_KEYMAP *keymap, const float *set) {
  DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, NULL, NULL, NULL};
  void *state = calloc(1, T->size(&setup));

  T->init(state, &setup, keymap);
  for (uint32_t i = 0; i < T->n_params; i++) {
    T->set_param(state, i, T->params[i].def);
  }

  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    T->set_param(state, (uint32_t)set[i], set[i + 1]);
  }

  return state;
}

/* full level whatever the velocity: what most tests read */
static const float FLAT[] = {SMP_VELOCITY, 0, -1};
/* the same, a note gone a millisecond after its note off */
static const float SHORT[] = {SMP_VELOCITY, 0, SMP_RELEASE, 1, -1};

typedef struct {
  uint32_t frame;
  int note;    /* -1: a parameter change */
  float value; /* the velocity (0: off), or the parameter's value */
  uint32_t param;
} EV;

static void play(void *state, float *out, uint32_t frames, const EV *event,
                 int count, uint32_t block) {
  DAW_NOTE_AT notes[64];
  DAW_PARAM_AT params[64];
  DAW_TRANSPORT transport = {RATE, 0, 0, 0.0, 120.0, 4, 0, 0,
                             0,    0, 4, 0.0, NULL,  0, 0};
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

    DAW_PROCESS proc = {out + 2 * (size_t)at,
                        part,
                        notes,
                        number,
                        params,
                        param_count,
                        &transport,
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

static int near(double a, double b, double cents) {
  return a > 0.0 && fabs(1200.0 * log2(a / b)) < cents;
}

/* one note at frame 0, held for frames (0: never let go), rendered */
static void hit(const DAW_KEYMAP *keymap, const float *set, int note,
                float velocity, uint32_t held, uint32_t frames) {
  void *state = sampler(keymap, set);
  EV events[] = {{0, note, velocity, 0}, {held, note, 0.0f, 0}};

  play(state, g_sound, frames, events, held ? 2 : 1, 512);
  free(state);
}

static void test_pitch(void) {
  DAW_KEYMAP *keymap = daw_keymap_add(P, "sine");
  DAW_REGION *region =
      daw_keymap_region(keymap, sample(RATE, RATE, 440.0, 0.5f));

  region->root = 69;
  hit(keymap, FLAT, 69, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(near(freq(g_sound, 1000, 8000), 440.0, 0.5),
                  "its root plays it as it is: 440 Hz");
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 3000]) <= 0.5f + 1e-3f &&
                      g_sound[2 * 3001] == g_sound[2 * 3001 + 1],
                  "at its level, centred: both sides alike");
  hit(keymap, FLAT, 81, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(near(freq(g_sound, 1000, 8000), 880.0, 0.5),
                  "an octave up: 880 Hz");
  hit(keymap, FLAT, 62, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(
      near(freq(g_sound, 1000, 8000), 440.0 * pow(2.0, -7.0 / 12.0), 0.5),
      "a fifth down");
  const float tr[] = {SMP_VELOCITY, 0, SMP_TRANSPOSE, -12, SMP_FINE, 50, -1};

  hit(keymap, tr, 69, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(
      near(freq(g_sound, 2000, 8000), 220.0 * pow(2.0, 0.5 / 12.0), 0.5),
      "transpose -12, fine +50 ct: a quarter tone over 220");
  region->tune = -100.0f;
  region->transpose = 2;
  hit(keymap, FLAT, 69, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(
      near(freq(g_sound, 1000, 8000), 440.0 * pow(2.0, 1.0 / 12.0), 0.5),
      "the region's transpose +2 and tune -100: a semitone up");
  region->tune = 0.0f;
  region->transpose = 0;
  region->keytrack = 0.0f;
  hit(keymap, FLAT, 40, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(near(freq(g_sound, 1000, 8000), 440.0, 0.5),
                  "no key tracking: every key at the root's pitch");

  /* a sample at 44.1 kHz: played at its own pitch at 48 */
  DAW_KEYMAP *k2 = daw_keymap_add(P, "44k");
  daw_keymap_region(k2, sample(44100, 44100, 441.0, 0.5f))->root = 60;
  hit(k2, FLAT, 60, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(near(freq(g_sound, 1000, 8000), 441.0, 0.5),
                  "44.1 kHz at 48: still 441 Hz");

  /* the bend: two semitones up at full, gliding there */
  void *state = sampler(k2, FLAT);
  EV events[] = {{0, 60, 1.0f, 0}, {4000, -1, 1.0f, SMP_BEND}};

  play(state, g_sound, 16384, events, 2, 256);
  free(state);
  DAW_TEST_ASSERT(
      near(freq(g_sound, 1000, 3900), 441.0, 0.5) &&
          near(freq(g_sound, 6000, 16000), 441.0 * pow(2.0, 2.0 / 12.0), 0.5),
      "the bend at full: +2 semitones (bend range 2)");
}

/* the level each side sounds at, settled */
static float level(uint32_t at) { return g_sound[2 * at]; }

static void test_zones(void) {
  DAW_KEYMAP *keymap = daw_keymap_add(P, "zones");
  DAW_SAMPLE *a = sample(RATE, RATE, 0.0, 0.1f);
  DAW_SAMPLE *b = sample(RATE, RATE, 0.0, 0.2f);
  DAW_SAMPLE *c = sample(RATE, RATE, 0.0, 0.3f);
  DAW_REGION *region = daw_keymap_region(keymap, a);

  region->hikey = 59;
  region = daw_keymap_region(keymap, b); /* from C3 up, soft */
  region->lokey = 60;
  region->hivel = 63;
  region = daw_keymap_region(keymap, c); /* from C3 up, loud */
  region->lokey = 60;
  region->lovel = 64;
  hit(keymap, FLAT, 50, 0.9f, 0, 2048);
  DAW_TEST_ASSERT(fabsf(level(1500) - 0.1f) < 1e-4f, "below C3: the first");
  hit(keymap, FLAT, 72, 0.3f, 0, 2048);
  DAW_TEST_ASSERT(fabsf(level(1500) - 0.2f) < 1e-4f,
                  "C4 softly (38): the soft layer");
  hit(keymap, FLAT, 72, 0.9f, 0, 2048);
  DAW_TEST_ASSERT(fabsf(level(1500) - 0.3f) < 1e-4f,
                  "C4 hard (114): the loud layer, not both");

  /* velocity scales the level (its square) unless the knob says not */
  hit(keymap, NULL, 50, 0.5f, 0, 2048);
  float half = 0.5f * 127.0f;
  float want =
      0.1f * ((int)(half + 0.5f) / 127.0f) * ((int)(half + 0.5f) / 127.0f);
  DAW_TEST_ASSERT(fabsf(level(1500) - want) < 1e-4f,
                  "velocity 64: its square of the level (%.4f)", level(1500));
  DAW_KEYMAP *other_keymap = daw_keymap_add(P, "pan");

  daw_keymap_region(other_keymap, a)->pan = 1.0f;
  hit(other_keymap, FLAT, 60, 1.0f, 0, 2048);
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 1500]) < 1e-6f &&
                      fabsf(g_sound[2 * 1500 + 1] - 0.1f) < 1e-4f,
                  "panned right: the right side only, at its level");
  DAW_KEYMAP *kv = daw_keymap_add(P, "volume");

  daw_keymap_region(kv, a)->volume = -6.0206f;
  hit(kv, FLAT, 60, 1.0f, 0, 2048);
  DAW_TEST_ASSERT(fabsf(level(1500) - 0.05f) < 1e-4f, "-6 dB: half");
}

/* successive notes: which region each one played, by its level */
static void notes_levels(const DAW_KEYMAP *keymap, int count, float *out) {
  void *state = sampler(keymap, SHORT);
  EV events[64];

  for (int i = 0; i < count; i++) {
    events[2 * i] = (EV){(uint32_t)i * 1000, 60, 1.0f, 0};
    events[2 * i + 1] = (EV){(uint32_t)i * 1000 + 500, 60, 0.0f, 0};
  }

  play(state, g_sound, (uint32_t)count * 1000, events, 2 * count, 128);
  free(state);

  for (int i = 0; i < count; i++) {
    out[i] = g_sound[2 * (i * 1000 + 400)];
  }
}

static void test_round_robin_random(void) {
  DAW_KEYMAP *keymap = daw_keymap_add(P, "rr");
  for (int i = 0; i < 3; i++) {
    DAW_REGION *region =
        daw_keymap_region(keymap, sample(RATE, RATE, 0.0, 0.1f * (i + 1)));
    region->seq_length = 3;
    region->seq_position = (uint32_t)i + 1;
  }

  float lv[7];
  notes_levels(keymap, 7, lv);
  int ok = 1;

  for (int i = 0; i < 7; i++) {
    ok &= fabsf(lv[i] - 0.1f * (float)(i % 3 + 1)) < 1e-4f;
  }

  DAW_TEST_ASSERT(ok, "round robin of 3: 1 2 3 1 2 3 1");

  DAW_KEYMAP *kr = daw_keymap_add(P, "random");
  DAW_REGION *region = daw_keymap_region(kr, sample(RATE, RATE, 0.0, 0.1f));

  region->hirand = 0.5f;
  region = daw_keymap_region(kr, sample(RATE, RATE, 0.0, 0.2f));
  region->lorand = 0.5f;
  float out_a[30];
  float out_b[30];

  notes_levels(kr, 30, out_a);
  notes_levels(kr, 30, out_b);
  int lo = 0;
  int hi = 0;
  int one = 1;

  for (int i = 0; i < 30; i++) {
    lo += fabsf(out_a[i] - 0.1f) < 1e-4f;
    hi += fabsf(out_a[i] - 0.2f) < 1e-4f;
    one &= out_a[i] == out_b[i];
  }

  DAW_TEST_ASSERT(lo + hi == 30 && lo > 5 && hi > 5,
                  "random halves: one of the two each note (%d / %d)", lo, hi);
  DAW_TEST_ASSERT(one, "... and the same draws in every instance");
}

static uint32_t voices_after(const DAW_KEYMAP *keymap, const EV *event,
                             int count, uint32_t frames) {
  void *state = sampler(keymap, FLAT);
  play(state, g_sound, frames, event, count, 256);
  uint32_t value = daw_sampler_voices(state, NULL);

  free(state);
  return value;
}

static void test_ends_and_loops(void) {
  DAW_KEYMAP *keymap = daw_keymap_add(P, "short");
  DAW_REGION *region = daw_keymap_region(keymap, sample(2000, RATE, 0.0, 0.5f));
  EV held[] = {{0, 60, 1.0f, 0}};
  DAW_TEST_ASSERT(voices_after(keymap, held, 1, 4000) == 0 &&
                      fabsf(level(1500) - 0.5f) < 1e-4f && level(2500) == 0.0f,
                  "held past its end: it ends there, the voice free");
  EV let_go[] = {{0, 60, 1.0f, 0}, {500, 60, 0.0f, 0}};

  voices_after(keymap, let_go, 2, 2000);
  DAW_TEST_ASSERT(fabsf(level(400) - 0.5f) < 1e-4f && level(1600) < 0.05f &&
                      level(3500) < 1e-3f,
                  "no loop: a note off releases (60 ms)");
  region->loop_mode = DAW_LOOP_ONE_SHOT;
  voices_after(keymap, let_go, 2, 2000);
  DAW_TEST_ASSERT(fabsf(level(1600) - 0.5f) < 1e-4f,
                  "a one-shot: on to its end whatever the note off");

  /* a 480 Hz sine (100 frames a period) looped over 30 periods inside
   * 0.1 s of sample */
  DAW_KEYMAP *kl = daw_keymap_add(P, "loop");
  DAW_SAMPLE *the_sample = sample(RATE / 10, RATE, 480.0, 0.5f);

  region = daw_keymap_region(kl, the_sample);
  region->root = 69;
  region->loop_mode = DAW_LOOP_CONTINUOUS;
  region->loop_start = 1000;
  region->loop_end = 1000 + 30 * 100;
  EV a4[] = {{0, 69, 1.0f, 0}};
  DAW_TEST_ASSERT(voices_after(kl, a4, 1, LEN) == 1,
                  "a continuous loop: still sounding after 2 s");
  float step = 0.0f;

  for (uint32_t i = 2000; i < LEN; i++) {
    float diff = fabsf(g_sound[2 * i] - g_sound[2 * (i - 1)]);
    step = diff > step ? diff : step;
  }

  DAW_TEST_ASSERT(near(freq(g_sound, LEN - 20000, LEN), 480.0, 0.5) &&
                      step < 0.5f * 2.0f * (float)M_PI * 480.0f / RATE * 1.01f,
                  "... at its pitch, round and round without a click (the "
                  "largest step %.4f, a sine's)",
                  step);
  region->loop_mode = DAW_LOOP_SUSTAIN;
  EV sus[] = {{0, 60 + 9, 1.0f, 0}, {RATE, 69, 0.0f, 0}};
  const float slow[] = {SMP_VELOCITY, 0, SMP_RELEASE, 10000, -1};
  void *state = sampler(kl, slow);
  play(state, g_sound, LEN, sus, 2, 256);
  uint32_t value = daw_sampler_voices(state, NULL);
  free(state);
  float peak = 0.0f;

  for (uint32_t i = RATE - 500; i < RATE - 100; i++) {
    peak = fabsf(g_sound[2 * i]) > peak ? fabsf(g_sound[2 * i]) : peak;
  }

  DAW_TEST_ASSERT(value == 0 && peak > 0.45f,
                  "a sustain loop: round while held, then on to the end "
                  "(even with a 10 s release)");
}

static void test_choke_release(void) {
  DAW_KEYMAP *keymap = daw_keymap_add(P, "hats");
  DAW_REGION *region = daw_keymap_region(keymap, sample(RATE, RATE, 0.0, 0.1f));

  region->lokey = region->hikey = 42; /* closed */
  region->group = 1;
  region = daw_keymap_region(keymap, sample(RATE, RATE, 0.0, 0.2f));
  region->lokey = region->hikey = 46; /* open */
  region->off_by = 1;
  region->loop_mode = DAW_LOOP_ONE_SHOT;
  EV events[] = {{0, 46, 1.0f, 0}, {100, 46, 0.0f, 0}, {4000, 42, 1.0f, 0}};

  voices_after(keymap, events, 3, 8000);
  DAW_TEST_ASSERT(fabsf(level(3900) - 0.2f) < 1e-4f,
                  "the open hat rings (a one-shot)");
  DAW_TEST_ASSERT(fabsf(level(4000 + 5 * 48 + 100) - 0.1f) < 2e-3f,
                  "the closed one cuts it within ~5 ms: its level alone");

  DAW_KEYMAP *kr = daw_keymap_add(P, "release");
  daw_keymap_region(kr, sample(RATE, RATE, 0.0, 0.1f))->hikey = 127;
  region = daw_keymap_region(kr, sample(RATE, RATE, 0.0, 0.3f));
  region->trigger = DAW_TRIGGER_RELEASE;
  region->loop_mode = DAW_LOOP_ONE_SHOT;
  EV rel[] = {{0, 60, 1.0f, 0}, {2000, 60, 0.0f, 0}};

  voices_after(kr, rel, 2, 12000);
  DAW_TEST_ASSERT(fabsf(level(1900) - 0.1f) < 1e-4f &&
                      fabsf(level(11000) - 0.3f) < 1e-3f,
                  "a release trigger: silent while held, plays at the note "
                  "off");
}

static void test_voices_knob(void) {
  DAW_KEYMAP *keymap = daw_keymap_add(P, "poly");
  daw_keymap_region(keymap, sample(RATE, RATE, 0.0, 0.1f));
  const float four[] = {SMP_VELOCITY, 0, SMP_VOICES, 4, -1};
  void *state = sampler(keymap, four);
  EV events[6];

  for (int i = 0; i < 6; i++) {
    events[i] = (EV){(uint32_t)i * 100, 60 + i, 1.0f, 0};
  }

  play(state, g_sound, 2000, events, 6, 64);
  int notes[SAMPLER_VOICES];
  uint32_t count = daw_sampler_voices(state, notes);
  free(state);
  int lowest = 127;

  for (uint32_t i = 0; i < count; i++) {
    lowest = notes[i] < lowest ? notes[i] : lowest;
  }

  DAW_TEST_ASSERT(count == 4 && lowest == 62,
                  "4 voices: the two oldest notes stolen (%u, from %d)", count,
                  lowest);
  DAW_KEYMAP *none = NULL;

  state = sampler(none, FLAT);
  play(state, g_sound, 1000, events, 2, 64);
  DAW_TEST_ASSERT(daw_sampler_voices(state, NULL) == 0 &&
                      g_sound[2 * 500] == 0.0f,
                  "no keymap: silence");
  free(state);
}

static void test_block_sizes(void) {
  DAW_KEYMAP *keymap = daw_keymap_add(P, "mix");
  DAW_REGION *region =
      daw_keymap_region(keymap, sample(RATE / 2, 44100, 330.0, 0.4f));

  region->root = 64;
  region->loop_mode = DAW_LOOP_SUSTAIN;
  region->loop_start = 400;
  region->loop_end = 400 + 44100 / 10;
  region->pan = -0.3f;
  region = daw_keymap_region(keymap, sample(RATE, RATE, 220.0, 0.3f));
  region->root = 57;
  region->lovel = 80;
  const float set[] = {SMP_FILTER_MODE,
                       SMP_FILTER_LOW,
                       SMP_CUTOFF,
                       3000,
                       SMP_RES,
                       0.4f,
                       SMP_RELEASE,
                       40,
                       -1};
  EV events[] = {{0, 60, 0.9f, 0},
                 {333, 64, 0.5f, 0},
                 {1001, -1, 800.0f, SMP_CUTOFF},
                 {2500, 67, 0.7f, 0},
                 {4100, 60, 0.0f, 0},
                 {5000, -1, 0.5f, SMP_BEND},
                 {7777, -1, 30.0f, SMP_FINE},
                 {9000, 64, 0.0f, 0},
                 {9001, 67, 0.0f, 0},
                 {12345, 48, 1.0f, 0}};
  static const uint32_t BLOCKS[] = {1024, 256, 37, 1};
  static float ref[2 * 16384];
  int same = 1;

  for (size_t b = 0; b < 4; b++) {
    void *state = sampler(keymap, set);
    play(state, b ? g_sound : ref, 16384, events, 10, BLOCKS[b]);

    if (b) {
      same &= memcmp(g_sound, ref, sizeof ref) == 0;
    }

    free(state);
  }

  double s = 0;
  for (int i = 0; i < 16384; i++) {
    s += (double)ref[2 * i] * ref[2 * i];
  }

  DAW_TEST_ASSERT(same && s > 10.0,
                  "1024, 256, 37 and 1-frame blocks: the same bits");
  const uint64_t hash = daw_fnv(DAW_FNV_BASIS, ref, sizeof ref);

  DAW_TEST_ASSERT(hash == SAMPLER_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)hash);
}

/* --- the sample's own effects ---------------------------------------- */

/* a one-file map on C4, a one shot */
static DAW_KEYMAP *one_shot(DAW_SAMPLE *sample) {
  DAW_KEYMAP *keymap = daw_keymap_add(P, "fx");
  DAW_REGION *region = daw_keymap_region(keymap, sample);

  region->root = 60;
  region->loop_mode = DAW_LOOP_ONE_SHOT;
  return keymap;
}

/* a held C4 at full velocity under the given settings, into g_x */
static void fx_hit(const DAW_KEYMAP *keymap, const float *set) {
  hit(keymap, set, 60, 1.0f, 0, 2048);
}

static void test_reverse_invert(void) {
  /* a rising ramp of 1000 frames */
  float *frame = malloc(1000 * sizeof(float));
  for (int i = 0; i < 1000; i++) {
    frame[i] = (float)i / 1000.0f;
  }

  DAW_KEYMAP *keymap =
      one_shot(daw_sample_add(P, "ramp", frame, 1000, RATE, 1));
  const float rev[] = {SMP_REVERSE, 1, -1};
  const float inv[] = {SMP_INVERT, 1, -1};
  fx_hit(keymap, NULL);
  const float a = g_sound[2 * 500];

  DAW_TEST_ASSERT(a > 0.4f, "the ramp forwards, rising");
  DAW_TEST_ASSERT(g_sound[2 * 600] > a, "rising");
  fx_hit(keymap, rev);
  DAW_TEST_ASSERT(g_sound[2 * 500] < g_sound[2 * 400], "reversed, falling");
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 900] - 0.1f) < 0.02f,
                  "its first frame comes last");
  DAW_TEST_ASSERT(g_sound[2 * 1100] == 0.0f, "and it stops there");
  fx_hit(keymap, inv);
  DAW_TEST_ASSERT(g_sound[2 * 500] == -a, "inverted: the same, negated");
}

static void test_reversed_loop_and_offset(void) {
  float *frame = malloc(1000 * sizeof(float));
  for (int i = 0; i < 1000; i++) {
    frame[i] = (float)i / 1000.0f;
  }

  DAW_KEYMAP *keymap =
      one_shot(daw_sample_add(P, "ramp", frame, 1000, RATE, 1));
  keymap->regions[0].offset = 800;
  const float rev[] = {SMP_REVERSE, 1, -1};

  fx_hit(keymap, rev);
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 150] - 0.85f) < 0.02f, "from the end down");
  DAW_TEST_ASSERT(g_sound[2 * 250] == 0.0f, "stopping at the offset");
  keymap->regions[0].offset = 0;
  keymap->regions[0].loop_mode = DAW_LOOP_CONTINUOUS;
  keymap->regions[0].loop_start = 200;
  keymap->regions[0].loop_end = 400;
  /* mirrored: frames 400 down to 200 go round, 600 .. 800 of what's played */
  fx_hit(keymap, rev);
  float lo = 1.0f;
  float hi = 0.0f;

  for (int i = 1000; i < 2000; i++) {
    lo = g_sound[2 * i] < lo ? g_sound[2 * i] : lo;
    hi = g_sound[2 * i] > hi ? g_sound[2 * i] : hi;
  }

  DAW_TEST_ASSERT(lo > 0.19f && hi < 0.41f, "round inside the loop");
}

static void test_sides_normalize_fades(void) {
  float *frame = malloc(2 * 2000 * sizeof(float));
  for (int i = 0; i < 2000; i++) {
    frame[2 * i] = 0.5f;
    frame[2 * i + 1] = 0.1f;
  }

  DAW_SAMPLE *sample = daw_sample_add(P, "st", frame, 2000, RATE, 2);
  DAW_TEST_ASSERT(sample->peak == 0.5f, "the sample's peak");
  DAW_KEYMAP *keymap = one_shot(sample);
  const float swap[] = {SMP_SWAP, 1, -1};
  const float mono[] = {SMP_MONO, 1, -1};
  const float norm[] = {SMP_NORMALIZE, 1, -1};
  const float fades[] = {SMP_FADE_IN, 10, SMP_FADE_OUT, 10, -1};
  fx_hit(keymap, NULL);
  const float l = g_sound[2 * 1000];
  const float r = g_sound[2 * 1000 + 1];

  DAW_TEST_ASSERT(fabsf(l - 0.5f) < 0.001f, "as it is");
  fx_hit(keymap, swap);
  DAW_TEST_ASSERT(g_sound[2 * 1000] == r && g_sound[2 * 1000 + 1] == l,
                  "swapped");
  fx_hit(keymap, mono);
  DAW_TEST_ASSERT(g_sound[2 * 1000] == g_sound[2 * 1000 + 1],
                  "both sides alike");
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 1000] - 0.3f) < 0.001f, "their mean");
  fx_hit(keymap, norm);
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 1000] - 1.0f) < 0.002f, "to full scale");
  fx_hit(keymap, fades);
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 240] - 0.25f) < 0.01f,
                  "half way up the fade in");
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 1000] - 0.5f) < 0.001f,
                  "untouched between");
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 1760] - 0.25f) < 0.01f,
                  "half way down the fade out");
  DAW_TEST_ASSERT(fabsf(g_sound[2 * 1999]) < 0.01f, "closed at the end");
}

int main(void) {
  T = daw_device_type("daw.sampler");
  P = daw_project_new(RATE);
  g_sound = calloc(2 * LEN, sizeof(float));
  DAW_TEST_ASSERT(T && T == &daw_sampler_type, "daw.sampler is a built-in");
  test_pitch();
  test_zones();
  test_round_robin_random();
  test_ends_and_loops();
  test_choke_release();
  test_voices_knob();
  test_block_sizes();
  test_reverse_invert();
  test_reversed_loop_and_offset();
  test_sides_normalize_fades();
  DAW_TEST_ASSERT(daw_rt_violations == 0,
                  "the realtime side allocated and locked nothing (%d)",
                  (int)daw_rt_violations);
  free(g_sound);
  daw_project_free(P);

  return daw_test_summary();
}
