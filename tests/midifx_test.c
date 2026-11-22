#include "daw_test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "engine/engine.h"
#include "engine/midifx/midifx.h"
#include "engine/plan/plan.h"
#include "engine/render.h"
#include "engine/scale.h"
#include "import/project.h"
#include "rt_guard.h"

/* The MIDI effects (d11): each device driven alone over blocks, its notes
 * out read back at their frames -- the Arpeggiator's steps on the tempo
 * map whatever the blocks, its styles, transposed steps, the free clock,
 * hold, repeats, retrigger; Chord's shifts and strum, Note Length,
 * Pitch, Random, Scale, Velocity, an off following its on. Then in the
 * plan: a MIDI track's Arpeggiator into an instrument that logs what it
 * gets, the render the same events at any block size and the engine the
 * render's (its realtime side guarded); a rack chain's zones before its
 * MIDI effects; an effect gone with notes held, its instrument stopped;
 * saved and read back. */

#define RATE 48000
#define STEP16 6000 /* a 16th at 120 BPM */

typedef struct {
  int64_t frame;
  DAW_NOTE_EVENT ev;
} EV;

#define ON(f, p, v)                                                            \
  {                                                                            \
    (f), { 1, (p), (v) }                                                       \
  }
#define OFF(f, p) {(f), {0, (p), 0.0f}}

static void *make(const DAW_DEVICE_TYPE *t) {
  const DAW_SETUP s = {RATE, DAW_MAX_BLOCK, NULL, t, NULL, NULL};
  void *st = calloc(1, t->size(&s));
  t->init(st, &s, NULL);
  for (uint32_t i = 0; i < t->n_params; i++) {
    t->set_param(st, i, t->params[i].def);
  }
  return st;
}

static void set(const DAW_DEVICE_TYPE *t, void *st, const char *name, float v) {
  const int i = daw_param_index(t, name);
  if (i < 0) {
    printf("  no parameter %s\n", name);
    return;
  }
  t->set_param(st, (uint32_t)i, v);
}

/* the song's key the transport carries in drive() */
static int key_root, key_scale;

/* t's instance driven for total frames in blocks of `block`, in's notes
 * (by frame) at their frames, at 120 BPM, playing or not; its notes out
 * at their frames into out (how many) */
static size_t drive(const DAW_DEVICE_TYPE *t, void *st, const EV *in,
                    size_t n_in, int64_t total, uint32_t block, int playing,
                    EV *out, size_t cap) {
  DAW_TEMPO_MAP m;
  daw_tempo_map_init(&m, daw_tempo_bpm(120000, RATE));
  size_t ni = 0, no = 0;
  for (int64_t f = 0; f < total;) {
    const uint32_t k =
        total - f < (int64_t)block ? (uint32_t)(total - f) : block;
    DAW_NOTE_AT notes[64];
    uint32_t nn = 0;
    while (ni < n_in && in[ni].frame < f + k && nn < 64) {
      notes[nn++] = (DAW_NOTE_AT){(uint32_t)(in[ni].frame - f), in[ni].ev};
      ni++;
    }
    DAW_TRANSPORT tr;
    daw_transport_at(&tr, &m, RATE, f, playing);
    tr.key_root = key_root;
    tr.key_scale = key_scale;
    DAW_NOTE_AT o[256];
    DAW_NOTES notes_out = {o, 0, 256};
    const DAW_PROCESS p = {.frames = k,
                           .notes = notes,
                           .n_notes = nn,
                           .transport = &tr,
                           .notes_out = &notes_out};
    t->process(st, &p);
    for (uint32_t j = 0; j < notes_out.n && no < cap; j++) {
      out[no++] = (EV){f + o[j].offset, o[j].ev};
    }
    f += k;
  }
  daw_tempo_map_fini(&m);
  return no;
}

static int same(const EV *a, size_t na, const EV *b, size_t nb) {
  if (na != nb) {
    return 0;
  }
  for (size_t i = 0; i < na; i++) {
    if (a[i].frame != b[i].frame || a[i].ev.on != b[i].ev.on ||
        a[i].ev.pitch != b[i].ev.pitch ||
        (a[i].ev.on && a[i].ev.velocity != b[i].ev.velocity)) {
      return 0;
    }
  }
  return 1;
}

static void show(const char *what, const EV *e, size_t n) {
  printf("  %s:", what);
  for (size_t i = 0; i < n && i < 24; i++) {
    printf(" %s%d@%lld",
           e[i].ev.on == 1 ? "+"
           : e[i].ev.on    ? "x"
                           : "-",
           e[i].ev.pitch, (long long)e[i].frame);
  }
  printf("\n");
}

/* the pitches of the ons, in order, into p (how many) */
static size_t ons(const EV *e, size_t n, int *p, size_t cap) {
  size_t k = 0;
  for (size_t i = 0; i < n && k < cap; i++) {
    if (e[i].ev.on == 1) {
      p[k++] = e[i].ev.pitch;
    }
  }
  return k;
}

static int pitches(const EV *e, size_t n, const int *want, size_t nw) {
  int got[64];
  const size_t k = ons(e, n, got, 64);
  if (k < nw) {
    return 0;
  }
  for (size_t i = 0; i < nw; i++) {
    if (got[i] != want[i]) {
      return 0;
    }
  }
  return 1;
}

/* --- the Arpeggiator ------------------------------------------------------ */

