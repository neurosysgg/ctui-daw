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

#define ON(f, p, v) {(f), {1, (p), (v), 0}}
#define OFF(f, p) {(f), {0, (p), 0.0f, 0}}

static void *make(const DAW_DEVICE_TYPE *type) {
  const DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, type, NULL, NULL};
  void *state = calloc(1, type->size(&setup));

  type->init(state, &setup, NULL);
  for (uint32_t i = 0; i < type->n_params; i++) {
    type->set_param(state, i, type->params[i].def);
  }

  return state;
}

static void set(const DAW_DEVICE_TYPE *type, void *state, const char *name,
                float value) {
  const int i = daw_param_index(type, name);
  if (i < 0) {
    printf("  no parameter %s\n", name);
    return;
  }

  type->set_param(state, (uint32_t)i, value);
}

/* the song's key the transport carries in drive() */
static int key_root, key_scale;

/* `type`'s instance driven for total frames in blocks of `block`, in's notes
 * (by frame) at their frames, at 120 BPM, playing or not; its notes out
 * at their frames into out (how many) */
static size_t drive(const DAW_DEVICE_TYPE *type, void *state, const EV *in,
                    size_t n_in, int64_t total, uint32_t block, int playing,
                    EV *out, size_t cap) {
  DAW_TEMPO_MAP tempo_map;
  daw_tempo_map_init(&tempo_map, daw_tempo_bpm(120000, RATE));

  size_t in_count = 0;
  size_t out_count = 0;

  for (int64_t frame = 0; frame < total;) {
    const uint32_t part =
        total - frame < (int64_t)block ? (uint32_t)(total - frame) : block;
    DAW_NOTE_AT notes[64];
    uint32_t number = 0;

    while (in_count < n_in && in[in_count].frame < frame + part &&
           number < 64) {
      notes[number++] = (DAW_NOTE_AT){(uint32_t)(in[in_count].frame - frame),
                                      in[in_count].ev};
      in_count++;
    }

    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &tempo_map, RATE, frame, playing);
    transport.key_root = key_root;
    transport.key_scale = key_scale;
    DAW_NOTE_AT note_at[256];
    DAW_NOTES notes_out = {note_at, 0, 256};
    const DAW_PROCESS proc = {.frames = part,
                              .notes = notes,
                              .n_notes = number,
                              .transport = &transport,
                              .notes_out = &notes_out};

    type->process(state, &proc);
    for (uint32_t j = 0; j < notes_out.n && out_count < cap; j++) {
      out[out_count++] = (EV){frame + note_at[j].offset, note_at[j].ev};
    }

    frame += part;
  }

  daw_tempo_map_fini(&tempo_map);
  return out_count;
}

static int same(const EV *a, size_t count_a, const EV *b, size_t count_b) {
  if (count_a != count_b) {
    return 0;
  }

  for (size_t i = 0; i < count_a; i++) {
    if (a[i].frame != b[i].frame || a[i].ev.on != b[i].ev.on ||
        a[i].ev.pitch != b[i].ev.pitch ||
        (a[i].ev.on && a[i].ev.velocity != b[i].ev.velocity)) {
      return 0;
    }
  }

  return 1;
}

static void show(const char *what, const EV *event, size_t count) {
  printf("  %s:", what);
  for (size_t i = 0; i < count && i < 24; i++) {
    printf(" %s%d@%lld",
           event[i].ev.on == 1 ? "+"
           : event[i].ev.on    ? "x"
                               : "-",
           event[i].ev.pitch, (long long)event[i].frame);
  }

  printf("\n");
}

/* the pitches of the ons, in order, into `pos` (how many) */
static size_t ons(const EV *event, size_t count, int *pos, size_t cap) {
  size_t k = 0;
  for (size_t i = 0; i < count && k < cap; i++) {
    if (event[i].ev.on == 1) {
      pos[k++] = event[i].ev.pitch;
    }
  }

  return k;
}

static int pitches(const EV *event, size_t count, const int *want,
                   size_t wanted) {
  int got[64];
  const size_t idx = ons(event, count, got, 64);

  if (idx < wanted) {
    return 0;
  }

  for (size_t i = 0; i < wanted; i++) {
    if (got[i] != want[i]) {
      return 0;
    }
  }

  return 1;
}

/* --- the Arpeggiator ------------------------------------------------------ */

static void test_arp_up(void) {
  const DAW_DEVICE_TYPE *type = &daw_arp_type;
  const EV in[] = {ON(0, 60, 0.8f), ON(0, 64, 0.8f), ON(0, 67, 0.8f),
                   OFF(30000, 60),  OFF(30000, 64),  OFF(30000, 67)};
  void *state = make(type);
  EV out[256];
  size_t len = drive(type, state, in, 6, 48000, 1000, 1, out, 256);
  const EV want[] = {
      ON(0, 60, 0.8f),     OFF(3000, 60),  ON(6000, 64, 0.8f),  OFF(9000, 64),
      ON(12000, 67, 0.8f), OFF(15000, 67), ON(18000, 60, 0.8f), OFF(21000, 60),
      ON(24000, 64, 0.8f), OFF(27000, 64)};
  const int ok = same(out, len, want, sizeof want / sizeof *want);

  if (!ok) {
    show("got", out, len);
  }

  DAW_TEST_ASSERT(ok, "Up at 1/16, gate 50 %%: a step every 6000 frames from "
                      "the keys, each off half way, none after they're up");
  free(state);
  /* the same at other blocks, and the keys a little after a step */
  const EV late[] = {ON(1234, 60, 0.8f), ON(1234, 64, 0.8f), OFF(40000, 60),
                     OFF(40000, 64)};
  EV a[256];
  EV b[256];
  state = make(type);
  size_t count_a = drive(type, state, late, 4, 48000, 1024, 1, a, 256);

  free(state);
  state = make(type);
  size_t count_b = drive(type, state, late, 4, 48000, 777, 1, b, 256);

  free(state);
  DAW_TEST_ASSERT(same(a, count_a, b, count_b) && count_a > 4 &&
                      a[0].frame == 1234 && a[2].frame == 6000 &&
                      a[4].frame == 12000,
                  "the first step with the keys (1234), the rest on the "
                  "map's 16ths; blocks of 1024 and 777 the same frames");
}

