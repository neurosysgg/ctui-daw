/* libFuzzer on the FL Studio import (src/import/flp/): files from
 * outside -- the events, the patterns' notes, the playlist's items, the
 * plugin wrapper's records and a VST3's state in them, the mixer's
 * inserts, routing and values (a tree of groups, returns at the end). An audio
 * clip's sample is silence, an eighth of a second to a second by its path's
 * length, a sampler's a keymap of it; no states written. `tools/fuzz.py
 * flp` builds and runs it (seeds in tools/fuzz/seeds/flp/, written by
 * `FLP_SEEDS=DIR build/test/flp_test`). */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "engine/model.h"
#include "import/flp/flp.h"

#define RATE 48000

static DAW_SAMPLE *fake_clip(void *user, DAW_PROJECT *project, const char *path,
                             char *err, size_t errlen) {
  (void)user;
  (void)err;
  (void)errlen;
  const size_t len = (strlen(path) % 8 + 1) * (RATE / 8);
  float *x = calloc(len, sizeof(float));
  DAW_SAMPLE *sample =
      x ? daw_sample_add(project, path, x, (uint32_t)len, RATE, 1) : NULL;

  if (sample) {
    sample->total = len;
  }

  return sample;
}

static DAW_KEYMAP *fake_keymap(void *user, DAW_PROJECT *project,
                               const char *path, int one_shot, char *err,
                               size_t errlen) {
  DAW_SAMPLE *sample = fake_clip(user, project, path, err, errlen);
  DAW_KEYMAP *keymap = sample ? daw_keymap_add(project, "fuzz") : NULL;
  DAW_REGION *region = keymap ? daw_keymap_region(keymap, sample) : NULL;

  if (region && one_shot) {
    region->loop_mode = DAW_LOOP_ONE_SHOT;
  }

  return region ? keymap : NULL;
}

static DAW_FLP_FILES FILES = {fake_clip, fake_keymap, NULL, NULL,
                              NULL,      0,           NULL, 0};

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  char err[256];
  char *report = NULL;
  /* the consolidated parts played live (flp_live.c) on odd last bytes */
  FILES.live = size && (data[size - 1] & 1);
  DAW_PROJECT *project =
      daw_flp_parse(data, size, RATE, &FILES, &report, err, sizeof err);

  if (!project) {
    if (report) {
      abort(); /* no report without a project */
    }

    return 0;
  }

  for (size_t i = 0; i < project->n_tracks; i++) {
    const DAW_TRACK *track = project->tracks[i];
    if (track->parent >= (int)i ||
        (track->parent >= 0 &&
         project->tracks[track->parent]->kind != DAW_TRACK_GROUP) ||
        (track->kind == DAW_TRACK_RETURN && track->parent != -1)) {
      abort();
    }

    for (int k = 0; k < DAW_SENDS; k++) {
      if (!(track->chain.mixer.send[k] >= 0) ||
          !(track->chain.mixer.volume >= 0) ||
          !(track->chain.mixer.pan >= -1 && track->chain.mixer.pan <= 1)) {
        abort();
      }
    }

    for (size_t k = 0; k < track->n_clips; k++) {
      const DAW_CLIP *clip = track->clips[k];
      if (clip->length <= 0 || clip->start < 0 ||
          (clip->sample &&
           (clip->offset < 0 || clip->offset > (int64_t)clip->sample->total ||
            (clip->warp &&
             (clip->bpm_milli < 20000 || clip->bpm_milli > 999000))))) {
        abort();
      }

      for (size_t j = 0; j < clip->n_notes; j++) {
        if (clip->notes[j].pitch > 127 || clip->notes[j].length <= 0 ||
            clip->notes[j].start < 0 || clip->notes[j].start >= clip->length ||
            !(clip->notes[j].velocity > 0 && clip->notes[j].velocity <= 1)) {
          abort();
        }
      }
    }
  }

  free(report);
  daw_project_free(project);
  return 0;
}
