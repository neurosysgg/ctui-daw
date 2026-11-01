#include "mp3.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* big-endian and synchsafe ints: the Xing/VBRI headers' (the ID3v2 tag
 * itself is id3.c's) */
static uint32_t read_be32(const unsigned char *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) |
         (uint32_t)p[3];
}

static uint32_t read_synchsafe32(const unsigned char *p) {
  return ((uint32_t)(p[0] & 0x7F) << 21) | ((uint32_t)(p[1] & 0x7F) << 14) |
         ((uint32_t)(p[2] & 0x7F) << 7) | (uint32_t)(p[3] & 0x7F);
}

/* -- MPEG frame decoding ----------------------------------------------
 * pulls exactly one audio frame from buf[*pos..len), advancing *pos past
 * it (whether it produced samples or just skipped junk while searching
 * for the next frame sync). Returns samples-per-channel on success, -1
 * once no further valid frame can be found before len -- the whole file
 * is already in file_buf, so "need more data" and "truly done" are the
 * same outcome here, unlike a refill-as-you-go streaming reader. Shared
 * between mp3_open()'s duration pre-scan (pcm=NULL, a throwaway dec) and
 * mp3_decode()'s real pull (pcm=scratch, state->dec) so the two can never
 * drift out of sync on what counts as "one frame". */
static int decode_one(mp3dec_t *dec, const unsigned char *buf, size_t *pos, size_t len,
                      mp3d_sample_t *pcm, mp3dec_frame_info_t *info) {
  for (;;) {
    if (*pos >= len) {
      return -1;
    }
    int samples = mp3dec_decode_frame(dec, buf + *pos, (int)(len - *pos), pcm, info);
    if (info->frame_bytes == 0) {
      return -1;
    }
    *pos += (size_t)info->frame_bytes;
    if (samples > 0) {
      return samples;
    }
    /* frame_bytes>0 but samples==0: junk skipped searching for the next
     * sync word (e.g. a trailing ID3v1 tag) -- keep scanning */
  }
}

/* the decoder's own delay, which LAME's encoder delay doesn't count
 * (the LAME tag spec's figure; minimp3_ex adds the same) */
#define MUS_MP3_DECODER_DELAY 529

/* frames decoded and dropped before a seek's target frame: the bit
 * reservoir reaches back up to 511 bytes (a frame or two) and the
 * synthesis overlaps one frame, so three put the target's audio where a
 * straight decode would have it */
#define MUS_MP3_SEEK_PREROLL 3

/* the frame at hdr (frame_bytes long) a Xing / Info / VBRI one? Such a
 * first frame holds the stream's own facts, not audio (minimp3 would play
 * it as a frame of silence). A LAME (or LAME-like: ffmpeg's Lavc) tag
 * after a Xing / Info header gives the encoder delay and padding; *delay
 * and *padding then hold them (else they're left alone). */
static int vbr_frame(const unsigned char *hdr, size_t frame_bytes, uint64_t *delay,
                     uint64_t *padding) {
  if (frame_bytes < 4 + 32 + 8) {
    return 0;
  }
  int mpeg1 = (hdr[1] & 0x18) == 0x18;
  int mono = (hdr[3] & 0xC0) == 0xC0;
  size_t side = mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17);
  if (memcmp(hdr + 4 + 32, "VBRI", 4) == 0) {
    return 1;
  }
  const unsigned char *x = hdr + 4 + side;
  if (memcmp(x, "Xing", 4) != 0 && memcmp(x, "Info", 4) != 0) {
    return 0;
  }
  uint32_t flags = read_be32(x + 4);
  size_t off = 4 + side + 8;
  off += (flags & 1) ? 4 : 0;   /* frames */
  off += (flags & 2) ? 4 : 0;   /* bytes */
  off += (flags & 4) ? 100 : 0; /* TOC */
  off += (flags & 8) ? 4 : 0;   /* quality */
  if (off + 24 <= frame_bytes) {
    const unsigned char *lame = hdr + off;
    if (memcmp(lame, "LAME", 4) == 0 || memcmp(lame, "Lavc", 4) == 0 ||
        memcmp(lame, "Lavf", 4) == 0) {
      const unsigned char *dp = lame + 21;
      *delay = ((uint64_t)dp[0] << 4) | (dp[1] >> 4);
      *padding = ((uint64_t)(dp[1] & 0x0F) << 8) | dp[2];
    }
  }
  return 1;
}

