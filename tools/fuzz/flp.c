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

static DAW_SAMPLE *fake_clip(void *user, DAW_PROJECT *p, const char *path,
                             char *err, size_t errlen) {
  (void)user;
  (void)err;
  (void)errlen;
  const size_t n = (strlen(path) % 8 + 1) * (RATE / 8);
  float *x = calloc(n, sizeof(float));
  DAW_SAMPLE *s = x ? daw_sample_add(p, path, x, (uint32_t)n, RATE, 1) : NULL;
  if (s) {
    s->total = n;
  }
  return s;
}

static DAW_KEYMAP *fake_keymap(void *user, DAW_PROJECT *p, const char *path,
                               int one_shot, char *err, size_t errlen) {
  DAW_SAMPLE *s = fake_clip(user, p, path, err, errlen);
  DAW_KEYMAP *k = s ? daw_keymap_add(p, "fuzz") : NULL;
  DAW_REGION *r = k ? daw_keymap_region(k, s) : NULL;
  if (r && one_shot) {
    r->loop_mode = DAW_LOOP_ONE_SHOT;
  }
  return r ? k : NULL;
}

static DAW_FLP_FILES FILES = {fake_clip, fake_keymap, NULL, NULL,
                              NULL,      0,           NULL, 0};

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  char err[256], *report = NULL;
  /* the consolidated parts played live (flp_live.c) on odd last bytes */
  FILES.live = size && (data[size - 1] & 1);
  DAW_PROJECT *p =
      daw_flp_parse(data, size, RATE, &FILES, &report, err, sizeof err);
  if (!p) {
    if (report) {
      abort(); /* no report without a project */
    }
    return 0;
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    const DAW_TRACK *t = p->tracks[i];
    if (t->parent >= (int)i ||
        (t->parent >= 0 && p->tracks[t->parent]->kind != DAW_TRACK_GROUP) ||
        (t->kind == DAW_TRACK_RETURN && t->parent != -1)) {
      abort();
    }
    for (int k = 0; k < DAW_SENDS; k++) {
      if (!(t->chain.mixer.send[k] >= 0) || !(t->chain.mixer.volume >= 0) ||
          !(t->chain.mixer.pan >= -1 && t->chain.mixer.pan <= 1)) {
        abort();
      }
    }
    for (size_t k = 0; k < t->n_clips; k++) {
      const DAW_CLIP *c = t->clips[k];
      if (c->length <= 0 || c->start < 0 ||
          (c->sample &&
           (c->offset < 0 || c->offset > (int64_t)c->sample->total ||
            (c->warp && (c->bpm_milli < 20000 || c->bpm_milli > 999000))))) {
        abort();
      }
      for (size_t j = 0; j < c->n_notes; j++) {
        if (c->notes[j].pitch > 127 || c->notes[j].length <= 0 ||
            c->notes[j].start < 0 || c->notes[j].start >= c->length ||
            !(c->notes[j].velocity > 0 && c->notes[j].velocity <= 1)) {
          abort();
        }
      }
    }
  }
  free(report);
  daw_project_free(p);
  return 0;
}
