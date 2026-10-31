#include "sample_load.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io/audio.h"

DAW_SAMPLE *daw_sample_missing(DAW_PROJECT *p, const char *path, int *fresh) {
  *fresh = 0;
  for (size_t i = 0; i < p->n_samples; i++) {
    DAW_SAMPLE *s = p->samples[i];
    if (s->missing && !strcmp(s->path, path)) {
      return s;
    }
  }
  DAW_SAMPLE *s = daw_sample_add(p, path, NULL, 0, p->rate, 2);
  if (s) {
    s->loading = s->missing = 1;
    *fresh = 1;
  }
  return s;
}

DAW_SAMPLE *daw_sample_load(DAW_PROJECT *p, const char *path, uint64_t head,
                            char *err, size_t errlen) {
  for (size_t i = 0; i < p->n_samples; i++) {
    /* not a clip's placeholder (u1b): it's filled on the UI's side while
     * the plans that would play it don't */
    if (p->samples[i]->path && !p->samples[i]->loading &&
        !strcmp(p->samples[i]->path, path)) {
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
    if (p->samples[i]->all_channels && !p->samples[i]->loading &&
        !strcmp(p->samples[i]->path, path)) {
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

DAW_SAMPLE *daw_sample_ir_placeholder(DAW_PROJECT *p, const char *path,
                                      int *fresh, char *err, size_t errlen) {
  *fresh = 0;
  for (size_t i = 0; i < p->n_samples; i++) {
    if (p->samples[i]->all_channels && !strcmp(p->samples[i]->path, path)) {
      return p->samples[i]; /* read, or being read */
    }
  }
  DAW_AUDIO_INFO in;
  DAW_AUDIO_FILE *f = daw_audio_open(path, &in, err, errlen);
  if (!f) {
    return NULL;
  }
  daw_audio_close(f);
  DAW_SAMPLE *s = daw_sample_add(p, path, NULL, 0, in.rate, in.channels_in);
  if (!s) {
    snprintf(err, errlen, "%s: out of memory", path);
    return NULL;
  }
  s->total = (uint64_t)(in.seconds * in.rate + 0.5);
  s->all_channels = 1;
  s->loading = 1;
  *fresh = 1;
  return s;
}

void daw_sample_ir_fill(DAW_SAMPLE *s, float *frames, uint64_t n, uint32_t rate,
                        uint32_t channels) {
  free(s->frames);
  s->frames = frames;
  s->frame_count = n > UINT32_MAX ? UINT32_MAX : (uint32_t)n;
  s->rate = rate;
  s->channels = channels;
  s->total = n;
  s->loading = 0;
}
