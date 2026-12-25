/* MIDI going out (m4a): the events into MIDI 1.0's bytes, the MIDI Out
 * device (its order at a frame, its channel, what it holds), and the
 * engine's way out -- a clip's notes and controllers at their frames held
 * back by the latency, a stop's offs, a MIDI Out taken out while its note
 * sounds, a track with one never played ahead; the engine's part under
 * rt_guard. */

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/engine.h"
#include "engine/midi.h"
#include "engine/midifx/midifx.h"
#include "engine/plan/plan.h"
#include "import/project.h"
#include "io/export.h"
#include "rt_guard.h"
#include "ui/inputs.h"

#define RATE 48000
#define BEAT DAW_PPQN
#define CYCLE 512

static int is(const DAW_MIDI_MSG *msg, uint8_t len, uint8_t a, uint8_t b,
              uint8_t c) {
  return msg->len == len && msg->b[0] == a && (len < 2 || msg->b[1] == b) &&
         (len < 3 || msg->b[2] == c);
}

static void test_bytes(void) {
  DAW_MIDI_MSG msgs[DAW_MIDI_MSGS];
  DAW_NOTE_EVENT on = {1, 60, 100 / 127.0f, 7};

  DAW_TEST_ASSERT(daw_midi_note_bytes(&on, 1, msgs) == 1 &&
                      is(msgs, 3, 0x91, 60, 100),
                  "a note on: 91 3c 64");
  on.velocity = 0.0f;
  DAW_TEST_ASSERT(daw_midi_note_bytes(&on, 0, msgs) == 1 &&
                      is(msgs, 3, 0x90, 60, 1),
                  "an on at velocity 0 goes at 1 (0 would be an off)");
  const DAW_NOTE_EVENT off = {0, 61, 0.0f, 0};
  DAW_TEST_ASSERT(daw_midi_note_bytes(&off, 15, msgs) == 1 &&
                      is(msgs, 3, 0x8f, 61, 64),
                  "an off with no velocity: 8f 3d 40 (the spec's 64)");
  const DAW_NOTE_EVENT choke = {DAW_NOTE_CHOKE, 0, 0.0f, 0};
  DAW_TEST_ASSERT(daw_midi_note_bytes(&choke, 0, msgs) == 0,
                  "a choke: nothing");

  DAW_CTL_EVENT event = {
      .kind = DAW_EV_CC, .channel = 9, .number = 74, .value = 0.5f};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&event, 2, msgs) == 1 &&
                      is(msgs, 3, 0xb2, 74, 64),
                  "a CC on the channel given (its own ignored): b2 4a 40");
  event = (DAW_CTL_EVENT){
      .kind = DAW_EV_CC14, .number = 1, .value = 1000 / 16383.0f};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&event, 0, msgs) == 2 &&
                      is(&msgs[0], 3, 0xb0, 1, 1000 >> 7) &&
                      is(&msgs[1], 3, 0xb0, 33, 1000 & 0x7f),
                  "a 14-bit CC: its MSB, then its LSB on number + 32");
  event = (DAW_CTL_EVENT){
      .kind = DAW_EV_NRPN, .number = 300, .value = 5000 / 16383.0f};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&event, 0, msgs) == 4 &&
                      is(&msgs[0], 3, 0xb0, 99, 300 >> 7) &&
                      is(&msgs[1], 3, 0xb0, 98, 300 & 0x7f) &&
                      is(&msgs[2], 3, 0xb0, 6, 5000 >> 7) &&
                      is(&msgs[3], 3, 0xb0, 38, 5000 & 0x7f),
                  "an NRPN: 99, 98, then the data entry 6, 38");
  event.kind = DAW_EV_RPN;
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&event, 0, msgs) == 4 &&
                      is(&msgs[0], 3, 0xb0, 101, 300 >> 7) &&
                      is(&msgs[1], 3, 0xb0, 100, 300 & 0x7f),
                  "an RPN: 101, 100 first");
  const float bends[] = {-1.0f, 0.0f, 1.0f, 0.5f};
  const int raw[] = {0, 8192, 16383, 12288};

  for (int i = 0; i < 4; i++) {
    event = (DAW_CTL_EVENT){.kind = DAW_EV_BEND, .value = bends[i]};
    DAW_TEST_ASSERT(daw_midi_ctl_bytes(&event, 3, msgs) == 1 &&
                        is(msgs, 3, 0xe3, raw[i] & 0x7f, raw[i] >> 7),
                    "a bend of %.1f: %d", (double)bends[i], raw[i]);
  }

  /* the decoder reads it back */
  uint8_t status = 0;
  DAW_MIDI_EVENT back;

  event = (DAW_CTL_EVENT){.kind = DAW_EV_BEND, .value = -0.25f};
  daw_midi_ctl_bytes(&event, 0, msgs);
  DAW_TEST_ASSERT(
      daw_midi_from_bytes(msgs->b, msgs->len, 0, &status, &back, 1) == 1 &&
          back.kind == DAW_MIDI_BEND && back.value == -0.25f,
      "a bend decodes to what it was (%f)", (double)back.value);
  event = (DAW_CTL_EVENT){.kind = DAW_EV_PRESSURE, .value = 1.0f};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&event, 4, msgs) == 1 &&
                      is(msgs, 2, 0xd4, 127, 0),
                  "channel pressure: two bytes");
  event = (DAW_CTL_EVENT){
      .kind = DAW_EV_POLY_PRESSURE, .number = 64, .value = 0.0f};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&event, 0, msgs) == 1 &&
                      is(msgs, 3, 0xa0, 64, 0),
                  "poly pressure: its key");
  event = (DAW_CTL_EVENT){
      .kind = DAW_EV_PROGRAM, .number = 5, .id = DAW_EV_NO_BANK};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&event, 0, msgs) == 1 &&
                      is(msgs, 2, 0xc0, 5, 0),
                  "a program with no bank: the change alone");
  event.id = 2 << 7 | 3;
  DAW_TEST_ASSERT(
      daw_midi_ctl_bytes(&event, 0, msgs) == 3 && is(&msgs[0], 3, 0xb0, 0, 2) &&
          is(&msgs[1], 3, 0xb0, 32, 3) && is(&msgs[2], 2, 0xc0, 5, 0),
      "a program with a bank: CC 0, CC 32, then the change");
  event = (DAW_CTL_EVENT){.kind = DAW_EV_SYSEX};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&event, 0, msgs) == 0,
                  "a SysEx: not yet (m5)");
  event = (DAW_CTL_EVENT){.kind = DAW_EV_CC, .number = 6, .value = 1.0f};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&event, 1, msgs) == 3 &&
                      is(&msgs[0], 3, 0xb1, 101, 127) &&
                      is(&msgs[1], 3, 0xb1, 100, 127) &&
                      is(&msgs[2], 3, 0xb1, 6, 127),
                  "a data entry CC of its own: the null RPN first");
}

/* RPN / NRPN coming in (midi.h's DAW_MIDI_PARAM): the number CCs taken,
 * the data entry the parameter's value */
