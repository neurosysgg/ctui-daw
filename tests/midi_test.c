/* MIDI in decoded (src/engine/midi.c): MIDI 1.0 bytes and UMP */

#include <math.h>

#include "daw_test.h"
#include "engine/midi.h"

static void test_bytes(void) {
  DAW_MIDI_EVENT ev[16];
  uint8_t st = 0;
  const uint8_t on[] = {0x91, 60, 100};
  size_t n = daw_midi_from_bytes(on, sizeof on, 37, &st, ev, 16);
  DAW_TEST_ASSERT(n == 1 && ev[0].kind == DAW_MIDI_NOTE_ON &&
                      ev[0].channel == 1 && ev[0].data1 == 60 &&
                      ev[0].value == 100 / 127.0f && ev[0].offset == 37,
                  "a note on, channel 2, at its offset");
  const uint8_t run[] = {0x90, 60, 100, 64, 90, 60, 0};
  st = 0;
  n = daw_midi_from_bytes(run, sizeof run, 0, &st, ev, 16);
  DAW_TEST_ASSERT(n == 3 && ev[1].kind == DAW_MIDI_NOTE_ON &&
                      ev[1].data1 == 64 && ev[2].kind == DAW_MIDI_NOTE_OFF &&
                      ev[2].data1 == 60,
                  "running status; velocity 0 is a note off");
  const uint8_t more[] = {67, 80};
  n = daw_midi_from_bytes(more, sizeof more, 5, &st, ev, 16);
  DAW_TEST_ASSERT(n == 1 && ev[0].kind == DAW_MIDI_NOTE_ON && ev[0].data1 == 67,
                  "running status carried into the next buffer");
  const uint8_t mixed[] = {0xb0, 0xf8, 64,   127, 0xf0, 1,    2,
                           3,    0xf7, 0xe0, 0,   0x40, 0xd3, 50};
  st = 0;
  n = daw_midi_from_bytes(mixed, sizeof mixed, 0, &st, ev, 16);
  DAW_TEST_ASSERT(n == 3 && ev[0].kind == DAW_MIDI_CC && ev[0].data1 == 64 &&
                      ev[0].value == 1.0f && ev[1].kind == DAW_MIDI_BEND &&
                      ev[1].value == 0.0f && ev[2].kind == DAW_MIDI_PRESSURE &&
                      ev[2].channel == 3 && ev[2].value == 50 / 127.0f,
                  "a clock byte inside a CC, a SysEx skipped, bend centred, "
                  "pressure");
  const uint8_t bend[] = {0xe0, 0x7f, 0x7f, 0xe0, 0, 0};
  st = 0;
  n = daw_midi_from_bytes(bend, sizeof bend, 0, &st, ev, 16);
  DAW_TEST_ASSERT(n == 2 && ev[0].value > 0.999f && ev[1].value == -1.0f,
                  "bend at its ends");
  const uint8_t junk[] = {60, 100, 0x90, 60};
  st = 0;
  n = daw_midi_from_bytes(junk, sizeof junk, 0, &st, ev, 16);
  DAW_TEST_ASSERT(n == 0, "data without a status, a message cut short: none");
  const uint8_t many[] = {0x90, 1, 1, 2, 1, 3, 1};
  st = 0;
  n = daw_midi_from_bytes(many, sizeof many, 0, &st, ev, 2);
  DAW_TEST_ASSERT(n == 2, "no more than max");
}

static void test_ump(void) {
  DAW_MIDI_EVENT ev[16];
  const uint32_t m1[] = {0x20913c64u, 0x10f80000u, 0x20b04000u};
  size_t n = daw_midi_from_ump(m1, 3, 9, ev, 16);
  DAW_TEST_ASSERT(n == 2 && ev[0].kind == DAW_MIDI_NOTE_ON &&
                      ev[0].channel == 1 && ev[0].data1 == 60 &&
                      ev[0].value == 100 / 127.0f && ev[0].offset == 9 &&
                      ev[1].kind == DAW_MIDI_CC && ev[1].value == 0.0f,
                  "MIDI 1.0 packets, a system one (clock) between");
  const uint32_t m2[] = {0x40903c00u, 0xffff0000u, 0x40803c00u, 0x80000000u,
                         0x40e00000u, 0x80000000u, 0x40903e00u, 0x00000000u};
  n = daw_midi_from_ump(m2, 8, 0, ev, 16);
  DAW_TEST_ASSERT(n == 4 && ev[0].kind == DAW_MIDI_NOTE_ON &&
                      ev[0].value == 1.0f && ev[1].kind == DAW_MIDI_NOTE_OFF &&
                      fabsf(ev[1].value - 0.5f) < 0.001f &&
                      ev[2].kind == DAW_MIDI_BEND && ev[2].value == 0.0f &&
                      ev[3].kind == DAW_MIDI_NOTE_ON && ev[3].value > 0.0f,
                  "MIDI 2.0: 16-bit velocities, a centred bend, velocity 0 "
                  "a soft note on");
  const uint32_t sx[] = {0x30160102u, 0x03040506u, 0x20903c64u};
  n = daw_midi_from_ump(sx, 3, 0, ev, 16);
  DAW_TEST_ASSERT(n == 1 && ev[0].data1 == 60, "a SysEx packet skipped whole");
  const uint32_t cut[] = {0x40903c00u};
  DAW_TEST_ASSERT(daw_midi_from_ump(cut, 1, 0, ev, 16) == 0,
                  "a packet cut short: none");
}

int main(void) {
  test_bytes();
  test_ump();
  return daw_test_summary();
}