static void styles(const char *style, const int *keys, size_t key_count,
                   const int *want, size_t wanted, const char *what) {
  const DAW_DEVICE_TYPE *type = &daw_arp_type;
  void *state = make(type);
  float value;
  daw_param_parse(&type->params[daw_param_index(type, "style")], style, &value);
  set(type, state, "style", value);
  EV in[8];

  for (size_t i = 0; i < key_count; i++) {
    in[i] = (EV)ON(0, (uint8_t)keys[i], 0.5f);
  }

  EV out[256];
  size_t len = drive(type, state, in, key_count, (int64_t)wanted * STEP16, 1000,
                     1, out, 256);
  const int ok = pitches(out, len, want, wanted);

  if (!ok) {
    show(style, out, len);
  }

  DAW_TEST_ASSERT(ok, "%s: %s", style, what);
  free(state);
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
  const DAW_DEVICE_TYPE *type = &daw_arp_type;
  void *state = make(type);
  set(type, state, "style", 14);
  const EV in[] = {ON(0, 60, 0.5f), ON(0, 64, 0.5f)};
  EV out[64];
  size_t len = drive(type, state, in, 2, 2 * STEP16, 1000, 1, out, 64);

  DAW_TEST_ASSERT(pitches(out, len, (int[]){60, 64, 60, 64}, 4) &&
                      out[0].frame == 0 && out[2].frame == 3000 &&
                      out[4].frame == 6000,
                  "Chord Trigger: both keys on each step");
  free(state);
  /* Random Other: each pass every key once */
  state = make(type);
  set(type, state, "style", 16);
  const EV in4[] = {ON(0, 60, 0.5f), ON(0, 62, 0.5f), ON(0, 64, 0.5f),
                    ON(0, 65, 0.5f)};
  len = drive(type, state, in4, 4, 12 * STEP16, 1000, 1, out, 64);
  int got[16];
  int each = ons(out, len, got, 16) == 12;

  for (int pass = 0; pass < 3 && each; pass++) {
    int sum = 0;
    for (int i = 0; i < 4; i++) {
      sum += 1 << (got[pass * 4 + i] - 60);
    }

    each = sum == (1 | 4 | 16 | 32);
  }

  DAW_TEST_ASSERT(each, "Random Other: every key once a pass");
  free(state);
}

static void test_arp_transpose(void) {
  const DAW_DEVICE_TYPE *type = &daw_arp_type;
  void *state = make(type);
  set(type, state, "steps", 1);
  const EV in[] = {ON(0, 60, 0.5f), ON(0, 64, 0.5f)};
  EV out[64];
  size_t len = drive(type, state, in, 2, 6 * STEP16, 1000, 1, out, 64);

  DAW_TEST_ASSERT(pitches(out, len, (int[]){60, 64, 72, 76, 60, 64}, 6),
                  "a step of 12: the pattern, an octave up, again");
  free(state);
  state = make(type);
  set(type, state, "steps", 2);
  set(type, state, "distance", 2);
  set(type, state, "transpose mode", 1);
  key_root = 0;
  key_scale = daw_scale_find("Major");
  const EV one[] = {ON(0, 60, 0.5f)};

  len = drive(type, state, one, 1, 4 * STEP16, 1000, 1, out, 64);
  key_scale = 0;
  DAW_TEST_ASSERT(pitches(out, len, (int[]){60, 64, 67, 60}, 4),
                  "Scale, 2 degrees of C major a step: C, E, G");
  free(state);
}

static void test_arp_clock(void) {
  const DAW_DEVICE_TYPE *type = &daw_arp_type;
  void *state = make(type);
  const EV in[] = {ON(100, 60, 0.5f)};
  EV out[64];
  size_t len = drive(type, state, in, 1, 3 * STEP16, 1000, 0, out, 64);

  DAW_TEST_ASSERT(len >= 5 && out[0].frame == 100 && out[2].frame == 6100 &&
                      out[4].frame == 12100,
                  "stopped: its own clock from the key (100, 6100, 12100)");
  free(state);
  state = make(type);
  set(type, state, "sync", 0);
  set(type, state, "free rate", 10);
  len = drive(type, state, in, 1, 12000, 1000, 1, out, 64);
  DAW_TEST_ASSERT(len >= 5 && out[2].frame == 4900 && out[4].frame == 9700,
                  "free at 10 Hz: every 4800 frames");
  free(state);
}

