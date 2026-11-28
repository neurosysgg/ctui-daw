#define _POSIX_C_SOURCE 200809L

/* MIDI in decoded (src/engine/midi.c): MIDI 1.0 bytes and UMP */

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/midi.h"
#include "import/syx.h"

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

/* m5: SysEx assembled from bytes -- across buffers, real-time bytes
 * inside, cut short by a status, past the most, out of room -- and from
 * UMP's 7-bit packets; the packets made from a message and its pieces */
static DAW_MIDI_IN in; /* 64 KB: not on the stack */

static void test_sysex(void) {
  DAW_MIDI_EVENT ev[8];
  static uint8_t sx[DAW_MIDI_SYSEX_MAX + 16];
  size_t used = 0;
  const uint8_t a[] = {0x90, 60, 100, 0xf0, 0x41, 0x10};
  const uint8_t b[] = {0x42, 0xf8, 0x12, 0xf7, 0x80, 60, 0};
  memset(&in, 0, sizeof in);
  size_t n =
      daw_midi_in_bytes(&in, a, sizeof a, 3, ev, 8, sx, sizeof sx, &used);
  DAW_TEST_ASSERT(n == 1 && ev[0].kind == DAW_MIDI_NOTE_ON && in.len == 3,
                  "a note, then a SysEx begun (3 bytes so far)");
  n = daw_midi_in_bytes(&in, b, sizeof b, 9, ev, 8, sx, sizeof sx, &used);
  const uint8_t want[] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0xf7};
  DAW_TEST_ASSERT(n == 2 && ev[0].kind == DAW_MIDI_SYSEX && ev[0].offset == 9 &&
                      ev[0].len == 6 && !memcmp(ev[0].data, want, 6) &&
                      ev[0].data == sx && used == 6 &&
                      ev[1].kind == DAW_MIDI_NOTE_OFF && ev[1].data1 == 60,
                  "its end in the next buffer: whole, the clock byte inside "
                  "it skipped, the note after it");
  const uint8_t cut[] = {0xf0, 0x7e, 0x01, 0x90, 61, 90, 0xf7};
  n = daw_midi_in_bytes(&in, cut, sizeof cut, 0, ev, 8, sx, sizeof sx, &used);
  DAW_TEST_ASSERT(n == 1 && ev[0].kind == DAW_MIDI_NOTE_ON &&
                      ev[0].data1 == 61 && used == 6 && in.len == 0,
                  "cut short by a note on: dropped, the note kept, a lone F7 "
                  "nothing");
  /* past the most: dropped at its end; the next one whole */
  static uint8_t big[DAW_MIDI_SYSEX_MAX + 2];
  memset(big, 0x11, sizeof big);
  big[0] = 0xf0;
  big[sizeof big - 1] = 0xf7;
  n = daw_midi_in_bytes(&in, big, sizeof big, 0, ev, 8, sx, sizeof sx, &used);
  const uint8_t small[] = {0xf0, 0x01, 0xf7};
  const size_t m =
      daw_midi_in_bytes(&in, small, 3, 0, ev, 8, sx, sizeof sx, &used);
  DAW_TEST_ASSERT(n == 0 && m == 1 && ev[0].len == 3 && used == 9,
                  "one past the most dropped; the next whole");
  used = sizeof sx - 2;
  n = daw_midi_in_bytes(&in, small, 3, 0, ev, 8, sx, sizeof sx, &used);
  DAW_TEST_ASSERT(n == 0 && used == sizeof sx - 2,
                  "no room left in the caller's bytes: dropped");
  DAW_TEST_ASSERT(daw_midi_from_bytes(want, 6, 0, &in.status, ev, 8) == 0,
                  "the plain decoder skips it, as before");

  /* the packets: a message of 13 data bytes is a start, a continue, an
   * end; the pieces of one the same; and back */
  uint8_t msg[15] = {0xf0};
  for (int i = 1; i < 14; i++) {
    msg[i] = (uint8_t)i;
  }
  msg[14] = 0xf7;
  uint32_t w[16];
  size_t nw = daw_midi_sysex_ump(msg, 15, w, 16);
  DAW_TEST_ASSERT(nw == 6 && (w[0] >> 20) == 0x301 && (w[2] >> 20) == 0x302 &&
                      (w[4] >> 20) == 0x303 && ((w[0] >> 16) & 0xf) == 6 &&
                      ((w[4] >> 16) & 0xf) == 1 && (w[4] & 0xff00) == 13 << 8,
                  "13 data bytes: start, continue, end (1 byte)");
  uint32_t p1[4], p2[4];
  const size_t n1 = daw_midi_sysex_ump(msg, 7, p1, 4);     /* F0 + 6 */
  const size_t n2 = daw_midi_sysex_ump(msg + 7, 8, p2, 4); /* 7 + F7 */
  DAW_TEST_ASSERT(n1 == 2 && n2 == 4 && (p1[0] >> 20) == 0x301 &&
                      (p2[0] >> 20) == 0x302 && (p2[2] >> 20) == 0x303,
                  "its pieces: a start, then a continue and an end");
  const uint8_t two[] = {0xf0, 0x7d, 0xf7};
  DAW_TEST_ASSERT(daw_midi_sysex_ump(two, 3, w, 2) == 2 &&
                      (w[0] >> 20) == 0x300 &&
                      daw_midi_sysex_ump(msg, 15, w, 4) == 0,
                  "a short one complete in a packet; no room: none");
  memset(&in, 0, sizeof in);
  used = 0;
  nw = daw_midi_sysex_ump(msg, 15, w, 16);
  n = daw_midi_in_ump(&in, w, nw - 2, 5, ev, 8, sx, sizeof sx, &used);
  const size_t n3 =
      daw_midi_in_ump(&in, w + 4, 2, 6, ev, 8, sx, sizeof sx, &used);
  DAW_TEST_ASSERT(n == 0 && n3 == 1 && ev[0].len == 15 &&
                      !memcmp(ev[0].data, msg, 15) && ev[0].offset == 6,
                  "and back: whole once its end came");
  n = daw_midi_in_ump(&in, w + 2, 4, 0, ev, 8, sx, sizeof sx, &used);
  DAW_TEST_ASSERT(n == 0, "a continue and an end of none: nothing");
  DAW_TEST_ASSERT(daw_midi_sysex_ok(msg, 15) && !daw_midi_sysex_ok(msg, 14) &&
                      !daw_midi_sysex_ok(a, sizeof a),
                  "a message is F0, data, F7");
}

