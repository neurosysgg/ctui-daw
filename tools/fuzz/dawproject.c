/* libFuzzer on the .dawproject import (src/import/dawproject/dawproject.c,
 * zip.c): files from outside. The first byte picks: even, the rest is a
 * project.xml (its audio files silence, an eighth of a second to a
 * second by their path's length; no states read), then a metadata.xml;
 * odd, a zip's end and
 * central directory. `tools/fuzz.py dawproject` builds and runs it
 * (seeds in tools/fuzz/seeds/dawproject/). */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "engine/model.h"
#include "import/dawproject/dawproject.h"
#include "import/zip.h"

#define RATE 48000

static DAW_SAMPLE *fake_sample(void *user, DAW_PROJECT *p, const char *path,
                               int external, char *err, size_t errlen) {
  (void)user;
  (void)external;
  (void)err;
  (void)errlen;
  for (size_t i = 0; i < p->n_samples; i++) {
    if (!strcmp(p->samples[i]->path, path)) {
      return p->samples[i];
    }
  }
  const size_t n = (strlen(path) % 8 + 1) * (RATE / 8);
  float *x = calloc(n, sizeof(float));
  DAW_SAMPLE *s = x ? daw_sample_add(p, path, x, (uint32_t)n, RATE, 1) : NULL;
  if (s) {
    s->total = n;
  }
  return s;
}

static const DAW_DP_FILES FILES = {fake_sample, NULL, NULL};

/* an audio clip's: its offset in the file, its markers rising in both and
 * no more than a clip holds, a warped one's BPM in range */
static int audio_ok(const DAW_CLIP *c) {
  if (c->offset < 0 || c->offset > (int64_t)c->sample->total ||
      c->n_markers > DAW_CLIP_MARKERS_MAX ||
      (c->warp && (c->bpm_milli < 20000 || c->bpm_milli > 999000))) {
    return 0;
  }
  for (size_t j = 1; j < c->n_markers; j++) {
    if (c->markers[j].tick <= c->markers[j - 1].tick ||
        c->markers[j].frame <= c->markers[j - 1].frame) {
      return 0;
    }
  }
  return 1;
}

static void project(const char *xml, size_t n) {
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      daw_dawproject_parse(xml, n, RATE, &FILES, &report, err, sizeof err);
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
      if (c->length <= 0 || (c->sample && !audio_ok(c))) {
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

/* the same bytes as a metadata.xml: each field short and trimmed */
static void metadata(const char *xml, size_t n) {
  DAW_PROJECT *p = daw_project_new(RATE);
  if (!p || !daw_dawproject_metadata(p, xml, n)) {
    abort(); /* nothing allocated big enough to fail */
  }
  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    const char *v = p->info[i];
    if (v &&
        (!v[0] || strlen(v) > 4096 || v[0] == ' ' || v[strlen(v) - 1] == ' ')) {
      abort();
    }
  }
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

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size == 0) {
    return 0;
  }
  if (data[0] & 1) {
    directory(data + 1, size - 1);
  } else {
    project((const char *)data + 1, size - 1);
    metadata((const char *)data + 1, size - 1);
  }
  return 0;
}
