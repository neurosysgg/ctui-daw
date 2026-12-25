#include "tonal_src.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"

float *daw_tonal_source(const DAW_SAMPLE *sample, int reversed,
                        const DAW_TONAL_SPEC *spec, char *err, size_t errlen) {
  const uint32_t ch = spec->channels;
  const uint32_t channels = sample->channels ? sample->channels : 1;
  const uint64_t count = (uint64_t)spec->count;
  /* the file's frames: a reversed span is its mirror's */
  const uint64_t first = reversed
                             ? sample->total - (uint64_t)spec->first - count
                             : (uint64_t)spec->first;
  float *out = malloc((count ? count : 1) * ch * sizeof(float));

  if (!out) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  const int held = !sample->streamed && sample->frames &&
                   first + count <= (uint64_t)sample->frame_count;
  if (held) {
    for (uint64_t i = 0; i < count; i++) {
      for (uint32_t c = 0; c < ch; c++) {
        out[i * ch + c] =
            sample->frames[(first + i) * channels + (c < channels ? c : 0)];
      }
    }
  }

  else {
    DAW_AUDIO_INFO info;
    DAW_AUDIO_FILE *audio =
        sample->path ? daw_audio_open(sample->path, &info, err, errlen) : NULL;

    if (!audio) {
      if (!sample->path) {
        snprintf(err, errlen, "its frames aren't in a file");
      }

      free(out);
      return NULL;
    }

    const uint32_t fch = info.channels ? info.channels : 1;
    float *buf =
        fch == ch ? out : malloc((count ? count : 1) * fch * sizeof(float));
    const size_t got = buf && daw_audio_seek(audio, first)
                           ? daw_audio_read(audio, buf, count)
                           : 0;

    daw_audio_close(audio);
    if (got != count) {
      snprintf(err, errlen, "%s: can't read there", sample->path);
      if (buf != out) {
        free(buf);
      }

      free(out);
      return NULL;
    }

    if (buf != out) {
      for (uint64_t i = 0; i < count; i++) {
        for (uint32_t c = 0; c < ch; c++) {
          out[i * ch + c] = buf[i * fch + (c < fch ? c : 0)];
        }
      }

      free(buf);
    }
  }

  if (reversed) {
    /* the mirror's order */
    for (uint64_t a = 0, b = count ? count - 1 : 0; a < b; a++, b--) {
      for (uint32_t c = 0; c < ch; c++) {
        const float t = out[a * ch + c];
        out[a * ch + c] = out[b * ch + c];
        out[b * ch + c] = t;
      }
    }
  }

  return out;
}

typedef struct {
  DAW_PROJECT *p;
  char *err;
  size_t errlen;
  int ok;
} MAKE;

static void make_one(void *ctx, const DAW_CLIP *clip, uint64_t key,
                     DAW_TONAL_SPEC *spec) {
  MAKE *make = ctx;
  char err[512];
  float *src = daw_tonal_source(
      clip->sample, (clip->fx & DAW_CLIP_REVERSE) != 0, spec, err, sizeof err);
  float *frames = src ? daw_tonal_render(spec, src) : NULL;

  free(src);
  if (src && !frames) {
    snprintf(err, sizeof err, "out of memory");
  }

  if (!frames || !daw_tonal_keep(make->p, key, spec, frames)) {
    if (make->ok) {
      snprintf(make->err, make->errlen, "A clip's render: %s",
               frames ? "out of memory" : err);
    }

    make->ok = 0;
  }
}

int daw_tonal_make_all(DAW_PROJECT *project, char *err, size_t errlen) {
  MAKE make = {project, err, errlen, 1};
  daw_tonal_sync(project, 0, 0, 0, make_one, &make);
  daw_tonal_sync(project, 0, 0, 0, NULL, NULL); /* each assigned */

  return make.ok;
}
