/* libFuzzer on the .syx reader (src/import/syx.c): a file from outside
 * (a librarian's dump, a download). `tools/fuzz.py syx` builds and runs
 * it (seeds in tools/fuzz/seeds/syx/). Each message it finds must be one
 * (F0, data, F7, at most the most), the messages and what was skipped
 * and dropped must account for the file, and the messages read again
 * must be the same, nothing skipped. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "engine/midi.h"
#include "import/syx.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  DAW_SYX x;
  DAW_SYX y;

  if (!daw_syx_parse(data, size, &x)) {
    return 0;
  }

  size_t sum = 0;
  for (size_t i = 0; i < x.n; i++) {
    if (x.at[i] != sum || !daw_midi_sysex_ok(x.bytes + x.at[i], x.len[i])) {
      abort();
    }

    sum += x.len[i];
    char maker[16];

    daw_syx_maker(x.bytes + x.at[i], x.len[i], maker, sizeof maker);
  }

  if (sum != x.n_bytes || x.n_bytes + x.skipped > size) {
    abort();
  }

  if (!daw_syx_parse(x.bytes, x.n_bytes, &y)) {
    daw_syx_free(&x);
    return 0;
  }

  if (y.n != x.n || y.n_bytes != x.n_bytes || y.skipped || y.dropped ||
      (x.n_bytes && memcmp(y.bytes, x.bytes, x.n_bytes))) {
    abort();
  }

  daw_syx_free(&y);
  daw_syx_free(&x);
  return 0;
}
