/* libFuzzer on the .vstpreset reader (src/io/vstpreset.c): a file from
 * outside (a .dawproject's plugin state). `make fuzz-vstpreset` builds
 * tools/fuzz/vstpreset-fuzz; run it with a corpus dir
 * (tools/fuzz/seeds/vstpreset/ to start) and -max_total_time=S. What it
 * reads must make a preset that reads back the same. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "io/vstpreset.h"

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
