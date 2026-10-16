#include "flac.h"

#include "tagtext.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static FLAC__StreamDecoderWriteStatus
flac_write(const FLAC__StreamDecoder *dec, const FLAC__Frame *frame,
          const FLAC__int32 *const buffer[], void *vstate) {
  (void)dec;
  MUS_FLAC_DECODER *state = vstate;
  size_t n = frame->header.blocksize;
  int channels = (int)frame->header.channels;

  /* flac_decode() hands frames out at the stream's width (STREAMINFO's
   * channels, what open() told the caller); a frame of another width
   * would be read at the wrong stride -- past carry's end when it has
   * fewer (a fuzzed file: STREAMINFO 4, its frames 1). Malformed for our
   * purposes: the stream ends there, as mp3.c's does on a channel
   * change. */
  if (channels != state->channels) {
    return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
  }

  /* capacity is tracked in *samples* (frames * channels), not frames --
   * the allocation below depends on both, so a frames-only cap silently
   * under-allocates whenever channels grows without blocksize growing
   * with it, and the interleave loop then writes past the end of carry.
   * Legal in FLAC (channel count is per-frame header data, not a
   * stream-wide constant), and cheap to just get right. */
  size_t need = n * (size_t)channels;
  if (need > state->carry_cap) {
    float *grown = realloc(state->carry, need * sizeof(float));
    if (!grown) {
      return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    }
    state->carry = grown;
    state->carry_cap = need;
  }

  /* libFLAC already hands back sign-extended per-sample integers
   * (unlike raw WAV bytes, no byte-alignment concern here) -- dividing
   * by 2^(bits-1) normalizes to [-1,1] for any bit depth uniformly. */
  float divisor = (float)(1u << (frame->header.bits_per_sample - 1));
  for (size_t i = 0; i < n; i++) {
    for (int c = 0; c < channels; c++) {
      state->carry[i * (size_t)channels + (size_t)c] = (float)buffer[c][i] / divisor;
    }
  }
  state->carry_count = n;
  state->carry_head = 0;

  return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

/* one VORBIS_COMMENT entry is "KEY=value" (key ASCII, case-insensitive by
 * convention -- see the Vorbis comment spec); entry->entry is
 * NUL-terminated by libFLAC's own guarantee (see FLAC/format.h's doc
 * comment on FLAC__StreamMetadata_VorbisComment_Entry) but not
 * necessarily short, hence the bounded copies into fixed stack buffers
 * before the key/value comparison. Unrecognized keys are silently
 * ignored -- this is deliberately a small fixed table of the common
 * fields, not a general tag store. */
/* snprintf(dst, cap, "%s", src) with an explicit precision so GCC's
 * -Wformat-truncation can see the copy is bounded regardless of src's
 * actual length (val[] below is a much larger stack buffer than any of
 * the destination tag fields, which -Wformat-truncation otherwise
 * correctly flags as a possible truncation it can't prove is intended). */
static void copy_field(char *dst, size_t cap, const char *src) {
  mus_tag_text(dst, cap, src, strlen(src));
}

static void vorbis_comment_apply(MUS_FLAC_DECODER *state,
                                 const FLAC__StreamMetadata_VorbisComment_Entry *entry) {
  const char *s = (const char *)entry->entry;
  const char *eq = memchr(s, '=', entry->length);
  if (!eq) {
    return;
  }

  size_t key_len = (size_t)(eq - s);
  char key[32];
  if (key_len >= sizeof(key)) {
    return;
  }
  memcpy(key, s, key_len);
  key[key_len] = '\0';

  size_t val_len = entry->length - key_len - 1;
  /* whole, before the value's cut below */
  if ((strcasecmp(key, "LYRICS") == 0 || strcasecmp(key, "UNSYNCEDLYRICS") == 0) &&
      !state->lyrics && val_len > 0) {
    state->lyrics = malloc(val_len);
    if (state->lyrics) {
      memcpy(state->lyrics, eq + 1, val_len);
      state->lyrics_len = val_len;
    }
    return;
  }
  char val[256];
  if (val_len >= sizeof(val)) {
    val_len = sizeof(val) - 1;
  }
  memcpy(val, eq + 1, val_len);
  val[val_len] = '\0';

  if (strcasecmp(key, "TITLE") == 0) {
    copy_field(state->title_tag, sizeof(state->title_tag), val);
  } else if (strcasecmp(key, "ARTIST") == 0) {
    copy_field(state->artist, sizeof(state->artist), val);
  } else if (strcasecmp(key, "ALBUM") == 0) {
    copy_field(state->album, sizeof(state->album), val);
  } else if (strcasecmp(key, "ALBUMARTIST") == 0) {
    copy_field(state->album_artist, sizeof(state->album_artist), val);
  } else if (strcasecmp(key, "GENRE") == 0) {
    copy_field(state->genre, sizeof(state->genre), val);
  } else if (strcasecmp(key, "DATE") == 0) {
    /* unconditional -- DATE always wins over YEAR below regardless of
     * which order the two tags appear in within this block */
    copy_field(state->date, sizeof(state->date), val);
  } else if (strcasecmp(key, "YEAR") == 0 && state->date[0] == '\0') {
    copy_field(state->date, sizeof(state->date), val);
  } else if (strcasecmp(key, "TRACKNUMBER") == 0) {
    state->track_number = (int)strtol(val, NULL, 10); /* "3/12" -> 3 */
  } else if (strcasecmp(key, "DISCNUMBER") == 0) {
    state->disc_number = (int)strtol(val, NULL, 10);
  } else {
    mus_replaygain_tag(&state->rg, key, val);
  }
}

/* prefers FLAC__STREAM_METADATA_PICTURE_TYPE_FRONT_COVER; if no front
 * cover is tagged, keeps whichever picture arrived first. A stream can
 * carry several PICTURE blocks (front cover, back cover, artist photo,
 * ...) -- this is a "pick one for the now-playing panel" heuristic, not
 * an attempt to expose all of them. */
static void picture_apply(MUS_FLAC_DECODER *state,
                          const FLAC__StreamMetadata_Picture *pic) {
  int is_front = pic->type == FLAC__STREAM_METADATA_PICTURE_TYPE_FRONT_COVER;
  if (!is_front && state->picture_data != NULL) {
    return;
  }

  unsigned char *copy = malloc(pic->data_length);
  if (!copy) {
    return;
  }
  memcpy(copy, pic->data, pic->data_length);

  free(state->picture_data);
  state->picture_data = copy;
  state->picture_len = pic->data_length;
  snprintf(state->picture_mime, sizeof(state->picture_mime), "%s", pic->mime_type);
}

/* captures everything open() needs straight off the STREAMINFO block
 * rather than querying FLAC__stream_decoder_get_sample_rate()/
 * get_channels()/get_bits_per_sample() afterward -- those are
 * documented as "only valid after decoding has started" (i.e. after at
 * least one audio frame), which open() never does; STREAMINFO's own
 * fields are valid the moment this callback runs. Also picks up
 * VORBIS_COMMENT (tags) and PICTURE (cover art) blocks, both optional
 * and possibly absent entirely. */
static void flac_metadata(const FLAC__StreamDecoder *dec,
                          const FLAC__StreamMetadata *metadata, void *vstate) {
  (void)dec;
  MUS_FLAC_DECODER *state = vstate;

  if (metadata->type == FLAC__METADATA_TYPE_STREAMINFO) {
    state->channels = (int)metadata->data.stream_info.channels;
    state->bits_per_sample = (int)metadata->data.stream_info.bits_per_sample;
    state->sample_rate = (int)metadata->data.stream_info.sample_rate;
    state->total_samples = metadata->data.stream_info.total_samples;
  } else if (metadata->type == FLAC__METADATA_TYPE_VORBIS_COMMENT) {
    const FLAC__StreamMetadata_VorbisComment *vc = &metadata->data.vorbis_comment;
    for (FLAC__uint32 i = 0; i < vc->num_comments; i++) {
      vorbis_comment_apply(state, &vc->comments[i]);
    }
  } else if (metadata->type == FLAC__METADATA_TYPE_PICTURE) {
    picture_apply(state, &metadata->data.picture);
  }
}

static void flac_error(const FLAC__StreamDecoder *dec,
                       FLAC__StreamDecoderErrorStatus status, void *vstate) {
  (void)dec;
  (void)status;
  MUS_FLAC_DECODER *state = vstate;
  state->had_error = 1;
}

static void flac_cleanup_failed_open(MUS_FLAC_DECODER *state) {
  if (state->dec) {
    FLAC__stream_decoder_finish(state->dec);
    FLAC__stream_decoder_delete(state->dec);
    state->dec = NULL;
  }
  /* what its metadata left (a stream that fails after its tags) */
  free(state->picture_data);
  state->picture_data = NULL;
  state->picture_len = 0;
  free(state->lyrics);
  state->lyrics = NULL;
  state->lyrics_len = 0;
}

static int flac_open(void *vstate, const char *path, MUS_AUDIO_FORMAT *fmt,
                     MUS_TRACK_INFO *info) {
  MUS_FLAC_DECODER *state = vstate;

  state->dec = FLAC__stream_decoder_new();
  if (!state->dec) {
    return -1;
  }

  /* libFLAC's metadata callback only ever fires for STREAMINFO unless
   * explicitly told otherwise -- without this, VORBIS_COMMENT/PICTURE
   * blocks are silently skipped rather than handed to flac_metadata(). */
  FLAC__stream_decoder_set_metadata_respond_all(state->dec);

  if (FLAC__stream_decoder_init_file(state->dec, path, flac_write, flac_metadata,
                                     flac_error, state) !=
      FLAC__STREAM_DECODER_INIT_STATUS_OK) {
    flac_cleanup_failed_open(state);
    return -1;
  }

  int meta_ok = FLAC__stream_decoder_process_until_end_of_metadata(state->dec);
  int ok = meta_ok && !state->had_error && state->channels > 0 &&
           state->sample_rate > 0 &&
           (state->bits_per_sample == 8 || state->bits_per_sample == 16 ||
            state->bits_per_sample == 24 || state->bits_per_sample == 32);
  if (!ok) {
    flac_cleanup_failed_open(state);
    return -1;
  }

  fmt->sample_rate = state->sample_rate;
  fmt->channels = state->channels;

  if (info) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    /* prefer a Vorbis-comment TITLE tag over the filename, when present */
    snprintf(info->title, sizeof(info->title), "%s",
             state->title_tag[0] != '\0' ? state->title_tag : base);
    snprintf(info->artist, sizeof(info->artist), "%s", state->artist);
    snprintf(info->album, sizeof(info->album), "%s", state->album);
    snprintf(info->album_artist, sizeof(info->album_artist), "%s", state->album_artist);
    snprintf(info->genre, sizeof(info->genre), "%s", state->genre);
    snprintf(info->date, sizeof(info->date), "%s", state->date);
    info->track_number = state->track_number;
    info->disc_number = state->disc_number;
    /* nominal uncompressed-PCM-equivalent bitrate, same convention
     * wav.c's info->bitrate already uses -- FLAC's actual (compressed)
     * bitrate varies and isn't worth computing from file size for v1 */
    info->bitrate = state->sample_rate * state->channels * state->bits_per_sample;
    info->duration_sec = state->total_samples > 0
                             ? (double)state->total_samples / (double)state->sample_rate
                             : 0.0;
    snprintf(info->sample_format, sizeof(info->sample_format), "%d-bit FLAC",
             state->bits_per_sample);
    snprintf(info->codec, sizeof(info->codec), "FLAC");
    info->rg = state->rg;
  }

  return 0;
}