static void test_params_in(void) {
  DAW_MIDI_PARAM midi_param = {0};
  DAW_CTL_EVENT event = {0};

  DAW_TEST_ASSERT(
      daw_midi_param_in(&midi_param, 6, 64, &event) == DAW_MIDI_PARAM_CC &&
          daw_midi_param_in(&midi_param, 74, 1, &event) == DAW_MIDI_PARAM_CC,
      "none selected: a data entry, CC 74 are CCs");
  DAW_TEST_ASSERT(
      daw_midi_param_in(&midi_param, 99, 9, &event) == DAW_MIDI_PARAM_TAKEN &&
          daw_midi_param_in(&midi_param, 98, 82, &event) ==
              DAW_MIDI_PARAM_TAKEN &&
          daw_midi_param_in(&midi_param, 6, 64, &event) ==
              DAW_MIDI_PARAM_EVENT &&
          event.kind == DAW_EV_NRPN && event.number == (9 << 7 | 82) &&
          event.value == (float)(64 << 7) / 16383.0f,
      "NRPN 9:82 (1234), an MSB of 64: 8192 (%u)", event.number);
  DAW_TEST_ASSERT(daw_midi_param_in(&midi_param, 38, 5, &event) ==
                          DAW_MIDI_PARAM_EVENT &&
                      event.value == (float)(64 << 7 | 5) / 16383.0f,
                  "its LSB after it: the whole value");
  daw_midi_param_in(&midi_param, 101, 0, &event);
  daw_midi_param_in(&midi_param, 100, 0, &event);
  DAW_TEST_ASSERT(daw_midi_param_in(&midi_param, 6, 12, &event) ==
                          DAW_MIDI_PARAM_EVENT &&
                      event.kind == DAW_EV_RPN && event.number == 0 &&
                      event.value == (float)(12 << 7) / 16383.0f,
                  "RPN 0 (the bend range) of 12: the last selected");
  daw_midi_param_in(&midi_param, 101, 127, &event);
  daw_midi_param_in(&midi_param, 100, 127, &event);
  DAW_TEST_ASSERT(
      daw_midi_param_in(&midi_param, 6, 12, &event) == DAW_MIDI_PARAM_CC &&
          daw_midi_param_in(&midi_param, 96, 0, &event) == DAW_MIDI_PARAM_CC,
      "the null RPN: a data entry a CC again; increment a CC");
  /* what goes out comes back */
  const DAW_CTL_EVENT out = {
      .kind = DAW_EV_NRPN, .number = 16000, .value = 9999 / 16383.0f};
  DAW_MIDI_MSG msgs[DAW_MIDI_MSGS];
  const size_t bytes = daw_midi_ctl_bytes(&out, 0, msgs);
  DAW_MIDI_PARAM q = {0};
  int row = DAW_MIDI_PARAM_CC;

  for (size_t i = 0; i < bytes; i++) {
    row = daw_midi_param_in(&q, msgs[i].b[1], msgs[i].b[2], &event);
  }

  DAW_TEST_ASSERT(row == DAW_MIDI_PARAM_EVENT && event.kind == DAW_EV_NRPN &&
                      event.number == 16000 && event.value == out.value,
                  "an NRPN sent reads back as itself");
}

/* --- the device ---------------------------------------------------------- */

typedef struct {
  _Alignas(16) unsigned char st[4096];
  DAW_MIDI_OUT_AT at[64];
  DAW_MIDI_OUT out;
  DAW_NOTE_AT passed[64];
  DAW_NOTES notes;
} RIG;

static void rig_init(RIG *rig, float channel) {
  memset(rig, 0, sizeof *rig);
  const DAW_DEVICE_TYPE *type = &daw_midi_out_type;
  const DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, type, NULL, NULL};

  DAW_TEST_ASSERT(type->size(&setup) <= sizeof rig->st,
                  "its state fits the rig");
  type->init(rig->st, &setup, NULL);
  type->set_param(rig->st, 0, channel);
  type->set_param(rig->st, 1, 0.0f);
}

static void rig_run(RIG *rig, const DAW_NOTE_AT *note_at, uint32_t number,
                    const DAW_CTL_AT *ctl_at, uint32_t nc,
                    const DAW_PARAM_AT *param_at, uint32_t param_count) {
  rig->out = (DAW_MIDI_OUT){rig->at, 0, 64, 0};
  rig->notes = (DAW_NOTES){rig->passed, 0, 64};
  const DAW_PROCESS proc = {.frames = 256,
                            .notes = note_at,
                            .n_notes = number,
                            .params = param_at,
                            .n_params = param_count,
                            .notes_out = &rig->notes,
                            .ctls = ctl_at,
                            .n_ctls = nc,
                            .midi_out = &rig->out};

  daw_midi_out_type.process(rig->st, &proc);
}

static int sent(const RIG *rig, uint32_t i, uint32_t offset, uint8_t a,
                uint8_t b, uint8_t c) {
  return i < rig->out.n && rig->at[i].offset == offset &&
         rig->at[i].b[0] == a && rig->at[i].b[1] == b && rig->at[i].b[2] == c;
}