static void test_arp_up(void) {
  const DAW_DEVICE_TYPE *t = &daw_arp_type;
  const EV in[] = {ON(0, 60, 0.8f), ON(0, 64, 0.8f), ON(0, 67, 0.8f),
                   OFF(30000, 60),  OFF(30000, 64),  OFF(30000, 67)};
  void *st = make(t);
  EV out[256];
  size_t n = drive(t, st, in, 6, 48000, 1000, 1, out, 256);
  const EV want[] = {
      ON(0, 60, 0.8f),     OFF(3000, 60),  ON(6000, 64, 0.8f),  OFF(9000, 64),
      ON(12000, 67, 0.8f), OFF(15000, 67), ON(18000, 60, 0.8f), OFF(21000, 60),
      ON(24000, 64, 0.8f), OFF(27000, 64)};
  const int ok = same(out, n, want, sizeof want / sizeof *want);
  if (!ok) {
    show("got", out, n);
  }
  DAW_TEST_ASSERT(ok, "Up at 1/16, gate 50 %%: a step every 6000 frames from "
                      "the keys, each off half way, none after they're up");
  free(st);
  /* the same at other blocks, and the keys a little after a step */
  const EV late[] = {ON(1234, 60, 0.8f), ON(1234, 64, 0.8f), OFF(40000, 60),
                     OFF(40000, 64)};
  EV a[256], b[256];
  st = make(t);
  size_t na = drive(t, st, late, 4, 48000, 1024, 1, a, 256);
  free(st);
  st = make(t);
  size_t nb = drive(t, st, late, 4, 48000, 777, 1, b, 256);
  free(st);
  DAW_TEST_ASSERT(same(a, na, b, nb) && na > 4 && a[0].frame == 1234 &&
                      a[2].frame == 6000 && a[4].frame == 12000,
                  "the first step with the keys (1234), the rest on the "
                  "map's 16ths; blocks of 1024 and 777 the same frames");
}

static void styles(const char *style, const int *keys, size_t nk,
                   const int *want, size_t nw, const char *what) {
  const DAW_DEVICE_TYPE *t = &daw_arp_type;
  void *st = make(t);
  float v;
  daw_param_parse(&t->params[daw_param_index(t, "style")], style, &v);
  set(t, st, "style", v);
  EV in[8];
  for (size_t i = 0; i < nk; i++) {
    in[i] = (EV)ON(0, (uint8_t)keys[i], 0.5f);
  }
  EV out[256];
  size_t n = drive(t, st, in, nk, (int64_t)nw * STEP16, 1000, 1, out, 256);
  const int ok = pitches(out, n, want, nw);
  if (!ok) {
    show(style, out, n);
  }
  DAW_TEST_ASSERT(ok, "%s: %s", style, what);
  free(st);
}

static void test_arp_styles(void) {
  const int k4[] = {60, 62, 64, 65};
  styles("UpDown", k4, 4, (int[]){60, 62, 64, 65, 64, 62, 60, 62}, 8,
         "up, back down, the ends once");
  styles("Up & Down", k4, 4, (int[]){60, 62, 64, 65, 65, 64, 62, 60, 60}, 9,
         "the ends twice");
  styles("DownUp", k4, 4, (int[]){65, 64, 62, 60, 62, 64, 65}, 7,
         "down, back up");
  styles("Converge", k4, 4, (int[]){60, 65, 62, 64, 60}, 5, "the outside in");
  styles("Diverge", k4, 4, (int[]){64, 62, 65, 60, 64}, 5, "the inside out");
  styles("Con & Diverge", k4, 4, (int[]){60, 65, 62, 64, 62, 65, 60}, 7,
         "in, then out");
  styles("Pinky Up", k4, 4, (int[]){60, 65, 62, 65, 64, 65, 60}, 7,
         "the top between each");
  styles("Pinky UpDown", k4, 4, (int[]){60, 65, 62, 65, 64, 65, 62, 65, 60}, 9,
         "the top between each, up and down");
  styles("Thumb Up", k4, 4, (int[]){60, 62, 60, 64, 60, 65, 60}, 7,
         "the bottom between each");
  styles("Thumb UpDown", k4, 4, (int[]){60, 62, 60, 64, 60, 65, 60, 64, 60}, 9,
         "the bottom between each, up and down");
  styles("Play Order", (int[]){64, 60, 65, 62}, 4, (int[]){64, 60, 65, 62, 64},
         5, "as the keys went down");
  styles("Down", k4, 4, (int[]){65, 64, 62, 60, 65}, 5, "top first");
  /* Chord Trigger: every key on each step */
  const DAW_DEVICE_TYPE *t = &daw_arp_type;
  void *st = make(t);
  set(t, st, "style", 14);
  const EV in[] = {ON(0, 60, 0.5f), ON(0, 64, 0.5f)};
  EV out[64];
  size_t n = drive(t, st, in, 2, 2 * STEP16, 1000, 1, out, 64);
  DAW_TEST_ASSERT(pitches(out, n, (int[]){60, 64, 60, 64}, 4) &&
                      out[0].frame == 0 && out[2].frame == 3000 &&
                      out[4].frame == 6000,
                  "Chord Trigger: both keys on each step");
  free(st);
  /* Random Other: each pass every key once */
  st = make(t);
  set(t, st, "style", 16);
  const EV in4[] = {ON(0, 60, 0.5f), ON(0, 62, 0.5f), ON(0, 64, 0.5f),
                    ON(0, 65, 0.5f)};
  n = drive(t, st, in4, 4, 12 * STEP16, 1000, 1, out, 64);
  int got[16], each = ons(out, n, got, 16) == 12;
  for (int pass = 0; pass < 3 && each; pass++) {
    int sum = 0;
    for (int i = 0; i < 4; i++) {
      sum += 1 << (got[pass * 4 + i] - 60);
    }
    each = sum == (1 | 4 | 16 | 32);
  }
  DAW_TEST_ASSERT(each, "Random Other: every key once a pass");
  free(st);
}

static void test_arp_transpose(void) {
  const DAW_DEVICE_TYPE *t = &daw_arp_type;
  void *st = make(t);
  set(t, st, "steps", 1);
  const EV in[] = {ON(0, 60, 0.5f), ON(0, 64, 0.5f)};
  EV out[64];
  size_t n = drive(t, st, in, 2, 6 * STEP16, 1000, 1, out, 64);
  DAW_TEST_ASSERT(pitches(out, n, (int[]){60, 64, 72, 76, 60, 64}, 6),
                  "a step of 12: the pattern, an octave up, again");
  free(st);
  st = make(t);
  set(t, st, "steps", 2);
  set(t, st, "distance", 2);
  set(t, st, "transpose mode", 1);
  key_root = 0;
  key_scale = daw_scale_find("Major");
  const EV one[] = {ON(0, 60, 0.5f)};
  n = drive(t, st, one, 1, 4 * STEP16, 1000, 1, out, 64);
  key_scale = 0;
  DAW_TEST_ASSERT(pitches(out, n, (int[]){60, 64, 67, 60}, 4),
                  "Scale, 2 degrees of C major a step: C, E, G");
  free(st);
}

