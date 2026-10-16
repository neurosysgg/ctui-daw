/* strcasecmp() / strncasecmp() under plain -std=c11 */
#define _DEFAULT_SOURCE

#include "id3.h"

#include "tagtext.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* minimp3 only skips ID3v2 (to find the first real audio frame); it
 * never reads it. Frame layout is plain TLV -- same "no codec math"
 * territory as flac.c's own VORBIS_COMMENT parsing, so this is
 * hand-rolled rather than pulling in another vendored dependency.
 * Only ID3v2.3/2.4 (4-char frame IDs, 10-byte frame headers) are
 * handled -- ID3v2.2's 3-char/6-byte layout is a different format this
 * parser doesn't implement, rare in the wild since ~2000; a v2.2 file
 * just falls back to a filename-derived title, same as a file with no
 * tag at all. */

static uint32_t read_be32(const unsigned char *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) |
         (uint32_t)p[3];
}

static uint32_t read_synchsafe32(const unsigned char *p) {
  return ((uint32_t)(p[0] & 0x7F) << 21) | ((uint32_t)(p[1] & 0x7F) << 14) |
         ((uint32_t)(p[2] & 0x7F) << 7) | (uint32_t)(p[3] & 0x7F);
}

/* BMP-only UTF-16 -> UTF-8 -- song tags are never emoji/astral-plane
 * text, so surrogate pairs are skipped rather than decoded. `has_bom`
 * selects encoding 1 (UTF-16 with a leading BOM marking endianness);
 * encoding 2 (UTF-16BE, v2.4 only, no BOM) passes has_bom=0. */
static void utf16_to_utf8(char *dst, size_t cap, const unsigned char *src, uint32_t len,
                          int has_bom) {
  size_t out = 0;
  int little_endian = 1;
  uint32_t i = 0;

  if (has_bom && len >= 2) {
    if (src[0] == 0xFF && src[1] == 0xFE) {
      little_endian = 1;
      i = 2;
    } else if (src[0] == 0xFE && src[1] == 0xFF) {
      little_endian = 0;
      i = 2;
    }
  }

  for (; i + 1 < len && out + 4 < cap; i += 2) {
    uint32_t cu = little_endian ? ((uint32_t)src[i] | ((uint32_t)src[i + 1] << 8))
                                 : (((uint32_t)src[i] << 8) | (uint32_t)src[i + 1]);
    if (cu == 0) {
      break;
    }
    if (cu >= 0xD800 && cu <= 0xDBFF) {
      i += 2; /* skip the low surrogate too */
      continue;
    }
    if (cu < 0x80) {
      dst[out++] = (char)cu;
    } else if (cu < 0x800) {
      dst[out++] = (char)(0xC0 | (cu >> 6));
      dst[out++] = (char)(0x80 | (cu & 0x3F));
    } else {
      dst[out++] = (char)(0xE0 | (cu >> 12));
      dst[out++] = (char)(0x80 | ((cu >> 6) & 0x3F));
      dst[out++] = (char)(0x80 | (cu & 0x3F));
    }
  }
  dst[out] = '\0';
}

/* frame body's first byte is always a text-encoding marker (0=Latin1,
 * 1=UTF-16+BOM, 2=UTF-16BE no BOM [v2.4 only], 3=UTF-8 [v2.4 only]),
 * followed by the text itself -- same shape for every T*** frame. */
static void text_frame_copy(char *dst, size_t cap, const unsigned char *data, uint32_t size) {
  if (size == 0 || cap == 0) {
    return;
  }

  unsigned char encoding = data[0];
  const unsigned char *text = data + 1;
  uint32_t text_len = size - 1;

  if (encoding == 1 || encoding == 2) {
    utf16_to_utf8(dst, cap, text, text_len, encoding == 1);
    return;
  }

  /* Latin-1 (taggers' code pages in practice, UTF-8 too) or UTF-8: up
   * to the NUL some encoders leave inside the frame body */
  mus_tag_text(dst, cap, text, text_len);
}

/* standard 80-entry ID3v1 genre table (indices 0-79) -- TCON frequently
 * carries a "(NN)" numeric-code reference into this same table rather
 * than a plain string, a holdover from ID3v1 tags. */
