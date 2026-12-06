#define _GNU_SOURCE
#include "wav.h"

#include "audio.h"

#include <errno.h>
#include <fcntl.h>
#include <sndfile.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "os/os.h"

void daw_wav_part(const char *path, char *out, size_t cap) {
  struct stat st;
  if (!daw_os_lstat(path, &st) && !S_ISREG(st.st_mode)) {
    snprintf(out, cap, "%s", path);
  } else {
    snprintf(out, cap, "%s.%d.part", path, (int)getpid());
  }
}

int daw_wav_commit(const char *part, const char *path, char *err,
                   size_t errlen) {
  if (!strcmp(part, path)) {
    return 1;
  }
  const int ok = !daw_os_fsync_path(part);
  const int e = errno;
  if (!ok || daw_os_rename(part, path)) {
    snprintf(err, errlen, "%s: %s", path, strerror(ok ? errno : e));
    unlink(part);
    return 0;
  }
  return 1;
}

int daw_wav_load(const char *path, float **frames, uint32_t *frame_count,
                 uint32_t *rate, uint32_t *channels, char *err, size_t errlen) {
  DAW_AUDIO_INFO info;
  uint64_t n;
  if (!daw_audio_load(path, 0, frames, &n, NULL, &info, err, errlen)) {
    return 0;
  }
  if (n > UINT32_MAX) {
    free(*frames);
    snprintf(err, errlen, "%s: too long", path);
    return 0;
  }
  *frame_count = (uint32_t)n;
  *rate = info.rate;
  *channels = info.channels;
  return 1;
}

void daw_pcm16(const float *in, int16_t *out, size_t n) {
  for (size_t i = 0; i < n; i++) {
    float v = in[i];
    v = v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
    v *= 32767.0f;
    v += v >= 0.0f ? 0.5f : -0.5f;
    int32_t q = (int32_t)v;
    out[i] = (int16_t)(q > 32767 ? 32767 : (q < -32768 ? -32768 : q));
  }
}

void daw_pcm24(const float *in, int32_t *out, size_t n) {
  for (size_t i = 0; i < n; i++) {
    double v = in[i];
    v = v > 1.0 ? 1.0 : (v < -1.0 ? -1.0 : v);
    v *= 8388607.0;
    v += v >= 0.0 ? 0.5 : -0.5;
    out[i] = (int32_t)v * 256; /* the top 24 bits */
  }
}

struct DAW_WAV_WRITER {
  SNDFILE *f;
  DAW_WAV_FORMAT fmt;
  uint32_t ch;
  int ok;
  int16_t pcm[4096];
  int32_t pcm32[4096];
};

DAW_WAV_WRITER *daw_wav_create(const char *path, uint32_t rate,
                               DAW_WAV_FORMAT fmt, char *err, size_t errlen) {
  return daw_wav_create_channels(path, rate, 2, fmt, err, errlen);
}

DAW_WAV_WRITER *daw_wav_create_channels(const char *path, uint32_t rate,
                                        uint32_t channels, DAW_WAV_FORMAT fmt,
                                        char *err, size_t errlen) {
  return daw_wav_create_file(path, rate, channels, fmt, 0, err, errlen);
}

DAW_WAV_WRITER *daw_wav_create_file(const char *path, uint32_t rate,
                                    uint32_t channels, DAW_WAV_FORMAT fmt,
                                    int flac, char *err, size_t errlen) {
  if (flac && fmt == DAW_WAV_FLOAT) {
    snprintf(err, errlen, "FLAC has no float samples: 16 or 24 bits");
    return NULL;
  }
  DAW_WAV_WRITER *w = calloc(1, sizeof(*w));
  if (!w) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  SF_INFO info = {0};
  info.samplerate = (int)rate;
  info.channels = (int)channels;
  info.format = (flac ? SF_FORMAT_FLAC : SF_FORMAT_WAV) |
                (fmt == DAW_WAV_FLOAT   ? SF_FORMAT_FLOAT
                 : fmt == DAW_WAV_PCM24 ? SF_FORMAT_PCM_24
                                        : SF_FORMAT_PCM_16);
  w->f = sf_open(path, SFM_WRITE, &info);
  if (!w->f) {
    snprintf(err, errlen, "%s: %s", path, sf_strerror(NULL));
    free(w);
    return NULL;
  }
  w->fmt = fmt;
  w->ch = channels;
  w->ok = 1;
  return w;
}