static void test_device(void) {
  RIG rig;
  rig_init(&rig, 2.0f);

  /* touching: 60's off and 62's on at 100 -- the on first as given;
   * overlapping: 64's on at 150 before 62's off at 200 (a slide) */
  const DAW_NOTE_AT notes[] = {{0, {1, 60, 1.0f, 1}},
                               {100, {1, 62, 1.0f, 2}},
                               {100, {0, 60, 0.0f, 1}},
                               {150, {1, 64, 1.0f, 3}},
                               {200, {0, 62, 0.0f, 2}}};
  const DAW_CTL_AT ctl_at[] = {
      {100, {.kind = DAW_EV_CC, .channel = 5, .number = 7, .value = 1.0f}}};

  rig_run(&rig, notes, 5, ctl_at, 1, NULL, 0);
  DAW_TEST_ASSERT(rig.out.n == 6 && sent(&rig, 0, 0, 0x91, 60, 127) &&
                      sent(&rig, 1, 100, 0xb1, 7, 127) &&
                      sent(&rig, 2, 100, 0x81, 60, 64) &&
                      sent(&rig, 3, 100, 0x91, 62, 127) &&
                      sent(&rig, 4, 150, 0x91, 64, 127) &&
                      sent(&rig, 5, 200, 0x81, 62, 64),
                  "at a frame: the controller, the off, then the on; an "
                  "overlap kept as it came (%u sent)",
                  rig.out.n);
  DAW_TEST_ASSERT(rig.notes.n == 5 && rig.passed[1].ev.pitch == 62 &&
                      rig.passed[2].ev.pitch == 60,
                  "its notes passed on as they came");
  /* channel 2 -> 5 with 64 held: 64 ended on channel 2 first */
  const DAW_PARAM_AT param_at[] = {{10, 0, 5.0f}};
  const DAW_NOTE_AT n2[] = {{20, {0, 64, 0.0f, 3}}, {30, {0, 50, 0.0f, 9}}};

  rig_run(&rig, n2, 2, NULL, 0, param_at, 1);
  DAW_TEST_ASSERT(rig.out.n == 1 && sent(&rig, 0, 10, 0x81, 64, 64),
                  "a channel moved ends what it held on the old one; an off "
                  "it never sent the on of stays (%u sent)",
                  rig.out.n);
  const DAW_NOTE_AT n3[] = {{0, {1, 40, 0.5f, 4}},
                            {0, {1, 41, 0.5f, 5}},
                            {9, {DAW_NOTE_CHOKE, 0, 0.0f, 0}}};

  rig_run(&rig, n3, 3, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(rig.out.n == 4 && sent(&rig, 0, 0, 0x94, 40, 64) &&
                      sent(&rig, 2, 9, 0x84, 40, 64) &&
                      sent(&rig, 3, 9, 0x84, 41, 64),
                  "a choke ends every note it holds, on its channel now");
  /* full: counted, not overrun */
  DAW_NOTE_AT many[80];

  for (int i = 0; i < 80; i++) {
    many[i] = (DAW_NOTE_AT){(uint32_t)i, {1, (uint8_t)i, 1.0f, 0}};
  }

  rig_run(&rig, many, 80, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(rig.out.n == 64 && rig.out.dropped == 16,
                  "past its room: dropped and counted");
}

/* m7 e5b: MPE out -- the rig's sends against what's expected, in order */
typedef struct {
  uint32_t offset;
  uint8_t b[3];
} WANT;

static int sends(const RIG *rig, const WANT *w, uint32_t count) {
  if (rig->out.n != count) {
    fprintf(stderr, "  %u sent, %u wanted\n", rig->out.n, count);
    return 0;
  }

  for (uint32_t i = 0; i < count; i++) {
    if (!sent(rig, i, w[i].offset, w[i].b[0], w[i].b[1], w[i].b[2])) {
      fprintf(stderr, "  %u: %u %02x %02x %02x, wanted %u %02x %02x %02x\n", i,
              rig->at[i].offset, rig->at[i].b[0], rig->at[i].b[1],
              rig->at[i].b[2], w[i].offset, w[i].b[0], w[i].b[1], w[i].b[2]);
      return 0;
    }
  }

  return 1;
}

static DAW_CTL_AT expr(uint32_t offset, uint32_t id, int dim, float value) {
  return (DAW_CTL_AT){
      offset,
      {.kind = DAW_EV_EXPR, .number = (uint16_t)dim, .id = id, .value = value}};
}

static void test_mpe(void) {
  RIG rig;
  rig_init(&rig, 2.0f);
  daw_midi_out_type.set_param(rig.st, 2, 1.0f);  /* lower */
  daw_midi_out_type.set_param(rig.st, 3, 3.0f);  /* three note channels */
  daw_midi_out_type.set_param(rig.st, 4, 48.0f); /* MPE's bend range */
  const DAW_NOTE_AT notes[] = {
      {0, {1, 60, 1.0f, 1}},   {0, {1, 64, 1.0f, 2}},
      {150, {0, 60, 0.5f, 1}}, {200, {1, 67, 1.0f, 3}},
      {210, {1, 69, 1.0f, 4}}, {220, {1, 71, 1.0f, 5}}};
  const DAW_CTL_AT ctls[] = {
      expr(0, 1, DAW_EXPR_PITCH, 12.0f),
      expr(0, 1, DAW_EXPR_PRESSURE, 0.5f),
      expr(100, 1, DAW_EXPR_PITCH, 24.0f),
      {100, {.kind = DAW_EV_CC, .number = 7, .value = 1.0f}},
      expr(100, 9, DAW_EXPR_PITCH, 3.0f), /* no such note */
  };
  rig_run(&rig, notes, 6, ctls, 5, NULL, 0);
  const WANT w[] = {
      /* the configuration: 3 note channels on master 1, their bend 48 */
      {0, {0xb0, 101, 0}},
      {0, {0xb0, 100, 6}},
      {0, {0xb0, 6, 3}},
      {0, {0xb0, 101, 127}},
      {0, {0xb0, 100, 127}},
      {0, {0xb1, 101, 0}},
      {0, {0xb1, 100, 0}},
      {0, {0xb1, 6, 48}},
      {0, {0xb1, 38, 0}},
      {0, {0xb1, 101, 127}},
      {0, {0xb1, 100, 127}},
      /* 60 on channel 2 at +12 (a quarter of 48) and half pressure */
      {0, {0xe1, 0, 0x50}},
      {0, {0xd1, 64, 0}},
      {0, {0xb1, 74, 0}},
      {0, {0x91, 60, 127}},
      /* 64 on channel 3, at rest */
      {0, {0xe2, 0, 0x40}},
      {0, {0xd2, 0, 0}},
      {0, {0xb2, 74, 0}},
      {0, {0x92, 64, 127}},
      /* the controller on the master, then 60's bend to +24 */
      {100, {0xb0, 7, 127}},
      {100, {0xe1, 0, 0x60}},
      {150, {0x81, 60, 64}},
      /* 67 on the channel never used, 69 on the one freed (put back to
       * rest: its timbre's already there), 71 on the busy one given its
       * note longest ago (at rest: nothing to send) */
      {200, {0xe3, 0, 0x40}},
      {200, {0xd3, 0, 0}},
      {200, {0xb3, 74, 0}},
      {200, {0x93, 67, 127}},
      {210, {0xe1, 0, 0x40}},
      {210, {0xd1, 0, 0}},
      {210, {0x91, 69, 127}},
      {220, {0x92, 71, 127}},
  };

  DAW_TEST_ASSERT(sends(&rig, w, sizeof w / sizeof w[0]),
                  "MPE: the configuration, each note on a channel of its own "
                  "with its start before its on, its curve there, the "
                  "controllers on the master channel");
  DAW_TEST_ASSERT(rig.notes.n == 6, "its notes passed on as they came");
  /* a choke ends the four held, each on its channel; the zone off says so */
  const DAW_NOTE_AT n2[] = {{0, {DAW_NOTE_CHOKE, 0, 0.0f, 0}},
                            {20, {1, 60, 1.0f, 6}}};
  const DAW_PARAM_AT param_at[] = {{10, 2, 0.0f}};
  rig_run(&rig, n2, 2, NULL, 0, param_at, 1);
  int offs = 0;

  for (uint32_t i = 0; i < 4 && i < rig.out.n; i++) {
    offs += rig.at[i].offset == 0 && (rig.at[i].b[0] & 0xf0) == 0x80;
  }

  const WANT w2[] = {{10, {0xb0, 101, 0}},   {10, {0xb0, 100, 6}},
                     {10, {0xb0, 6, 0}},     {10, {0xb0, 101, 127}},
                     {10, {0xb0, 100, 127}}, {20, {0x91, 60, 127}}};
  RIG tail = rig;

  tail.out.n = rig.out.n >= 4 ? rig.out.n - 4 : 0;
  memmove(tail.at, rig.at + 4, tail.out.n * sizeof rig.at[0]);
  DAW_TEST_ASSERT(offs == 4 && sends(&tail, w2, sizeof w2 / sizeof w2[0]),
                  "a choke ends every note on its own channel; MPE off: "
                  "the zone's note channels 0, then the channel again");
  /* a chord's copies share their source's id: each bends, each off its
   * own */
  RIG c2;
  rig_init(&c2, 1.0f);
  daw_midi_out_type.set_param(c2.st, 2, 1.0f);
  const DAW_NOTE_AT ch[] = {
      {0, {1, 60, 1.0f, 7}}, {0, {1, 64, 1.0f, 7}}, {50, {0, 64, 0.0f, 7}}};
  const DAW_CTL_AT cc[] = {expr(20, 7, DAW_EXPR_PITCH, 12.0f)};
  rig_run(&c2, ch, 3, cc, 1, NULL, 0);
  int bent = 0;
  int off64 = 0;

  for (uint32_t i = 0; i < c2.out.n; i++) {
    bent += c2.at[i].offset == 20 && (c2.at[i].b[0] & 0xf0) == 0xe0 &&
            c2.at[i].b[2] == 0x50;
    off64 +=
        c2.at[i].offset == 50 && c2.at[i].b[0] == 0x82 && c2.at[i].b[1] == 64;
  }

  DAW_TEST_ASSERT(bent == 2 && off64 == 1,
                  "a chord's two copies of one id: both bent, 64's off on "
                  "64's channel (%d, %d)",
                  bent, off64);
}

/* --- the engine ------------------------------------------------------------
 */

typedef struct {
  uint64_t frame;
  DAW_ENGINE_MIDI_OUT m;
  size_t sx_at; /* a SysEx piece's bytes in sx_log (m5) */
} GOT;

#define GOT_MAX 4096
static GOT got[GOT_MAX];
static size_t n_got;
static uint64_t clock_at;
static uint8_t sx_log[1 << 16];
static size_t n_sx_log;

/* midi_out[0..count) taken at clock_at: into got, a SysEx piece's bytes
 * logged */
static void log_out(const DAW_ENGINE_MIDI_OUT *midi_out, size_t count) {
  for (size_t j = 0; j < count && n_got < GOT_MAX; j++) {
    got[n_got++] = (GOT){clock_at + midi_out[j].offset, midi_out[j], n_sx_log};
    if (midi_out[j].sx && n_sx_log + midi_out[j].sx_len <= sizeof sx_log) {
      memcpy(sx_log + n_sx_log, midi_out[j].sx, midi_out[j].sx_len);
      n_sx_log += midi_out[j].sx_len;
    }
  }
}

static void cycles(DAW_ENGINE *engine, uint32_t count) {
  static float out[CYCLE * 2];
  for (uint32_t i = 0; i < count; i++) {
    DAW_ENGINE_MIDI_OUT midi_outs[64];
    daw_rt_guarded = 1;
    daw_engine_process(engine, out, CYCLE);
    const size_t idx = daw_engine_midi_out(engine, midi_outs, 64);

    daw_rt_guarded = 0;
    log_out(midi_outs, idx);
    clock_at += CYCLE;
  }
}

static const GOT *find(uint8_t status, uint8_t data1) {
  for (size_t i = 0; i < n_got; i++) {
    if (got[i].m.b[0] == status && got[i].m.b[1] == data1) {
      return &got[i];
    }
  }

  return NULL;
}

/* a MIDI track: a MIDI Out (channel 3, slot 2) ahead of a voice, a clip
 * at beat 1 with a note a beat long and CC 74 at half */
static DAW_PROJECT *project(DAW_DEVICE **mo) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 16 * BEAT;
  DAW_TRACK *hw_track = daw_track_add(project, "hw", DAW_TRACK_MIDI, -1);

  *mo = daw_chain_add(&hw_track->chain, "daw.midi_out");
  daw_device_set(*mo, "channel", 3.0f);
  (*mo)->out_slot = 2;
  daw_chain_add(&hw_track->chain, "utrk.voice");
  DAW_CLIP *clip = daw_clip_add(hw_track, BEAT, 4 * BEAT);

  daw_clip_note(clip, 0, BEAT, 60, 100 / 127.0f);
  daw_clip_ctl_add(clip, DAW_EV_CC, 74, 0, 0.5f);
  return project;
}

static void test_engine(void) {
  DAW_DEVICE *midi_out;
  DAW_PROJECT *song = project(&midi_out);
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  DAW_TEST_ASSERT(daw_engine_install(engine, song, err, sizeof err),
                  "installed (%s)", err);
  daw_engine_midi_delay(engine, 100);
  daw_engine_play(engine);
  const int before = daw_rt_violations;

  n_got = 0;
  clock_at = 0;
  cycles(engine, 120);            /* past beat 2 (48000 frames) */
  const uint64_t beat = RATE / 2; /* 120 BPM */
  const GOT *cc = find(0xb2, 74);
  const GOT *on = find(0x92, 60);
  const GOT *off = find(0x82, 60);

  DAW_TEST_ASSERT(cc && cc->frame == beat + 100 && cc->m.slot == 1 &&
                      cc->m.b[2] == 64,
                  "the clip's CC 74 at its start, 100 frames late, on slot 2 "
                  "(at %llu)",
                  cc ? (unsigned long long)cc->frame : 0ull);
  DAW_TEST_ASSERT(on && on->frame == beat + 100 && on > cc && on->m.b[2] == 100,
                  "its note on there too, after the controller (at %llu)",
                  on ? (unsigned long long)on->frame : 0ull);
  DAW_TEST_ASSERT(off && off->frame == 2 * beat + 100,
                  "its off a beat later (at %llu)",
                  off ? (unsigned long long)off->frame : 0ull);
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "nothing allocated or locked on the way out");

  /* stopped with the note sounding: its off goes out */
  daw_engine_locate(engine, 0);
  n_got = 0;
  cycles(engine, 50 + 10); /* into the note (beat 1 = 24000 / 512 ~ 47) */
  DAW_TEST_ASSERT(find(0x92, 60) && !find(0x82, 60), "sounding again");
  daw_engine_stop(engine);
  cycles(engine, 4);
  DAW_TEST_ASSERT(find(0x82, 60) != NULL, "a stop ends it on the hardware");

  /* the MIDI Out taken out while its note sounds: ended at the switch */
  daw_engine_locate(engine, 0);
  daw_engine_play(engine);
  n_got = 0;
  cycles(engine, 60);
  DAW_TEST_ASSERT(find(0x92, 60) && !find(0x82, 60), "sounding once more");
  daw_device_free(daw_chain_detach(&song->tracks[0]->chain, 0));
  daw_engine_install(engine, song, err, sizeof err);
  cycles(engine, 4);
  daw_engine_collect(engine);
  DAW_TEST_ASSERT(find(0x82, 60) != NULL,
                  "its device gone from the song: the note it held ended");
  daw_engine_stop(engine);
  cycles(engine, 2);
  daw_engine_collect(engine);
  daw_engine_free(engine);
  daw_project_free(song);
}