static const char *id3v1_genre(int code) {
  static const char *table[] = {
      "Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk", "Grunge", "Hip-Hop",
      "Jazz", "Metal", "New Age", "Oldies", "Other", "Pop", "R&B", "Rap", "Reggae", "Rock",
      "Techno", "Industrial", "Alternative", "Ska", "Death Metal", "Pranks", "Soundtrack",
      "Euro-Techno", "Ambient", "Trip-Hop", "Vocal", "Jazz+Funk", "Fusion", "Trance",
      "Classical", "Instrumental", "Acid", "House", "Game", "Sound Clip", "Gospel", "Noise",
      "AlternRock", "Bass", "Soul", "Punk", "Space", "Meditative", "Instrumental Pop",
      "Instrumental Rock", "Ethnic", "Gothic", "Darkwave", "Techno-Industrial", "Electronic",
      "Pop-Folk", "Eurodance", "Dream", "Southern Rock", "Comedy", "Cult", "Gangsta",
      "Top 40", "Christian Rap", "Pop/Funk", "Jungle", "Native American", "Cabaret",
      "New Wave", "Psychedelic", "Rave", "Showtunes", "Trailer", "Lo-Fi", "Tribal",
      "Acid Punk", "Acid Jazz", "Polka", "Retro", "Musical", "Rock & Roll", "Hard Rock"};
  if (code < 0 || (size_t)code >= sizeof(table) / sizeof(table[0])) {
    return NULL;
  }
  return table[code];
}

/* `raw` is TCON's already-decoded text, one of: "(17)" (bare numeric
 * code), "(17)Custom Rock" (code + an explicit override -- the override
 * wins), or plain text ("Rock") -- all three are real-world encoder
 * output, not hypothetical. */
/* explicit precision, same reason flac.c's copy_field() uses one: `raw`
 * (up to 256 bytes) is much larger than `dst` (t->genre, 64 bytes)
 * can ever be, which -Wformat-truncation otherwise correctly flags as a
 * possible truncation it can't prove is intended here. */
static void genre_apply(char *dst, size_t cap, const char *raw) {
  int code;
  if (raw[0] == '(' && sscanf(raw, "(%d)", &code) == 1) {
    const char *paren = strchr(raw, ')');
    const char *rest = paren ? paren + 1 : "";
    const char *name = id3v1_genre(code);
    if (rest[0] != '\0') {
      snprintf(dst, cap, "%.*s", (int)cap - 1, rest);
    } else if (name) {
      snprintf(dst, cap, "%.*s", (int)cap - 1, name);
    } else {
      snprintf(dst, cap, "%.*s", (int)cap - 1, raw);
    }
  } else {
    snprintf(dst, cap, "%.*s", (int)cap - 1, raw);
  }
}

/* APIC body: encoding(1) + MIME(NUL-terminated, always Latin1 regardless
 * of `encoding`) + picture-type(1) + description(NUL-terminated in
 * `encoding`'s width) + picture data (rest of frame). Prefers picture
 * type 3 ("Cover (front)"); if no front cover is tagged, keeps whichever
 * picture arrived first -- same heuristic as flac.c's picture_apply(). */
static void picture_frame_apply(MUS_ID3_TAGS *t, const unsigned char *data,
                                uint32_t size) {
  if (size < 2) {
    return;
  }

  unsigned char encoding = data[0];
  const unsigned char *p = data + 1;
  uint32_t remaining = size - 1;

  uint32_t mime_len = 0;
  while (mime_len < remaining && p[mime_len] != '\0') {
    mime_len++;
  }
  if (mime_len >= remaining) {
    return; /* no NUL terminator found -- malformed */
  }
  const unsigned char *mime = p;
  p += mime_len + 1;
  remaining -= mime_len + 1;

  if (remaining < 1) {
    return;
  }
  unsigned char pic_type = p[0];
  p += 1;
  remaining -= 1;

  uint32_t desc_len = 0;
  if (encoding == 1 || encoding == 2) {
    while (desc_len + 1 < remaining && !(p[desc_len] == 0 && p[desc_len + 1] == 0)) {
      desc_len += 2;
    }
    desc_len += (desc_len + 1 < remaining) ? 2 : remaining - desc_len;
  } else {
    while (desc_len < remaining && p[desc_len] != '\0') {
      desc_len++;
    }
    desc_len += (desc_len < remaining) ? 1 : 0;
  }
  if (desc_len > remaining) {
    return;
  }
  p += desc_len;
  remaining -= desc_len;
  if (remaining == 0) {
    return;
  }

  int is_front = pic_type == 3;
  if (!is_front && t->picture_data != NULL) {
    return;
  }

  unsigned char *copy = malloc(remaining);
  if (!copy) {
    return;
  }
  memcpy(copy, p, remaining);

  free(t->picture_data);
  t->picture_data = copy;
  t->picture_len = remaining;
  snprintf(t->picture_mime, sizeof(t->picture_mime), "%.*s", (int)mime_len, mime);
}

/* text (n bytes in `encoding`) as the tag's lyrics: UTF-16 made UTF-8
 * (encoding 1: its own BOM, else little-endian), the rest as stored */
