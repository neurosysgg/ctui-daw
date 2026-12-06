#include "tonal_src.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"

float *daw_tonal_source(const DAW_SAMPLE *smp, int reversed,
                        const DAW_TONAL_SPEC *sp, char *err, size_t errlen) {
  const uint32_t ch = sp->channels, sch = smp->channels ? smp->channels : 1;
  const uint64_t n = (uint64_t)sp->count;
  /* the file's frames: a reversed span is its mirror's */
  const uint64_t first =
      reversed ? smp->total - (uint64_t)sp->first - n : (uint64_t)sp->first;
  float *out = malloc((n ? n : 1) * ch * sizeof(float));
  if (!out) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  const int held =
      !smp->streamed && smp->frames && first + n <= (uint64_t)smp->frame_count;
  if (held) {
    for (uint64_t i = 0; i < n; i++) {
      for (uint32_t c = 0; c < ch; c++) {
        out[i * ch + c] = smp->frames[(first + i) * sch + (c < sch ? c : 0)];
      }
    }
  } else {
    DAW_AUDIO_INFO in;
    DAW_AUDIO_FILE *f =
        smp->path ? daw_audio_open(smp->path, &in, err, errlen) : NULL;
    if (!f) {
      if (!smp->path) {
        snprintf(err, errlen, "its frames aren't in a file");
      }
      free(out);
      return NULL;
    }
    const uint32_t fch = in.channels ? in.channels : 1;
    float *buf = fch == ch ? out : malloc((n ? n : 1) * fch * sizeof(float));
    const size_t got =
        buf && daw_audio_seek(f, first) ? daw_audio_read(f, buf, n) : 0;
    daw_audio_close(f);
    if (got != n) {
      snprintf(err, errlen, "%s: can't read there", smp->path);
      if (buf != out) {
        free(buf);
      }
      free(out);
      return NULL;
    }
    if (buf != out) {
      for (uint64_t i = 0; i < n; i++) {
        for (uint32_t c = 0; c < ch; c++) {
          out[i * ch + c] = buf[i * fch + (c < fch ? c : 0)];
        }
      }
      free(buf);
    }
  }
  if (reversed) { /* the mirror's order */
    for (uint64_t a = 0, b = n ? n - 1 : 0; a < b; a++, b--) {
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

static void make_one(void *ctx, const DAW_CLIP *c, uint64_t key,
                     DAW_TONAL_SPEC *sp) {
  MAKE *m = ctx;
  char err[512];
  float *src = daw_tonal_source(c->sample, (c->fx & DAW_CLIP_REVERSE) != 0, sp,
                                err, sizeof err);
  float *frames = src ? daw_tonal_render(sp, src) : NULL;
  free(src);
  if (src && !frames) {
    snprintf(err, sizeof err, "out of memory");
  }
  if (!frames || !daw_tonal_keep(m->p, key, sp, frames)) {
    if (m->ok) {
      snprintf(m->err, m->errlen, "A clip's render: %s",
               frames ? "out of memory" : err);
    }
    m->ok = 0;
  }
}

int daw_tonal_make_all(DAW_PROJECT *p, char *err, size_t errlen) {
  MAKE m = {p, err, errlen, 1};
  daw_tonal_sync(p, 0, 0, 0, make_one, &m);
  daw_tonal_sync(p, 0, 0, 0, NULL, NULL); /* each assigned */
  return m.ok;
}
