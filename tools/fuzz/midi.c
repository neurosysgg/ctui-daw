/* libFuzzer on the MIDI in decoder (src/engine/midi.c): bytes and UMP
 * from any device the system has. `tools/fuzz.py midi` builds and runs it
 * (seeds in tools/fuzz/seeds/midi/). The input's first byte picks the
 * form (even: MIDI 1.0 bytes, odd: UMP words) and the next how it's cut
 * into calls, so a SysEx comes in pieces. Each SysEx it gives must be one
 * (F0, data, F7, at most the most) inside the caller's bytes, and its
 * packets must decode back to it. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "engine/midi.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static DAW_MIDI_IN in, back;
static uint8_t sx[2 * DAW_MIDI_SYSEX_MAX], sx2[DAW_MIDI_SYSEX_MAX];
static uint32_t words[DAW_MIDI_SYSEX_MAX / 3 + 8];

static void check(const DAW_MIDI_EVENT *ev, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (ev[i].kind != DAW_MIDI_SYSEX) {
      continue;
    }
    if (!ev[i].data || ev[i].data < sx ||
        ev[i].data + ev[i].len > sx + sizeof sx ||
        !daw_midi_sysex_ok(ev[i].data, ev[i].len)) {
      abort();
    }
    const size_t nw = daw_midi_sysex_ump(ev[i].data, ev[i].len, words,
                                         sizeof words / sizeof words[0]);
    DAW_MIDI_EVENT out[4];
    size_t used = 0;
    memset(&back, 0, sizeof back);
    const size_t m =
        daw_midi_in_ump(&back, words, nw, 0, out, 4, sx2, sizeof sx2, &used);
    if (nw == 0 || m != 1 || out[0].len != ev[i].len ||
        memcmp(out[0].data, ev[i].data, ev[i].len)) {
      abort();
    }
  }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size < 2) {
    return 0;
  }
  const int ump = data[0] & 1;
  const size_t step = (size_t)data[1] + 1;
  data += 2;
  size -= 2;
  memset(&in, 0, sizeof in);
  for (size_t at = 0; at < size; at += step) {
    const size_t k = size - at < step ? size - at : step;
    DAW_MIDI_EVENT ev[64];
    size_t used = 0, n;
    if (ump) {
      uint32_t w[64];
      const size_t nw = k / 4 < 64 ? k / 4 : 64;
      memcpy(w, data + at, nw * 4);
      n = daw_midi_in_ump(&in, w, nw, 0, ev, 64, sx, sizeof sx, &used);
    } else {
      n = daw_midi_in_bytes(&in, data + at, k, 0, ev, 64, sx, sizeof sx, &used);
    }
    if (n > 64 || used > sizeof sx) {
      abort();
    }
    check(ev, n);
  }
  return 0;
}