static void test_arp_hold(void) {
  const DAW_DEVICE_TYPE *type = &daw_arp_type;
  void *state = make(type);
  set(type, state, "hold", 1);
  const EV in[] = {ON(0, 60, 0.5f), ON(0, 64, 0.5f),     OFF(1000, 60),
                   OFF(1000, 64),   ON(13000, 67, 0.5f), OFF(14000, 67)};
  EV out[64];
  size_t count = drive(type, state, in, 6, 4 * STEP16, 1000, 1, out, 64);
  int64_t fourth = -1;

  for (size_t i = 0, k = 0; i < count; i++) {
    if (out[i].ev.on == 1 && ++k == 4) {
      fourth = out[i].frame;
    }
  }

  const int ok =
      pitches(out, count, (int[]){60, 64, 60, 67, 67}, 5) && fourth == 13000;
  if (!ok) {
    show("hold", out, count);
  }

  DAW_TEST_ASSERT(ok, "Hold: playing on after the keys are up; a key with "
                      "none down replaces them, from its own frame");
  free(state);
  state = make(type);
  set(type, state, "repeats", 0); /* once */
  const EV two[] = {ON(0, 60, 0.5f), ON(0, 64, 0.5f)};
  count = drive(type, state, two, 2, 4 * STEP16, 1000, 1, out, 64);
  int got[8];

  DAW_TEST_ASSERT(ons(out, count, got, 8) == 2,
                  "Repeats 1: the pattern once, then quiet with the keys "
                  "still down");
  free(state);
  state = make(type);
  set(type, state, "retrigger", 1);
  const EV re[] = {ON(0, 60, 0.5f), ON(7000, 64, 0.5f)};

  count = drive(type, state, re, 2, 3 * STEP16, 1000, 1, out, 64);
  DAW_TEST_ASSERT(pitches(out, count, (int[]){60, 60, 60, 64}, 4) &&
                      out[4].frame == 7000,
                  "Retrigger Note: the second key starts it over at 7000");
  free(state);
  state = make(type);
  set(type, state, "retrigger", 2);
  set(type, state, "retrigger every", 2); /* a quarter */
  const EV three[] = {ON(0, 60, 0.5f), ON(0, 62, 0.5f), ON(0, 64, 0.5f)};

  count = drive(type, state, three, 3, 8 * STEP16, 1000, 1, out, 64);
  DAW_TEST_ASSERT(
      pitches(out, count, (int[]){60, 62, 64, 60, 60, 62, 64, 60}, 8),
      "Retrigger Beat, every quarter: three keys' pattern "
      "started over on each beat");
  free(state);
  state = make(type);
  set(type, state, "velocity", 1);
  set(type, state, "decay", 250);
  set(type, state, "target", 0);
  const EV event[] = {ON(0, 60, 1.0f)};

  count = drive(type, state, event, 1, 3 * STEP16, 1000, 1, out, 64);
  DAW_TEST_ASSERT(count >= 5 && out[0].ev.velocity == 1.0f &&
                      out[4].ev.velocity == 1.0f / 127.0f,
                  "a velocity decay: from the key's to the target over 250 "
                  "ms (%.3f at 125 ms)",
                  count >= 3 ? (double)out[2].ev.velocity : -1.0);
  free(state);
}

/* --- the other six -------------------------------------------------------- */

static void test_chord(void) {
  const DAW_DEVICE_TYPE *type = &daw_chord_type;
  void *state = make(type);

  set(type, state, "shift 1", 4);
  set(type, state, "shift 2", 7);
  set(type, state, "velocity 2", 50);
  const EV in[] = {ON(10, 60, 0.5f), OFF(500, 60)};
  EV out[64];
  size_t len = drive(type, state, in, 2, 1000, 256, 1, out, 64);

  DAW_TEST_ASSERT(len == 6 && pitches(out, len, (int[]){60, 64, 67}, 3) &&
                      out[2].ev.velocity == 0.25f && out[3].ev.on == 0 &&
                      out[3].frame == 500,
                  "Chord: a major triad from one key (the fifth at 50 %%), "
                  "all three ended with it");
  free(state);
  state = make(type);
  set(type, state, "shift 1", 4);
  set(type, state, "shift 2", 7);
  set(type, state, "strum", 10);
  len = drive(type, state, in, 2, 1000, 256, 1, out, 64);
  DAW_TEST_ASSERT(len == 6 && out[0].frame == 10 && out[1].frame == 250 &&
                      out[2].frame == 490,
                  "strummed 10 ms: low to high, 240 frames apart");
  free(state);
  state = make(type);
  set(type, state, "shift 1", 4);
  set(type, state, "shift 2", 7);
  set(type, state, "strum", 10);
  const EV quick[] = {ON(10, 60, 0.5f), OFF(100, 60)};

  len = drive(type, state, quick, 2, 1000, 256, 1, out, 64);
  DAW_TEST_ASSERT(len == 2 && out[1].ev.on == 0 && out[1].ev.pitch == 60,
                  "let go mid-strum: the notes not played yet never are");
  free(state);
}

static void test_note_length(void) {
  const DAW_DEVICE_TYPE *type = &daw_note_length_type;
  void *state = make(type);
  set(type, state, "length", 100);
  const EV in[] = {ON(0, 60, 0.5f), OFF(100, 60)};
  EV out[16];
  size_t len = drive(type, state, in, 2, 10000, 512, 1, out, 16);

  DAW_TEST_ASSERT(len == 2 && out[1].ev.on == 0 && out[1].frame == 4800,
                  "Note Length 100 ms: the off at 4800, the key's ignored");
  free(state);
  state = make(type);
  set(type, state, "trigger", 1);
  set(type, state, "length", 100);
  const EV up[] = {ON(0, 60, 0.5f), OFF(1000, 60)};

  len = drive(type, state, up, 2, 10000, 512, 1, out, 16);
  DAW_TEST_ASSERT(len == 2 && out[0].ev.on == 1 && out[0].frame == 1000 &&
                      out[1].frame == 5800,
                  "Note Off: played as the key comes up");
  free(state);
}