/* a Xing / Info frame's count of audio frames (its flag 1), 0 when hdr
 * isn't one or doesn't say: a tags-only open's length from it */
static uint64_t xing_frames(const unsigned char *hdr, size_t frame_bytes) {
  int mpeg1 = (hdr[1] & 0x18) == 0x18;
  int mono = (hdr[3] & 0xC0) == 0xC0;
  size_t side = mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17);
  if (frame_bytes < 4 + side + 12) {
    return 0;
  }
  const unsigned char *x = hdr + 4 + side;
  if (memcmp(x, "Xing", 4) != 0 && memcmp(x, "Info", 4) != 0) {
    return 0;
  }
  return (read_be32(x + 4) & 1) ? read_be32(x + 8) : 0;
}

/* how much past a tags-only read's ID3v2 tag to keep, so mp3_open()'s
 * one header-parse pass still finds a real frame: generous next to the
 * ~1.5KB maximum MPEG-1 frame, cheap next to the multi-MB file it
 * replaces reading, and enough slack to skip whatever junk/padding sits
 * between the tag and the first sync word. */
#define MUS_MP3_TAGS_ONLY_SLACK (64 * 1024)

static int mp3_open(void *vstate, const char *path, MUS_AUDIO_FORMAT *fmt,
                    MUS_TRACK_INFO *info) {
  MUS_MP3_DECODER *state = vstate;

  FILE *f = fopen(path, "rb");
  if (!f) {
    return -1;
  }
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return -1;
  }
  long size = ftell(f);
  /* minimp3 takes an int length, frames are found by uint32_t offsets */
  if (size <= 0 || size > INT_MAX || fseek(f, 0, SEEK_SET) != 0) {
    fclose(f);
    return -1;
  }

  /* a tags-only open() reads just the ID3v2 tag (whose own 10-byte header
   * declares its length) plus MUS_MP3_TAGS_ONLY_SLACK, rather than the
   * whole file -- with the duration prescan already skipped, reading a
   * multi-MB file was the entire remaining cost of the tag read, and
   * nothing past the tag plus one frame is ever looked at on this path.
   * A file with no ID3v2 tag falls back to the slack alone, which is
   * still far more than the one frame mp3_open()'s header read needs. */
  size_t want = (size_t)size;
  if (state->tags_only) {
    unsigned char probe[10];
    size_t tag_len = 0;
    if (fread(probe, 1, sizeof(probe), f) == sizeof(probe) &&
        memcmp(probe, "ID3", 3) == 0) {
      tag_len = 10 + (size_t)read_synchsafe32(probe + 6);
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
      fclose(f);
      return -1;
    }
    want = tag_len + MUS_MP3_TAGS_ONLY_SLACK;
    if (want > (size_t)size) {
      want = (size_t)size;
    }
  }

  unsigned char *buf = malloc(want);
  if (!buf) {
    fclose(f);
    return -1;
  }
  if (fread(buf, 1, want, f) != want) {
    fclose(f);
    free(buf);
    return -1;
  }
  fclose(f);

  state->file_buf = buf;
  state->file_len = want;

  size_t audio_start = mus_id3v2_parse(&state->tags, buf, state->file_len);

  /* header-only pass (pcm=NULL -> mp3dec_decode_frame skips synthesis
   * entirely, just parses each frame header) to get an exact total
   * sample count -- MP3 has no STREAMINFO-equivalent field, so unlike
   * wav.c/flac.c this is the only way to get real (VBR-safe) duration
   * short of trusting an optional, encoder-dependent Xing/VBRI tag. The
   * same pass indexes the frames for seek() and finds a Xing / Info
   * frame's LAME tag (gapless trimming). */
  mp3dec_t scan_dec;
  mp3dec_init(&scan_dec);
  size_t scan_pos = audio_start;
  uint64_t raw_total = 0, delay = 0, padding = 0;
  int channels = 0, sample_rate = 0, bitrate_kbps = 0, layer = 0, have_lame = 0;
  uint64_t xing = 0; /* tags-only: a Xing / Info frame's count */
  size_t frame_cap = 0;
  mp3dec_frame_info_t scan_info;
  int samples;
  while ((samples = decode_one(&scan_dec, buf, &scan_pos, state->file_len, NULL, &scan_info)) >
         0) {
    size_t hdr_at = scan_pos - (size_t)scan_info.frame_bytes + (size_t)scan_info.frame_offset;
    size_t frame_len = (size_t)(scan_info.frame_bytes - scan_info.frame_offset);
    if (channels == 0) {
      if (state->tags_only) {
        xing = xing_frames(buf + hdr_at, frame_len);
        vbr_frame(buf + hdr_at, frame_len, &delay, &padding);
      }
      uint64_t d = (uint64_t)-1, pad = 0;
      if (!state->tags_only && vbr_frame(buf + hdr_at, frame_len, &d, &pad)) {
        if (d != (uint64_t)-1) {
          delay = d;
          padding = pad;
          have_lame = 1;
        }
        continue; /* not audio */
      }
      channels = scan_info.channels;
      sample_rate = scan_info.hz;
      layer = scan_info.layer;
    }
    bitrate_kbps = scan_info.bitrate_kbps;

    /* tags-only callers stop after the first frame -- that's already
     * enough for channels/sample_rate/layer/bitrate, and walking the rest
     * of the file exists purely to total up an exact duration (see
     * mus_mp3_decoder_make_tags_only()). Their length is an estimate
     * instead: a Xing / Info frame's frame count (VBR; a LAME tag's trim
     * taken off), else the audio's
     * bytes at this frame's bitrate (CBR); one frame's worth when neither
     * says, so duration_sec stays a number. */
    if (state->tags_only) {
      uint64_t bytes = (uint64_t)size - hdr_at;
      if (xing) { /* less the LAME tag's delay and padding, as decode() trims */
        raw_total = xing * (uint64_t)samples;
        raw_total -= delay + padding < raw_total ? delay + padding : 0;
      } else if (bitrate_kbps > 0 && scan_info.hz > 0) {
        raw_total = bytes * 8u * (uint64_t)scan_info.hz / ((uint64_t)bitrate_kbps * 1000u);
      } else {
        raw_total = (uint64_t)samples;
      }
      break;
    }
    if (state->frame_count == frame_cap) {
      size_t cap = frame_cap ? frame_cap * 2 : 256;
      uint32_t *off = realloc(state->frame_off, cap * sizeof(*off));
      if (off) {
        state->frame_off = off;
      }
      uint64_t *start = realloc(state->frame_start, cap * sizeof(*start));
      if (start) {
        state->frame_start = start;
      }
      if (!off || !start) {
        break; /* what's indexed so far plays */
      }
      frame_cap = cap;
    }
    state->frame_off[state->frame_count] = (uint32_t)hdr_at;
    state->frame_start[state->frame_count] = raw_total;
    state->frame_count++;
    raw_total += (uint64_t)samples;
  }

  uint64_t trim_front = have_lame ? delay + MUS_MP3_DECODER_DELAY : 0;
  uint64_t trim_back = have_lame && padding > MUS_MP3_DECODER_DELAY ? padding - MUS_MP3_DECODER_DELAY : 0;
  if (trim_front + trim_back >= raw_total) {
    trim_front = trim_back = 0; /* a tag that doesn't fit the audio */
  }
  state->trim_front = trim_front;
  state->total = raw_total - trim_front - trim_back;
  state->pos = 0;
  state->discard = trim_front;
  size_t first_audio = state->frame_count > 0 ? state->frame_off[0] : audio_start;

  if (channels == 0 || sample_rate == 0) {
    /* a failed open() gets no close(): the tag's picture goes here too
     * (tools/fuzz.py mp3 found it leaking: an APIC with no audio after) */
    free(buf);
    free(state->frame_off);
    free(state->frame_start);
    mus_id3_tags_free(&state->tags);
    state->file_buf = NULL;
    state->file_len = 0;
    state->frame_off = NULL;
    state->frame_start = NULL;
    state->frame_count = 0;
    return -1;
  }

  mp3dec_init(&state->dec);
  state->file_pos = first_audio;
  state->channels = channels;
  state->stream_channels = channels;
  state->bitrate_kbps = bitrate_kbps;

  fmt->sample_rate = sample_rate;
  fmt->channels = channels;

  if (info) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    snprintf(info->title, sizeof(info->title), "%s", base);
    mus_id3_tags_to_info(&state->tags, info);
    info->bitrate = bitrate_kbps * 1000;
    info->duration_sec =
        (double)(state->tags_only ? raw_total : state->total) / (double)sample_rate;
    snprintf(info->sample_format, sizeof(info->sample_format), "MPEG-1 Layer %d", layer);
    snprintf(info->codec, sizeof(info->codec), "MP3");
  }

  return 0;
}

