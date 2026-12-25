#define _DEFAULT_SOURCE /* strdup */

/* libFuzzer on the SFZ parser (src/import/sfz/sfz.c): text from outside.
 * `tools/fuzz.py sfz` builds and runs it (seeds in tools/fuzz/seeds/sfz/). */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "import/sfz/sfz.h"

/* an #include: a region and an include of its own (nesting, the cap) */
static char *include(void *user, const char *path) {
  (void)user;
  (void)path;
  return strdup("<region> sample=inc.wav key=c4\n#include \"x\"\n");
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  DAW_SFZ sfz;
  char err[256];

  if (daw_sfz_parse(&sfz, (const char *)data, size, include, NULL, err,
                    sizeof err)) {
    for (size_t i = 0; i < sfz.n_regions; i++) {
      const DAW_REGION *region = &sfz.regions[i].r;
      if (region->lokey > 127 || region->hikey > 127 || region->lovel < 1 ||
          region->hivel > 127 || region->root > 127 || !sfz.regions[i].sample) {
        abort();
      }
    }

    daw_sfz_free(&sfz);
  }

  return 0;
}
