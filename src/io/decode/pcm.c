/* fileno() under plain -std=c11 */
#define _DEFAULT_SOURCE

#include "pcm.h"

#include "tagtext.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static uint32_t rd_u32(const unsigned char *p, int be) {
  return be ? ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]
            : (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
                  ((uint32_t)p[3] << 24);
}

/* one sample's bytes as a float in [-1, 1) */
static float convert_sample(const MUS_PCM_DECODER *s, const unsigned char *p) {
  int be = s->big_endian;
  if (s->encoding == MUS_PCM_FLOAT) {
    if (s->bytes_per_sample == 4) {
      uint32_t u = rd_u32(p, be);
      float f;
      memcpy(&f, &u, sizeof f);
      return f;
    }
    uint64_t hi = rd_u32(p + (be ? 0 : 4), be);
    uint64_t lo = rd_u32(p + (be ? 4 : 0), be);
    uint64_t u = (hi << 32) | lo;
    double d;
    memcpy(&d, &u, sizeof d);
    return (float)d;
  }
  if (s->encoding == MUS_PCM_UINT8) {
    return ((float)p[0] - 128.0f) / 128.0f;
  }
  /* signed, left-justified in its bytes (AIFF's 12-bit in 2): read as
   * the whole bytes, the low ones zero */
  uint32_t u = 0;
  int n = s->bytes_per_sample;
  for (int i = 0; i < n; i++) {
    u = (u << 8) | p[be ? i : n - 1 - i];
  }
  u <<= 8 * (4 - n);
  return (float)(int32_t)u / 2147483648.0f;
}

void mus_pcm_read_id3(MUS_PCM_DECODER *state, long size) {
  if (size < 10 || size > MUS_PCM_TAG_MAX) {
    return;
  }
  unsigned char *buf = malloc((size_t)size);
  if (buf && fread(buf, 1, (size_t)size, state->f) == (size_t)size) {
    mus_id3v2_parse(&state->tags, buf, (size_t)size);
  }
  free(buf);
}

void mus_pcm_text(char *dst, size_t cap, const unsigned char *src, size_t len) {
  size_t n = 0;
  while (n < len && src[n]) {
    n++;
  }
  while (n > 0 && src[n - 1] == ' ') {
    n--; /* INFO fields are often space-padded */
  }
  mus_tag_text(dst, cap, src, n);
}

void mus_pcm_tags_fill(MUS_ID3_TAGS *into, const MUS_ID3_TAGS *from) {
#define FILL(field)                                                          \
  if (!into->field[0]) {                                                     \
    memcpy(into->field, from->field, sizeof into->field);                    \
  }
  FILL(title)
  FILL(artist)
  FILL(album)
  FILL(album_artist)
  FILL(genre)
  FILL(date)
#undef FILL
  if (!into->track_number) {
    into->track_number = from->track_number;
  }
  if (!into->disc_number) {
    into->disc_number = from->disc_number;
  }
}

int mus_pcm_open_done(MUS_PCM_DECODER *state, const char *path, long sample_rate,
                      MUS_AUDIO_FORMAT *fmt, MUS_TRACK_INFO *info) {
  int b = state->bits_per_sample;
  int ok = state->channels > 0 && state->channels <= 64 && sample_rate > 0 &&
           sample_rate <= 1536000 && state->data_size > 0;
  if (state->encoding == MUS_PCM_FLOAT) {
    ok = ok && (b == 32 || b == 64);
  } else if (state->encoding == MUS_PCM_UINT8) {
    ok = ok && b == 8;
  } else {
    ok = ok && b >= 1 && b <= 32;
  }
  struct stat st;
  if (ok && fstat(fileno(state->f), &st) == 0) {
    /* a header that overstates, or points past the end: what's there */
    const long room = (long)st.st_size > state->data_start ? (long)st.st_size - state->data_start : 0;
    if (state->data_size > room) {
      state->data_size = room;
    }
  }
  state->bytes_per_sample = (b + 7) / 8;
  long frame_bytes = (long)state->channels * state->bytes_per_sample;
  if (ok) {
    state->data_size -= state->data_size % frame_bytes;
    ok = state->data_size > 0 && fseek(state->f, state->data_start, SEEK_SET) == 0;
  }
  if (!ok) {
    mus_pcm_free(state);
    return -1;
  }
  state->data_remaining = state->data_size;

  fmt->sample_rate = (int)sample_rate;
  fmt->channels = state->channels;

  if (info) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    /* every field set, even to nothing: the caller's MUS_TRACK_INFO is
     * reused across tracks (format.h), and a previous track's artist
     * must not leak into an untagged one */
    memset(info, 0, sizeof *info);
    snprintf(info->title, sizeof(info->title), "%s", base);
    mus_id3_tags_to_info(&state->tags, info);
    info->bitrate = (int)(sample_rate * state->channels * b);
    long frames = state->data_size / frame_bytes; /* whole: open_done trimmed the rest */
    info->duration_sec = (double)frames / (double)sample_rate;
    snprintf(info->sample_format, sizeof(info->sample_format), "%d-bit %s", b,
             state->encoding == MUS_PCM_FLOAT ? "float" : "PCM");
    snprintf(info->codec, sizeof(info->codec), "PCM");
    info->has_root = state->has_root;
    info->root_note = state->root_note;
    info->fine_cents = state->fine_cents;
    info->has_loop = state->has_loop;
    info->loop_start = state->loop_start;
    info->loop_end = state->loop_end;
  }
  return 0;
}

