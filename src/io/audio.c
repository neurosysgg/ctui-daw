#include "audio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decode/any.h"

#define CHUNK 4096 /* frames a decode call takes */

struct DAW_AUDIO_FILE {
  MUS_ANY_DECODER st;
  MUS_DECODER dec;
  uint32_t ch_in, ch_out;
  float *scratch; /* CHUNK frames of the file's channels */
};

int daw_audio_is_audio(const char *path) {
  return mus_format_is_recognized(path);
}

/* every channel the file has (all), else its first two */
static DAW_AUDIO_FILE *open_file(const char *path, DAW_AUDIO_INFO *info,
                                 int all, char *err, size_t errlen) {
  DAW_AUDIO_FILE *f = calloc(1, sizeof(*f));
  if (!f) {
    snprintf(err, errlen, "%s: out of memory", path);
    return NULL;
  }
  MUS_AUDIO_FORMAT fmt = {0};
  MUS_TRACK_INFO ti;
  memset(&ti, 0, sizeof ti);
  if (mus_decoder_open(path, &f->st, &f->dec, &fmt, &ti) != 0) {
    snprintf(err, errlen, "%s: not audio we can read", path);
    free(f);
    return NULL;
  }
  f->ch_in = (uint32_t)fmt.channels;
  f->ch_out = f->ch_in > 2 && !all ? 2 : f->ch_in;
  f->scratch = malloc((size_t)CHUNK * f->ch_in * sizeof(float));
  if (!f->scratch || fmt.sample_rate <= 0 || f->ch_in < 1) {
    snprintf(err, errlen, "%s: %s", path,
             f->scratch ? "no audio in it" : "out of memory");
    daw_audio_close(f);
    return NULL;
  }
  if (info) {
    memset(info, 0, sizeof(*info));
    info->rate = (uint32_t)fmt.sample_rate;
    info->channels = f->ch_out;
    info->channels_in = f->ch_in;
    info->has_root = ti.has_root;
    info->root_note = ti.root_note;
    info->fine_cents = ti.fine_cents;
    info->has_loop = ti.has_loop;
    info->loop_start = ti.loop_start;
    info->loop_end = ti.loop_end;
    info->seconds = ti.duration_sec;
    snprintf(info->codec, sizeof info->codec, "%s", ti.codec);
  }
  return f;
}

DAW_AUDIO_FILE *daw_audio_open(const char *path, DAW_AUDIO_INFO *info,
                               char *err, size_t errlen) {
  return open_file(path, info, 0, err, errlen);
}

void daw_audio_close(DAW_AUDIO_FILE *f) {
  if (!f) {
    return;
  }
  if (f->dec.close) {
    f->dec.close(f->dec.state);
  }
  free(f->scratch);
  free(f);
}

size_t daw_audio_read(DAW_AUDIO_FILE *f, float *out, size_t frames) {
  size_t done = 0;
  while (done < frames) {
    size_t want = frames - done < CHUNK ? frames - done : CHUNK;
    float *dst = f->ch_in == f->ch_out ? out + done * f->ch_out : f->scratch;
    size_t got = f->dec.decode(f->dec.state, dst, want);
    if (got == 0) {
      break;
    }
    if (dst == f->scratch) {
      for (size_t i = 0; i < got; i++) {
        out[(done + i) * 2] = f->scratch[i * f->ch_in];
        out[(done + i) * 2 + 1] = f->scratch[i * f->ch_in + 1];
      }
    }
    done += got;
  }
  return done;
}

int daw_audio_seek(DAW_AUDIO_FILE *f, uint64_t frame) {
  return f->dec.seek && f->dec.seek(f->dec.state, frame) == 0;
}

static int load(const char *path, uint64_t max, int all_channels,
                float **frames, uint64_t *n, int *complete,
                DAW_AUDIO_INFO *info, char *err, size_t errlen) {
  DAW_AUDIO_INFO in;
  DAW_AUDIO_FILE *f = open_file(path, &in, all_channels, err, errlen);
  if (!f) {
    return 0;
  }
  uint32_t ch = in.channels;
  /* the length's guess, then doubling: a decoder's is close, not exact */
  uint64_t cap = (uint64_t)(in.seconds * in.rate) + CHUNK;
  if (max && cap > max) {
    cap = max;
  }
  float *all = NULL;
  uint64_t got = 0;
  int end = 0;
  for (;;) {
    if (got == cap) {
      if (max && cap == max) {
        break;
      }
      cap *= 2;
      cap = max && cap > max ? max : cap;
    }
    float *grown = realloc(all, (size_t)cap * ch * sizeof(float));
    if (!grown) {
      free(all);
      daw_audio_close(f);
      snprintf(err, errlen, "%s: out of memory", path);
      return 0;
    }
    all = grown;
    size_t r = daw_audio_read(f, all + got * ch, (size_t)(cap - got));
    got += r;
    if (got < cap) {
      end = 1;
      break;
    }
  }
  if (!end && max) {
    /* exactly max frames: the whole file only if nothing comes after */
    float probe[2];
    end = daw_audio_read(f, probe, 1) == 0;
  }
  daw_audio_close(f);
  if (got == 0) {
    free(all);
    snprintf(err, errlen, "%s: no audio in it", path);
    return 0;
  }
  float *fit = realloc(all, (size_t)got * ch * sizeof(float));
  *frames = fit ? fit : all;
  *n = got;
  if (complete) {
    *complete = end;
  }
  if (info) {
    *info = in;
  }
  return 1;
}

int daw_audio_load(const char *path, uint64_t max, float **frames, uint64_t *n,
                   int *complete, DAW_AUDIO_INFO *info, char *err,
                   size_t errlen) {
  return load(path, max, 0, frames, n, complete, info, err, errlen);
}

int daw_audio_load_all(const char *path, float **frames, uint64_t *n,
                       DAW_AUDIO_INFO *info, char *err, size_t errlen) {
  return load(path, 0, 1, frames, n, NULL, info, err, errlen);
}