static void lyrics_store(MUS_ID3_TAGS *t, unsigned char encoding, const unsigned char *text,
                         uint32_t n) {
  int wide = encoding == 1 || encoding == 2;
  /* a UTF-16 unit is at most 3 bytes of UTF-8 */
  size_t cap = wide ? (size_t)n / 2 * 3 + 1 : (size_t)n + 1;
  t->lyrics = malloc(cap);
  if (!t->lyrics) {
    return;
  }
  if (wide) {
    utf16_to_utf8(t->lyrics, cap, text, n, encoding == 1);
  } else {
    memcpy(t->lyrics, text, n);
    t->lyrics[n] = '\0';
  }
  t->lyrics_len = strlen(t->lyrics);
  if (!t->lyrics_len) {
    free(t->lyrics);
    t->lyrics = NULL;
  }
}

/* where a description (from `from`, in `encoding`) ends: its terminator's
 * place (one NUL, two for UTF-16) */
static uint32_t description_end(const unsigned char *data, uint32_t from, uint32_t size,
                                unsigned char encoding) {
  uint32_t end = from;
  if (encoding == 1 || encoding == 2) {
    while (end + 1 < size && (data[end] != 0 || data[end + 1] != 0)) {
      end += 2;
    }
  } else {
    while (end < size && data[end] != 0) {
      end++;
    }
  }
  return end;
}

/* TXXX: an encoding byte, a description, its terminator (one NUL, two
 * for UTF-16), the value -- ReplayGain's REPLAYGAIN_* tags live here,
 * keyed by the description. */
static void txxx_frame_apply(MUS_ID3_TAGS *t, const unsigned char *data, uint32_t size) {
  if (size < 2) {
    return;
  }
  unsigned char encoding = data[0];
  int wide = encoding == 1 || encoding == 2;
  uint32_t end = 1;
  if (wide) {
    while (end + 1 < size && (data[end] != 0 || data[end + 1] != 0)) {
      end += 2;
    }
  } else {
    while (end < size && data[end] != 0) {
      end++;
    }
  }
  uint32_t term = wide ? 2 : 1;
  if (end + term > size) {
    return; /* no value */
  }
  char key[64], value[64];
  /* ffmpeg writes lyrics as a TXXX "lyrics-eng" (its name for USLT's),
   * others "LYRICS": a USLT frame wins over them */
  if (wide) {
    utf16_to_utf8(key, sizeof(key), data + 1, end - 1, encoding == 1);
  } else {
    mus_tag_text(key, sizeof(key), data + 1, end - 1);
  }
  if (strncasecmp(key, "lyrics", 6) == 0 || strcasecmp(key, "UNSYNCEDLYRICS") == 0) {
    if (!t->lyrics) {
      lyrics_store(t, encoding, data + end + term, size - end - term);
      t->lyrics_txxx = t->lyrics != NULL;
    }
    return;
  }
  if (wide) {
    utf16_to_utf8(key, sizeof(key), data + 1, end - 1, encoding == 1);
    utf16_to_utf8(value, sizeof(value), data + end + term, size - end - term, encoding == 1);
  } else {
    uint32_t klen = end - 1 < sizeof(key) - 1 ? end - 1 : (uint32_t)sizeof(key) - 1;
    memcpy(key, data + 1, klen);
    key[klen] = '\0';
    uint32_t vlen = size - end - term;
    vlen = vlen < sizeof(value) - 1 ? vlen : (uint32_t)sizeof(value) - 1;
    memcpy(value, data + end + term, vlen);
    value[vlen] = '\0';
  }
  mus_replaygain_tag(&t->rg, key, value);
}

/* USLT: an encoding byte, a language (3), a description and its
 * terminator (as TXXX's), the lyrics -- the first frame with text kept,
 * over ffmpeg's TXXX ones (txxx_frame_apply()) */
static void uslt_frame_apply(MUS_ID3_TAGS *t, const unsigned char *data, uint32_t size) {
  if ((t->lyrics && !t->lyrics_txxx) || size < 5) {
    return;
  }
  unsigned char encoding = data[0];
  uint32_t at = description_end(data, 4, size, encoding) + (encoding == 1 || encoding == 2 ? 2 : 1);
  if (at >= size) {
    return; /* no text: a frame some taggers leave empty */
  }
  char *had = t->lyrics;
  size_t had_len = t->lyrics_len;
  t->lyrics = NULL;
  lyrics_store(t, encoding, data + at, size - at);
  if (t->lyrics) {
    free(had);
    t->lyrics_txxx = 0;
  } else {
    t->lyrics = had;
    t->lyrics_len = had_len;
  }
}