/* --- the clock (m4b) -------------------------------------------------------
 */

/* the n-th message on slot from got[from] with status b0 (-1: none) */
static long nth(size_t from, uint8_t slot, uint8_t b0, int count) {
  for (size_t i = from; i < n_got; i++) {
    if (got[i].m.slot == slot && got[i].m.b[0] == b0 && count-- == 0) {
      return (long)i;
    }
  }

  return -1;
}

static int count(uint8_t slot, uint8_t b0) {
  int count = 0;
  for (size_t i = 0; i < n_got; i++) {
    count += got[i].m.slot == slot && got[i].m.b[0] == b0;
  }

  return count;
}

/* m7 e5b: a clip's note curves out as MPE, through the engine */
static void test_engine_mpe(void) {
  DAW_DEVICE *midi_out;
  DAW_PROJECT *song = project(&midi_out);
  daw_device_set(midi_out, "mpe", 1.0f);
  DAW_CLIP *clip = song->tracks[0]->clips[0];
  const uint32_t idx = daw_note_ex_key(clip, 0);

  daw_note_ex_add(clip, idx, DAW_EXPR_PITCH, 0, 0.0f);
  daw_note_ex_add(clip, idx, DAW_EXPR_PITCH, BEAT / 2, 12.0f);
  daw_note_ex_add(clip, idx, DAW_EXPR_TIMBRE, 0, 0.5f);
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  DAW_TEST_ASSERT(daw_engine_install(engine, song, err, sizeof err),
                  "installed (%s)", err);
  daw_engine_play(engine);
  const int before = daw_rt_violations;

  n_got = 0;
  clock_at = 0;
  cycles(engine, 120);
  const GOT *mcm = find(0xb0, 6);
  const GOT *on = find(0x91, 60);
  const GOT *cc = find(0xb0, 74);
  const GOT *tb = find(0xb1, 74);
  const GOT *off = find(0x81, 60);
  const GOT *bend = NULL;
  int bends = 0;
  int rising = 1;

  for (size_t i = 0; i < n_got; i++) {
    if (got[i].m.b[0] == 0xe1) {
      const int value = got[i].m.b[1] | got[i].m.b[2] << 7;
      rising &= !bend || value >= (bend->m.b[1] | bend->m.b[2] << 7);
      bend = &got[i];
      bends++;
    }
  }

  DAW_TEST_ASSERT(mcm && mcm->m.b[2] == 15 && mcm->m.slot == 1,
                  "the zone's configuration out first: 15 note channels");
  DAW_TEST_ASSERT(on && cc && cc->m.b[2] == 64 && tb && tb->m.b[2] == 64 &&
                      tb < on,
                  "the clip's CC 74 on the master channel, the note's timbre "
                  "on its own before its on");
  DAW_TEST_ASSERT(bend && bends > 4 && rising && bend->m.b[1] == 0 &&
                      bend->m.b[2] == 0x50 && off && bend < off,
                  "its pitch curve its channel's bend, rising to +12 of 48 "
                  "(%d bends)",
                  bends);
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "nothing allocated or locked on the way out");
  daw_engine_stop(engine);
  cycles(engine, 2);
  daw_engine_collect(engine);
  daw_engine_free(engine);
  daw_project_free(song);
}

