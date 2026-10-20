#include "sample_load.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io/audio.h"

DAW_SAMPLE *daw_sample_load(DAW_PROJECT *p, const char *path, uint64_t head,
                            char *err, size_t errlen) {
  for (size_t i = 0; i < p->n_samples; i++) {
    if (p->samples[i]->path && !strcmp(p->samples[i]->path, path)) {
      return p->samples[i];
    }
  }
  float *frames;
  uint64_t n;
  int complete;
  DAW_AUDIO_INFO in;
  if (!daw_audio_load(path, head, &frames, &n, &complete, &in, err, errlen)) {
    return NULL;
  }
  if (!complete && in.has_loop && in.loop_end > in.loop_start) {
    /* a loop goes round in memory: the whole of it */
    free(frames);
    if (!daw_audio_load(path, 0, &frames, &n, &complete, &in, err, errlen)) {
      return NULL;
    }
  }
  if (n > UINT32_MAX) {
    n = UINT32_MAX;
  }
  DAW_SAMPLE *s =
      daw_sample_add(p, path, frames, (uint32_t)n, in.rate, in.channels);
  if (!s) {
    snprintf(err, errlen, "%s: out of memory", path);
    return NULL;
  }
  s->streamed = !complete;
  s->total = complete ? n : 0;
  s->has_root = in.has_root;
  s->root = in.root_note;
  s->has_loop = in.has_loop && in.loop_end > in.loop_start;
  s->loop_start = in.loop_start;
  s->loop_end = in.loop_end;
  return s;
}

DAW_SAMPLE *daw_sample_load_ir(DAW_PROJECT *p, const char *path, char *err,
                               size_t errlen) {
  for (size_t i = 0; i < p->n_samples; i++) {
    if (p->samples[i]->all_channels && !strcmp(p->samples[i]->path, path)) {
      return p->samples[i];
    }
  }
  float *frames;
  uint64_t n;
  DAW_AUDIO_INFO in;
  if (!daw_audio_load_all(path, &frames, &n, &in, err, errlen)) {
    return NULL;
  }
  DAW_SAMPLE *s =
      daw_sample_add(p, path, frames, n > UINT32_MAX ? UINT32_MAX : (uint32_t)n,
                     in.rate, in.channels);
  if (!s) {
    snprintf(err, errlen, "%s: out of memory", path);
    return NULL;
  }
  s->total = n;
  s->all_channels = 1;
  return s;
}
