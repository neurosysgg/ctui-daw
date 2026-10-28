/* libFuzzer on the .vstpreset reader (src/io/plugins/vstpreset.c): a file from
 * outside (a .dawproject's plugin state). `tools/fuzz.py vstpreset`
 * builds and runs it (seeds in tools/fuzz/seeds/vstpreset/). What it
 * reads must make a preset that reads back the same. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "io/plugins/vstpreset.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  char cid[33];
  void *blob = NULL, *again = NULL;
  size_t blen, plen, alen;
  if (!daw_vstpreset_read(data, size, cid, &blob, &blen)) {
    return 0;
  }
  void *p = daw_vstpreset_make(cid, blob, blen, &plen);
  if (!p || !daw_vstpreset_read(p, plen, NULL, &again, &alen) || alen != blen ||
      memcmp(again, blob, blen)) {
    abort();
  }
  free(again);
  free(p);
  free(blob);
  return 0;
}
