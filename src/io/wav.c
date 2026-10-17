#include "wav.h"

#include "audio.h"

#include <sndfile.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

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

struct DAW_WAV_WRITER {
  SNDFILE *f;
  DAW_WAV_FORMAT fmt;
  uint32_t ch;
  int ok;
  int16_t pcm[4096];
};

DAW_WAV_WRITER *daw_wav_create(const char *path, uint32_t rate,
                               DAW_WAV_FORMAT fmt, char *err, size_t errlen) {
  return daw_wav_create_channels(path, rate, 2, fmt, err, errlen);
}

DAW_WAV_WRITER *daw_wav_create_channels(const char *path, uint32_t rate,
                                        uint32_t channels, DAW_WAV_FORMAT fmt,
                                        char *err, size_t errlen) {
  DAW_WAV_WRITER *w = calloc(1, sizeof(*w));
  if (!w) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  SF_INFO info = {0};
  info.samplerate = (int)rate;
  info.channels = (int)channels;
  info.format = SF_FORMAT_WAV |
                (fmt == DAW_WAV_FLOAT ? SF_FORMAT_FLOAT : SF_FORMAT_PCM_16);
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

int daw_wav_write(DAW_WAV_WRITER *w, const float *frames, size_t n) {
  if (w->fmt == DAW_WAV_FLOAT) {
    w->ok &= sf_writef_float(w->f, frames, (sf_count_t)n) == (sf_count_t)n;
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