static void test_clock(void) {
  DAW_DEVICE *midi_out;
  DAW_PROJECT *song = project(&midi_out); /* its notes on slot 1 */
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  DAW_TEST_ASSERT(daw_engine_install(engine, song, err, sizeof err),
                  "installed (%s)", err);
  daw_engine_midi_delay(engine, 100);
  daw_engine_midi_clock(engine, 0x3); /* slots 0 and 1 */
  /* 120 BPM: 1000 */
  const uint64_t beat = RATE / 2;
  const uint64_t clk = beat / 24;

  n_got = 0;
  clock_at = 0;
  cycles(engine, 10);
  DAW_TEST_ASSERT(n_got == 0, "stopped: no clock (%zu)", n_got);

  const int before = daw_rt_violations;
  daw_engine_play(engine);
  n_got = 0;
  cycles(engine, 60); /* past beat 1 (24000) */
  const long s0 = nth(0, 0, DAW_MIDI_START, 0);
  const long col0 = nth(0, 0, 0xf8, 0);
  const long col1 = nth(0, 0, 0xf8, 1);
  const long c24 = nth(0, 0, 0xf8, 24);
  const uint64_t frame = s0 >= 0 ? got[s0].frame : 0;

  DAW_TEST_ASSERT(s0 >= 0 && col0 == s0 + 2 && got[col0].frame == frame &&
                      nth(0, 1, DAW_MIDI_START, 0) == s0 + 1,
                  "a start at the song's beginning on both slots, then the "
                  "first clock at its frame");
  DAW_TEST_ASSERT(
      col1 >= 0 && got[col1].frame == frame + clk && c24 >= 0 &&
          got[c24].frame == frame + beat,
      "24 clocks a beat: the next a 24th of one later, the 25th on "
      "beat 1 (%llu, %llu)",
      col1 >= 0 ? (unsigned long long)(got[col1].frame - frame) : 0ull,
      c24 >= 0 ? (unsigned long long)(got[c24].frame - frame) : 0ull);
  const long on = nth(0, 1, 0x92, 0);
  const long c24s1 = nth(0, 1, 0xf8, 24);

  DAW_TEST_ASSERT(on >= 0 && c24s1 >= 0 && got[on].frame == got[c24s1].frame &&
                      c24s1 < on && got[on].frame == frame + beat &&
                      frame == 10 * CYCLE + 100,
                  "held back as the notes are: the start 100 frames late, the "
                  "clip's note on beat 1 with the clock's beat, after it");
  DAW_TEST_ASSERT(count(2, 0xf8) == 0 && count(2, DAW_MIDI_START) == 0,
                  "nothing to a slot it isn't on");

  /* a locate between sixteenths, playing: stopped there, the next
   * sixteenth's position and a continue, the clocks from it */
  daw_engine_locate(engine, 2 * BEAT + 100); /* 6th sixteenth past 100 ticks */
  n_got = 0;
  cycles(engine, 20);
  const long st = nth(0, 0, DAW_MIDI_STOP, 0);
  const long sp = nth(0, 0, DAW_MIDI_SONG_POSITION, 0);
  const long ct = nth(0, 0, DAW_MIDI_CONTINUE, 0);
  const long first = ct >= 0 ? nth((size_t)ct, 0, 0xf8, 0) : -1;

  DAW_TEST_ASSERT(st >= 0 && sp > st && got[sp].m.b[1] == 9 &&
                      got[sp].m.b[2] == 0 && ct == sp + 2 && first == ct + 2,
                  "a locate: stop, song position 9 (sixteenths), continue, "
                  "then the clock (slot 1's each after slot 0's)");
  DAW_TEST_ASSERT(first >= 0 && got[first].frame == got[ct].frame &&
                      got[first].frame - got[st].frame ==
                          (9 * BEAT / 4 - (2 * BEAT + 100)) * 25,
                  "the position's clock on its sixteenth, the playhead's "
                  "frames past the locate (%llu)",
                  first >= 0 && st >= 0
                      ? (unsigned long long)(got[first].frame - got[st].frame)
                      : 0ull);

  /* slot 1 taken off: stopped; slot 2 turned on: in on a sixteenth */
  daw_engine_midi_clock(engine, 0x5);
  n_got = 0;
  cycles(engine, 20);
  const long sp2 = nth(0, 2, DAW_MIDI_SONG_POSITION, 0);
  const long c2 = nth(0, 2, 0xf8, 0);

  DAW_TEST_ASSERT(count(1, DAW_MIDI_STOP) == 1 && count(1, 0xf8) == 0 &&
                      count(0, DAW_MIDI_STOP) == 0,
                  "a slot taken off stopped, the others going on");
  DAW_TEST_ASSERT(sp2 >= 0 && nth(0, 2, DAW_MIDI_CONTINUE, 0) == sp2 + 1 &&
                      c2 == sp2 + 3 && count(2, DAW_MIDI_START) == 0,
                  "one turned on joins on a sixteenth: its position, a "
                  "continue, the clock with the others'");
  DAW_TEST_ASSERT(c2 >= 1 && got[c2 - 1].m.slot == 0 &&
                      got[c2 - 1].m.b[0] == 0xf8 &&
                      got[c2 - 1].frame == got[c2].frame,
                  "in step with slot 0's clock");

  daw_engine_stop(engine);
  n_got = 0;
  cycles(engine, 10);
  DAW_TEST_ASSERT(count(0, DAW_MIDI_STOP) == 1 && count(2, DAW_MIDI_STOP) == 1,
                  "a stop to each slot it's on");
  const long last = nth(0, 0, DAW_MIDI_STOP, 0);

  DAW_TEST_ASSERT(last >= 0 && nth((size_t)last, 0, 0xf8, 0) < 0,
                  "and no clock after it");

  /* a loop over beats 0..1: its wrap a stop and a start again */
  daw_engine_loop(engine, 1, 0, BEAT);
  daw_engine_locate(engine, 0);
  daw_engine_play(engine);
  n_got = 0;
  cycles(engine, 120); /* two and a half passes */
  DAW_TEST_ASSERT(count(0, DAW_MIDI_START) == 3 &&
                      count(0, DAW_MIDI_STOP) == 2 && count(0, 0xf8) >= 2 * 24,
                  "each pass started from the top (%d starts, %d stops, %d "
                  "clocks)",
                  count(0, DAW_MIDI_START), count(0, DAW_MIDI_STOP),
                  count(0, 0xf8));
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "nothing allocated or locked for the clock");
  daw_engine_stop(engine);
  cycles(engine, 2);
  daw_engine_collect(engine);
  daw_engine_free(engine);
  daw_project_free(song);
}

/* --- the External Instrument (m4c) -----------------------------------------
 */

/* a MIDI track: an External Instrument (port slot 1, the input's slots 1
 * and 2 its stereo pair, the input 100 frames late, its own knob 10 ms),
 * a clip at beat 1 with a note a beat long; a second track's MIDI Out
 * (slot 2) with the same note */
static DAW_PROJECT *ext_project(DAW_DEVICE **ex, float gain_db) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 16 * BEAT;
  DAW_TRACK *synth_track = daw_track_add(project, "synth", DAW_TRACK_MIDI, -1);

  *ex = daw_chain_add(&synth_track->chain, "daw.external");
  daw_device_set(*ex, "channel", 2.0f);
  daw_device_set(*ex, "gain", gain_db);
  daw_device_set(*ex, "hardware latency", 10.0f);
  daw_device_set_audio(*ex, "mic", 0, 2);
  (*ex)->out_slot = 1;
  (*ex)->in_slot[0] = 1;
  (*ex)->in_slot[1] = 2;
  (*ex)->in_latency = 100;
  daw_clip_note(daw_clip_add(synth_track, BEAT, 4 * BEAT), 0, BEAT, 64, 1.0f);
  DAW_TRACK *hw_track = daw_track_add(project, "hw", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *midi_out = daw_chain_add(&hw_track->chain, "daw.midi_out");

  midi_out->out_slot = 2;
  daw_clip_note(daw_clip_add(hw_track, BEAT, 4 * BEAT), 0, BEAT, 60, 1.0f);
  return project;
}

/* `count` cycles with the input's two slots at 0.5 and 0.25; the master's last
 * frame into last[] */
static void ext_cycles(DAW_ENGINE *engine, uint32_t count, float last[2]) {
  static float out[CYCLE * 2];
  static float l[CYCLE];
  static float r[CYCLE];

  for (int k = 0; k < CYCLE; k++) {
    l[k] = 0.5f;
    r[k] = 0.25f;
  }

  const float *in[2] = {l, r};
  for (uint32_t i = 0; i < count; i++) {
    DAW_ENGINE_MIDI_OUT midi_outs[64];
    daw_rt_guarded = 1;
    daw_engine_input(engine, in, 2);
    daw_engine_process(engine, out, CYCLE);
    const size_t idx = daw_engine_midi_out(engine, midi_outs, 64);

    daw_rt_guarded = 0;
    log_out(midi_outs, idx);
    clock_at += CYCLE;
  }

  last[0] = out[CYCLE * 2 - 2];
  last[1] = out[CYCLE * 2 - 1];
}