/* -- a stream's window (mus_mp3_decoder_make_stream()) --------------- */

#define MUS_MP3_STREAM_WINDOW (64 * 1024)
/* what's wanted unread before a frame is decoded mid-stream: minimp3
 * checks a frame against the headers after it (up to ten while it finds
 * its sync), so a frame near the window's end would be taken for junk */
#define MUS_MP3_STREAM_MIN (16 * 1024)

/* what's unread moved to the window's front, then the pull's bytes after
 * it, as many as it has */
static void stream_fill(MUS_MP3_DECODER *state) {
  if (state->file_pos > 0) {
    memmove(state->file_buf, state->file_buf + state->file_pos,
            state->file_len - state->file_pos);
    state->file_len -= state->file_pos;
    state->file_pos = 0;
  }
  while (!state->pull_ended && state->file_len < state->file_cap) {
    long got = state->pull(state->pull_ctx, state->file_buf + state->file_len,
                           state->file_cap - state->file_len);
    if (got < 0) {
      state->pull_ended = 1;
    } else if (got == 0) {
      break;
    } else {
      state->file_len += (size_t)got;
    }
  }
}

static int mp3_stream_open(void *vstate, const char *path, MUS_AUDIO_FORMAT *fmt,
                           MUS_TRACK_INFO *info) {
  MUS_MP3_DECODER *state = vstate;
  state->file_buf = malloc(MUS_MP3_STREAM_WINDOW);
  if (!state->file_buf) {
    return -1;
  }
  state->file_cap = MUS_MP3_STREAM_WINDOW;
  stream_fill(state);

  /* the first audio frame's header (a Xing / Info frame at an MP3 file's
   * start isn't one) */
  mp3dec_t scan_dec;
  mp3dec_init(&scan_dec);
  size_t scan_pos = 0, first = 0;
  mp3dec_frame_info_t fi;
  int channels = 0;
  while (decode_one(&scan_dec, state->file_buf, &scan_pos, state->file_len, NULL, &fi) > 0) {
    size_t hdr_at = scan_pos - (size_t)fi.frame_bytes + (size_t)fi.frame_offset;
    uint64_t delay, padding;
    if (vbr_frame(state->file_buf + hdr_at, (size_t)(fi.frame_bytes - fi.frame_offset), &delay,
                  &padding)) {
      continue;
    }
    channels = fi.channels;
    first = hdr_at;
    break;
  }
  if (channels == 0 || fi.hz == 0) {
    free(state->file_buf);
    state->file_buf = NULL;
    state->file_len = state->file_cap = 0;
    return -1;
  }

  mp3dec_init(&state->dec);
  state->file_pos = first;
  state->channels = channels;
  state->stream_channels = channels;
  state->bitrate_kbps = fi.bitrate_kbps;
  state->total = UINT64_MAX; /* no end but the pull's */
  state->pos = 0;
  state->discard = 0;

  fmt->sample_rate = fi.hz;
  fmt->channels = channels;
  if (info) {
    memset(info, 0, sizeof(*info));
    const char *base = strrchr(path, '/');
    snprintf(info->title, sizeof(info->title), "%s", base && base[1] ? base + 1 : path);
    info->bitrate = fi.bitrate_kbps * 1000;
    snprintf(info->sample_format, sizeof(info->sample_format), "MPEG-1 Layer %d", fi.layer);
    snprintf(info->codec, sizeof(info->codec), "MP3");
  }
  return 0;
}