static size_t pcm_decode(void *vstate, float *out, size_t out_frames) {
  MUS_PCM_DECODER *state = vstate;
  if (state->data_remaining <= 0) {
    return 0;
  }

  size_t bytes_per_frame = (size_t)state->channels * (size_t)state->bytes_per_sample;
  size_t want_bytes = out_frames * bytes_per_frame;
  size_t avail_bytes = (size_t)state->data_remaining;
  size_t read_bytes = want_bytes < avail_bytes ? want_bytes : avail_bytes;
  read_bytes -= read_bytes % bytes_per_frame;
  if (read_bytes == 0) {
    return 0;
  }

  if (read_bytes > state->scratch_cap) {
    unsigned char *grown = realloc(state->scratch, read_bytes);
    if (!grown) {
      return 0;
    }
    state->scratch = grown;
    state->scratch_cap = read_bytes;
  }

  size_t got = fread(state->scratch, 1, read_bytes, state->f);
  size_t frames = got / bytes_per_frame;
  state->data_remaining -= (long)(frames * bytes_per_frame);
  if (got < read_bytes) {
    state->data_remaining = 0; /* the file ended early */
  }

  size_t step = (size_t)state->bytes_per_sample;
  for (size_t i = 0; i < frames * (size_t)state->channels; i++) {
    out[i] = convert_sample(state, state->scratch + i * step);
  }

  return frames;
}

/* a frame's bytes are at a fixed place in the data: seek there */
static int pcm_seek(void *vstate, uint64_t frame) {
  MUS_PCM_DECODER *state = vstate;
  long bytes_per_frame = (long)state->channels * (long)state->bytes_per_sample;
  uint64_t frames = (uint64_t)(state->data_size / bytes_per_frame);
  if (frame > frames) {
    frame = frames;
  }
  long off = (long)frame * bytes_per_frame;
  if (fseek(state->f, state->data_start + off, SEEK_SET) != 0) {
    state->data_remaining = 0;
    return -1;
  }
  state->data_remaining = state->data_size - off;
  return 0;
}

static int pcm_get_lyrics(void *vstate, const char **text, size_t *len) {
  MUS_PCM_DECODER *state = vstate;
  if (!state->tags.lyrics) {
    return -1;
  }
  *text = state->tags.lyrics;
  *len = state->tags.lyrics_len;
  return 0;
}

static int pcm_get_cover(void *vstate, const unsigned char **data, size_t *len,
                         char mime[64]) {
  MUS_PCM_DECODER *state = vstate;
  if (!state->tags.picture_data) {
    return -1;
  }
  *data = state->tags.picture_data;
  *len = state->tags.picture_len;
  snprintf(mime, 64, "%s", state->tags.picture_mime);
  return 0;
}

void mus_pcm_free(MUS_PCM_DECODER *state) {
  if (state->f) {
    fclose(state->f);
  }
  free(state->scratch);
  mus_id3_tags_free(&state->tags);
  state->f = NULL;
  state->scratch = NULL;
  state->scratch_cap = 0;
}

static void pcm_close(void *vstate) {
  mus_pcm_free(vstate);
}

MUS_DECODER mus_pcm_decoder(MUS_PCM_DECODER *state,
                            int (*open)(void *state, const char *path, MUS_AUDIO_FORMAT *fmt,
                                        MUS_TRACK_INFO *info)) {
  return (MUS_DECODER){.state = state,
                       .open = open,
                       .decode = pcm_decode,
                       .close = pcm_close,
                       .get_cover = pcm_get_cover,
                       .get_lyrics = pcm_get_lyrics,
                       .seek = pcm_seek};
}