size_t mus_id3v2_parse(MUS_ID3_TAGS *t, const unsigned char *buf, size_t len) {
  if (len < 10 || memcmp(buf, "ID3", 3) != 0) {
    return 0;
  }

  unsigned char major = buf[3];
  unsigned char flags = buf[5];
  uint32_t tag_size = read_synchsafe32(buf + 6);
  size_t tag_end = 10 + (size_t)tag_size;
  if (tag_end > len) {
    tag_end = len;
  }

  if (major < 3) {
    return tag_end;
  }

  size_t p = 10;
  if (flags & 0x40) {
    /* extended header: v2.3 stores its size as a plain 4-byte int
     * excluding the size field itself; v2.4 stores it synchsafe and
     * inclusive of the size field -- a real ID3v2 wart, not a bug here. */
    if (p + 4 > tag_end) {
      return tag_end;
    }
    uint32_t ext_size = (major == 4) ? read_synchsafe32(buf + p) : read_be32(buf + p);
    p += (major == 4) ? ext_size : ext_size + 4;
  }

  while (p + 10 <= tag_end) {
    if (buf[p] == '\0') {
      break; /* padding */
    }
    char frame_id[5];
    memcpy(frame_id, buf + p, 4);
    frame_id[4] = '\0';
    uint32_t frame_size = (major == 4) ? read_synchsafe32(buf + p + 4) : read_be32(buf + p + 4);
    const unsigned char *frame_data = buf + p + 10;
    if (frame_size == 0 || p + 10 + (size_t)frame_size > tag_end) {
      break;
    }

    if (strcmp(frame_id, "TIT2") == 0) {
      text_frame_copy(t->title, sizeof(t->title), frame_data, frame_size);
    } else if (strcmp(frame_id, "TPE1") == 0) {
      text_frame_copy(t->artist, sizeof(t->artist), frame_data, frame_size);
    } else if (strcmp(frame_id, "TALB") == 0) {
      text_frame_copy(t->album, sizeof(t->album), frame_data, frame_size);
    } else if (strcmp(frame_id, "TPE2") == 0) {
      text_frame_copy(t->album_artist, sizeof(t->album_artist), frame_data, frame_size);
    } else if (strcmp(frame_id, "TCON") == 0) {
      char raw[256];
      text_frame_copy(raw, sizeof(raw), frame_data, frame_size);
      genre_apply(t->genre, sizeof(t->genre), raw);
    } else if (strcmp(frame_id, "TDRC") == 0) {
      /* unconditional -- TDRC (v2.4) always wins over TYER (v2.3) below
       * regardless of which order the two appear in, same trick flac.c's
       * DATE/YEAR handling uses */
      text_frame_copy(t->date, sizeof(t->date), frame_data, frame_size);
    } else if (strcmp(frame_id, "TYER") == 0 && t->date[0] == '\0') {
      text_frame_copy(t->date, sizeof(t->date), frame_data, frame_size);
    } else if (strcmp(frame_id, "TRCK") == 0) {
      char raw[16];
      text_frame_copy(raw, sizeof(raw), frame_data, frame_size);
      t->track_number = (int)strtol(raw, NULL, 10); /* "3/12" -> 3 */
    } else if (strcmp(frame_id, "TPOS") == 0) {
      char raw[16];
      text_frame_copy(raw, sizeof(raw), frame_data, frame_size);
      t->disc_number = (int)strtol(raw, NULL, 10);
    } else if (strcmp(frame_id, "APIC") == 0) {
      picture_frame_apply(t, frame_data, frame_size);
    } else if (strcmp(frame_id, "TXXX") == 0) {
      txxx_frame_apply(t, frame_data, frame_size);
    } else if (strcmp(frame_id, "USLT") == 0) {
      uslt_frame_apply(t, frame_data, frame_size);
    }

    p += 10 + (size_t)frame_size;
  }

  return tag_end;
}

void mus_id3_tags_free(MUS_ID3_TAGS *t) {
  free(t->picture_data);
  t->picture_data = NULL;
  t->picture_len = 0;
  t->picture_mime[0] = '\0';
  free(t->lyrics);
  t->lyrics = NULL;
  t->lyrics_len = 0;
  t->lyrics_txxx = 0;
}

void mus_id3_tags_to_info(const MUS_ID3_TAGS *t, MUS_TRACK_INFO *info) {
  if (t->title[0]) {
    snprintf(info->title, sizeof(info->title), "%s", t->title);
  }
  snprintf(info->artist, sizeof(info->artist), "%s", t->artist);
  snprintf(info->album, sizeof(info->album), "%s", t->album);
  snprintf(info->album_artist, sizeof(info->album_artist), "%s", t->album_artist);
  snprintf(info->genre, sizeof(info->genre), "%s", t->genre);
  snprintf(info->date, sizeof(info->date), "%s", t->date);
  info->track_number = t->track_number;
  info->disc_number = t->disc_number;
  info->rg = t->rg;
}