static void test_external(void) {
  DAW_DEVICE *ex;
  DAW_PROJECT *project = ext_project(&ex, 0.0f);
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  DAW_TEST_ASSERT(daw_engine_install(engine, project, err, sizeof err),
                  "installed (%s)", err);
  daw_engine_midi_delay(engine, 100);
  const int64_t round = 100 + RATE / 100; /* the input's and 10 ms */
  float out[2];

  n_got = 0;
  clock_at = 0;
  ext_cycles(engine, 4, out);
  const DAW_PLAN *plan = daw_engine_plan(engine);

  DAW_TEST_ASSERT(plan && daw_plan_latency(plan) == round,
                  "its latency the round trip: the input's and its knob's "
                  "(%lld)",
                  plan ? (long long)daw_plan_latency(plan) : -1ll);
  DAW_TEST_ASSERT(out[0] > 0.0f && fabsf(out[0] - 2.0f * out[1]) < 1e-5f,
                  "stopped, the synth's audio heard: its input's pair, left "
                  "and right (%g, %g)",
                  out[0], out[1]);
  const int before = daw_rt_violations;

  daw_engine_play(engine);
  n_got = 0;
  const uint64_t start = clock_at;
  ext_cycles(engine, 70, out);
  const uint64_t beat = RATE / 2;
  const GOT *on = find(0x91, 64);
  const GOT *mon = find(0x90, 60);

  DAW_TEST_ASSERT(on && on->m.slot == 0 && on->frame == start + beat,
                  "its note on beat 1 on its channel, out at once: what "
                  "comes back is the latency (at %lld)",
                  on ? (long long)(on->frame - start) : -1ll);
  DAW_TEST_ASSERT(mon && mon->m.slot == 1 &&
                      mon->frame == start + beat + (uint64_t)round + 100,
                  "the MIDI Out's held back to meet it: the round trip and "
                  "the output's (at %lld)",
                  mon ? (long long)(mon->frame - start) : -1ll);
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "nothing allocated or locked on the way out");
  daw_engine_stop(engine);
  ext_cycles(engine, 4, out);
  DAW_TEST_ASSERT(find(0x81, 64) != NULL, "a stop ends its note");
  daw_engine_collect(engine);
  daw_engine_free(engine);

  /* its gain: +6.02 dB twice the level */
  DAW_DEVICE *ex2;
  DAW_PROJECT *other = ext_project(&ex2, 20.0f * log10f(2.0f));

  engine = daw_engine_new(RATE);
  daw_engine_install(engine, other, err, sizeof err);
  float out2[2];

  ext_cycles(engine, 8, out2);
  DAW_TEST_ASSERT(fabsf(out2[0] - 2.0f * out[0]) < 1e-4f,
                  "its gain on the synth's audio (%g against %g)", out2[0],
                  out[0]);
  daw_engine_collect(engine);
  daw_engine_free(engine);
  daw_project_free(other);

  /* the UI's: the input slots from its source, the file, the export */
  ex->in_slot[0] = ex->in_slot[1] = 0;
  DAW_TRACK *vox_track = daw_track_add(project, "vox", DAW_TRACK_AUDIO, -1);

  vox_track->input.source = strdup("mic");
  vox_track->input.channel = 1;
  vox_track->input.channels = 1;
  DAW_UI_PATCH patches[DAW_UI_INPUT_SLOTS];
  const size_t len = daw_ui_patch(project, patches, DAW_UI_INPUT_SLOTS);
  DAW_TEST_ASSERT(len == 2 && vox_track->slot[0] == 0 && ex->in_slot[0] == 2 &&
                      ex->in_slot[1] == 1 && patches[1].channel == 0,
                  "its pair a slot each after the tracks', the one a track "
                  "takes shared (%zu: %u %u)",
                  len, ex->in_slot[0], ex->in_slot[1]);
  char hw_name[128];

  daw_export_hardware(project, hw_name, sizeof hw_name);
  DAW_TEST_ASSERT(strstr(hw_name, "synth") != NULL,
                  "the export names its track as hardware: %s", hw_name);
  char warn[256];
  char *text = daw_project_text(project, NULL, err, sizeof err);
  DAW_PROJECT *reloaded =
      text
          ? daw_project_parse(text, NULL, 0, err, sizeof err, warn, sizeof warn)
          : NULL;
  const DAW_DEVICE *track =
      reloaded ? reloaded->tracks[0]->chain.devices[0] : NULL;

  DAW_TEST_ASSERT(track && track->audio_in.source &&
                      !strcmp(track->audio_in.source, "mic") &&
                      track->audio_in.channels == 2 && track->in_slot[0] == 0 &&
                      track->params[2] == 10.0f,
                  "saved and read back: its source, its knob (its slots the "
                  "screen's)");
  free(text);
  daw_project_free(reloaded);
  daw_project_free(project);
}

static void test_ump(void) {
  const uint8_t on[3] = {0x92, 60, 100};
  const uint8_t f8[1] = {0xf8};
  const uint8_t spp[3] = {0xf2, 9, 1};
  const uint8_t sx[1] = {0xf0};
  DAW_MIDI_MSG msg = daw_midi_song_position(9 + 128);

  DAW_TEST_ASSERT(daw_midi_ump_word(on, 3) == 0x20923c64u &&
                      daw_midi_ump_word(f8, 1) == 0x10f80000u &&
                      daw_midi_ump_word(spp, 3) == 0x10f20901u &&
                      daw_midi_ump_word(sx, 1) == 0 && is(&msg, 3, 0xf2, 9, 1),
                  "packets: a note's type 2, the clock's and the song "
                  "position's type 1, a SysEx none");
  msg = daw_midi_song_position(1 << 20);
  DAW_TEST_ASSERT(is(&msg, 3, 0xf2, 0x7f, 0x7f),
                  "a position past 14 bits held");
  DAW_MIDI_EVENT events[4];
  const uint32_t w[2] = {0x10f80000u, 0x20923c64u};

  DAW_TEST_ASSERT(daw_midi_from_ump(w, 2, 0, events, 4) == 1 &&
                      events[0].kind == DAW_MIDI_NOTE_ON,
                  "the decoder steps over a clock");
}

static void test_ahead(void) {
  DAW_DEVICE *midi_out;
  DAW_PROJECT *song = project(&midi_out);
  daw_track_add(song, "soft", DAW_TRACK_MIDI, -1);
  uint8_t ahead[2];

  daw_plan_ahead_tracks(song, 0, ahead);
  DAW_TEST_ASSERT(!ahead[0] && ahead[1],
                  "a track with a MIDI Out plays live, never ahead");
  daw_project_free(song);
}

/* what a freeze or a bounce can't render: a track sending to hardware, a
 * group with one in it; not a MIDI Out without a port */
static void test_track_hardware(void) {
  DAW_DEVICE *midi_out;
  DAW_PROJECT *song = project(&midi_out);

  DAW_TEST_ASSERT(!daw_export_track_hardware(song, 0), "no port: nothing sent");
  daw_device_set_port(midi_out, "TD-3:TD-3 MIDI 1");
  DAW_TEST_ASSERT(daw_export_track_hardware(song, 0), "a port: it sends");
  daw_track_add(song, "G", DAW_TRACK_GROUP, -1);
  const int g = (int)song->n_tracks - 1;

  daw_track_add(song, "soft", DAW_TRACK_MIDI, g);
  DAW_TEST_ASSERT(!daw_export_track_hardware(song, (size_t)g),
                  "a group of a soft track: not");
  DAW_TRACK *volca_track = daw_track_add(song, "volca", DAW_TRACK_MIDI, g);

  daw_device_set_port(daw_chain_add(&volca_track->chain, "daw.midi_out"),
                      "volca kick:volca kick");
  DAW_TEST_ASSERT(daw_export_track_hardware(song, (size_t)g) &&
                      !daw_export_track_hardware(song, (size_t)g + 1),
                  "the group with a Volca's track in it: it sends");
  daw_project_free(song);
}

/* the UI's side: the slots from the devices' ports, a port's label, the
 * file, the export's list */