static size_t flac_decode(void *vstate, float *out, size_t out_frames) {
  MUS_FLAC_DECODER *state = vstate;
  size_t produced = 0;

  while (produced < out_frames) {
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
    if (state->eof || state->had_error || !state->dec) {
      break;
    }
    if (!FLAC__stream_decoder_process_single(state->dec)) {
      break;
    }
    if (FLAC__stream_decoder_get_state(state->dec) == FLAC__STREAM_DECODER_END_OF_STREAM) {
      state->eof = 1;
    }
  }

  return produced;
}

/* libFLAC finds the frame itself (the seek table, else a bisection) and
 * hands the next write callback samples from frame on: what's carried
 * from before goes. A failed seek leaves the decoder in SEEK_ERROR, which
 * only a flush clears; it then reads as EOF. */
static int flac_seek(void *vstate, uint64_t frame) {
  MUS_FLAC_DECODER *state = vstate;
  if (!state->dec) {
    return -1;
  }
  state->carry_head = state->carry_count = 0;
  if (state->total_samples > 0 && frame >= state->total_samples) {
    state->eof = 1;
    return 0;
  }
  if (!FLAC__stream_decoder_seek_absolute(state->dec, frame)) {
    if (FLAC__stream_decoder_get_state(state->dec) == FLAC__STREAM_DECODER_SEEK_ERROR) {
      FLAC__stream_decoder_flush(state->dec);
    }
    state->eof = 1;
    return -1;
  }
  state->eof = 0;
  return 0;
}

