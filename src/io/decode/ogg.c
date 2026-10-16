/* strcasecmp() / strncasecmp() under plain -std=c11 */
#define _DEFAULT_SOURCE

#include "ogg.h"
#include "tagtext.h"

#include <opusfile.h>
#include <vorbis/vorbisfile.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

struct MUS_OGG {
  FILE *range_f; /* a byte range's file (MUS_OGG_DECODER.range_size) */
  long range_start, range_size, range_pos;
  OggOpusFile *op;   /* one of the two */
  OggVorbis_File vf; /* vorbis: valid when is_vorbis */
  int is_vorbis;
  int at_end; /* seeked to the end or past it: decode() gives EOF */
  int channels;
  long rate;
  MUS_REPLAYGAIN rg;
  unsigned char *picture;
  size_t picture_len;
  char *lyrics; /* LYRICS / UNSYNCEDLYRICS, as stored */
  size_t lyrics_len;
  char picture_mime[64];
  int picture_front;
  char title[128], artist[128], album[128], album_artist[128], genre[64], date[32];
  int track_number, disc_number;
};

static void copy_field(char *dst, size_t cap, const char *val) {
  mus_tag_text(dst, cap, val, strlen(val));
}

/* a METADATA_BLOCK_PICTURE (base64 of FLAC's PICTURE block):
 * libopusfile's parser serves Vorbis too, the tag being the same */
static void picture_tag(struct MUS_OGG *o, const char *entry) {
  OpusPictureTag pic;
  opus_picture_tag_init(&pic);
  if (opus_picture_tag_parse(&pic, entry) == 0 && pic.data_length > 0 &&
      pic.format != OP_PIC_FORMAT_URL) {
    int front = pic.type == 3;
    if (!o->picture || (front && !o->picture_front)) {
      unsigned char *copy = malloc(pic.data_length);
      if (copy) {
        memcpy(copy, pic.data, pic.data_length);
        free(o->picture);
        o->picture = copy;
        o->picture_len = pic.data_length;
        o->picture_front = front;
        copy_field(o->picture_mime, sizeof o->picture_mime, pic.mime_type ? pic.mime_type : "");
      }
    }
  }
  opus_picture_tag_clear(&pic);
}

/* an R128 gain (Q7.8 dB, re -23 LUFS) as ReplayGain's (re -18) */
static void r128_tag(struct MUS_OGG *o, const MUS_PLUGIN_HOST *host, const char *key,
                     const char *val) {
  char *end;
  long q = strtol(val, &end, 10);
  if (end == val || q < -32768 || q > 32767) {
    return;
  }
  char db[32];
  int whole = (int)(q * 100 / 256) + 500; /* hundredths of a dB */
  snprintf(db, sizeof db, "%s%d.%02d dB", whole < 0 ? "-" : "", abs(whole) / 100,
           abs(whole) % 100);
  host->replaygain_tag(&o->rg, key, db);
}

static void comment(struct MUS_OGG *o, const MUS_PLUGIN_HOST *host, const char *entry) {
  const char *eq = strchr(entry, '=');
  if (!eq || eq == entry || eq - entry >= 32) {
    return;
  }
  char key[32];
  memcpy(key, entry, (size_t)(eq - entry));
  key[eq - entry] = '\0';
  const char *val = eq + 1;
  if (!strcasecmp(key, "TITLE")) {
    copy_field(o->title, sizeof o->title, val);
  } else if (!strcasecmp(key, "ARTIST")) {
    copy_field(o->artist, sizeof o->artist, val);
  } else if (!strcasecmp(key, "ALBUM")) {
    copy_field(o->album, sizeof o->album, val);
  } else if (!strcasecmp(key, "ALBUMARTIST") || !strcasecmp(key, "ALBUM ARTIST")) {
    copy_field(o->album_artist, sizeof o->album_artist, val);
  } else if (!strcasecmp(key, "GENRE")) {
    copy_field(o->genre, sizeof o->genre, val);
  } else if (!strcasecmp(key, "DATE")) {
    copy_field(o->date, sizeof o->date, val);
  } else if (!strcasecmp(key, "YEAR") && !o->date[0]) {
    copy_field(o->date, sizeof o->date, val);
  } else if (!strcasecmp(key, "TRACKNUMBER")) {
    o->track_number = (int)strtol(val, NULL, 10);
  } else if (!strcasecmp(key, "DISCNUMBER")) {
    o->disc_number = (int)strtol(val, NULL, 10);
  } else if ((!strcasecmp(key, "LYRICS") || !strcasecmp(key, "UNSYNCEDLYRICS")) && !o->lyrics &&
             val[0]) {
    o->lyrics = strdup(val);
    o->lyrics_len = o->lyrics ? strlen(o->lyrics) : 0;
  } else if (!strcasecmp(key, "METADATA_BLOCK_PICTURE")) {
    picture_tag(o, entry);
  } else if (!strcasecmp(key, "R128_TRACK_GAIN")) {
    r128_tag(o, host, "REPLAYGAIN_TRACK_GAIN", val);
  } else if (!strcasecmp(key, "R128_ALBUM_GAIN")) {
    r128_tag(o, host, "REPLAYGAIN_ALBUM_GAIN", val);
  } else {
    host->replaygain_tag(&o->rg, key, val);
  }
}