static void test_patch_and_file(void) {
  DAW_DEVICE *midi_out;
  DAW_PROJECT *song = project(&midi_out);
  daw_device_set_port(midi_out, "TD-3:TD-3 MIDI 1");
  DAW_TRACK *volcas_track = daw_track_add(song, "volcas", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *bass = daw_chain_add(&volcas_track->chain, "daw.midi_out");
  daw_device_set_port(bass, "USB MIDI:USB MIDI 1");
  /* the same TD-3 again, inside a MIDI rack; one with no port */
  DAW_DEVICE *rack = daw_chain_add(&volcas_track->chain, DAW_MIDI_RACK);
  DAW_CHAIN *chain = daw_rack_add_chain(rack, "c");
  DAW_DEVICE *inner = daw_chain_add(chain, "daw.midi_out");
  daw_device_set_port(inner, "TD-3:TD-3 MIDI 1");
  DAW_DEVICE *none = daw_chain_add(&volcas_track->chain, "daw.midi_out");
  none->out_slot = 5;
  const char *names[DAW_UI_MIDI_SLOTS];
  uint32_t clk = 1;
  size_t len = daw_ui_midi_patch(song, names, DAW_UI_MIDI_SLOTS, &clk);

  DAW_TEST_ASSERT(
      len == 2 && clk == 0 && !strcmp(names[0], "TD-3:TD-3 MIDI 1") &&
          !strcmp(names[1], "USB MIDI:USB MIDI 1") && midi_out->out_slot == 1 &&
          bass->out_slot == 2 && inner->out_slot == 1 && none->out_slot == 0,
      "a slot a port, shared by the devices naming it, a rack's "
      "too; no port, no slot (%zu)",
      len);
  /* the clock to the TD-3 (its slot already) and to a Volca no MIDI Out
   * sends to (a slot of its own); one turned on and off again gone */
  DAW_TEST_ASSERT(daw_project_set_clock(song, "TD-3:TD-3 MIDI 1", 1) &&
                      daw_project_set_clock(song, "volca kick:volca kick", 1) &&
                      daw_project_set_clock(song, "x:y", 1) &&
                      daw_project_set_clock(song, "x:y", 0) &&
                      daw_project_set_clock(song, "TD-3:TD-3 MIDI 1", 1),
                  "the clock's ports set");
  len = daw_ui_midi_patch(song, names, DAW_UI_MIDI_SLOTS, &clk);
  DAW_TEST_ASSERT(len == 3 && !strcmp(names[2], "volca kick:volca kick") &&
                      clk == 5 && song->n_clock_ports == 2 &&
                      daw_project_clock(song, "TD-3:TD-3 MIDI 1") &&
                      !daw_project_clock(song, "x:y"),
                  "the clock's slots: the TD-3's shared, the Volca's after "
                  "the devices' (%zu, %u)",
                  len, clk);
  const DAW_UI_PORT ports[] = {{"TD-3:TD-3 MIDI 1", "TD-3 MIDI 1"}};
  char label[128];

  daw_ui_port_label(midi_out, ports, 1, label, sizeof label);
  DAW_TEST_ASSERT(!strcmp(label, "TD-3 MIDI 1"), "a port there: \"%s\"", label);
  daw_ui_port_label(bass, ports, 1, label, sizeof label);
  DAW_TEST_ASSERT(!strcmp(label, "USB MIDI 1 (not here)"),
                  "one unplugged: \"%s\"", label);
  daw_ui_port_label(none, ports, 1, label, sizeof label);
  DAW_TEST_ASSERT(!strcmp(label, "No port"), "none: \"%s\"", label);

  char hw_name[128];
  DAW_TEST_ASSERT(daw_export_hardware(song, hw_name, sizeof hw_name) == 2 &&
                      !strcmp(hw_name, "hw, volcas"),
                  "the export names the tracks sending to hardware: %s",
                  hw_name);

  char err[256];
  char warn[256];
  char *text = daw_project_text(song, NULL, err, sizeof err);
  DAW_PROJECT *reloaded =
      text
          ? daw_project_parse(text, NULL, 0, err, sizeof err, warn, sizeof warn)
          : NULL;
  const DAW_DEVICE *track =
      reloaded ? reloaded->tracks[0]->chain.devices[0] : NULL;
  const DAW_DEVICE *dev =
      reloaded ? reloaded->tracks[1]->chain.devices[0] : NULL;
  const DAW_DEVICE *the_device =
      reloaded ? reloaded->tracks[1]->chain.devices[2] : NULL;

  DAW_TEST_ASSERT(
      track && track->port && !strcmp(track->port, "TD-3:TD-3 MIDI 1") && dev &&
          dev->port && !strcmp(dev->port, "USB MIDI:USB MIDI 1") &&
          the_device && !the_device->port && track->out_slot == 0 &&
          track->params[0] == 3.0f && reloaded->n_clock_ports == 2 &&
          daw_project_clock(reloaded, "volca kick:volca kick"),
      "saved and read back: the ports, their channel, the "
      "clock's (the slots the screen's, not saved)");
  free(text);
  daw_project_free(reloaded);
  daw_project_free(song);
}

/* m5: SysEx played into a MIDI Out's track goes out on its slot, held
 * back as its notes are; a long one a piece a cycle -- whole packets, the
 * note after it waiting for its end, the clock between its pieces --;
 * all under rt_guard */
static void test_sysex(void) {
  DAW_DEVICE *midi_out;
  DAW_PROJECT *song = project(&midi_out);

  song->tracks[0]->clips[0]->n_notes = 0; /* the clip's note out of the way */
  song->tracks[0]->clips[0]->n_ctls = 0;
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  daw_engine_install(engine, song, err, sizeof err);
  daw_engine_midi_delay(engine, 100);
  daw_engine_midi_track(engine, song->tracks[0]->id);
  n_got = n_sx_log = 0;
  clock_at = 0;
  cycles(engine, 1);
  const int before = daw_rt_violations;
  static uint8_t small[] = {0xf0, 0x41, 0x10, 0x00, 0x7f, 0xf7};
  const DAW_MIDI_EVENT events[] = {
      {100, DAW_MIDI_SYSEX, 0, 0, 0.0f, 0, sizeof small, small},
      {100, DAW_MIDI_NOTE_ON, 0, 60, 1.0f, 0, 0, NULL}};

  daw_rt_guarded = 1;
  daw_engine_midi(engine, events, 2);
  daw_rt_guarded = 0;
  cycles(engine, 2);
  const GOT *on = find(0x92, 60);
  DAW_TEST_ASSERT(n_got == 2 && got[0].m.len == 0 && got[0].m.slot == 1 &&
                      got[0].m.sx_len == sizeof small &&
                      !memcmp(sx_log, small, sizeof small) &&
                      got[0].frame == CYCLE + 100 + 100 && on == &got[1] &&
                      on->frame == got[0].frame,
                  "a SysEx played in: out on slot 2 whole, 100 late, before "
                  "the note at its frame (%zu out, at %llu)",
                  n_got, n_got ? (unsigned long long)got[0].frame : 0ull);
  /* 1000 bytes: 253, 252, 252, 243, a cycle each, the clock between */
  static uint8_t big[1000];

  big[0] = 0xf0;
  for (int i = 1; i < 999; i++) {
    big[i] = (uint8_t)(i & 0x7f);
  }

  big[999] = 0xf7;
  daw_engine_midi_clock(engine, 1u << 1);
  daw_engine_play(engine);
  cycles(engine, 1);
  n_got = n_sx_log = 0;
  const DAW_MIDI_EVENT ev2[] = {
      {0, DAW_MIDI_SYSEX, 0, 0, 0.0f, 0, sizeof big, big},
      {0, DAW_MIDI_NOTE_ON, 0, 62, 1.0f, 0, 0, NULL}};

  daw_rt_guarded = 1;
  daw_engine_midi(engine, ev2, 2);
  daw_rt_guarded = 0;
  cycles(engine, 8);
  size_t pieces[8] = {0};
  size_t point_count = 0;
  long first = -1;
  long last = -1;
  long note = -1;
  long clocks = 0;

  for (size_t i = 0; i < n_got; i++) {
    if (got[i].m.len == 0 && point_count < 8) {
      pieces[point_count++] = got[i].m.sx_len;
      first = first < 0 ? (long)i : first;
      last = (long)i;
    }

    else if (got[i].m.b[0] == 0x92 && got[i].m.b[1] == 62) {
      note = (long)i;
    }
  }

  for (long i = first; i >= 0 && i < last; i++) {
    clocks += got[i].m.b[0] == DAW_MIDI_CLOCK && got[i].m.len == 1;
  }

  const uint64_t spread = first >= 0 ? got[last].frame - got[first].frame : 0;
  DAW_TEST_ASSERT(point_count == 4 && pieces[0] == 253 && pieces[1] == 252 &&
                      pieces[2] == 252 && pieces[3] == 243 &&
                      n_sx_log == sizeof big &&
                      !memcmp(sx_log, big, sizeof big) && spread > 2 * CYCLE,
                  "a long one a piece a cycle, the pieces its bytes (%zu: "
                  "%zu %zu %zu %zu, %zu bytes, over %llu frames)",
                  point_count, pieces[0], pieces[1], pieces[2], pieces[3],
                  n_sx_log, (unsigned long long)spread);
  DAW_TEST_ASSERT(note > last && clocks > 0,
                  "the note played with it after its end; the clock between "
                  "its pieces (%ld)",
                  clocks);
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "nothing allocated or locked on the way");
  daw_engine_stop(engine);
  cycles(engine, 2);
  daw_engine_collect(engine);
  daw_engine_free(engine);
  daw_project_free(song);
}