static int flac_get_lyrics(void *vstate, const char **text, size_t *len) {
  MUS_FLAC_DECODER *state = vstate;
  if (!state->lyrics) {
    return -1;
  }
  *text = state->lyrics;
  *len = state->lyrics_len;
  return 0;
}

static int flac_get_cover(void *vstate, const unsigned char **data, size_t *len,
                          char mime[64]) {
  MUS_FLAC_DECODER *state = vstate;
  if (!state->picture_data) {
    return -1;
  }
  *data = state->picture_data;
  *len = state->picture_len;
  snprintf(mime, 64, "%s", state->picture_mime);
  return 0;
}

static void flac_close(void *vstate) {
  MUS_FLAC_DECODER *state = vstate;
  if (state->dec) {
    FLAC__stream_decoder_finish(state->dec);
    FLAC__stream_decoder_delete(state->dec);
  }
  free(state->carry);
  free(state->picture_data);
  free(state->lyrics);
  state->lyrics = NULL;
  state->lyrics_len = 0;
  state->dec = NULL;
  state->carry = NULL;
  state->carry_cap = 0;
  state->carry_count = 0;
  state->carry_head = 0;
  state->picture_data = NULL;
  state->picture_len = 0;
}

MUS_DECODER mus_flac_decoder_make(MUS_FLAC_DECODER *state) {
  return (MUS_DECODER){.state = state,
                       .open = flac_open,
                       .decode = flac_decode,
                       .close = flac_close,
                       .get_cover = flac_get_cover,
                       .get_lyrics = flac_get_lyrics,
                       .seek = flac_seek};
}