int daw_wav_tags(DAW_WAV_WRITER *w, char *const info[DAW_INFO_FIELDS],
                 const char *title, const char *software) {
  static const int STR[DAW_INFO_FIELDS] = {
      [DAW_INFO_TITLE] = SF_STR_TITLE,
      [DAW_INFO_ARTIST] = SF_STR_ARTIST,
      [DAW_INFO_ALBUM] = SF_STR_ALBUM,
      [DAW_INFO_GENRE] = SF_STR_GENRE,
      [DAW_INFO_YEAR] = SF_STR_DATE,
      [DAW_INFO_TRACK] = SF_STR_TRACKNUMBER,
      [DAW_INFO_COMMENT] = SF_STR_COMMENT,
      [DAW_INFO_COPYRIGHT] = SF_STR_COPYRIGHT,
  };
  int ok = 1;
  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    const char *v = i == DAW_INFO_TITLE && title ? title : info[i];
    if (STR[i] && v && v[0]) {
      ok &= sf_set_string(w->f, STR[i], v) == 0;
    }
  }
  if (software && software[0]) {
    ok &= sf_set_string(w->f, SF_STR_SOFTWARE, software) == 0;
  }
  return ok;
}

int daw_wav_write(DAW_WAV_WRITER *w, const float *frames, size_t n) {
  if (w->fmt == DAW_WAV_FLOAT) {
    w->ok &= sf_writef_float(w->f, frames, (sf_count_t)n) == (sf_count_t)n;
    return w->ok;
  }
  if (w->fmt == DAW_WAV_PCM24) {
    const size_t chunk = sizeof(w->pcm32) / sizeof(w->pcm32[0]) / w->ch;
    for (size_t done = 0; done < n;) {
      size_t k = n - done < chunk ? n - done : chunk;
      daw_pcm24(frames + done * w->ch, w->pcm32, k * w->ch);
      w->ok &= sf_writef_int(w->f, w->pcm32, (sf_count_t)k) == (sf_count_t)k;
      done += k;
    }
    return w->ok;
  }
  const size_t chunk = sizeof(w->pcm) / sizeof(w->pcm[0]) / w->ch;
  for (size_t done = 0; done < n;) {
    size_t k = n - done < chunk ? n - done : chunk;
    daw_pcm16(frames + done * w->ch, w->pcm, k * w->ch);
    w->ok &= sf_writef_short(w->f, w->pcm, (sf_count_t)k) == (sf_count_t)k;
    done += k;
  }
  return w->ok;
}

int daw_wav_close(DAW_WAV_WRITER *w) {
  int ok = w->ok && sf_close(w->f) == 0;
  free(w);
  return ok;
}

int daw_wav_crop(const DAW_SAMPLE *smp, uint64_t first, uint64_t count,
                 const char *path, char *err, size_t errlen) {
  enum { CHUNK = 4096 };
  const uint32_t ch = smp->channels ? smp->channels : 1;
  const uint64_t have = smp->total ? smp->total : UINT64_MAX;
  if (!count || first >= have || count > have - first) {
    snprintf(err, errlen, "nothing to write there");
    return 0;
  }
  const int held = !smp->streamed && smp->frames &&
                   first < (uint64_t)smp->frame_count &&
                   count <= (uint64_t)smp->frame_count - first;
  DAW_AUDIO_INFO in;
  DAW_AUDIO_FILE *f = NULL;
  if (!held) {
    f = smp->path ? daw_audio_open(smp->path, &in, err, errlen) : NULL;
    if (!f) {
      if (!smp->path) {
        snprintf(err, errlen, "its frames aren't in a file");
      }
      return 0;
    }
    if (in.channels < ch || !daw_audio_seek(f, first)) {
      snprintf(err, errlen, "%s: can't read there", smp->path);
      daw_audio_close(f);
      return 0;
    }
  }
  char part[4200];
  daw_wav_part(path, part, sizeof part);
  DAW_WAV_WRITER *w =
      daw_wav_create_channels(part, smp->rate, ch, DAW_WAV_FLOAT, err, errlen);
  float *buf = f ? malloc((size_t)CHUNK * in.channels * sizeof(float)) : NULL;
  int ok = w && (!f || buf);
  if (w && f && !buf) {
    snprintf(err, errlen, "out of memory");
  }
  for (uint64_t at = 0; ok && at < count;) {
    const size_t n = count - at < CHUNK ? (size_t)(count - at) : CHUNK;
    if (held) {
      ok = daw_wav_write(w, smp->frames + (size_t)(first + at) * ch, n);
    } else {
      const size_t got = daw_audio_read(f, buf, n);
      for (size_t i = 0; i < got; i++) { /* its first ch channels */
        memmove(buf + i * ch, buf + i * in.channels, ch * sizeof(float));
      }
      if (got != n) {
        snprintf(err, errlen, "%s: ended early", smp->path);
        ok = 0;
        break;
      }
      ok = daw_wav_write(w, buf, n);
    }
    if (!ok) {
      snprintf(err, errlen, "%s: not written", part);
    }
    at += n;
  }
  free(buf);
  if (f) {
    daw_audio_close(f);
  }
  if (w && !daw_wav_close(w) && ok) {
    snprintf(err, errlen, "%s: not written", part);
    ok = 0;
  }
  if (!ok) {
    if (w) {
      remove(part);
    }
    return 0;
  }
  return daw_wav_commit(part, path, err, errlen);
}