static int mp3_stalled(void *vstate) {
  return ((MUS_MP3_DECODER *)vstate)->stalled;
}

static size_t mp3_decode(void *vstate, float *out, size_t out_frames) {
  MUS_MP3_DECODER *state = vstate;
  size_t produced = 0;
  state->stalled = 0;

  /* the padding at the end isn't handed out */
  if (state->pos >= state->total) {
    return 0;
  }
  if ((uint64_t)out_frames > state->total - state->pos) {
    out_frames = (size_t)(state->total - state->pos);
  }

  while (produced < out_frames) {
    if (state->carry_head < state->carry_count && state->discard > 0) {
      size_t avail = state->carry_count - state->carry_head;
      size_t drop = state->discard < avail ? (size_t)state->discard : avail;
      state->carry_head += drop;
      state->discard -= drop;
      continue;
    }
    if (state->carry_head < state->carry_count) {
      size_t avail = state->carry_count - state->carry_head;
      size_t want = out_frames - produced;
      size_t take = want < avail ? want : avail;
      memcpy(out + produced * (size_t)state->channels,
            state->carry + state->carry_head * (size_t)state->channels,
            take * (size_t)state->channels * sizeof(float));
      state->carry_head += take;
      produced += take;
      continue;
    }

    state->carry_head = state->carry_count = 0;
    if (state->eof) {
      break;
    }

    if (state->pull) {
      if (state->file_len - state->file_pos < 2 * MUS_MP3_STREAM_MIN) {
        stream_fill(state);
      }
      if (!state->pull_ended && state->file_len - state->file_pos < MUS_MP3_STREAM_MIN) {
        state->stalled = 1;
        break;
      }
    }

    mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    mp3dec_frame_info_t info;
    int samples =
        decode_one(&state->dec, state->file_buf, &state->file_pos, state->file_len, pcm, &info);
    if (samples <= 0) {
      if (state->pull && !state->pull_ended) {
        state->stalled = 1; /* junk to the window's end: more input wanted */
        break;
      }
      state->eof = 1;
      continue;
    }

    /* the caller's `out` was sized from the MUS_AUDIO_FORMAT open()
     * reported, so a frame that suddenly carries more channels than that
     * would overflow it (interleaving is produced * channels wide). MP3
     * allows the channel mode to change between frames; a file that
     * actually does it mid-stream is malformed for our purposes, so stop
     * cleanly at the change rather than writing past the caller's buffer.
     * Fewer channels is equally a mismatch -- the interleave stride the
     * caller expects would silently shift. */
    if (info.channels != state->stream_channels) {
      state->eof = 1;
      continue;
    }
    state->bitrate_kbps = info.bitrate_kbps;

    size_t n = (size_t)samples;
    /* capacity is tracked in interleaved samples, not frames -- channels
     * is re-read from every frame header just above, so a frames-only cap
     * under-allocates whenever it grows without `samples` growing too,
     * and the normalize loop below then runs past the end of carry. */
    size_t need = n * (size_t)state->channels;
    if (need > state->carry_cap) {
      float *grown = realloc(state->carry, need * sizeof(float));
      if (!grown) {
        state->eof = 1;
        continue;
      }
      state->carry = grown;
      state->carry_cap = need;
    }
    /* minimp3's default (non-MINIMP3_FLOAT_OUTPUT) build hands back
     * signed 16-bit samples -- same normalize-by-full-scale approach
     * wav.c/flac.c use for their own integer sample depths. */
    for (size_t i = 0; i < n * (size_t)state->channels; i++) {
      state->carry[i] = (float)pcm[i] / 32768.0f;
    }
    state->carry_count = n;
  }

  state->pos += produced;
  return produced;
}