static void test_arp_clock(void) {
  const DAW_DEVICE_TYPE *t = &daw_arp_type;
  void *st = make(t);
  const EV in[] = {ON(100, 60, 0.5f)};
  EV out[64];
  size_t n = drive(t, st, in, 1, 3 * STEP16, 1000, 0, out, 64);
  DAW_TEST_ASSERT(n >= 5 && out[0].frame == 100 && out[2].frame == 6100 &&
                      out[4].frame == 12100,
                  "stopped: its own clock from the key (100, 6100, 12100)");
  free(st);
  st = make(t);
  set(t, st, "sync", 0);
  set(t, st, "free rate", 10);
  n = drive(t, st, in, 1, 12000, 1000, 1, out, 64);
  DAW_TEST_ASSERT(n >= 5 && out[2].frame == 4900 && out[4].frame == 9700,
                  "free at 10 Hz: every 4800 frames");
  free(st);
}

static void test_arp_hold(void) {
  const DAW_DEVICE_TYPE *t = &daw_arp_type;
  void *st = make(t);
  set(t, st, "hold", 1);
  const EV in[] = {ON(0, 60, 0.5f), ON(0, 64, 0.5f),     OFF(1000, 60),
                   OFF(1000, 64),   ON(13000, 67, 0.5f), OFF(14000, 67)};
  EV out[64];
  size_t n = drive(t, st, in, 6, 4 * STEP16, 1000, 1, out, 64);
  int64_t fourth = -1;
  for (size_t i = 0, k = 0; i < n; i++) {
    if (out[i].ev.on == 1 && ++k == 4) {
      fourth = out[i].frame;
    }
  }
  const int ok =
      pitches(out, n, (int[]){60, 64, 60, 67, 67}, 5) && fourth == 13000;
  if (!ok) {
    show("hold", out, n);
  }
  DAW_TEST_ASSERT(ok, "Hold: playing on after the keys are up; a key with "
                      "none down replaces them, from its own frame");
  free(st);
  st = make(t);
  set(t, st, "repeats", 0); /* once */
  const EV two[] = {ON(0, 60, 0.5f), ON(0, 64, 0.5f)};
  n = drive(t, st, two, 2, 4 * STEP16, 1000, 1, out, 64);
  int got[8];
  DAW_TEST_ASSERT(ons(out, n, got, 8) == 2,
                  "Repeats 1: the pattern once, then quiet with the keys "
                  "still down");
  free(st);
  st = make(t);
  set(t, st, "retrigger", 1);
  const EV re[] = {ON(0, 60, 0.5f), ON(7000, 64, 0.5f)};
  n = drive(t, st, re, 2, 3 * STEP16, 1000, 1, out, 64);
  DAW_TEST_ASSERT(pitches(out, n, (int[]){60, 60, 60, 64}, 4) &&
                      out[4].frame == 7000,
                  "Retrigger Note: the second key starts it over at 7000");
  free(st);
  st = make(t);
  set(t, st, "retrigger", 2);
  set(t, st, "retrigger every", 2); /* a quarter */
  const EV three[] = {ON(0, 60, 0.5f), ON(0, 62, 0.5f), ON(0, 64, 0.5f)};
  n = drive(t, st, three, 3, 8 * STEP16, 1000, 1, out, 64);
  DAW_TEST_ASSERT(pitches(out, n, (int[]){60, 62, 64, 60, 60, 62, 64, 60}, 8),
                  "Retrigger Beat, every quarter: three keys' pattern "
                  "started over on each beat");
  free(st);
  st = make(t);
  set(t, st, "velocity", 1);
  set(t, st, "decay", 250);
  set(t, st, "target", 0);
  const EV v[] = {ON(0, 60, 1.0f)};
  n = drive(t, st, v, 1, 3 * STEP16, 1000, 1, out, 64);
  DAW_TEST_ASSERT(n >= 5 && out[0].ev.velocity == 1.0f &&
                      out[4].ev.velocity == 1.0f / 127.0f,
                  "a velocity decay: from the key's to the target over 250 "
                  "ms (%.3f at 125 ms)",
                  n >= 3 ? (double)out[2].ev.velocity : -1.0);
  free(st);
}

/* --- the other six -------------------------------------------------------- */

static void test_chord(void) {
  const DAW_DEVICE_TYPE *t = &daw_chord_type;
  void *st = make(t);
  set(t, st, "shift 1", 4);
  set(t, st, "shift 2", 7);
  set(t, st, "velocity 2", 50);
  const EV in[] = {ON(10, 60, 0.5f), OFF(500, 60)};
  EV out[64];
  size_t n = drive(t, st, in, 2, 1000, 256, 1, out, 64);
  DAW_TEST_ASSERT(n == 6 && pitches(out, n, (int[]){60, 64, 67}, 3) &&
                      out[2].ev.velocity == 0.25f && out[3].ev.on == 0 &&
                      out[3].frame == 500,
                  "Chord: a major triad from one key (the fifth at 50 %%), "
                  "all three ended with it");
  free(st);
  st = make(t);
  set(t, st, "shift 1", 4);
  set(t, st, "shift 2", 7);
  set(t, st, "strum", 10);
  n = drive(t, st, in, 2, 1000, 256, 1, out, 64);
  DAW_TEST_ASSERT(n == 6 && out[0].frame == 10 && out[1].frame == 250 &&
                      out[2].frame == 490,
                  "strummed 10 ms: low to high, 240 frames apart");
  free(st);
  st = make(t);
  set(t, st, "shift 1", 4);
  set(t, st, "shift 2", 7);
  set(t, st, "strum", 10);
  const EV quick[] = {ON(10, 60, 0.5f), OFF(100, 60)};
  n = drive(t, st, quick, 2, 1000, 256, 1, out, 64);
  DAW_TEST_ASSERT(n == 2 && out[1].ev.on == 0 && out[1].ev.pitch == 60,
                  "let go mid-strum: the notes not played yet never are");
  free(st);
}