static void comments(struct MUS_OGG *o, const MUS_PLUGIN_HOST *host, char **list, int n) {
  for (int i = 0; i < n && list; i++) {
    if (list[i]) {
      comment(o, host, list[i]);
    }
  }
}

/* ctui-daw: a byte range of a file as libvorbisfile's input */
static size_t range_read(void *buf, size_t size, size_t n, void *src) {
  struct MUS_OGG *o = src;
  size_t want = size * n, left = (size_t)(o->range_size - o->range_pos);
  want = want < left ? want : left;
  if (size == 0 || want == 0 || fseek(o->range_f, o->range_start + o->range_pos, SEEK_SET) != 0) {
    return 0;
  }
  size_t got = fread(buf, 1, want, o->range_f);
  o->range_pos += (long)got;
  return got / size;
}

static int range_seek(void *src, ogg_int64_t off, int whence) {
  struct MUS_OGG *o = src;
  ogg_int64_t to = whence == SEEK_SET ? off : whence == SEEK_CUR ? o->range_pos + off
                                                                 : o->range_size + off;
  if (to < 0 || to > o->range_size) {
    return -1;
  }
  o->range_pos = (long)to;
  return 0;
}

static long range_tell(void *src) {
  return ((struct MUS_OGG *)src)->range_pos;
}

static void release(struct MUS_OGG *o) {
  if (o->op) {
    op_free(o->op);
  }
  if (o->is_vorbis) {
    ov_clear(&o->vf);
  }
  if (o->range_f) {
    fclose(o->range_f);
  }
  free(o->picture);
  free(o->lyrics);
  free(o);
}

static int ogg_open(void *vstate, const char *path, MUS_AUDIO_FORMAT *fmt,
                    MUS_TRACK_INFO *info) {
  MUS_OGG_DECODER *state = vstate;
  struct MUS_OGG *o = calloc(1, sizeof *o);
  if (!o) {
    return -1;
  }
  const char *codec;
  char sample_format[32];
  long bitrate;
  double seconds;
  int err = 0;
  int vorbis_ok;
  if (state->range_size > 0) {
    /* a range: Vorbis only (Opus in a WAVE isn't a thing) */
    o->range_f = fopen(path, "rb");
    o->range_start = state->range_start;
    o->range_size = state->range_size;
    ov_callbacks cb = {range_read, range_seek, NULL, range_tell};
    vorbis_ok = o->range_f && ov_open_callbacks(o, &o->vf, NULL, 0, cb) == 0;
    if (!vorbis_ok && o->range_f) {
      fclose(o->range_f);
      o->range_f = NULL;
    }
  } else {
    o->op = op_open_file(path, &err);
    vorbis_ok = !o->op && ov_fopen(path, &o->vf) == 0;
  }
  if (o->op) {
    const OpusHead *head = op_head(o->op, -1);
    const OpusTags *tags = op_tags(o->op, -1);
    o->channels = head ? head->channel_count : 0;
    o->rate = 48000; /* libopusfile always decodes at 48 kHz */
    if (tags) {
      comments(o, state->host, tags->user_comments, tags->comments);
    }
    ogg_int64_t total = op_pcm_total(o->op, -1);
    seconds = total > 0 ? (double)total / 48000.0 : 0.0;
    bitrate = op_bitrate(o->op, -1);
    codec = "Opus";
    snprintf(sample_format, sizeof sample_format, "Opus");
  } else if (vorbis_ok) {
    o->is_vorbis = 1;
    const vorbis_info *vi = ov_info(&o->vf, -1);
    vorbis_comment *vc = ov_comment(&o->vf, -1);
    o->channels = vi ? vi->channels : 0;
    o->rate = vi ? vi->rate : 0;
    if (vc) {
      comments(o, state->host, vc->user_comments, vc->comments);
    }
    double t = ov_seekable(&o->vf) ? ov_time_total(&o->vf, -1) : 0.0;
    seconds = t > 0 ? t : 0.0;
    bitrate = ov_bitrate(&o->vf, -1);
    codec = "Vorbis";
    snprintf(sample_format, sizeof sample_format, "Vorbis");
  } else {
    free(o);
    return -1;
  }
  if (o->channels < 1 || o->channels > 255 || o->rate < 1) {
    release(o);
    return -1;
  }
  state->impl = o;
  fmt->sample_rate = (int)o->rate;
  fmt->channels = o->channels;
  if (info) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    memset(info, 0, sizeof *info);
    copy_field(info->title, sizeof info->title, o->title[0] ? o->title : base);
    copy_field(info->artist, sizeof info->artist, o->artist);
    copy_field(info->album, sizeof info->album, o->album);
    copy_field(info->album_artist, sizeof info->album_artist, o->album_artist);
    copy_field(info->genre, sizeof info->genre, o->genre);
    copy_field(info->date, sizeof info->date, o->date);
    info->track_number = o->track_number;
    info->disc_number = o->disc_number;
    info->bitrate = bitrate > 0 ? (int)bitrate : 0;
    info->duration_sec = seconds;
    copy_field(info->sample_format, sizeof info->sample_format, sample_format);
    copy_field(info->codec, sizeof info->codec, codec);
    info->rg = o->rg;
  }
  return 0;
}

