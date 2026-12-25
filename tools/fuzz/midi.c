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
static uint8_t sysex[2 * DAW_MIDI_SYSEX_MAX], sysex2[DAW_MIDI_SYSEX_MAX];
static uint32_t words[DAW_MIDI_SYSEX_MAX / 3 + 8];

static void check(const DAW_MIDI_EVENT *event, size_t count) {
  for (size_t i = 0; i < count; i++) {
    if (event[i].kind != DAW_MIDI_SYSEX) {
      continue;
    }

    if (!event[i].data || event[i].data < sysex ||
        event[i].data + event[i].len > sysex + sizeof sysex ||
        !daw_midi_sysex_ok(event[i].data, event[i].len)) {
      abort();
    }

    const size_t wanted = daw_midi_sysex_ump(event[i].data, event[i].len, words,
                                             sizeof words / sizeof words[0]);
    DAW_MIDI_EVENT out[4];
    size_t used = 0;
    memset(&back, 0, sizeof back);
    const size_t len = daw_midi_in_ump(&back, words, wanted, 0, out, 4, sysex2,
                                       sizeof sysex2, &used);

    if (wanted == 0 || len != 1 || out[0].len != event[i].len ||
        memcmp(out[0].data, event[i].data, event[i].len)) {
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
    const size_t part = size - at < step ? size - at : step;
    DAW_MIDI_EVENT events[64];
    size_t used = 0;
    size_t len;

    if (ump) {
      uint32_t w[64];
      const size_t wanted = part / 4 < 64 ? part / 4 : 64;

      memcpy(w, data + at, wanted * 4);
      len = daw_midi_in_ump(&in, w, wanted, 0, events, 64, sysex, sizeof sysex,
                            &used);
    }

    else {
      len = daw_midi_in_bytes(&in, data + at, part, 0, events, 64, sysex,
                              sizeof sysex, &used);
    }

    if (len > 64 || used > sizeof sysex) {
      abort();
    }

    check(events, len);
  }

  return 0;
}
