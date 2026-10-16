#include "wav.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint16_t rd_u16le(const unsigned char *p) {
  return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd_u32le(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

/* LIST/INFO's subchunks into t */
static void read_info(MUS_ID3_TAGS *t, const unsigned char *p, size_t len) {
  size_t i = 0;
  while (i + 8 <= len) {
    size_t n = rd_u32le(p + i + 4);
    const unsigned char *v = p + i + 8;
    if (n > len - i - 8) {
      break;
    }
    if (memcmp(p + i, "INAM", 4) == 0) {
      mus_pcm_text(t->title, sizeof t->title, v, n);
    } else if (memcmp(p + i, "IART", 4) == 0) {
      mus_pcm_text(t->artist, sizeof t->artist, v, n);
    } else if (memcmp(p + i, "IPRD", 4) == 0) {
      mus_pcm_text(t->album, sizeof t->album, v, n);
    } else if (memcmp(p + i, "IGNR", 4) == 0) {
      mus_pcm_text(t->genre, sizeof t->genre, v, n);
    } else if (memcmp(p + i, "ICRD", 4) == 0) {
      mus_pcm_text(t->date, sizeof t->date, v, n);
    } else if (memcmp(p + i, "ITRK", 4) == 0 || memcmp(p + i, "IPRT", 4) == 0) {
      char raw[16];
      mus_pcm_text(raw, sizeof raw, v, n);
      t->track_number = (int)strtol(raw, NULL, 10);
    }
    i += 8 + n + (n & 1);
  }
}

/* "smpl": the MIDI unity note, its pitch fraction (of a semitone, as
 * 2^32ths), and the first loop (inclusive end, in frames) */
static void read_smpl(MUS_PCM_DECODER *state, long csize) {
  unsigned char b[60];
  if (csize < 36 || fread(b, 1, csize < 60 ? (size_t)csize : 60, state->f) < 36) {
    return;
  }
  uint32_t note = rd_u32le(b + 12), frac = rd_u32le(b + 16);
  if (note <= 127) {
    state->has_root = 1;
    state->root_note = (int)note;
    state->fine_cents = (int)((double)frac / 4294967296.0 * 100.0 + 0.5);
  }
  if (rd_u32le(b + 28) >= 1 && csize >= 60) {
    uint32_t start = rd_u32le(b + 44), end = rd_u32le(b + 48);
    if (end >= start) {
      state->has_loop = 1;
      state->loop_start = start;
      state->loop_end = (unsigned long)end + 1;
    }
  }
}

/* the format chunk's body: tag, channels, rate, bits, and an extensible
 * one's subformat in place of its tag. 0, or -1 when it's too short. */
static int read_fmt(MUS_PCM_DECODER *state, long csize, long *rate) {
  unsigned char b[40];
  long n = csize < 40 ? csize : 40;
  if (n < 16 || fread(b, 1, (size_t)n, state->f) != (size_t)n) {
    return -1;
  }
  int tag = rd_u16le(b);
  state->channels = rd_u16le(b + 2);
  *rate = (long)rd_u32le(b + 4);
  state->bits_per_sample = rd_u16le(b + 14);
  if (tag >= 0x674f && tag <= 0x6771) {
    state->ogg_start = -1; /* Vorbis: wav_open() hands it on */
  }
  if (tag == 0xFFFE) {
    /* cbSize, valid bits, channel mask, then the subformat GUID, whose
     * first two bytes are the plain tag */
    tag = n >= 26 ? rd_u16le(b + 24) : 0;
  }
  state->big_endian = 0;
  if (tag == 1) {
    state->encoding = state->bits_per_sample == 8 ? MUS_PCM_UINT8 : MUS_PCM_INT;
  } else if (tag == 3) {
    state->encoding = MUS_PCM_FLOAT;
  } else {
    state->channels = 0; /* not one we decode: open_done refuses it */
  }
  return 0;
}

static int wav_open(void *vstate, const char *path, MUS_AUDIO_FORMAT *fmt,
                    MUS_TRACK_INFO *info) {
  MUS_PCM_DECODER *state = vstate;
  state->f = fopen(path, "rb");
  if (!state->f) {
    return -1;
  }

  unsigned char hdr[12];
  if (fread(hdr, 1, 12, state->f) != 12 || memcmp(hdr, "RIFF", 4) != 0 ||
      memcmp(hdr + 8, "WAVE", 4) != 0) {
    mus_pcm_free(state);
    return -1;
  }

  int have_fmt = 0;
  long rate = 0;
  MUS_ID3_TAGS native = {0};
  state->data_start = 0;
  state->data_size = 0;

  /* every chunk: the tags may sit after the data. A data chunk whose
   * size runs past the file (one still being written) ends the walk. */
  long pos = 12;
  for (;;) {
    unsigned char chdr[8];
    if (fseek(state->f, pos, SEEK_SET) != 0 || fread(chdr, 1, 8, state->f) != 8) {
      break;
    }
    long csize = (long)rd_u32le(chdr + 4);
    long body = pos + 8;

    if (memcmp(chdr, "fmt ", 4) == 0 && !have_fmt) {
      if (read_fmt(state, csize, &rate) != 0) {
        break;
      }
      have_fmt = 1;
    } else if (memcmp(chdr, "smpl", 4) == 0) {
      read_smpl(state, csize);
    } else if (memcmp(chdr, "data", 4) == 0 && !state->data_start) {
      state->data_start = body;
      state->data_size = csize;
    } else if (memcmp(chdr, "id3 ", 4) == 0 || memcmp(chdr, "ID3 ", 4) == 0) {
      mus_pcm_read_id3(state, csize);
    } else if (memcmp(chdr, "LIST", 4) == 0 && csize >= 4 && csize <= MUS_PCM_TAG_MAX) {
      unsigned char *list = malloc((size_t)csize);
      if (list && fread(list, 1, (size_t)csize, state->f) == (size_t)csize &&
          memcmp(list, "INFO", 4) == 0) {
        read_info(&native, list + 4, (size_t)csize - 4);
      }
      free(list);
    }
    pos = body + csize + (csize & 1);
  }

  if (!have_fmt || !state->data_start) {
    mus_pcm_free(state);
    return -1;
  }
  if (state->ogg_start) {
    state->ogg_start = state->data_start;
    state->ogg_size = state->data_size;
    mus_pcm_free(state);
    return MUS_WAV_OGG;
  }
  mus_pcm_tags_fill(&state->tags, &native);
  return mus_pcm_open_done(state, path, rate, fmt, info);
}

MUS_DECODER mus_wav_decoder_make(MUS_PCM_DECODER *state) {
  return mus_pcm_decoder(state, wav_open);
}
