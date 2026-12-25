#include "sample_load.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io/audio.h"

DAW_SAMPLE *daw_sample_missing(DAW_PROJECT *project, const char *path,
                               int *fresh) {
  *fresh = 0;
  for (size_t i = 0; i < project->n_samples; i++) {
    DAW_SAMPLE *sample = project->samples[i];
    if (sample->missing && !strcmp(sample->path, path)) {
      return sample;
    }
  }

  DAW_SAMPLE *sample = daw_sample_add(project, path, NULL, 0, project->rate, 2);
  if (sample) {
    sample->loading = sample->missing = 1;
    *fresh = 1;
  }

  return sample;
}

DAW_SAMPLE *daw_sample_load(DAW_PROJECT *project, const char *path,
                            uint64_t head, char *err, size_t errlen) {
  for (size_t i = 0; i < project->n_samples; i++) {
    /* not a clip's placeholder (u1b): it's filled on the UI's side while
     * the plans that would play it don't */
    if (project->samples[i]->path && !project->samples[i]->loading &&
        !strcmp(project->samples[i]->path, path)) {
      return project->samples[i];
    }
  }

  float *frames;
  uint64_t count;
  int complete;
  DAW_AUDIO_INFO info;

  if (!daw_audio_load(path, head, &frames, &count, &complete, &info, err,
                      errlen)) {
    return NULL;
  }

  if (!complete && info.has_loop && info.loop_end > info.loop_start) {
    /* a loop goes round in memory: the whole of it */
    free(frames);
    if (!daw_audio_load(path, 0, &frames, &count, &complete, &info, err,
                        errlen)) {
      return NULL;
    }
  }

  if (count > UINT32_MAX) {
    count = UINT32_MAX;
  }

  DAW_SAMPLE *sample = daw_sample_add(project, path, frames, (uint32_t)count,
                                      info.rate, info.channels);
  if (!sample) {
    snprintf(err, errlen, "%s: out of memory", path);
    return NULL;
  }

  sample->streamed = !complete;
  sample->total = complete ? count : 0;
  sample->has_root = info.has_root;
  sample->root = info.root_note;
  sample->has_loop = info.has_loop && info.loop_end > info.loop_start;
  sample->loop_start = info.loop_start;
  sample->loop_end = info.loop_end;

  return sample;
}

DAW_SAMPLE *daw_sample_load_ir(DAW_PROJECT *project, const char *path,
                               char *err, size_t errlen) {
  for (size_t i = 0; i < project->n_samples; i++) {
    if (project->samples[i]->all_channels && !project->samples[i]->loading &&
        !strcmp(project->samples[i]->path, path)) {
      return project->samples[i];
    }
  }

  float *frames;
  uint64_t count;
  DAW_AUDIO_INFO info;

  if (!daw_audio_load_all(path, &frames, &count, &info, err, errlen)) {
    return NULL;
  }

  DAW_SAMPLE *sample = daw_sample_add(
      project, path, frames, count > UINT32_MAX ? UINT32_MAX : (uint32_t)count,
      info.rate, info.channels);
  if (!sample) {
    snprintf(err, errlen, "%s: out of memory", path);
    return NULL;
  }

  sample->total = count;
  sample->all_channels = 1;
  return sample;
}

DAW_SAMPLE *daw_sample_ir_placeholder(DAW_PROJECT *project, const char *path,
                                      int *fresh, char *err, size_t errlen) {
  *fresh = 0;
  for (size_t i = 0; i < project->n_samples; i++) {
    if (project->samples[i]->all_channels &&
        !strcmp(project->samples[i]->path, path)) {
      return project->samples[i]; /* read, or being read */
    }
  }

  DAW_AUDIO_INFO info;
  DAW_AUDIO_FILE *audio = daw_audio_open(path, &info, err, errlen);

  if (!audio) {
    return NULL;
  }

  daw_audio_close(audio);
  DAW_SAMPLE *sample =
      daw_sample_add(project, path, NULL, 0, info.rate, info.channels_in);

  if (!sample) {
    snprintf(err, errlen, "%s: out of memory", path);
    return NULL;
  }

  sample->total = (uint64_t)(info.seconds * info.rate + 0.5);
  sample->all_channels = 1;
  sample->loading = 1;
  *fresh = 1;

  return sample;
}

void daw_sample_ir_fill(DAW_SAMPLE *sample, float *frames, uint64_t count,
                        uint32_t rate, uint32_t channels) {
  free(sample->frames);
  sample->frames = frames;
  sample->frame_count = count > UINT32_MAX ? UINT32_MAX : (uint32_t)count;
  sample->rate = rate;
  sample->channels = channels;
  sample->total = count;
  sample->loading = 0;
}
