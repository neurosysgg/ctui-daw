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
static float *g_x;

/* a mono sample of n frames at rate: a sine at hz, or a constant level
 * (hz 0) -- a region told apart by its level */
static DAW_SAMPLE *sample(uint32_t n, uint32_t rate, double hz, float level) {
  float *f = malloc(n * sizeof(float));
  for (uint32_t i = 0; i < n; i++) {
    f[i] = hz > 0.0 ? level * (float)sin(2.0 * M_PI * hz * i / rate) : level;
  }
  return daw_sample_add(P, "test", f, n, rate, 1);
}

static void *sampler(const DAW_KEYMAP *k, const float *set) {
  DAW_SETUP su = {RATE, DAW_MAX_BLOCK, NULL, NULL, NULL, NULL};
  void *st = calloc(1, T->size(&su));
  T->init(st, &su, k);
  for (uint32_t i = 0; i < T->n_params; i++) {
    T->set_param(st, i, T->params[i].def);
  }
  for (int i = 0; set && set[i] >= 0.0f; i += 2) {
    T->set_param(st, (uint32_t)set[i], set[i + 1]);
  }
  return st;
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

static void play(void *st, float *out, uint32_t frames, const EV *ev, int n,
                 uint32_t block) {
  DAW_NOTE_AT notes[64];
  DAW_PARAM_AT params[64];
  DAW_TRANSPORT tr = {RATE, 0, 0, 0.0, 120.0, 4, 0, 0,
                      0,    0, 4, 0.0, NULL,  0, 0};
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
    DAW_PROCESS p = {out + 2 * (size_t)at,
                     k,
                     notes,
                     nn,
                     params,
                     np,
                     &tr,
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

static int near(double a, double b, double cents) {
  return a > 0.0 && fabs(1200.0 * log2(a / b)) < cents;
}

/* one note at frame 0, held for frames (0: never let go), rendered */
static void hit(const DAW_KEYMAP *k, const float *set, int note, float vel,
                uint32_t held, uint32_t frames) {
  void *st = sampler(k, set);
  EV ev[] = {{0, note, vel, 0}, {held, note, 0.0f, 0}};
  play(st, g_x, frames, ev, held ? 2 : 1, 512);
  free(st);
}

static void test_pitch(void) {
  DAW_KEYMAP *k = daw_keymap_add(P, "sine");
  DAW_REGION *r = daw_keymap_region(k, sample(RATE, RATE, 440.0, 0.5f));
  r->root = 69;
  hit(k, FLAT, 69, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(near(freq(g_x, 1000, 8000), 440.0, 0.5),
                  "its root plays it as it is: 440 Hz");
  DAW_TEST_ASSERT(fabsf(g_x[2 * 3000]) <= 0.5f + 1e-3f &&
                      g_x[2 * 3001] == g_x[2 * 3001 + 1],
                  "at its level, centred: both sides alike");
  hit(k, FLAT, 81, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(near(freq(g_x, 1000, 8000), 880.0, 0.5),
                  "an octave up: 880 Hz");
  hit(k, FLAT, 62, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(
      near(freq(g_x, 1000, 8000), 440.0 * pow(2.0, -7.0 / 12.0), 0.5),
      "a fifth down");
  const float tr[] = {SMP_VELOCITY, 0, SMP_TRANSPOSE, -12, SMP_FINE, 50, -1};
  hit(k, tr, 69, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(
      near(freq(g_x, 2000, 8000), 220.0 * pow(2.0, 0.5 / 12.0), 0.5),
      "transpose -12, fine +50 ct: a quarter tone over 220");
  r->tune = -100.0f;
  r->transpose = 2;
  hit(k, FLAT, 69, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(
      near(freq(g_x, 1000, 8000), 440.0 * pow(2.0, 1.0 / 12.0), 0.5),
      "the region's transpose +2 and tune -100: a semitone up");
  r->tune = 0.0f;
  r->transpose = 0;
  r->keytrack = 0.0f;
  hit(k, FLAT, 40, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(near(freq(g_x, 1000, 8000), 440.0, 0.5),
                  "no key tracking: every key at the root's pitch");

  /* a sample at 44.1 kHz: played at its own pitch at 48 */
  DAW_KEYMAP *k2 = daw_keymap_add(P, "44k");
  daw_keymap_region(k2, sample(44100, 44100, 441.0, 0.5f))->root = 60;
  hit(k2, FLAT, 60, 1.0f, 0, 8192);
  DAW_TEST_ASSERT(near(freq(g_x, 1000, 8000), 441.0, 0.5),
                  "44.1 kHz at 48: still 441 Hz");

  /* the bend: two semitones up at full, gliding there */
  void *st = sampler(k2, FLAT);
  EV ev[] = {{0, 60, 1.0f, 0}, {4000, -1, 1.0f, SMP_BEND}};
  play(st, g_x, 16384, ev, 2, 256);
  free(st);
  DAW_TEST_ASSERT(
      near(freq(g_x, 1000, 3900), 441.0, 0.5) &&
          near(freq(g_x, 6000, 16000), 441.0 * pow(2.0, 2.0 / 12.0), 0.5),
      "the bend at full: +2 semitones (bend range 2)");
}

/* the level each side sounds at, settled */
static float level(uint32_t at) { return g_x[2 * at]; }

static void test_zones(void) {
  DAW_KEYMAP *k = daw_keymap_add(P, "zones");
  DAW_SAMPLE *a = sample(RATE, RATE, 0.0, 0.1f);
  DAW_SAMPLE *b = sample(RATE, RATE, 0.0, 0.2f);
  DAW_SAMPLE *c = sample(RATE, RATE, 0.0, 0.3f);
  DAW_REGION *r = daw_keymap_region(k, a);
  r->hikey = 59;
  r = daw_keymap_region(k, b); /* from C3 up, soft */
  r->lokey = 60;
  r->hivel = 63;
  r = daw_keymap_region(k, c); /* from C3 up, loud */
  r->lokey = 60;
  r->lovel = 64;
  hit(k, FLAT, 50, 0.9f, 0, 2048);
  DAW_TEST_ASSERT(fabsf(level(1500) - 0.1f) < 1e-4f, "below C3: the first");
  hit(k, FLAT, 72, 0.3f, 0, 2048);
  DAW_TEST_ASSERT(fabsf(level(1500) - 0.2f) < 1e-4f,
                  "C4 softly (38): the soft layer");
  hit(k, FLAT, 72, 0.9f, 0, 2048);
  DAW_TEST_ASSERT(fabsf(level(1500) - 0.3f) < 1e-4f,
                  "C4 hard (114): the loud layer, not both");

  /* velocity scales the level (its square) unless the knob says not */
  hit(k, NULL, 50, 0.5f, 0, 2048);
  float half = 0.5f * 127.0f;
  float want =
      0.1f * ((int)(half + 0.5f) / 127.0f) * ((int)(half + 0.5f) / 127.0f);
  DAW_TEST_ASSERT(fabsf(level(1500) - want) < 1e-4f,
                  "velocity 64: its square of the level (%.4f)", level(1500));
  DAW_KEYMAP *kp = daw_keymap_add(P, "pan");
  daw_keymap_region(kp, a)->pan = 1.0f;
  hit(kp, FLAT, 60, 1.0f, 0, 2048);
  DAW_TEST_ASSERT(fabsf(g_x[2 * 1500]) < 1e-6f &&
                      fabsf(g_x[2 * 1500 + 1] - 0.1f) < 1e-4f,
                  "panned right: the right side only, at its level");
  DAW_KEYMAP *kv = daw_keymap_add(P, "volume");
  daw_keymap_region(kv, a)->volume = -6.0206f;
  hit(kv, FLAT, 60, 1.0f, 0, 2048);
  DAW_TEST_ASSERT(fabsf(level(1500) - 0.05f) < 1e-4f, "-6 dB: half");
}

/* successive notes: which region each one played, by its level */
static void notes_levels(const DAW_KEYMAP *k, int n, float *out) {
  void *st = sampler(k, SHORT);
  EV ev[64];
  for (int i = 0; i < n; i++) {
    ev[2 * i] = (EV){(uint32_t)i * 1000, 60, 1.0f, 0};
    ev[2 * i + 1] = (EV){(uint32_t)i * 1000 + 500, 60, 0.0f, 0};
  }
  play(st, g_x, (uint32_t)n * 1000, ev, 2 * n, 128);
  free(st);
  for (int i = 0; i < n; i++) {
    out[i] = g_x[2 * (i * 1000 + 400)];
  }
}

static void test_round_robin_random(void) {
  DAW_KEYMAP *k = daw_keymap_add(P, "rr");
  for (int i = 0; i < 3; i++) {
    DAW_REGION *r =
        daw_keymap_region(k, sample(RATE, RATE, 0.0, 0.1f * (i + 1)));
    r->seq_length = 3;
    r->seq_position = (uint32_t)i + 1;
  }
  float lv[7];
  notes_levels(k, 7, lv);
  int ok = 1;
  for (int i = 0; i < 7; i++) {
    ok &= fabsf(lv[i] - 0.1f * (float)(i % 3 + 1)) < 1e-4f;
  }
  DAW_TEST_ASSERT(ok, "round robin of 3: 1 2 3 1 2 3 1");

  DAW_KEYMAP *kr = daw_keymap_add(P, "random");
  DAW_REGION *r = daw_keymap_region(kr, sample(RATE, RATE, 0.0, 0.1f));
  r->hirand = 0.5f;
  r = daw_keymap_region(kr, sample(RATE, RATE, 0.0, 0.2f));
  r->lorand = 0.5f;
  float a[30], b[30];
  notes_levels(kr, 30, a);
  notes_levels(kr, 30, b);
  int lo = 0, hi = 0, one = 1;
  for (int i = 0; i < 30; i++) {
    lo += fabsf(a[i] - 0.1f) < 1e-4f;
    hi += fabsf(a[i] - 0.2f) < 1e-4f;
    one &= a[i] == b[i];
  }
  DAW_TEST_ASSERT(lo + hi == 30 && lo > 5 && hi > 5,
                  "random halves: one of the two each note (%d / %d)", lo, hi);
  DAW_TEST_ASSERT(one, "... and the same draws in every instance");
}

static uint32_t voices_after(const DAW_KEYMAP *k, const EV *ev, int n,
                             uint32_t frames) {
  void *st = sampler(k, FLAT);
  play(st, g_x, frames, ev, n, 256);
  uint32_t v = daw_sampler_voices(st, NULL);
  free(st);
  return v;
}

static void test_ends_and_loops(void) {
  DAW_KEYMAP *k = daw_keymap_add(P, "short");
  DAW_REGION *r = daw_keymap_region(k, sample(2000, RATE, 0.0, 0.5f));
  EV held[] = {{0, 60, 1.0f, 0}};
  DAW_TEST_ASSERT(voices_after(k, held, 1, 4000) == 0 &&
                      fabsf(level(1500) - 0.5f) < 1e-4f && level(2500) == 0.0f,
                  "held past its end: it ends there, the voice free");
  EV let_go[] = {{0, 60, 1.0f, 0}, {500, 60, 0.0f, 0}};
  voices_after(k, let_go, 2, 2000);
  DAW_TEST_ASSERT(fabsf(level(400) - 0.5f) < 1e-4f && level(1600) < 0.05f &&
                      level(3500) < 1e-3f,
                  "no loop: a note off releases (60 ms)");
  r->loop_mode = DAW_LOOP_ONE_SHOT;
  voices_after(k, let_go, 2, 2000);
  DAW_TEST_ASSERT(fabsf(level(1600) - 0.5f) < 1e-4f,
                  "a one-shot: on to its end whatever the note off");

  /* a 480 Hz sine (100 frames a period) looped over 30 periods inside
   * 0.1 s of sample */
  DAW_KEYMAP *kl = daw_keymap_add(P, "loop");
  DAW_SAMPLE *s = sample(RATE / 10, RATE, 480.0, 0.5f);
  r = daw_keymap_region(kl, s);
  r->root = 69;
  r->loop_mode = DAW_LOOP_CONTINUOUS;
  r->loop_start = 1000;
  r->loop_end = 1000 + 30 * 100;
  EV a4[] = {{0, 69, 1.0f, 0}};
  DAW_TEST_ASSERT(voices_after(kl, a4, 1, LEN) == 1,
                  "a continuous loop: still sounding after 2 s");
  float step = 0.0f;
  for (uint32_t i = 2000; i < LEN; i++) {
    float d = fabsf(g_x[2 * i] - g_x[2 * (i - 1)]);
    step = d > step ? d : step;
  }
  DAW_TEST_ASSERT(near(freq(g_x, LEN - 20000, LEN), 480.0, 0.5) &&
                      step < 0.5f * 2.0f * (float)M_PI * 480.0f / RATE * 1.01f,
                  "... at its pitch, round and round without a click (the "
                  "largest step %.4f, a sine's)",
                  step);
  r->loop_mode = DAW_LOOP_SUSTAIN;
  EV sus[] = {{0, 60 + 9, 1.0f, 0}, {RATE, 69, 0.0f, 0}};
  const float slow[] = {SMP_VELOCITY, 0, SMP_RELEASE, 10000, -1};
  void *st = sampler(kl, slow);
  play(st, g_x, LEN, sus, 2, 256);
  uint32_t v = daw_sampler_voices(st, NULL);
  free(st);
  float pk = 0.0f;
  for (uint32_t i = RATE - 500; i < RATE - 100; i++) {
    pk = fabsf(g_x[2 * i]) > pk ? fabsf(g_x[2 * i]) : pk;
  }
  DAW_TEST_ASSERT(v == 0 && pk > 0.45f,
                  "a sustain loop: round while held, then on to the end "
                  "(even with a 10 s release)");
}

static void test_choke_release(void) {
  DAW_KEYMAP *k = daw_keymap_add(P, "hats");
  DAW_REGION *r = daw_keymap_region(k, sample(RATE, RATE, 0.0, 0.1f));
  r->lokey = r->hikey = 42; /* closed */
  r->group = 1;
  r = daw_keymap_region(k, sample(RATE, RATE, 0.0, 0.2f));
  r->lokey = r->hikey = 46; /* open */
  r->off_by = 1;
  r->loop_mode = DAW_LOOP_ONE_SHOT;
  EV ev[] = {{0, 46, 1.0f, 0}, {100, 46, 0.0f, 0}, {4000, 42, 1.0f, 0}};
  voices_after(k, ev, 3, 8000);
  DAW_TEST_ASSERT(fabsf(level(3900) - 0.2f) < 1e-4f,
                  "the open hat rings (a one-shot)");
  DAW_TEST_ASSERT(fabsf(level(4000 + 5 * 48 + 100) - 0.1f) < 2e-3f,
                  "the closed one cuts it within ~5 ms: its level alone");

  DAW_KEYMAP *kr = daw_keymap_add(P, "release");
  daw_keymap_region(kr, sample(RATE, RATE, 0.0, 0.1f))->hikey = 127;
  r = daw_keymap_region(kr, sample(RATE, RATE, 0.0, 0.3f));
  r->trigger = DAW_TRIGGER_RELEASE;
  r->loop_mode = DAW_LOOP_ONE_SHOT;
  EV rel[] = {{0, 60, 1.0f, 0}, {2000, 60, 0.0f, 0}};
  voices_after(kr, rel, 2, 12000);
  DAW_TEST_ASSERT(fabsf(level(1900) - 0.1f) < 1e-4f &&
                      fabsf(level(11000) - 0.3f) < 1e-3f,
                  "a release trigger: silent while held, plays at the note "
                  "off");
}

static void test_voices_knob(void) {
  DAW_KEYMAP *k = daw_keymap_add(P, "poly");
  daw_keymap_region(k, sample(RATE, RATE, 0.0, 0.1f));
  const float four[] = {SMP_VELOCITY, 0, SMP_VOICES, 4, -1};
  void *st = sampler(k, four);
  EV ev[6];
  for (int i = 0; i < 6; i++) {
    ev[i] = (EV){(uint32_t)i * 100, 60 + i, 1.0f, 0};
  }
  play(st, g_x, 2000, ev, 6, 64);
  int notes[SAMPLER_VOICES];
  uint32_t n = daw_sampler_voices(st, notes);
  free(st);
  int lowest = 127;
  for (uint32_t i = 0; i < n; i++) {
    lowest = notes[i] < lowest ? notes[i] : lowest;
  }
  DAW_TEST_ASSERT(n == 4 && lowest == 62,
                  "4 voices: the two oldest notes stolen (%u, from %d)", n,
                  lowest);
  DAW_KEYMAP *none = NULL;
  st = sampler(none, FLAT);
  play(st, g_x, 1000, ev, 2, 64);
  DAW_TEST_ASSERT(daw_sampler_voices(st, NULL) == 0 && g_x[2 * 500] == 0.0f,
                  "no keymap: silence");
  free(st);
}

static void test_block_sizes(void) {
  DAW_KEYMAP *k = daw_keymap_add(P, "mix");
  DAW_REGION *r = daw_keymap_region(k, sample(RATE / 2, 44100, 330.0, 0.4f));
  r->root = 64;
  r->loop_mode = DAW_LOOP_SUSTAIN;
  r->loop_start = 400;
  r->loop_end = 400 + 44100 / 10;
  r->pan = -0.3f;
  r = daw_keymap_region(k, sample(RATE, RATE, 220.0, 0.3f));
  r->root = 57;
  r->lovel = 80;
  const float set[] = {SMP_FILTER_MODE,
                       SMP_FILTER_LOW,
                       SMP_CUTOFF,
                       3000,
                       SMP_RES,
                       0.4f,
                       SMP_RELEASE,
                       40,
                       -1};
  EV ev[] = {{0, 60, 0.9f, 0},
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
    void *st = sampler(k, set);
    play(st, b ? g_x : ref, 16384, ev, 10, BLOCKS[b]);
    if (b) {
      same &= memcmp(g_x, ref, sizeof ref) == 0;
    }
    free(st);
  }
  double s = 0;
  for (int i = 0; i < 16384; i++) {
    s += (double)ref[2 * i] * ref[2 * i];
  }
  DAW_TEST_ASSERT(same && s > 10.0,
                  "1024, 256, 37 and 1-frame blocks: the same bits");
  uint64_t h = 0xcbf29ce484222325ull;
  const unsigned char *bytes = (const unsigned char *)ref;
  for (size_t i = 0; i < sizeof ref; i++) {
    h = (h ^ bytes[i]) * 0x100000001b3ull;
  }
  DAW_TEST_ASSERT(h == SAMPLER_RENDER_HASH, "the render's hash: %016llx",
                  (unsigned long long)h);
}

/* --- the sample's own effects ---------------------------------------- */

/* a one-file map on C4, a one shot */
static DAW_KEYMAP *one_shot(DAW_SAMPLE *smp) {
  DAW_KEYMAP *k = daw_keymap_add(P, "fx");
  DAW_REGION *r = daw_keymap_region(k, smp);
  r->root = 60;
  r->loop_mode = DAW_LOOP_ONE_SHOT;
  return k;
}

/* a held C4 at full velocity under the given settings, into g_x */
static void fx_hit(const DAW_KEYMAP *k, const float *set) {
  hit(k, set, 60, 1.0f, 0, 2048);
}

static void test_reverse_invert(void) {
  /* a rising ramp of 1000 frames */
  float *f = malloc(1000 * sizeof(float));
  for (int i = 0; i < 1000; i++) {
    f[i] = (float)i / 1000.0f;
  }
  DAW_KEYMAP *k = one_shot(daw_sample_add(P, "ramp", f, 1000, RATE, 1));
  const float rev[] = {SMP_REVERSE, 1, -1};
  const float inv[] = {SMP_INVERT, 1, -1};
  fx_hit(k, NULL);
  const float a = g_x[2 * 500];
  DAW_TEST_ASSERT(a > 0.4f, "the ramp forwards, rising");
  DAW_TEST_ASSERT(g_x[2 * 600] > a, "rising");
  fx_hit(k, rev);
  DAW_TEST_ASSERT(g_x[2 * 500] < g_x[2 * 400], "reversed, falling");
  DAW_TEST_ASSERT(fabsf(g_x[2 * 900] - 0.1f) < 0.02f,
                  "its first frame comes last");
  DAW_TEST_ASSERT(g_x[2 * 1100] == 0.0f, "and it stops there");
  fx_hit(k, inv);
  DAW_TEST_ASSERT(g_x[2 * 500] == -a, "inverted: the same, negated");
}

static void test_reversed_loop_and_offset(void) {
  float *f = malloc(1000 * sizeof(float));
  for (int i = 0; i < 1000; i++) {
    f[i] = (float)i / 1000.0f;
  }
  DAW_KEYMAP *k = one_shot(daw_sample_add(P, "ramp", f, 1000, RATE, 1));
  k->regions[0].offset = 800;
  const float rev[] = {SMP_REVERSE, 1, -1};
  fx_hit(k, rev);
  DAW_TEST_ASSERT(fabsf(g_x[2 * 150] - 0.85f) < 0.02f, "from the end down");
  DAW_TEST_ASSERT(g_x[2 * 250] == 0.0f, "stopping at the offset");
  k->regions[0].offset = 0;
  k->regions[0].loop_mode = DAW_LOOP_CONTINUOUS;
  k->regions[0].loop_start = 200;
  k->regions[0].loop_end = 400;
  /* mirrored: frames 400 down to 200 go round, 600 .. 800 of what's played */
  fx_hit(k, rev);
  float lo = 1.0f, hi = 0.0f;
  for (int i = 1000; i < 2000; i++) {
    lo = g_x[2 * i] < lo ? g_x[2 * i] : lo;
    hi = g_x[2 * i] > hi ? g_x[2 * i] : hi;
  }
  DAW_TEST_ASSERT(lo > 0.19f && hi < 0.41f, "round inside the loop");
}

static void test_sides_normalize_fades(void) {
  float *f = malloc(2 * 2000 * sizeof(float));
  for (int i = 0; i < 2000; i++) {
    f[2 * i] = 0.5f;
    f[2 * i + 1] = 0.1f;
  }
  DAW_SAMPLE *smp = daw_sample_add(P, "st", f, 2000, RATE, 2);
  DAW_TEST_ASSERT(smp->peak == 0.5f, "the sample's peak");
  DAW_KEYMAP *k = one_shot(smp);
  const float swap[] = {SMP_SWAP, 1, -1};
  const float mono[] = {SMP_MONO, 1, -1};
  const float norm[] = {SMP_NORMALIZE, 1, -1};
  const float fades[] = {SMP_FADE_IN, 10, SMP_FADE_OUT, 10, -1};
  fx_hit(k, NULL);
  const float l = g_x[2 * 1000], r = g_x[2 * 1000 + 1];
  DAW_TEST_ASSERT(fabsf(l - 0.5f) < 0.001f, "as it is");
  fx_hit(k, swap);
  DAW_TEST_ASSERT(g_x[2 * 1000] == r && g_x[2 * 1000 + 1] == l, "swapped");
  fx_hit(k, mono);
  DAW_TEST_ASSERT(g_x[2 * 1000] == g_x[2 * 1000 + 1], "both sides alike");
  DAW_TEST_ASSERT(fabsf(g_x[2 * 1000] - 0.3f) < 0.001f, "their mean");
  fx_hit(k, norm);
  DAW_TEST_ASSERT(fabsf(g_x[2 * 1000] - 1.0f) < 0.002f, "to full scale");
  fx_hit(k, fades);
  DAW_TEST_ASSERT(fabsf(g_x[2 * 240] - 0.25f) < 0.01f,
                  "half way up the fade in");
  DAW_TEST_ASSERT(fabsf(g_x[2 * 1000] - 0.5f) < 0.001f, "untouched between");
  DAW_TEST_ASSERT(fabsf(g_x[2 * 1760] - 0.25f) < 0.01f,
                  "half way down the fade out");
  DAW_TEST_ASSERT(fabsf(g_x[2 * 1999]) < 0.01f, "closed at the end");
}

int main(void) {
  T = daw_device_type("daw.sampler");
  P = daw_project_new(RATE);
  g_x = calloc(2 * LEN, sizeof(float));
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
  free(g_x);
  daw_project_free(P);
  return daw_test_summary();
}
