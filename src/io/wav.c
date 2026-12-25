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
  struct stat file_info;
  if (!daw_os_lstat(path, &file_info) && !S_ISREG(file_info.st_mode)) {
    snprintf(out, cap, "%s", path);
  }

  else {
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
  uint64_t count;

  if (!daw_audio_load(path, 0, frames, &count, NULL, &info, err, errlen)) {
    return 0;
  }

  if (count > UINT32_MAX) {
    free(*frames);
    snprintf(err, errlen, "%s: too long", path);
    return 0;
  }

  *frame_count = (uint32_t)count;
  *rate = info.rate;
  *channels = info.channels;

  return 1;
}

void daw_pcm16(const float *in, int16_t *out, size_t count) {
  for (size_t i = 0; i < count; i++) {
    float value = in[i];
    value = value > 1.0f ? 1.0f : (value < -1.0f ? -1.0f : value);
    value *= 32767.0f;
    value += value >= 0.0f ? 0.5f : -0.5f;
    int32_t q = (int32_t)value;

    out[i] = (int16_t)(q > 32767 ? 32767 : (q < -32768 ? -32768 : q));
  }
}

void daw_pcm24(const float *in, int32_t *out, size_t count) {
  for (size_t i = 0; i < count; i++) {
    double value = in[i];
    value = value > 1.0 ? 1.0 : (value < -1.0 ? -1.0 : value);
    value *= 8388607.0;
    value += value >= 0.0 ? 0.5 : -0.5;
    out[i] = (int32_t)value * 256; /* the top 24 bits */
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

  DAW_WAV_WRITER *writer = calloc(1, sizeof(*writer));
  if (!writer) {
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
  writer->f = sf_open(path, SFM_WRITE, &info);

  if (!writer->f) {
    snprintf(err, errlen, "%s: %s", path, sf_strerror(NULL));
    free(writer);
    return NULL;
  }

  writer->fmt = fmt;
  writer->ch = channels;
  writer->ok = 1;

  return writer;
}

int daw_wav_tags(DAW_WAV_WRITER *writer, char *const info[DAW_INFO_FIELDS],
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
    const char *value = i == DAW_INFO_TITLE && title ? title : info[i];
    if (STR[i] && value && value[0]) {
      ok &= sf_set_string(writer->f, STR[i], value) == 0;
    }
  }

  if (software && software[0]) {
    ok &= sf_set_string(writer->f, SF_STR_SOFTWARE, software) == 0;
  }

  return ok;
}

int daw_wav_write(DAW_WAV_WRITER *writer, const float *frames, size_t count) {
  if (writer->fmt == DAW_WAV_FLOAT) {
    writer->ok &= sf_writef_float(writer->f, frames, (sf_count_t)count) ==
                  (sf_count_t)count;
    return writer->ok;
  }

  if (writer->fmt == DAW_WAV_PCM24) {
    const size_t chunk =
        sizeof(writer->pcm32) / sizeof(writer->pcm32[0]) / writer->ch;
    for (size_t done = 0; done < count;) {
      size_t part = count - done < chunk ? count - done : chunk;
      daw_pcm24(frames + done * writer->ch, writer->pcm32, part * writer->ch);
      writer->ok &= sf_writef_int(writer->f, writer->pcm32, (sf_count_t)part) ==
                    (sf_count_t)part;
      done += part;
    }

    return writer->ok;
  }

  const size_t chunk =
      sizeof(writer->pcm) / sizeof(writer->pcm[0]) / writer->ch;
  for (size_t done = 0; done < count;) {
    size_t part = count - done < chunk ? count - done : chunk;
    daw_pcm16(frames + done * writer->ch, writer->pcm, part * writer->ch);
    writer->ok &= sf_writef_short(writer->f, writer->pcm, (sf_count_t)part) ==
                  (sf_count_t)part;
    done += part;
  }

  return writer->ok;
}

int daw_wav_close(DAW_WAV_WRITER *writer) {
  int ok = writer->ok && sf_close(writer->f) == 0;
  free(writer);
  return ok;
}

int daw_wav_crop(const DAW_SAMPLE *sample, uint64_t first, uint64_t count,
                 const char *path, char *err, size_t errlen) {
  enum { CHUNK = 4096 };
  const uint32_t ch = sample->channels ? sample->channels : 1;
  const uint64_t have = sample->total ? sample->total : UINT64_MAX;

  if (!count || first >= have || count > have - first) {
    snprintf(err, errlen, "nothing to write there");
    return 0;
  }

  const int held = !sample->streamed && sample->frames &&
                   first < (uint64_t)sample->frame_count &&
                   count <= (uint64_t)sample->frame_count - first;
  DAW_AUDIO_INFO info;
  DAW_AUDIO_FILE *audio = NULL;

  if (!held) {
    audio =
        sample->path ? daw_audio_open(sample->path, &info, err, errlen) : NULL;
    if (!audio) {
      if (!sample->path) {
        snprintf(err, errlen, "its frames aren't in a file");
      }

      return 0;
    }

    if (info.channels < ch || !daw_audio_seek(audio, first)) {
      snprintf(err, errlen, "%s: can't read there", sample->path);
      daw_audio_close(audio);
      return 0;
    }
  }

  char part[4200];
  daw_wav_part(path, part, sizeof part);
  DAW_WAV_WRITER *writer = daw_wav_create_channels(part, sample->rate, ch,
                                                   DAW_WAV_FLOAT, err, errlen);
  float *buf =
      audio ? malloc((size_t)CHUNK * info.channels * sizeof(float)) : NULL;
  int ok = writer && (!audio || buf);

  if (writer && audio && !buf) {
    snprintf(err, errlen, "out of memory");
  }

  for (uint64_t at = 0; ok && at < count;) {
    const size_t len = count - at < CHUNK ? (size_t)(count - at) : CHUNK;
    if (held) {
      ok = daw_wav_write(writer, sample->frames + (size_t)(first + at) * ch,
                         len);
    }

    else {
      const size_t got = daw_audio_read(audio, buf, len);
      for (size_t i = 0; i < got; i++) {
        /* its first ch channels */
        memmove(buf + i * ch, buf + i * info.channels, ch * sizeof(float));
      }

      if (got != len) {
        snprintf(err, errlen, "%s: ended early", sample->path);
        ok = 0;
        break;
      }

      ok = daw_wav_write(writer, buf, len);
    }

    if (!ok) {
      snprintf(err, errlen, "%s: not written", part);
    }

    at += len;
  }

  free(buf);
  if (audio) {
    daw_audio_close(audio);
  }

  if (writer && !daw_wav_close(writer) && ok) {
    snprintf(err, errlen, "%s: not written", part);
    ok = 0;
  }

  if (!ok) {
    if (writer) {
      remove(part);
    }

    return 0;
  }

  return daw_wav_commit(part, path, err, errlen);
}