/* the frame holding the target sample, by binary search over the index;
 * MUS_MP3_SEEK_PREROLL frames before it are decoded and dropped (they
 * fill the bit reservoir and the synthesis' overlap), then decode()
 * drops the target frame's samples before the target. */
static int mp3_seek(void *vstate, uint64_t frame) {
  MUS_MP3_DECODER *state = vstate;
  state->carry_head = state->carry_count = 0;
  if (frame >= state->total || state->frame_count == 0) {
    state->pos = state->total;
    state->eof = 1;
    return 0;
  }
  uint64_t raw = frame + state->trim_front;
  size_t lo = 0, hi = state->frame_count;
  while (hi - lo > 1) {
    size_t mid = lo + (hi - lo) / 2;
    if (state->frame_start[mid] <= raw) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  size_t k = lo;
  size_t first = k >= MUS_MP3_SEEK_PREROLL ? k - MUS_MP3_SEEK_PREROLL : 0;

  mp3dec_init(&state->dec);
  mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
  for (size_t f = first; f < k; f++) {
    size_t at = state->frame_off[f];
    mp3dec_frame_info_t info;
    mp3dec_decode_frame(&state->dec, state->file_buf + at, (int)(state->file_len - at), pcm,
                        &info);
  }
  state->file_pos = state->frame_off[k];
  state->discard = raw - state->frame_start[k];
  state->pos = frame;
  state->eof = 0;
  return 0;
}

static int mp3_get_lyrics(void *vstate, const char **text, size_t *len) {
  MUS_MP3_DECODER *state = vstate;
  if (!state->tags.lyrics) {
    return -1;
  }
  *text = state->tags.lyrics;
  *len = state->tags.lyrics_len;
  return 0;
}

static int mp3_get_cover(void *vstate, const unsigned char **data, size_t *len,
                         char mime[64]) {
  MUS_MP3_DECODER *state = vstate;
  if (!state->tags.picture_data) {
    return -1;
  }
  *data = state->tags.picture_data;
  *len = state->tags.picture_len;
  snprintf(mime, 64, "%s", state->tags.picture_mime);
  return 0;
}

static void mp3_close(void *vstate) {
  MUS_MP3_DECODER *state = vstate;
  free(state->file_buf);
  free(state->carry);
  mus_id3_tags_free(&state->tags);
  free(state->frame_off);
  free(state->frame_start);
  state->frame_off = NULL;
  state->frame_start = NULL;
  state->frame_count = 0;
  state->file_buf = NULL;
  state->file_len = 0;
  state->file_pos = 0;
  state->carry = NULL;
  state->carry_cap = 0;
  state->carry_count = 0;
  state->carry_head = 0;
  state->eof = 0;
}

MUS_DECODER mus_mp3_decoder_make(MUS_MP3_DECODER *state) {
  return (MUS_DECODER){.state = state,
                       .open = mp3_open,
                       .decode = mp3_decode,
                       .close = mp3_close,
                       .get_cover = mp3_get_cover,
                       .get_lyrics = mp3_get_lyrics,
                       .seek = mp3_seek};
}

MUS_DECODER mus_mp3_decoder_make_tags_only(MUS_MP3_DECODER *state) {
  MUS_DECODER d = mus_mp3_decoder_make(state);
  state->tags_only = 1;
  return d;
}

MUS_DECODER mus_mp3_decoder_make_stream(MUS_MP3_DECODER *state, MUS_MP3_PULL pull, void *ctx) {
  state->pull = pull;
  state->pull_ctx = ctx;
  return (MUS_DECODER){.state = state,
                       .open = mp3_stream_open,
                       .decode = mp3_decode,
                       .close = mp3_close,
                       .stalled = mp3_stalled};
}