static void test_note_length(void) {
  const DAW_DEVICE_TYPE *t = &daw_note_length_type;
  void *st = make(t);
  set(t, st, "length", 100);
  const EV in[] = {ON(0, 60, 0.5f), OFF(100, 60)};
  EV out[16];
  size_t n = drive(t, st, in, 2, 10000, 512, 1, out, 16);
  DAW_TEST_ASSERT(n == 2 && out[1].ev.on == 0 && out[1].frame == 4800,
                  "Note Length 100 ms: the off at 4800, the key's ignored");
  free(st);
  st = make(t);
  set(t, st, "trigger", 1);
  set(t, st, "length", 100);
  const EV up[] = {ON(0, 60, 0.5f), OFF(1000, 60)};
  n = drive(t, st, up, 2, 10000, 512, 1, out, 16);
  DAW_TEST_ASSERT(n == 2 && out[0].ev.on == 1 && out[0].frame == 1000 &&
                      out[1].frame == 5800,
                  "Note Off: played as the key comes up");
  free(st);
}

static void test_pitch(void) {
  const DAW_DEVICE_TYPE *t = &daw_pitch_type;
  void *st = make(t);
  set(t, st, "pitch", 12);
  EV in[] = {ON(0, 60, 0.5f), OFF(500, 60)};
  EV out[16];
  size_t n = drive(t, st, in, 1, 256, 256, 1, out, 16);
  set(t, st, "pitch", 0); /* moved while it's held */
  n += drive(t, st, in + 1, 1, 1000, 256, 1, out + n, 16 - n);
  DAW_TEST_ASSERT(n == 2 && out[0].ev.pitch == 72 && out[1].ev.on == 0 &&
                      out[1].ev.pitch == 72,
                  "Pitch +12: 60 plays 72, its off goes to 72 though the "
                  "knob moved");
  free(st);
  st = make(t);
  set(t, st, "pitch", 12);
  set(t, st, "range", 70);
  const EV hi[] = {ON(0, 65, 0.5f), OFF(10, 65)};
  n = drive(t, st, hi, 2, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(n == 0, "Block: 77 past the range, dropped with its off");
  set(t, st, "mode", 1);
  n = drive(t, st, hi, 2, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(n == 2 && out[0].ev.pitch == 65,
                  "Fold: brought down an octave into it");
  free(st);
  st = make(t);
  const EV stray[] = {OFF(5, 50)};
  n = drive(t, st, stray, 1, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(n == 1 && out[0].ev.on == 0 && out[0].ev.pitch == 50,
                  "an off it never saw the on of goes on as it is");
  free(st);
}

static void test_random(void) {
  const DAW_DEVICE_TYPE *t = &daw_random_type;
  void *st = make(t);
  set(t, st, "chance", 100);
  EV in[16];
  for (int i = 0; i < 8; i++) {
    in[2 * i] = (EV)ON(i * 100, 60, 0.5f);
    in[2 * i + 1] = (EV)OFF(i * 100 + 50, 60);
  }
  EV out[32];
  size_t n = drive(t, st, in, 16, 1000, 256, 1, out, 32);
  int all = n == 16;
  for (size_t i = 0; i < n; i++) {
    all &= out[i].ev.pitch == 72;
  }
  DAW_TEST_ASSERT(all, "Random 100 %%, one choice of 12: always an octave up");
  free(st);
  st = make(t);
  set(t, st, "chance", 50);
  set(t, st, "choices", 3);
  set(t, st, "sign", 2);
  n = drive(t, st, in, 16, 1000, 256, 1, out, 32);
  void *st2 = make(t);
  set(t, st2, "chance", 50);
  set(t, st2, "choices", 3);
  set(t, st2, "sign", 2);
  EV again[32];
  size_t n2 = drive(t, st2, in, 16, 1000, 100, 1, again, 32);
  int moved = 0;
  for (size_t i = 0; i < n; i++) {
    moved += out[i].ev.on == 1 && out[i].ev.pitch != 60;
  }
  DAW_TEST_ASSERT(same(out, n, again, n2) && moved > 0 && moved < 8,
                  "50 %%, three choices either way: some moved (%d of 8), "
                  "the same ones every run",
                  moved);
  free(st);
  free(st2);
}

static void test_scale(void) {
  static const char *const NAMES[] = {"Chromatic",
                                      "Major",
                                      "Minor",
                                      "Dorian",
                                      "Mixolydian",
                                      "Lydian",
                                      "Phrygian",
                                      "Locrian",
                                      "Harmonic Minor",
                                      "Melodic Minor",
                                      "Major Pentatonic",
                                      "Minor Pentatonic",
                                      "Blues",
                                      "Whole Tone",
                                      "Diminished"};
  const DAW_DEVICE_TYPE *t = &daw_scale_fx_type;
  const DAW_PARAM_INFO *sc = &t->params[daw_param_index(t, "scale")];
  int names = sc->max == DAW_SCALES - 1;
  for (int i = 0; i < DAW_SCALES && names; i++) {
    names = !strcmp(sc->labels[i], daw_scales[i].name) &&
            !strcmp(NAMES[i], daw_scales[i].name);
  }
  DAW_TEST_ASSERT(names, "Scale's list is scale.c's scales");
  void *st = make(t);
  set(t, st, "use current scale", 0);
  const EV in[] = {ON(0, 61, 0.5f), ON(1, 66, 0.5f), ON(2, 60, 0.5f),
                   OFF(10, 61),     OFF(11, 66),     OFF(12, 60)};
  EV out[16];
  size_t n = drive(t, st, in, 6, 256, 256, 1, out, 16);
  const int ok = n == 5 && pitches(out, n, (int[]){60, 65, 60}, 3) &&
                 out[3].ev.on == 0 && out[3].ev.pitch == 65 &&
                 out[4].frame == 12 && out[4].ev.pitch == 60;
  if (!ok) {
    show("scale", out, n);
  }
  DAW_TEST_ASSERT(ok, "C major, nearest: C# and C to C, F# to F; C sounds "
                      "until the last of the two lets go");
  set(t, st, "snap", 1);
  set(t, st, "transpose", 12);
  n = drive(t, st, in, 1, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(n == 1 && out[0].ev.pitch == 74,
                  "up, then an octave: C# to D, 74");
  free(st);
  st = make(t);
  key_root = 2;
  key_scale = daw_scale_find("Minor");
  const EV f[] = {ON(0, 66, 0.5f)}; /* F# out of D minor */
  n = drive(t, st, f, 1, 256, 256, 1, out, 16);
  key_scale = 0;
  DAW_TEST_ASSERT(n == 1 && out[0].ev.pitch == 65,
                  "the song's key (D minor): F# to F");
  free(st);
}

static void test_velocity(void) {
  const DAW_DEVICE_TYPE *t = &daw_velocity_type;
  void *st = make(t);
  const EV in[] = {ON(0, 60, 0.2f), OFF(10, 60), ON(20, 62, 0.9f), OFF(30, 62)};
  EV out[16];
  size_t n = drive(t, st, in, 4, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(n == 4 && out[0].ev.velocity > 0.1999f &&
                      out[0].ev.velocity < 0.2001f,
                  "Velocity at its defaults: as it came");
  set(t, st, "mode", 2);
  set(t, st, "out hi", 100);
  n = drive(t, st, in, 4, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(n == 4 && out[0].ev.velocity == 100.0f / 127.0f &&
                      out[2].ev.velocity == 100.0f / 127.0f,
                  "Fixed: every note at Out Hi");
  set(t, st, "mode", 1);
  set(t, st, "lowest", 50);
  set(t, st, "range", 77);
  n = drive(t, st, in, 4, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(n == 2 && out[0].ev.pitch == 62,
                  "Gate: 25 under the range, dropped with its off");
  set(t, st, "mode", 0);
  set(t, st, "range", 127);
  set(t, st, "lowest", 1);
  set(t, st, "out hi", 127);
  set(t, st, "drive", 32);
  n = drive(t, st, in, 4, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(n == 4 && out[0].ev.velocity > 0.35f,
                  "drive 32: softer notes louder (%.3f from 0.2)",
                  (double)out[0].ev.velocity);
  free(st);
}

/* --- notes inside a block (p5) ------------------------------------------- */

static void test_arp_key_inside(void) {
  /* a key just after a step of the map, in a block that began before
   * that step: the pattern starts at the key, not at the step it missed */
  const DAW_DEVICE_TYPE *t = &daw_arp_type;
  const EV in[] = {ON(6014, 60, 0.8f), OFF(20000, 60)};
  EV a[64], b[64];
  void *st = make(t);
  const size_t na = drive(t, st, in, 2, 24000, 1024, 1, a, 64);
  free(st);
  st = make(t);
  const size_t nb = drive(t, st, in, 2, 24000, 1, 1, b, 64);
  free(st);
  if (!same(a, na, b, nb)) {
    show("1024", a, na);
    show("1", b, nb);
  }
  DAW_TEST_ASSERT(same(a, na, b, nb) && na > 0 && a[0].frame == 6014,
                  "a key at 6014 in a block from 5120 (a 16th at 6000): its "
                  "first step at the key, blocks of 1024 as of 1");
}

/* a draw in [0, n) */
static int draw(uint64_t *rng, int n) {
  *rng = *rng * 6364136223846793005ull + 1442695040888963407ull;
  return (int)((*rng >> 33) % (uint64_t)n);
}

/* every MIDI effect, at made-up settings, given a few keys off the grid:
 * the same notes out in blocks of 256 or 97 as in blocks of one frame,
 * where every key comes at a block's start */
static void test_any_offsets(void) {
  static const DAW_DEVICE_TYPE *const TYPES[] = {
      &daw_arp_type,     &daw_chord_type,  &daw_note_length_type,
      &daw_pitch_type,   &daw_random_type, &daw_scale_fx_type,
      &daw_velocity_type};
  const size_t n_types = sizeof TYPES / sizeof *TYPES;
  uint64_t rng = 7;
  int bad = -1;
  for (int trial = 0; trial < 70 * (int)n_types && bad < 0; trial++) {
    const DAW_DEVICE_TYPE *t = TYPES[(size_t)trial % n_types];
    EV in[8];
    size_t ni = 0;
    for (int k = 1 + draw(&rng, 4); k > 0; k--) {
      const int64_t beat = draw(&rng, 4) * 3000;
      const int64_t on = beat + draw(&rng, 61);
      const uint8_t pitch = (uint8_t)(48 + draw(&rng, 24));
      in[ni++] = (EV)ON(on, pitch, 0.8f);
      in[ni++] = (EV)OFF(on + 2000 + draw(&rng, 9000), pitch);
    }
    for (size_t i = 1; i < ni; i++) { /* by frame */
      for (size_t j = i; j > 0 && in[j - 1].frame > in[j].frame; j--) {
        const EV x = in[j];
        in[j] = in[j - 1];
        in[j - 1] = x;
      }
    }
    float v[64];
    for (uint32_t i = 0; i < t->n_params && i < 64; i++) {
      const DAW_PARAM_INFO *pi = &t->params[i];
      v[i] =
          daw_param_clamp(pi, pi->min + (pi->max - pi->min) *
                                            (float)draw(&rng, 1001) / 1000.0f);
    }
    static EV want[1024], got[1024];
    size_t n_want = 0;
    for (int b = 0; b < 3; b++) {
      void *st = make(t);
      for (uint32_t i = 0; i < t->n_params && i < 64; i++) {
        t->set_param(st, i, v[i]);
      }
      static const uint32_t BLOCKS[] = {1, 256, 97};
      const size_t n =
          drive(t, st, in, ni, 24000, BLOCKS[b], 1, b ? got : want, 1024);
      free(st);
      if (b == 0) {
        n_want = n;
      } else if (!same(want, n_want, got, n)) {
        bad = trial;
        printf("  %s, blocks of %u:\n", t->id, BLOCKS[b]);
        show("1", want, n_want);
        show("now", got, n);
      }
    }
  }
  DAW_TEST_ASSERT(bad < 0,
                  "every MIDI effect (70 made-up settings and keys each): "
                  "blocks of 256 and 97 the same notes as blocks of 1 "
                  "(trial %d)",
                  bad);
}

/* --- in the plan ---------------------------------------------------------- */

/* an instrument logging what it gets, at the timeline's frame */
static EV logged[4096];
static size_t n_logged;

static size_t log_size(const DAW_SETUP *s) {
  (void)s;
  return 1;
}

static void log_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)st, (void)s, (void)data;
}

static void log_set(void *st, uint32_t i, float v) {
  (void)st, (void)i, (void)v;
}

static size_t n_procs; /* its process() calls */

static void log_process(void *st, const DAW_PROCESS *p) {
  (void)st;
  n_procs++;
  for (uint32_t i = 0; i < p->n_notes && n_logged < 4096; i++) {
    logged[n_logged++] =
        (EV){p->transport->frame + p->notes[i].offset, p->notes[i].ev};
  }
  memset(p->io, 0, (size_t)p->frames * 2 * sizeof(float));
}

static const DAW_DEVICE_TYPE LOG_TYPE = {.id = "test.log",
                                         .name = "Log",
                                         .role = DAW_ROLE_INSTRUMENT,
                                         .size = log_size,
                                         .init = log_init,
                                         .set_param = log_set,
                                         .process = log_process};

static DAW_DEVICE *log_device(DAW_CHAIN *c) {
  DAW_DEVICE *d = daw_chain_add(c, "utrk.voice");
  d->type = &LOG_TYPE;
  return d;
}

/* a MIDI track: an Arpeggiator and the log, a bar of C E G */
static DAW_PROJECT *arp_project(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 8 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "daw.arpeggiator");
  log_device(&t->chain);
  DAW_CLIP *c = daw_clip_add(t, 0, 8 * DAW_PPQN);
  daw_clip_note(c, 0, 4 * DAW_PPQN, 60, 0.8f);
  daw_clip_note(c, 0, 4 * DAW_PPQN, 64, 0.8f);
  daw_clip_note(c, 0, 4 * DAW_PPQN, 67, 0.8f);
  return p;
}

static size_t render_log(const DAW_PROJECT *p, size_t block, EV *out) {
  char err[128];
  DAW_RENDER r;
  n_logged = 0;
  if (!daw_render_open(&r, p, 0, err, sizeof err)) {
    printf("  render: %s\n", err);
    return 0;
  }
  r.cut = 1; /* blocks end where the calls' frames do */
  float buf[DAW_MAX_BLOCK * 2];
  while (daw_render_next(&r, buf, block) > 0) {
  }
  daw_render_close(&r);
  memcpy(out, logged, n_logged * sizeof(EV));
  return n_logged;
}

static void test_plan_arp(void) {
  DAW_PROJECT *p = arp_project();
  static EV a[4096], b[4096];
  size_t na = render_log(p, DAW_MAX_BLOCK, a);
  size_t nb = render_log(p, 300, b);
  int on16 = na == 32;
  for (size_t i = 0; i < na && on16; i += 2) {
    static const int UP[] = {60, 64, 67};
    on16 = a[i].ev.on == 1 && a[i].frame == (int64_t)(i / 2) * STEP16 &&
           a[i].ev.pitch == UP[(i / 2) % 3] && a[i + 1].ev.on == 0;
  }
  if (!on16) {
    show("render", a, na);
  }
  DAW_TEST_ASSERT(on16, "rendered: a bar of C E G as 16 sixteenths, Up, to "
                        "the instrument at their frames");
  DAW_TEST_ASSERT(same(a, na, b, nb),
                  "the render's blocks (1024, 300): the same frames");
  /* the engine, its realtime side guarded */
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  n_logged = 0;
  int ok = daw_engine_install(e, p, err, sizeof err);
  daw_engine_play(e);
  float buf[333 * 2];
  const int before = atomic_load(&daw_rt_violations);
  for (int64_t f = 0; ok && f < 8 * 24000; f += 333) {
    daw_rt_guarded = 1;
    daw_engine_process(e, buf, 333);
    daw_rt_guarded = 0;
  }
  daw_engine_free(e);
  DAW_TEST_ASSERT(ok && same(a, na, logged, n_logged),
                  "played by the engine, 333 frames a cycle: the render's "
                  "events");
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "the MIDI stage never allocated or locked");
  daw_project_free(p);
}

/* p5: a part's notes at their frames inside one process, not a process
 * ending at each -- the render's and the engine's; past 64 of them in
 * one, a cut where the next frame starts */
static void test_plan_inside(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 4 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  log_device(&t->chain);
  DAW_CLIP *c = daw_clip_add(t, 0, 4 * DAW_PPQN);
  /* a played part: 40 notes off the grid (a tick is 12.5 frames) */
  for (int k = 0; k < 40; k++) {
    daw_clip_note(c, 3 + k * 37 + (k % 3), 20, (uint8_t)(48 + k % 24), 0.8f);
  }
  /* then 100 at a tick each: more than 64 in a block of 1024 */
  for (int k = 0; k < 100; k++) {
    daw_clip_note(c, 2 * DAW_PPQN + k, 1, (uint8_t)(40 + k % 60), 0.8f);
  }
  static EV want[4096], got[4096];
  /* blocks of 1 frame: every note at a process's start */
  const size_t n_want = render_log(p, 1, want);
  n_procs = 0;
  const size_t n = render_log(p, 256, got);
  const size_t total = (size_t)(4 * 24000);
  DAW_TEST_ASSERT(same(want, n_want, got, n) && n == 280,
                  "rendered in blocks of 256: each note at its frame (%zu of "
                  "280)",
                  n);
  DAW_TEST_ASSERT(n_procs == total / 256,
                  "a process a block, none cut at a note (%zu for %zu)",
                  n_procs, total / 256);
  n_procs = 0;
  const size_t n_big = render_log(p, DAW_MAX_BLOCK, got);
  const size_t blocks = (total + DAW_MAX_BLOCK - 1) / DAW_MAX_BLOCK;
  DAW_TEST_ASSERT(same(want, n_want, got, n_big) && n_procs > blocks &&
                      n_procs <= blocks + 4,
                  "blocks of %d: the same notes, the 100 a tick apart cut "
                  "once or so past 64 (%zu processes)",
                  DAW_MAX_BLOCK, n_procs);
  /* the engine, its realtime side guarded */
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  n_logged = 0;
  int ok = daw_engine_install(e, p, err, sizeof err);
  daw_engine_play(e);
  float buf[200 * 2];
  const int before = atomic_load(&daw_rt_violations);
  n_procs = 0;
  for (int64_t f = 0; ok && f < (int64_t)total; f += 200) {
    daw_rt_guarded = 1;
    daw_engine_process(e, buf, 200);
    daw_rt_guarded = 0;
  }
  const size_t engine_procs = n_procs;
  daw_engine_free(e);
  DAW_TEST_ASSERT(ok && same(want, n_want, logged, n_logged),
                  "played by the engine, 200 frames a cycle: the same "
                  "frames");
  DAW_TEST_ASSERT(engine_procs == total / 200,
                  "a process a cycle (%zu for %zu)", engine_procs, total / 200);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked");
  daw_project_free(p);
}

static void test_plan_rack(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 4 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *r = daw_chain_add(&t->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *c = daw_rack_add_chain(r, "low");
  c->key_lo = 0;
  c->key_hi = 63;
  daw_device_set(daw_chain_add(c, "daw.pitch"), "pitch", 12);
  log_device(c);
  DAW_CLIP *cl = daw_clip_add(t, 0, 4 * DAW_PPQN);
  daw_clip_note(cl, 0, DAW_PPQN, 60, 0.8f);
  daw_clip_note(cl, 0, DAW_PPQN, 70, 0.8f);
  static EV a[64];
  size_t n = render_log(p, DAW_MAX_BLOCK, a);
  DAW_TEST_ASSERT(n == 2 && a[0].ev.pitch == 72 && a[1].ev.on == 0 &&
                      a[1].ev.pitch == 72 && a[1].frame == 24000,
                  "a rack chain's zone (0..63) before its Pitch: 60 in, "
                  "played as 72; 70 kept out");
  daw_project_free(p);
}

/* a MIDI Effect Rack (d11b): a chain transposing, an empty one passing,
 * their notes merged into the log; a chain muted live (its ons gone, an
 * off still through), the selector, a zone; grouped from a MIDI effect */
static void test_midi_rack(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 4 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *r = daw_chain_add(&t->chain, DAW_MIDI_RACK);
  DAW_CHAIN *up = daw_rack_add_chain(r, "up");
  daw_device_set(daw_chain_add(up, "daw.pitch"), "pitch", 12);
  daw_rack_add_chain(r, "dry");
  log_device(&t->chain);
  char err[128];
  DAW_PLAN *pl = daw_plan_build(p, NULL, err, sizeof err);
  DAW_TEMPO_MAP m;
  daw_tempo_map_init(&m, daw_tempo_bpm(120000, RATE));
  DAW_TRANSPORT tr;
  float buf[256 * 2];
  int64_t at = 0;
#define BLOCK()                                                                \
  do {                                                                         \
    daw_transport_at(&tr, &m, RATE, at, 1);                                    \
    daw_plan_process(pl, buf, 256, &tr);                                       \
    at += 256;                                                                 \
  } while (0)
  n_logged = 0;
  daw_plan_note(pl, 0, &(DAW_NOTE_EVENT){1, 60, 0.5f});
  BLOCK();
  int got[8];
  const int both =
      ons(logged, n_logged, got, 8) == 2 &&
      ((got[0] == 72 && got[1] == 60) || (got[0] == 60 && got[1] == 72));
  DAW_TEST_ASSERT(pl && both,
                  "a Note FX Rack: the transposing chain's 72 and the "
                  "empty chain's 60, merged into the instrument");
  const DAW_PLAN_CHAIN mute = {1.0f, 0.0f, 1, 0};
  daw_plan_chain(pl, r->id, 0, &mute);
  daw_plan_note(pl, 0, &(DAW_NOTE_EVENT){0, 60, 0.0f});
  daw_plan_note(pl, 0, &(DAW_NOTE_EVENT){1, 62, 0.5f});
  n_logged = 0;
  BLOCK();
  int offs72 = 0, on74 = 0, on62 = 0;
  for (size_t i = 0; i < n_logged; i++) {
    offs72 += logged[i].ev.on == 0 && logged[i].ev.pitch == 72;
    on74 += logged[i].ev.on == 1 && logged[i].ev.pitch == 74;
    on62 += logged[i].ev.on == 1 && logged[i].ev.pitch == 62;
  }
  DAW_TEST_ASSERT(offs72 == 1 && on74 == 0 && on62 == 1,
                  "its first chain muted while it plays: no 74, the held "
                  "72 still let go");
  daw_plan_free(pl);
  /* the selector: chain 1 answers 64..127 only */
  r->chains[1]->sel_lo = 64;
  r->params[DAW_RACK_SELECTOR] = 0;
  r->chains[0]->key_lo = 0;
  r->chains[0]->key_hi = 59;
  pl = daw_plan_build(p, NULL, err, sizeof err);
  n_logged = 0;
  daw_plan_note(pl, 0, &(DAW_NOTE_EVENT){1, 50, 0.5f});
  daw_plan_note(pl, 0, &(DAW_NOTE_EVENT){1, 60, 0.5f});
  BLOCK();
  const int zoned = ons(logged, n_logged, got, 8) == 1 && got[0] == 62;
  daw_plan_param(pl, r->id, DAW_RACK_SELECTOR, 100);
  daw_plan_note(pl, 0, &(DAW_NOTE_EVENT){1, 61, 0.5f});
  n_logged = 0;
  BLOCK();
  const int sel = ons(logged, n_logged, got, 8) == 1 && got[0] == 61;
  DAW_TEST_ASSERT(zoned && sel,
                  "the zones: 50 up an octave (chain 1 keys 0..59), 60 "
                  "nowhere (chain 2 off the selector); the selector at 100: "
                  "61 through chain 2 alone");
#undef BLOCK
  daw_plan_free(pl);
  daw_tempo_map_fini(&m);
  daw_chain_insert(&t->chain, 1, "daw.arpeggiator");
  DAW_DEVICE *g = daw_chain_group(&t->chain, 1);
  DAW_TEST_ASSERT(g && !strcmp(g->type->id, DAW_MIDI_RACK) &&
                      g->n_chains == 1 &&
                      g->chains[0]->devices[0]->type == &daw_arp_type,
                  "an Arpeggiator grouped (ctrl+G): into a Note FX Rack");
  daw_chain_remove(&t->chain, 2); /* the log: not a type a project names */
  char *text = daw_project_text(p, NULL, err, sizeof err);
  char warn[256];
  DAW_PROJECT *q = text ? daw_project_parse(text, NULL, 0, err, sizeof err,
                                            warn, sizeof warn)
                        : NULL;
  DAW_TEST_ASSERT(
      q && q->tracks[0]->chain.n_devices == 2 &&
          !strcmp(q->tracks[0]->chain.devices[0]->type->id, DAW_MIDI_RACK) &&
          q->tracks[0]->chain.devices[0]->n_chains == 2 &&
          q->tracks[0]->chain.devices[0]->chains[0]->key_hi == 59,
      "saved and read back: the rack, its chains, a zone");
  free(text);
  daw_project_free(q);
  daw_project_free(p);
}

static void test_plan_gone(void) {
  DAW_PROJECT *p = arp_project();
  char err[128];
  DAW_PLAN *a = daw_plan_build(p, NULL, err, sizeof err);
  DAW_TEMPO_MAP m;
  daw_tempo_map_init(&m, daw_tempo_bpm(120000, RATE));
  DAW_TRANSPORT tr;
  daw_transport_at(&tr, &m, RATE, 0, 1);
  float buf[512 * 2];
  n_logged = 0;
  daw_plan_note(a, 0, &(DAW_NOTE_EVENT){1, 60, 0.8f});
  daw_plan_process(a, buf, 512, &tr);
  const int on = n_logged == 1 && logged[0].ev.on == 1;
  daw_chain_remove(&p->tracks[0]->chain, 0);
  DAW_PLAN *b = daw_plan_build(p, a, err, sizeof err);
  daw_plan_start(b);
  daw_transport_at(&tr, &m, RATE, 512, 1);
  daw_plan_process(b, buf, 512, &tr);
  DAW_TEST_ASSERT(on && b && n_logged == 2 && logged[1].ev.on == DAW_NOTE_CHOKE,
                  "the Arpeggiator taken out with a note held: its "
                  "instrument stopped with the next plan's first block");
  daw_plan_free(a);
  daw_plan_free(b);
  daw_tempo_map_fini(&m);
  daw_project_free(p);
}

static void test_saved(void) {
  DAW_PROJECT *p = arp_project();
  DAW_DEVICE *arp = p->tracks[0]->chain.devices[0];
  daw_device_set(arp, "style", 6);
  daw_device_set(arp, "rate", 3);
  daw_device_set(arp, "gate", 120);
  DAW_CHAIN *ch = &p->tracks[0]->chain;
  daw_chain_remove(ch, 1); /* the log: not a type a project names */
  daw_chain_add(ch, "daw.chord");
  daw_chain_add(ch, "daw.synth");
  char err[256], warn[512];
  char *text = daw_project_text(p, NULL, err, sizeof err);
  DAW_PROJECT *q = text ? daw_project_parse(text, NULL, 0, err, sizeof err,
                                            warn, sizeof warn)
                        : NULL;
  const DAW_CHAIN *c = q && q->n_tracks ? &q->tracks[0]->chain : NULL;
  DAW_TEST_ASSERT(
      c && c->n_devices == 3 && c->devices[0]->type == &daw_arp_type &&
          c->devices[0]->params[0] == 6 && c->devices[0]->params[5] == 3 &&
          c->devices[0]->params[7] == 120 &&
          c->devices[1]->type == &daw_chord_type,
      "saved and read back: the Arpeggiator's style, rate, "
      "gate; the Chord after it");
  free(text);
  daw_project_free(q);
  daw_project_free(p);
}

/* the Arpeggiator's pattern (its panel's): Up at 1/16 over a Cmaj7, two
 * bars at 120 BPM -- 32 notes, C E G B over and over, half a step each;
 * a transposed step: the second pass an octave up */
static void test_arp_pattern(void) {
  float params[64] = {0};
  uint32_t steps = 0;
  for (uint32_t i = 0; i < daw_arp_type.n_params && i < 64; i++) {
    params[i] = daw_arp_type.params[i].def;
    steps = strcmp(daw_arp_type.params[i].name, "steps") ? steps : i;
  }
  DAW_ARP_STEP s[64];
  const size_t n = daw_arp_pattern(params, RATE, 8.0, s, 64);
  DAW_TEST_ASSERT(n == 32 && s[0].pitch == 60 && s[1].pitch == 64 &&
                      s[3].pitch == 71 && s[4].pitch == 60 &&
                      fabs(s[1].beat - 0.25) < 1e-6 &&
                      fabs(s[1].length - 0.125) < 1e-6 &&
                      fabsf(s[0].velocity - 0.8f) < 1e-6f,
                  "Up at 1/16: %zu notes, C E G B, a quarter beat apart, "
                  "half of it long",
                  n);
  params[steps] = 1;
  const size_t m = daw_arp_pattern(params, RATE, 8.0, s, 64);
  DAW_TEST_ASSERT(m == 32 && s[4].pitch == 72 && s[7].pitch == 83 &&
                      s[8].pitch == 60,
                  "a transposed step: the second pass an octave up, then "
                  "back");
}

int main(void) {
  test_arp_pattern();
  test_arp_up();
  test_arp_styles();
  test_arp_transpose();
  test_arp_clock();
  test_arp_hold();
  test_chord();
  test_note_length();
  test_pitch();
  test_random();
  test_scale();
  test_velocity();
  test_arp_key_inside();
  test_any_offsets();
  test_plan_arp();
  test_plan_inside();
  test_plan_rack();
  test_plan_gone();
  test_midi_rack();
  test_saved();
  return daw_test_summary();
}