/* m5b: a .syx's messages, the junk between skipped, one cut short or
 * unended dropped; a maker's ID; a file's round trip */
static void test_syx(void) {
  const uint8_t f[] = {0x00, 0xf0, 0x41, 0x10, 0xf7,       /* junk, one */
                       0xf0, 0x00, 0x20, 0x32, 0x01, 0xf7, /* Behringer */
                       0xf0, 0x01, 0x90, 0x3c,             /* cut short */
                       0xf0, 0x7e, 0xf7, 0xf0, 0x02};      /* one, unended */
  DAW_SYX x;
  DAW_TEST_ASSERT(daw_syx_parse(f, sizeof f, &x) && x.n == 3 && x.len[0] == 4 &&
                      x.len[1] == 6 && x.len[2] == 3 && x.at[2] == 10 &&
                      x.n_bytes == 13 && x.skipped == 3 && x.dropped == 2,
                  "three messages, three bytes skipped, two dropped (%zu, "
                  "%zu, %zu)",
                  x.n, x.skipped, x.dropped);
  char m1[16], m2[16], m3[16];
  daw_syx_maker(x.bytes + x.at[0], x.len[0], m1, sizeof m1);
  daw_syx_maker(x.bytes + x.at[1], x.len[1], m2, sizeof m2);
  daw_syx_maker(x.bytes + x.at[2], x.len[2], m3, sizeof m3);
  DAW_TEST_ASSERT(!strcmp(m1, "41") && !strcmp(m2, "00 20 32") &&
                      !strcmp(m3, "7E"),
                  "the makers: %s, %s, %s", m1, m2, m3);
  char path[] = "/tmp/ctui-daw-syx-XXXXXX", err[256];
  const int fd = mkstemp(path);
  if (fd >= 0) {
    close(fd);
  }
  DAW_SYX y;
  const int ok = fd >= 0 &&
                 daw_syx_write(path, x.bytes, x.n_bytes, err, sizeof err) &&
                 daw_syx_read(path, &y, err, sizeof err);
  DAW_TEST_ASSERT(ok && y.n == 3 && y.n_bytes == x.n_bytes &&
                      !memcmp(y.bytes, x.bytes, x.n_bytes) && !y.skipped,
                  "written and read back the same (%s)", ok ? "" : err);
  if (ok) {
    daw_syx_free(&y);
  }
  const uint8_t none[] = {0x90, 60, 100};
  daw_syx_write(path, none, sizeof none, err, sizeof err);
  DAW_TEST_ASSERT(!daw_syx_read(path, &y, err, sizeof err) &&
                      strstr(err, "no SysEx"),
                  "a file with none: refused (%s)", err);
  unlink(path);
  daw_syx_free(&x);
}

int main(void) {
  test_bytes();
  test_ump();
  test_sysex();
  test_syx();
  return daw_test_summary();
}
