/* libFuzzer on the .dawproject import (src/import/dawproject.c, zip.c):
 * files from outside. The first byte picks: even, the rest is a
 * project.xml (no audio, no states read); odd, a zip's end and central
 * directory. `make fuzz-dawproject` builds tools/fuzz/dawproject-fuzz;
 * run it with a corpus dir (tools/fuzz/seeds/dawproject/ to start),
 * -timeout=2 and -max_total_time=S. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "import/dawproject.h"
#include "import/zip.h"

static void project(const char *xml, size_t n) {
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      daw_dawproject_parse(xml, n, 48000, NULL, &report, err, sizeof err);
  if (!p) {
    if (report) {
      abort(); /* no report without a project */
    }
    return;
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    const DAW_TRACK *t = p->tracks[i];
    if (t->parent >= (int)i ||
        (t->parent >= 0 && p->tracks[t->parent]->kind != DAW_TRACK_GROUP)) {
      abort();
    }
    for (size_t k = 0; k < t->n_clips; k++) {
      const DAW_CLIP *c = t->clips[k];
      if (c->length <= 0) {
        abort();
      }
      for (size_t j = 0; j < c->n_notes; j++) {
        if (c->notes[j].pitch > 127 || c->notes[j].length <= 0 ||
            c->notes[j].start < 0 || c->notes[j].start >= c->length) {
          abort();
        }
      }
    }
  }
  free(report);
  daw_project_free(p);
}

static void directory(const unsigned char *d, size_t n) {
  uint64_t at, len;
  char err[256];
  DAW_ZIP z = {.fd = -1};
  if (daw_zip_locate(d, n, 0, &at, &len, err, sizeof err) && at <= n &&
      len <= n - at) {
    if (daw_zip_directory(&z, d + at, (size_t)len, err, sizeof err)) {
      daw_zip_close(&z);
    }
  }
  /* the whole input as a directory too */
  if (daw_zip_directory(&z, d, n, err, sizeof err)) {
    daw_zip_close(&z);
  }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size == 0) {
    return 0;
  }
  if (data[0] & 1) {
    directory(data + 1, size - 1);
  } else {
    project((const char *)data + 1, size - 1);
  }
  return 0;
}