/* m5c: a clip's SysEx out on the MIDI Out's slot at its tick, held back
 * as the clip's notes are, before the note at its frame; not sent again
 * by a locate past it (no chase); under rt_guard */
static void test_clip_sysex(void) {
  DAW_DEVICE *midi_out;
  DAW_PROJECT *song = project(&midi_out);
  static const uint8_t patch[] = {0xf0, 0x41, 0x10, 0x00, 0x12, 0x55, 0xf7};
  daw_clip_sysex_add(song->tracks[0]->clips[0], 0, patch, sizeof patch);
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  daw_engine_install(engine, song, err, sizeof err);
  daw_engine_midi_delay(engine, 100);
  daw_engine_play(engine);
  const int before = daw_rt_violations;

  n_got = n_sx_log = 0;
  clock_at = 0;
  cycles(engine, 120);
  const uint64_t beat = RATE / 2;
  const GOT *on = find(0x92, 60);
  long sx = -1;
  long n_sx = 0;

  for (size_t i = 0; i < n_got; i++) {
    if (got[i].m.len == 0) {
      sx = sx < 0 ? (long)i : sx;
      n_sx++;
    }
  }

  DAW_TEST_ASSERT(sx >= 0 && n_sx == 1 && got[sx].frame == beat + 100 &&
                      got[sx].m.slot == 1 && got[sx].m.sx_len == sizeof patch &&
                      !memcmp(sx_log, patch, sizeof patch) && on &&
                      on > &got[sx] && on->frame == got[sx].frame,
                  "the clip's SysEx at its start, 100 late, on slot 2, whole, "
                  "before the note there (%ld sent)",
                  n_sx);
  n_got = n_sx_log = 0;
  daw_engine_locate(engine, BEAT + BEAT / 2);
  cycles(engine, 20);
  n_sx = 0;

  for (size_t i = 0; i < n_got; i++) {
    n_sx += got[i].m.len == 0;
  }

  DAW_TEST_ASSERT(n_sx == 0, "a locate past it: not sent again (%ld)", n_sx);
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "nothing allocated or locked on the way");
  daw_engine_stop(engine);
  cycles(engine, 2);
  daw_engine_collect(engine);
  daw_engine_free(engine);
  daw_project_free(song);
}

/* m5b: the librarian's send -- a message at a time on its slot, each a
 * gap after the last one's end, straight out, done after the last --;
 * cancelled; what comes in kept for the UI with its port; all under
 * rt_guard */
static void test_librarian(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  daw_engine_install(engine, project, err, sizeof err);
  daw_engine_midi_delay(engine, 100); /* not for these */
  n_got = n_sx_log = 0;
  clock_at = 0;
  cycles(engine, 1);
  static uint8_t bytes[620];
  static const size_t at[] = {0, 10, 610};
  static const size_t len[] = {10, 600, 10};

  for (size_t count = 0; count < 3; count++) {
    bytes[at[count]] = 0xf0;
    for (size_t i = 1; i + 1 < len[count]; i++) {
      bytes[at[count] + i] = (uint8_t)(count + 1);
    }

    bytes[at[count] + len[count] - 1] = 0xf7;
  }

  static DAW_ENGINE_SYSEX job;
  job = (DAW_ENGINE_SYSEX){bytes, at, len, 3, 3, 1000, 0, 0, 0};
  const int before = daw_rt_violations;

  daw_engine_sysex_send(engine, &job);
  cycles(engine, 20);
  uint64_t start[3] = {0};
  uint64_t end[3] = {0};
  int seen[3] = {0};
  int other = 0;

  for (size_t i = 0; i < n_got; i++) {
    const GOT *the_got = &got[i];
    if (the_got->m.len || the_got->m.slot != 3 || !the_got->m.sx_len) {
      other = 1;
      continue;
    }

    const int count = sx_log[the_got->sx_at] == 0xf0
                          ? sx_log[the_got->sx_at + 1] - 1
                          : sx_log[the_got->sx_at] - 1;
    if (count < 0 || count > 2) {
      other = 1;
      continue;
    }

    start[count] = seen[count]++ ? start[count] : the_got->frame;
    end[count] = the_got->frame;
  }

  DAW_TEST_ASSERT(!other && seen[0] == 1 && seen[1] == 3 && seen[2] == 1 &&
                      n_sx_log == sizeof bytes &&
                      !memcmp(sx_log, bytes, sizeof bytes),
                  "three messages on slot 4, the long one in three pieces, "
                  "their bytes in order");
  DAW_TEST_ASSERT(start[0] == CYCLE && start[1] >= end[0] + 1000 &&
                      start[1] < end[0] + 1000 + CYCLE &&
                      start[2] >= end[1] + 1000,
                  "the first at once (not held back), each next a gap after "
                  "the last one's end (%llu, %llu, %llu)",
                  (unsigned long long)start[0], (unsigned long long)start[1],
                  (unsigned long long)start[2]);
  DAW_TEST_ASSERT(atomic_load(&job.done) && atomic_load(&job.sent) == 3,
                  "done, all sent");
  /* cancelled after the first */
  job = (DAW_ENGINE_SYSEX){bytes, at, len, 3, 3, 1000, 0, 0, 0};
  daw_engine_sysex_send(engine, &job);
  n_got = n_sx_log = 0;
  cycles(engine, 1);
  atomic_store(&job.cancel, 1);
  cycles(engine, 10);
  DAW_TEST_ASSERT(atomic_load(&job.done) && atomic_load(&job.sent) == 1 &&
                      n_sx_log == 10,
                  "cancelled: done after the one that went");
  /* what comes in, for the UI */
  static uint8_t in1[] = {0xf0, 0x00, 0x20, 0x32, 0x01, 0xf7};
  static uint8_t in2[] = {0xf0, 0x7e, 0xf7};
  const DAW_MIDI_EVENT events[] = {
      {0, DAW_MIDI_SYSEX, 0, 0, 0.0f, 2, sizeof in1, in1},
      {5, DAW_MIDI_SYSEX, 0, 0, 0.0f, 0, sizeof in2, in2}};

  daw_rt_guarded = 1;
  daw_engine_midi(engine, events, 2);
  daw_rt_guarded = 0;
  cycles(engine, 1);
  uint8_t buf[16];
  uint8_t port = 9;
  const size_t n1 = daw_engine_sysex_seen(engine, buf, sizeof buf, &port);
  const int ok1 = n1 == sizeof in1 && !memcmp(buf, in1, n1) && port == 2;
  const size_t n2 = daw_engine_sysex_seen(engine, buf, 2, &port);

  DAW_TEST_ASSERT(ok1 && n2 == 2 && buf[1] == 0x7e && port == 0 &&
                      daw_engine_sysex_seen(engine, buf, sizeof buf, NULL) == 0,
                  "what came in kept for the UI, with its port, cut to the "
                  "room given");
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "nothing allocated or locked on the realtime side");
  daw_engine_free(engine);
  daw_project_free(project);
}

int main(void) {
  test_bytes();
  test_params_in();
  test_device();
  test_mpe();
  test_engine();
  test_engine_mpe();
  test_sysex();
  test_clip_sysex();
  test_librarian();
  test_clock();
  test_external();
  test_ump();
  test_ahead();
  test_patch_and_file();
  test_track_hardware();

  return daw_test_summary();
}