static size_t ogg_decode(void *vstate, float *out, size_t out_frames) {
  MUS_OGG_DECODER *state = vstate;
  struct MUS_OGG *o = state->impl;
  size_t done = 0;
  int ch = o->channels;
  if (o->at_end) {
    return 0;
  }
  while (done < out_frames) {
    size_t want = out_frames - done;
    if (want > 4096) {
      want = 4096;
    }
    long got;
    if (!o->is_vorbis) {
      int li;
      got = op_read_float(o->op, out + done * (size_t)ch, (int)(want * (size_t)ch), &li);
      if (got > 0) {
        const OpusHead *head = op_head(o->op, li);
        if (!head || head->channel_count != ch) {
          break; /* a chained link of another layout: the end here */
        }
      }
    } else {
      float **pcm;
      int link;
      got = ov_read_float(&o->vf, &pcm, (int)want, &link);
      if (got > 0) {
        const vorbis_info *vi = ov_info(&o->vf, link);
        if (!vi || vi->channels != ch || vi->rate != o->rate) {
          break;
        }
        for (long i = 0; i < got; i++) {
          for (int c = 0; c < ch; c++) {
            out[(done + (size_t)i) * (size_t)ch + (size_t)c] = pcm[c][i];
          }
        }
      }
    }
    if (got == OP_HOLE || got == OV_HOLE) {
      continue; /* a gap in the stream: the libraries go on past it */
    }
    if (got <= 0) {
      break;
    }
    done += (size_t)got;
  }
  return done;
}

/* the libraries refuse a seek to the very end: that one is ours */
static int ogg_seek(void *vstate, uint64_t frame) {
  MUS_OGG_DECODER *state = vstate;
  struct MUS_OGG *o = state->impl;
  ogg_int64_t total = o->is_vorbis ? ov_pcm_total(&o->vf, -1) : op_pcm_total(o->op, -1);
  o->at_end = total >= 0 && frame >= (uint64_t)total;
  if (o->at_end) {
    return 0;
  }
  int rc = o->is_vorbis ? ov_pcm_seek(&o->vf, (ogg_int64_t)frame)
                        : op_pcm_seek(o->op, (ogg_int64_t)frame);
  return rc == 0 ? 0 : -1;
}

static int ogg_get_lyrics(void *vstate, const char **text, size_t *len) {
  MUS_OGG_DECODER *state = vstate;
  struct MUS_OGG *o = state->impl;
  if (!o->lyrics) {
    return -1;
  }
  *text = o->lyrics;
  *len = o->lyrics_len;
  return 0;
}

static int ogg_get_cover(void *vstate, const unsigned char **data, size_t *len, char mime[64]) {
  MUS_OGG_DECODER *state = vstate;
  struct MUS_OGG *o = state->impl;
  if (!o->picture) {
    return -1;
  }
  *data = o->picture;
  *len = o->picture_len;
  snprintf(mime, 64, "%s", o->picture_mime);
  return 0;
}

static void ogg_close(void *vstate) {
  MUS_OGG_DECODER *state = vstate;
  if (state->impl) {
    release(state->impl);
    state->impl = NULL;
  }
}

MUS_DECODER mus_ogg_decoder_make(void *vstate, const MUS_PLUGIN_HOST *host) {
  MUS_OGG_DECODER *state = vstate;
  state->impl = NULL;
  state->host = host;
  return (MUS_DECODER){.state = state,
                       .open = ogg_open,
                       .decode = ogg_decode,
                       .close = ogg_close,
                       .get_cover = ogg_get_cover,
                       .get_lyrics = ogg_get_lyrics,
                       .seek = ogg_seek};
}
