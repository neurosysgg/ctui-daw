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

static DAW_SAMPLE *fake_sample(void *user, DAW_PROJECT *project,
                               const char *path, int external, char *err,
                               size_t errlen) {
  (void)user;
  (void)external;
  (void)err;
  (void)errlen;

  for (size_t i = 0; i < project->n_samples; i++) {
    if (!strcmp(project->samples[i]->path, path)) {
      return project->samples[i];
    }
  }

  const size_t len = (strlen(path) % 8 + 1) * (RATE / 8);
  float *x = calloc(len, sizeof(float));
  DAW_SAMPLE *sample =
      x ? daw_sample_add(project, path, x, (uint32_t)len, RATE, 1) : NULL;

  if (sample) {
    sample->total = len;
  }

  return sample;
}

static const DAW_DP_FILES FILES = {fake_sample, NULL, NULL};

/* an audio clip's: its offset in the file, its markers rising in both and
 * no more than a clip holds, a warped one's BPM in range */
static int audio_ok(const DAW_CLIP *clip) {
  if (clip->offset < 0 || clip->offset > (int64_t)clip->sample->total ||
      clip->n_markers > DAW_CLIP_MARKERS_MAX ||
      (clip->warp && (clip->bpm_milli < 20000 || clip->bpm_milli > 999000))) {
    return 0;
  }

  for (size_t j = 1; j < clip->n_markers; j++) {
    if (clip->markers[j].tick <= clip->markers[j - 1].tick ||
        clip->markers[j].frame <= clip->markers[j - 1].frame) {
      return 0;
    }
  }

  return 1;
}

static void project(const char *xml, size_t len) {
  char err[256];
  char *report = NULL;
  DAW_PROJECT *project =
      daw_dawproject_parse(xml, len, RATE, &FILES, &report, err, sizeof err);

  if (!project) {
    if (report) {
      abort(); /* no report without a project */
    }

    return;
  }

  for (size_t i = 0; i < project->n_tracks; i++) {
    const DAW_TRACK *track = project->tracks[i];
    if (track->parent >= (int)i ||
        (track->parent >= 0 &&
         project->tracks[track->parent]->kind != DAW_TRACK_GROUP)) {
      abort();
    }

    for (size_t k = 0; k < track->n_clips; k++) {
      const DAW_CLIP *clip = track->clips[k];
      if (clip->length <= 0 || (clip->sample && !audio_ok(clip))) {
        abort();
      }

      for (size_t j = 0; j < clip->n_notes; j++) {
        if (clip->notes[j].pitch > 127 || clip->notes[j].length <= 0 ||
            clip->notes[j].start < 0 || clip->notes[j].start >= clip->length) {
          abort();
        }
      }
    }
  }

  free(report);
  daw_project_free(project);
}

/* the same bytes as a metadata.xml: each field short and trimmed */
static void metadata(const char *xml, size_t len) {
  DAW_PROJECT *project = daw_project_new(RATE);
  if (!project || !daw_dawproject_metadata(project, xml, len)) {
    abort(); /* nothing allocated big enough to fail */
  }

  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    const char *info = project->info[i];
    if (info && (!info[0] || strlen(info) > 4096 || info[0] == ' ' ||
                 info[strlen(info) - 1] == ' ')) {
      abort();
    }
  }

  daw_project_free(project);
}

static void directory(const unsigned char *data, size_t byte_len) {
  uint64_t at;
  uint64_t len;
  char err[256];
  DAW_ZIP zip = {.fd = -1};

  if (daw_zip_locate(data, byte_len, 0, &at, &len, err, sizeof err) &&
      at <= byte_len && len <= byte_len - at) {
    if (daw_zip_directory(&zip, data + at, (size_t)len, err, sizeof err)) {
      daw_zip_close(&zip);
    }
  }

  /* the whole input as a directory too */
  if (daw_zip_directory(&zip, data, byte_len, err, sizeof err)) {
    daw_zip_close(&zip);
  }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size == 0) {
    return 0;
  }

  if (data[0] & 1) {
    directory(data + 1, size - 1);
  }

  else {
    project((const char *)data + 1, size - 1);
    metadata((const char *)data + 1, size - 1);
  }

  return 0;
}
