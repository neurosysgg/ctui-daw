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
  DAW_AUDIO_FILE *audio = calloc(1, sizeof(*audio));
  if (!audio) {
    snprintf(err, errlen, "%s: out of memory", path);
    return NULL;
  }

  MUS_AUDIO_FORMAT fmt = {0};
  MUS_TRACK_INFO mus_track_info;
  memset(&mus_track_info, 0, sizeof mus_track_info);

  if (mus_decoder_open(path, &audio->st, &audio->dec, &fmt, &mus_track_info) !=
      0) {
    snprintf(err, errlen, "%s: not audio we can read", path);
    free(audio);
    return NULL;
  }

  audio->ch_in = (uint32_t)fmt.channels;
  audio->ch_out = audio->ch_in > 2 && !all ? 2 : audio->ch_in;
  audio->scratch = malloc((size_t)CHUNK * audio->ch_in * sizeof(float));

  if (!audio->scratch || fmt.sample_rate <= 0 || audio->ch_in < 1) {
    snprintf(err, errlen, "%s: %s", path,
             audio->scratch ? "no audio in it" : "out of memory");
    daw_audio_close(audio);
    return NULL;
  }

  if (info) {
    memset(info, 0, sizeof(*info));
    info->rate = (uint32_t)fmt.sample_rate;
    info->channels = audio->ch_out;
    info->channels_in = audio->ch_in;
    info->has_root = mus_track_info.has_root;
    info->root_note = mus_track_info.root_note;
    info->fine_cents = mus_track_info.fine_cents;
    info->has_loop = mus_track_info.has_loop;
    info->loop_start = mus_track_info.loop_start;
    info->loop_end = mus_track_info.loop_end;
    info->seconds = mus_track_info.duration_sec;
    snprintf(info->codec, sizeof info->codec, "%s", mus_track_info.codec);
  }

  return audio;
}

DAW_AUDIO_FILE *daw_audio_open(const char *path, DAW_AUDIO_INFO *info,
                               char *err, size_t errlen) {
  return open_file(path, info, 0, err, errlen);
}

void daw_audio_close(DAW_AUDIO_FILE *audio) {
  if (!audio) {
    return;
  }

  if (audio->dec.close) {
    audio->dec.close(audio->dec.state);
  }

  free(audio->scratch);
  free(audio);
}

size_t daw_audio_read(DAW_AUDIO_FILE *audio, float *out, size_t frames) {
  size_t done = 0;
  while (done < frames) {
    size_t want = frames - done < CHUNK ? frames - done : CHUNK;
    float *dst = audio->ch_in == audio->ch_out ? out + done * audio->ch_out
                                               : audio->scratch;
    size_t got = audio->dec.decode(audio->dec.state, dst, want);

    if (got == 0) {
      break;
    }

    if (dst == audio->scratch) {
      for (size_t i = 0; i < got; i++) {
        out[(done + i) * 2] = audio->scratch[i * audio->ch_in];
        out[(done + i) * 2 + 1] = audio->scratch[i * audio->ch_in + 1];
      }
    }

    done += got;
  }

  return done;
}

int daw_audio_seek(DAW_AUDIO_FILE *audio, uint64_t frame) {
  return audio->dec.seek && audio->dec.seek(audio->dec.state, frame) == 0;
}

static int load(const char *path, uint64_t max, int all_channels,
                float **frames, uint64_t *count, int *complete,
                DAW_AUDIO_INFO *info, char *err, size_t errlen) {
  DAW_AUDIO_INFO param_info;
  DAW_AUDIO_FILE *audio =
      open_file(path, &param_info, all_channels, err, errlen);

  if (!audio) {
    return 0;
  }

  uint32_t ch = param_info.channels;
  /* the length's guess, then doubling: a decoder's is close, not exact */
  uint64_t cap = (uint64_t)(param_info.seconds * param_info.rate) + CHUNK;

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
      daw_audio_close(audio);
      snprintf(err, errlen, "%s: out of memory", path);

      return 0;
    }

    all = grown;
    size_t got_len = daw_audio_read(audio, all + got * ch, (size_t)(cap - got));

    got += got_len;
    if (got < cap) {
      end = 1;
      break;
    }
  }

  if (!end && max) {
    /* exactly max frames: the whole file only if nothing comes after */
    float probe[2];
    end = daw_audio_read(audio, probe, 1) == 0;
  }

  daw_audio_close(audio);
  if (got == 0) {
    free(all);
    snprintf(err, errlen, "%s: no audio in it", path);
    return 0;
  }

  float *fit = realloc(all, (size_t)got * ch * sizeof(float));
  *frames = fit ? fit : all;
  *count = got;

  if (complete) {
    *complete = end;
  }

  if (info) {
    *info = param_info;
  }

  return 1;
}

int daw_audio_load(const char *path, uint64_t max, float **frames,
                   uint64_t *count, int *complete, DAW_AUDIO_INFO *info,
                   char *err, size_t errlen) {
  return load(path, max, 0, frames, count, complete, info, err, errlen);
}

int daw_audio_load_all(const char *path, float **frames, uint64_t *count,
                       DAW_AUDIO_INFO *info, char *err, size_t errlen) {
  return load(path, 0, 1, frames, count, NULL, info, err, errlen);
}