static void test_pitch(void) {
  const DAW_DEVICE_TYPE *type = &daw_pitch_type;
  void *state = make(type);
  set(type, state, "pitch", 12);
  EV in[] = {ON(0, 60, 0.5f), OFF(500, 60)};
  EV out[16];
  size_t len = drive(type, state, in, 1, 256, 256, 1, out, 16);

  set(type, state, "pitch", 0); /* moved while it's held */
  len += drive(type, state, in + 1, 1, 1000, 256, 1, out + len, 16 - len);
  DAW_TEST_ASSERT(len == 2 && out[0].ev.pitch == 72 && out[1].ev.on == 0 &&
                      out[1].ev.pitch == 72,
                  "Pitch +12: 60 plays 72, its off goes to 72 though the "
                  "knob moved");
  free(state);
  state = make(type);
  set(type, state, "pitch", 12);
  set(type, state, "range", 70);
  const EV hi[] = {ON(0, 65, 0.5f), OFF(10, 65)};

  len = drive(type, state, hi, 2, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(len == 0, "Block: 77 past the range, dropped with its off");
  set(type, state, "mode", 1);
  len = drive(type, state, hi, 2, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(len == 2 && out[0].ev.pitch == 65,
                  "Fold: brought down an octave into it");
  free(state);
  state = make(type);
  const EV stray[] = {OFF(5, 50)};

  len = drive(type, state, stray, 1, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(len == 1 && out[0].ev.on == 0 && out[0].ev.pitch == 50,
                  "an off it never saw the on of goes on as it is");
  free(state);
}

static void test_random(void) {
  const DAW_DEVICE_TYPE *type = &daw_random_type;
  void *state = make(type);
  set(type, state, "chance", 100);
  EV in[16];

  for (int i = 0; i < 8; i++) {
    in[2 * i] = (EV)ON(i * 100, 60, 0.5f);
    in[2 * i + 1] = (EV)OFF(i * 100 + 50, 60);
  }

  EV out[32];
  size_t count = drive(type, state, in, 16, 1000, 256, 1, out, 32);
  int all = count == 16;

  for (size_t i = 0; i < count; i++) {
    all &= out[i].ev.pitch == 72;
  }

  DAW_TEST_ASSERT(all, "Random 100 %%, one choice of 12: always an octave up");
  free(state);
  state = make(type);
  set(type, state, "chance", 50);
  set(type, state, "choices", 3);
  set(type, state, "sign", 2);
  count = drive(type, state, in, 16, 1000, 256, 1, out, 32);
  void *state2 = make(type);

  set(type, state2, "chance", 50);
  set(type, state2, "choices", 3);
  set(type, state2, "sign", 2);
  EV again[32];
  size_t n2 = drive(type, state2, in, 16, 1000, 100, 1, again, 32);
  int moved = 0;

  for (size_t i = 0; i < count; i++) {
    moved += out[i].ev.on == 1 && out[i].ev.pitch != 60;
  }

  DAW_TEST_ASSERT(same(out, count, again, n2) && moved > 0 && moved < 8,
                  "50 %%, three choices either way: some moved (%d of 8), "
                  "the same ones every run",
                  moved);
  free(state);
  free(state2);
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
  const DAW_DEVICE_TYPE *type = &daw_scale_fx_type;
  const DAW_PARAM_INFO *param = &type->params[daw_param_index(type, "scale")];
  int names = param->max == DAW_SCALES - 1;

  for (int i = 0; i < DAW_SCALES && names; i++) {
    names = !strcmp(param->labels[i], daw_scales[i].name) &&
            !strcmp(NAMES[i], daw_scales[i].name);
  }

  DAW_TEST_ASSERT(names, "Scale's list is scale.c's scales");
  void *state = make(type);
  set(type, state, "use current scale", 0);
  const EV in[] = {ON(0, 61, 0.5f), ON(1, 66, 0.5f), ON(2, 60, 0.5f),
                   OFF(10, 61),     OFF(11, 66),     OFF(12, 60)};
  EV out[16];
  size_t len = drive(type, state, in, 6, 256, 256, 1, out, 16);
  const int ok = len == 5 && pitches(out, len, (int[]){60, 65, 60}, 3) &&
                 out[3].ev.on == 0 && out[3].ev.pitch == 65 &&
                 out[4].frame == 12 && out[4].ev.pitch == 60;

  if (!ok) {
    show("scale", out, len);
  }

  DAW_TEST_ASSERT(ok, "C major, nearest: C# and C to C, F# to F; C sounds "
                      "until the last of the two lets go");
  set(type, state, "snap", 1);
  set(type, state, "transpose", 12);
  len = drive(type, state, in, 1, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(len == 1 && out[0].ev.pitch == 74,
                  "up, then an octave: C# to D, 74");
  free(state);
  state = make(type);
  key_root = 2;
  key_scale = daw_scale_find("Minor");
  const EV event[] = {ON(0, 66, 0.5f)}; /* F# out of D minor */

  len = drive(type, state, event, 1, 256, 256, 1, out, 16);
  key_scale = 0;
  DAW_TEST_ASSERT(len == 1 && out[0].ev.pitch == 65,
                  "the song's key (D minor): F# to F");
  free(state);
}

static void test_velocity(void) {
  const DAW_DEVICE_TYPE *type = &daw_velocity_type;
  void *state = make(type);
  const EV in[] = {ON(0, 60, 0.2f), OFF(10, 60), ON(20, 62, 0.9f), OFF(30, 62)};
  EV out[16];
  size_t len = drive(type, state, in, 4, 256, 256, 1, out, 16);

  DAW_TEST_ASSERT(len == 4 && out[0].ev.velocity > 0.1999f &&
                      out[0].ev.velocity < 0.2001f,
                  "Velocity at its defaults: as it came");
  set(type, state, "mode", 2);
  set(type, state, "out hi", 100);
  len = drive(type, state, in, 4, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(len == 4 && out[0].ev.velocity == 100.0f / 127.0f &&
                      out[2].ev.velocity == 100.0f / 127.0f,
                  "Fixed: every note at Out Hi");
  set(type, state, "mode", 1);
  set(type, state, "lowest", 50);
  set(type, state, "range", 77);
  len = drive(type, state, in, 4, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(len == 2 && out[0].ev.pitch == 62,
                  "Gate: 25 under the range, dropped with its off");
  set(type, state, "mode", 0);
  set(type, state, "range", 127);
  set(type, state, "lowest", 1);
  set(type, state, "out hi", 127);
  set(type, state, "drive", 32);
  len = drive(type, state, in, 4, 256, 256, 1, out, 16);
  DAW_TEST_ASSERT(len == 4 && out[0].ev.velocity > 0.35f,
                  "drive 32: softer notes louder (%.3f from 0.2)",
                  (double)out[0].ev.velocity);
  free(state);
}

/* --- notes inside a block (p5) ------------------------------------------- */

static void test_arp_key_inside(void) {
  /* a key just after a step of the map, in a block that began before
   * that step: the pattern starts at the key, not at the step it missed */
  const DAW_DEVICE_TYPE *type = &daw_arp_type;
  const EV in[] = {ON(6014, 60, 0.8f), OFF(20000, 60)};
  EV a[64];
  EV b[64];
  void *state = make(type);
  const size_t count_a = drive(type, state, in, 2, 24000, 1024, 1, a, 64);

  free(state);
  state = make(type);
  const size_t count_b = drive(type, state, in, 2, 24000, 1, 1, b, 64);

  free(state);
  if (!same(a, count_a, b, count_b)) {
    show("1024", a, count_a);
    show("1", b, count_b);
  }

  DAW_TEST_ASSERT(same(a, count_a, b, count_b) && count_a > 0 &&
                      a[0].frame == 6014,
                  "a key at 6014 in a block from 5120 (a 16th at 6000): its "
                  "first step at the key, blocks of 1024 as of 1");
}

/* a draw in [0, `count`) */
static int draw(uint64_t *rng, int count) {
  *rng = *rng * 6364136223846793005ull + 1442695040888963407ull;
  return (int)((*rng >> 33) % (uint64_t)count);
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
    const DAW_DEVICE_TYPE *type = TYPES[(size_t)trial % n_types];
    EV in[8];
    size_t in_count = 0;

    for (int k = 1 + draw(&rng, 4); k > 0; k--) {
      const int64_t beat = draw(&rng, 4) * 3000;
      const int64_t on = beat + draw(&rng, 61);
      const uint8_t pitch = (uint8_t)(48 + draw(&rng, 24));

      in[in_count++] = (EV)ON(on, pitch, 0.8f);
      in[in_count++] = (EV)OFF(on + 2000 + draw(&rng, 9000), pitch);
    }

    for (size_t i = 1; i < in_count; i++) {
      /* by frame */
      for (size_t j = i; j > 0 && in[j - 1].frame > in[j].frame; j--) {
        const EV x = in[j];
        in[j] = in[j - 1];
        in[j - 1] = x;
      }
    }

    float values[64];
    for (uint32_t i = 0; i < type->n_params && i < 64; i++) {
      const DAW_PARAM_INFO *info = &type->params[i];
      values[i] = daw_param_clamp(
          info, info->min + (info->max - info->min) * (float)draw(&rng, 1001) /
                                1000.0f);
    }

    static EV want[1024];
    static EV got[1024];
    size_t n_want = 0;

    for (int b = 0; b < 3; b++) {
      void *state = make(type);
      for (uint32_t i = 0; i < type->n_params && i < 64; i++) {
        type->set_param(state, i, values[i]);
      }

      static const uint32_t BLOCKS[] = {1, 256, 97};
      const size_t len = drive(type, state, in, in_count, 24000, BLOCKS[b], 1,
                               b ? got : want, 1024);

      free(state);
      if (b == 0) {
        n_want = len;
      }

      else if (!same(want, n_want, got, len)) {
        bad = trial;
        printf("  %s, blocks of %u:\n", type->id, BLOCKS[b]);
        show("1", want, n_want);
        show("now", got, len);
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

static size_t log_size(const DAW_SETUP *setup) {
  (void)setup;
  return 1;
}

static void log_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)state, (void)setup, (void)data;
}

static void log_set(void *state, uint32_t i, float value) {
  (void)state, (void)i, (void)value;
}

static size_t n_procs; /* its process() calls */

static void log_process(void *state, const DAW_PROCESS *proc) {
  (void)state;
  n_procs++;

  for (uint32_t i = 0; i < proc->n_notes && n_logged < 4096; i++) {
    logged[n_logged++] =
        (EV){proc->transport->frame + proc->notes[i].offset, proc->notes[i].ev};
  }

  memset(proc->io, 0, (size_t)proc->frames * 2 * sizeof(float));
}

static const DAW_DEVICE_TYPE LOG_TYPE = {.id = "test.log",
                                         .name = "Log",
                                         .role = DAW_ROLE_INSTRUMENT,
                                         .size = log_size,
                                         .init = log_init,
                                         .set_param = log_set,
                                         .process = log_process};

static DAW_DEVICE *log_device(DAW_CHAIN *chain) {
  DAW_DEVICE *voice = daw_chain_add(chain, "utrk.voice");
  voice->type = &LOG_TYPE;
  return voice;
}

/* a MIDI track: an Arpeggiator and the log, a bar of C E G */
static DAW_PROJECT *arp_project(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 8 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);

  daw_chain_add(&track->chain, "daw.arpeggiator");
  log_device(&track->chain);
  DAW_CLIP *clip = daw_clip_add(track, 0, 8 * DAW_PPQN);

  daw_clip_note(clip, 0, 4 * DAW_PPQN, 60, 0.8f);
  daw_clip_note(clip, 0, 4 * DAW_PPQN, 64, 0.8f);
  daw_clip_note(clip, 0, 4 * DAW_PPQN, 67, 0.8f);

  return project;
}

static size_t render_log(const DAW_PROJECT *project, size_t block, EV *out) {
  char err[128];
  DAW_RENDER render;

  n_logged = 0;
  if (!daw_render_open(&render, project, 0, err, sizeof err)) {
    printf("  render: %s\n", err);
    return 0;
  }

  render.cut = 1; /* blocks end where the calls' frames do */
  float buf[DAW_MAX_BLOCK * 2];

  while (daw_render_next(&render, buf, block) > 0) {
  }

  daw_render_close(&render);
  memcpy(out, logged, n_logged * sizeof(EV));
  return n_logged;
}

static void test_plan_arp(void) {
  DAW_PROJECT *project = arp_project();
  static EV a[4096];
  static EV b[4096];
  size_t count_a = render_log(project, DAW_MAX_BLOCK, a);
  size_t count_b = render_log(project, 300, b);
  int on16 = count_a == 32;

  for (size_t i = 0; i < count_a && on16; i += 2) {
    static const int UP[] = {60, 64, 67};
    on16 = a[i].ev.on == 1 && a[i].frame == (int64_t)(i / 2) * STEP16 &&
           a[i].ev.pitch == UP[(i / 2) % 3] && a[i + 1].ev.on == 0;
  }

  if (!on16) {
    show("render", a, count_a);
  }

  DAW_TEST_ASSERT(on16, "rendered: a bar of C E G as 16 sixteenths, Up, to "
                        "the instrument at their frames");
  DAW_TEST_ASSERT(same(a, count_a, b, count_b),
                  "the render's blocks (1024, 300): the same frames");
  /* the engine, its realtime side guarded */
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);
  n_logged = 0;
  int ok = daw_engine_install(engine, project, err, sizeof err);
  daw_engine_play(engine);
  float buf[333 * 2];
  const int before = atomic_load(&daw_rt_violations);

  for (int64_t frame = 0; ok && frame < 8 * 24000; frame += 333) {
    daw_rt_guarded = 1;
    daw_engine_process(engine, buf, 333);
    daw_rt_guarded = 0;
  }

  daw_engine_free(engine);
  DAW_TEST_ASSERT(ok && same(a, count_a, logged, n_logged),
                  "played by the engine, 333 frames a cycle: the render's "
                  "events");
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "the MIDI stage never allocated or locked");
  daw_project_free(project);
}

/* p5: a part's notes at their frames inside one process, not a process
 * ending at each -- the render's and the engine's; past 64 of them in
 * one, a cut where the next frame starts */
static void test_plan_inside(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 4 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  log_device(&track->chain);
  DAW_CLIP *clip = daw_clip_add(track, 0, 4 * DAW_PPQN);

  /* a played part: 40 notes off the grid (a tick is 12.5 frames) */
  for (int k = 0; k < 40; k++) {
    daw_clip_note(clip, 3 + k * 37 + (k % 3), 20, (uint8_t)(48 + k % 24), 0.8f);
  }

  /* then 100 at a tick each: more than 64 in a block of 1024 */
  for (int k = 0; k < 100; k++) {
    daw_clip_note(clip, 2 * DAW_PPQN + k, 1, (uint8_t)(40 + k % 60), 0.8f);
  }

  static EV want[4096];
  static EV got[4096];
  /* blocks of 1 frame: every note at a process's start */
  const size_t n_want = render_log(project, 1, want);
  n_procs = 0;
  const size_t len = render_log(project, 256, got);
  const size_t total = (size_t)(4 * 24000);

  DAW_TEST_ASSERT(same(want, n_want, got, len) && len == 280,
                  "rendered in blocks of 256: each note at its frame (%zu of "
                  "280)",
                  len);
  DAW_TEST_ASSERT(n_procs == total / 256,
                  "a process a block, none cut at a note (%zu for %zu)",
                  n_procs, total / 256);
  n_procs = 0;
  const size_t n_big = render_log(project, DAW_MAX_BLOCK, got);
  const size_t blocks = (total + DAW_MAX_BLOCK - 1) / DAW_MAX_BLOCK;
  DAW_TEST_ASSERT(same(want, n_want, got, n_big) && n_procs > blocks &&
                      n_procs <= blocks + 4,
                  "blocks of %d: the same notes, the 100 a tick apart cut "
                  "once or so past 64 (%zu processes)",
                  DAW_MAX_BLOCK, n_procs);
  /* the engine, its realtime side guarded */
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);
  n_logged = 0;
  int ok = daw_engine_install(engine, project, err, sizeof err);
  daw_engine_play(engine);
  float buf[200 * 2];
  const int before = atomic_load(&daw_rt_violations);

  n_procs = 0;
  for (int64_t frame = 0; ok && frame < (int64_t)total; frame += 200) {
    daw_rt_guarded = 1;
    daw_engine_process(engine, buf, 200);
    daw_rt_guarded = 0;
  }

  const size_t engine_procs = n_procs;
  daw_engine_free(engine);
  DAW_TEST_ASSERT(ok && same(want, n_want, logged, n_logged),
                  "played by the engine, 200 frames a cycle: the same "
                  "frames");
  DAW_TEST_ASSERT(engine_procs == total / 200,
                  "a process a cycle (%zu for %zu)", engine_procs, total / 200);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked");
  daw_project_free(project);
}

static void test_plan_rack(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 4 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&track->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *low_chain = daw_rack_add_chain(rack, "low");

  low_chain->key_lo = 0;
  low_chain->key_hi = 63;
  daw_device_set(daw_chain_add(low_chain, "daw.pitch"), "pitch", 12);
  log_device(low_chain);
  DAW_CLIP *clip = daw_clip_add(track, 0, 4 * DAW_PPQN);

  daw_clip_note(clip, 0, DAW_PPQN, 60, 0.8f);
  daw_clip_note(clip, 0, DAW_PPQN, 70, 0.8f);
  static EV events[64];
  size_t len = render_log(project, DAW_MAX_BLOCK, events);

  DAW_TEST_ASSERT(len == 2 && events[0].ev.pitch == 72 &&
                      events[1].ev.on == 0 && events[1].ev.pitch == 72 &&
                      events[1].frame == 24000,
                  "a rack chain's zone (0..63) before its Pitch: 60 in, "
                  "played as 72; 70 kept out");
  daw_project_free(project);
}

/* a MIDI Effect Rack (d11b): a chain transposing, an empty one passing,
 * their notes merged into the log; a chain muted live (its ons gone, an
 * off still through), the selector, a zone; grouped from a MIDI effect */
static void test_midi_rack(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 4 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&track->chain, DAW_MIDI_RACK);
  DAW_CHAIN *up_chain = daw_rack_add_chain(rack, "up");

  daw_device_set(daw_chain_add(up_chain, "daw.pitch"), "pitch", 12);
  daw_rack_add_chain(rack, "dry");
  log_device(&track->chain);
  char err[128];
  DAW_PLAN *plan = daw_plan_build(project, NULL, err, sizeof err);
  DAW_TEMPO_MAP tempo_map;
  daw_tempo_map_init(&tempo_map, daw_tempo_bpm(120000, RATE));

  DAW_TRANSPORT transport;
  float buf[256 * 2];
  int64_t at = 0;
#define BLOCK()                                                                \
  do {                                                                         \
    daw_transport_at(&transport, &tempo_map, RATE, at, 1);                     \
    daw_plan_process(plan, buf, 256, &transport);                              \
    at += 256;                                                                 \
  } while (0)
  n_logged = 0;
  daw_plan_note(plan, 0, &(DAW_NOTE_EVENT){1, 60, 0.5f, 0});
  BLOCK();
  int got[8];
  const int both =
      ons(logged, n_logged, got, 8) == 2 &&
      ((got[0] == 72 && got[1] == 60) || (got[0] == 60 && got[1] == 72));
  DAW_TEST_ASSERT(plan && both,
                  "a Note FX Rack: the transposing chain's 72 and the "
                  "empty chain's 60, merged into the instrument");
  const DAW_PLAN_CHAIN mute = {1.0f, 0.0f, 1, 0};

  daw_plan_chain(plan, rack->id, 0, &mute);
  daw_plan_note(plan, 0, &(DAW_NOTE_EVENT){0, 60, 0.0f, 0});
  daw_plan_note(plan, 0, &(DAW_NOTE_EVENT){1, 62, 0.5f, 0});
  n_logged = 0;
  BLOCK();
  int offs72 = 0;
  int on74 = 0;
  int on62 = 0;

  for (size_t i = 0; i < n_logged; i++) {
    offs72 += logged[i].ev.on == 0 && logged[i].ev.pitch == 72;
    on74 += logged[i].ev.on == 1 && logged[i].ev.pitch == 74;
    on62 += logged[i].ev.on == 1 && logged[i].ev.pitch == 62;
  }

  DAW_TEST_ASSERT(offs72 == 1 && on74 == 0 && on62 == 1,
                  "its first chain muted while it plays: no 74, the held "
                  "72 still let go");
  daw_plan_free(plan);
  /* the selector: chain 1 answers 64..127 only */
  rack->chains[1]->sel_lo = 64;
  rack->params[DAW_RACK_SELECTOR] = 0;
  rack->chains[0]->key_lo = 0;
  rack->chains[0]->key_hi = 59;
  plan = daw_plan_build(project, NULL, err, sizeof err);
  n_logged = 0;
  daw_plan_note(plan, 0, &(DAW_NOTE_EVENT){1, 50, 0.5f, 0});
  daw_plan_note(plan, 0, &(DAW_NOTE_EVENT){1, 60, 0.5f, 0});
  BLOCK();
  const int zoned = ons(logged, n_logged, got, 8) == 1 && got[0] == 62;

  daw_plan_param(plan, rack->id, DAW_RACK_SELECTOR, 100);
  daw_plan_note(plan, 0, &(DAW_NOTE_EVENT){1, 61, 0.5f, 0});
  n_logged = 0;
  BLOCK();
  const int sel = ons(logged, n_logged, got, 8) == 1 && got[0] == 61;

  DAW_TEST_ASSERT(zoned && sel,
                  "the zones: 50 up an octave (chain 1 keys 0..59), 60 "
                  "nowhere (chain 2 off the selector); the selector at 100: "
                  "61 through chain 2 alone");
#undef BLOCK
  daw_plan_free(plan);
  daw_tempo_map_fini(&tempo_map);
  daw_chain_insert(&track->chain, 1, "daw.arpeggiator");
  DAW_DEVICE *device = daw_chain_group(&track->chain, 1);

  DAW_TEST_ASSERT(device && !strcmp(device->type->id, DAW_MIDI_RACK) &&
                      device->n_chains == 1 &&
                      device->chains[0]->devices[0]->type == &daw_arp_type,
                  "an Arpeggiator grouped (ctrl+G): into a Note FX Rack");
  daw_chain_remove(&track->chain, 2); /* the log: not a type a project names */
  char *text = daw_project_text(project, NULL, err, sizeof err);
  char warn[256];
  DAW_PROJECT *reloaded =
      text
          ? daw_project_parse(text, NULL, 0, err, sizeof err, warn, sizeof warn)
          : NULL;

  DAW_TEST_ASSERT(
      reloaded && reloaded->tracks[0]->chain.n_devices == 2 &&
          !strcmp(reloaded->tracks[0]->chain.devices[0]->type->id,
                  DAW_MIDI_RACK) &&
          reloaded->tracks[0]->chain.devices[0]->n_chains == 2 &&
          reloaded->tracks[0]->chain.devices[0]->chains[0]->key_hi == 59,
      "saved and read back: the rack, its chains, a zone");
  free(text);
  daw_project_free(reloaded);
  daw_project_free(project);
}

static void test_plan_gone(void) {
  DAW_PROJECT *project = arp_project();
  char err[128];
  DAW_PLAN *a = daw_plan_build(project, NULL, err, sizeof err);
  DAW_TEMPO_MAP tempo_map;
  daw_tempo_map_init(&tempo_map, daw_tempo_bpm(120000, RATE));

  DAW_TRANSPORT transport;
  daw_transport_at(&transport, &tempo_map, RATE, 0, 1);

  float buf[512 * 2];
  n_logged = 0;
  daw_plan_note(a, 0, &(DAW_NOTE_EVENT){1, 60, 0.8f, 0});
  daw_plan_process(a, buf, 512, &transport);
  const int on = n_logged == 1 && logged[0].ev.on == 1;
  daw_chain_remove(&project->tracks[0]->chain, 0);
  DAW_PLAN *b = daw_plan_build(project, a, err, sizeof err);

  daw_plan_start(b);
  daw_transport_at(&transport, &tempo_map, RATE, 512, 1);
  daw_plan_process(b, buf, 512, &transport);
  DAW_TEST_ASSERT(on && b && n_logged == 2 && logged[1].ev.on == DAW_NOTE_CHOKE,
                  "the Arpeggiator taken out with a note held: its "
                  "instrument stopped with the next plan's first block");
  daw_plan_free(a);
  daw_plan_free(b);
  daw_tempo_map_fini(&tempo_map);
  daw_project_free(project);
}

static void test_saved(void) {
  DAW_PROJECT *project = arp_project();
  DAW_DEVICE *arp = project->tracks[0]->chain.devices[0];

  daw_device_set(arp, "style", 6);
  daw_device_set(arp, "rate", 3);
  daw_device_set(arp, "gate", 120);
  DAW_CHAIN *chain = &project->tracks[0]->chain;

  daw_chain_remove(chain, 1); /* the log: not a type a project names */
  daw_chain_add(chain, "daw.chord");
  daw_chain_add(chain, "daw.synth");
  char err[256];
  char warn[512];
  char *text = daw_project_text(project, NULL, err, sizeof err);
  DAW_PROJECT *reloaded =
      text
          ? daw_project_parse(text, NULL, 0, err, sizeof err, warn, sizeof warn)
          : NULL;
  const DAW_CHAIN *other_chain =
      reloaded && reloaded->n_tracks ? &reloaded->tracks[0]->chain : NULL;

  DAW_TEST_ASSERT(other_chain && other_chain->n_devices == 3 &&
                      other_chain->devices[0]->type == &daw_arp_type &&
                      other_chain->devices[0]->params[0] == 6 &&
                      other_chain->devices[0]->params[5] == 3 &&
                      other_chain->devices[0]->params[7] == 120 &&
                      other_chain->devices[1]->type == &daw_chord_type,
                  "saved and read back: the Arpeggiator's style, rate, "
                  "gate; the Chord after it");
  free(text);
  daw_project_free(reloaded);
  daw_project_free(project);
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

  DAW_ARP_STEP step[64];
  const size_t len = daw_arp_pattern(params, RATE, 8.0, step, 64);

  DAW_TEST_ASSERT(len == 32 && step[0].pitch == 60 && step[1].pitch == 64 &&
                      step[3].pitch == 71 && step[4].pitch == 60 &&
                      fabs(step[1].beat - 0.25) < 1e-6 &&
                      fabs(step[1].length - 0.125) < 1e-6 &&
                      fabsf(step[0].velocity - 0.8f) < 1e-6f,
                  "Up at 1/16: %zu notes, C E G B, a quarter beat apart, "
                  "half of it long",
                  len);
  params[steps] = 1;
  const size_t count = daw_arp_pattern(params, RATE, 8.0, step, 64);

  DAW_TEST_ASSERT(count == 32 && step[4].pitch == 72 && step[7].pitch == 83 &&
                      step[8].pitch == 60,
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
