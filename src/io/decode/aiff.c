#include "aiff.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

static uint32_t rd_u32be(const unsigned char *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* COMM's sample rate: an 80-bit IEEE extended (sign, 15-bit exponent,
 * 64-bit mantissa with its integer bit) */
static double rd_extended(const unsigned char *p) {
  int exponent = ((p[0] & 0x7F) << 8) | p[1];
  uint64_t mantissa = ((uint64_t)rd_u32be(p + 2) << 32) | rd_u32be(p + 6);
  if (exponent == 0 && mantissa == 0) {
    return 0.0;
  }
  if (exponent == 0x7FFF) {
    return 0.0; /* infinity / NaN: not a rate */
  }
  double v = ldexp((double)mantissa, exponent - 16383 - 63);
  return (p[0] & 0x80) ? -v : v;
}

/* AIFC's compression type into state's encoding; 0, or -1 when it's
 * one we don't decode */
static int compression(MUS_PCM_DECODER *state, const unsigned char *type) {
  state->big_endian = 1;
  state->encoding = MUS_PCM_INT;
  if (!memcmp(type, "NONE", 4) || !memcmp(type, "twos", 4)) {
    return 0;
  }
  if (!memcmp(type, "in24", 4) || !memcmp(type, "in32", 4)) {
    state->bits_per_sample = type[3] == '4' ? 24 : 32;
    return 0;
  }
  if (!memcmp(type, "sowt", 4)) {
    state->big_endian = 0;
    return 0;
  }
  if (!memcmp(type, "raw ", 4)) {
    state->encoding = MUS_PCM_UINT8;
    return 0;
  }
  if (!memcmp(type, "fl32", 4) || !memcmp(type, "FL32", 4)) {
    state->encoding = MUS_PCM_FLOAT;
    state->bits_per_sample = 32;
    return 0;
  }
  if (!memcmp(type, "fl64", 4) || !memcmp(type, "FL64", 4)) {
    state->encoding = MUS_PCM_FLOAT;
    state->bits_per_sample = 64;
    return 0;
  }
  return -1;
}

static int aiff_open(void *vstate, const char *path, MUS_AUDIO_FORMAT *fmt,
                     MUS_TRACK_INFO *info) {
  MUS_PCM_DECODER *state = vstate;
  state->f = fopen(path, "rb");
  if (!state->f) {
    return -1;
  }

  unsigned char hdr[12];
  if (fread(hdr, 1, 12, state->f) != 12 || memcmp(hdr, "FORM", 4) != 0 ||
      (memcmp(hdr + 8, "AIFF", 4) != 0 && memcmp(hdr + 8, "AIFC", 4) != 0)) {
    mus_pcm_free(state);
    return -1;
  }
  int aifc = hdr[11] == 'C';

  int have_comm = 0, ok = 1;
  long frames = 0;
  double rate = 0.0;
  MUS_ID3_TAGS native = {0};
  state->data_start = 0;
  state->data_size = 0;

  long pos = 12;
  for (;;) {
    unsigned char chdr[8];
    if (fseek(state->f, pos, SEEK_SET) != 0 || fread(chdr, 1, 8, state->f) != 8) {
      break;
    }
    long csize = (long)rd_u32be(chdr + 4);
    long body = pos + 8;

    if (memcmp(chdr, "COMM", 4) == 0 && !have_comm) {
      unsigned char c[22];
      long n = aifc ? 22 : 18;
      if (csize < n || fread(c, 1, (size_t)n, state->f) != (size_t)n) {
        break;
      }
      state->channels = (c[0] << 8) | c[1];
      frames = (long)rd_u32be(c + 2);
      state->bits_per_sample = (c[6] << 8) | c[7];
      rate = rd_extended(c + 8);
      state->big_endian = 1;
      state->encoding = MUS_PCM_INT;
      if (aifc && compression(state, c + 18) != 0) {
        ok = 0;
      }
      have_comm = 1;
    } else if (memcmp(chdr, "SSND", 4) == 0 && !state->data_start) {
      unsigned char s[8];
      if (csize < 8 || fread(s, 1, 8, state->f) != 8) {
        break;
      }
      long offset = (long)rd_u32be(s);
      if (offset > csize - 8) {
        break;
      }
      state->data_start = body + 8 + offset;
      state->data_size = csize - 8 - offset;
    } else if (memcmp(chdr, "ID3 ", 4) == 0 || memcmp(chdr, "id3 ", 4) == 0) {
      mus_pcm_read_id3(state, csize);
    } else if ((memcmp(chdr, "NAME", 4) == 0 || memcmp(chdr, "AUTH", 4) == 0) &&
               csize <= 1024) {
      unsigned char text[1024];
      if (fread(text, 1, (size_t)csize, state->f) == (size_t)csize) {
        if (chdr[0] == 'N') {
          mus_pcm_text(native.title, sizeof native.title, text, (size_t)csize);
        } else {
          mus_pcm_text(native.artist, sizeof native.artist, text, (size_t)csize);
        }
      }
    }
    pos = body + csize + (csize & 1);
  }

  if (!ok || !have_comm || !state->data_start || rate < 1.0 || rate > 1536000.0) {
    mus_pcm_free(state);
    return -1;
  }
  /* COMM's frame count bounds the data (SSND may carry padding) */
  long frame_bytes = (long)state->channels * ((state->bits_per_sample + 7) / 8);
  if (frame_bytes > 0 && frames >= 0 && frames <= state->data_size / frame_bytes) {
    state->data_size = frames * frame_bytes;
  }
  mus_pcm_tags_fill(&state->tags, &native);
  return mus_pcm_open_done(state, path, lround(rate), fmt, info);
}

MUS_DECODER mus_aiff_decoder_make(MUS_PCM_DECODER *state) {
  return mus_pcm_decoder(state, aiff_open);
}
