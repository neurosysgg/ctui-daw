#ifndef MUS_PLAYER_DECODERS_ID3_H
#define MUS_PLAYER_DECODERS_ID3_H

#include "format.h"

#include <stddef.h>

/* an ID3v2 tag's fields: MP3's tag at the start of the file, and the
 * same tag inside a WAV's "id3 " / an AIFF's "ID3 " chunk (pcm.c). Empty
 * string / 0 where the tag lacks the frame. The picture (APIC, the front
 * cover preferred, else the first) is owned here: mus_id3_tags_free(). */
typedef struct MUS_ID3_TAGS {
  char title[128];
  char artist[128];
  char album[128];
  char album_artist[128];
  char genre[64];
  char date[32];
  int track_number;
  int disc_number;
  MUS_REPLAYGAIN rg; /* REPLAYGAIN_* TXXX frames */
  unsigned char *picture_data;
  size_t picture_len;
  char picture_mime[64];
  /* the first USLT frame's text (unsynchronised lyrics), else a TXXX
   * named LYRICS / lyrics-LANG / UNSYNCEDLYRICS: UTF-16 made UTF-8, the
   * other encodings as stored (lyrics.h reads them) */
  char *lyrics;
  size_t lyrics_len;
  int lyrics_txxx; /* they came from a TXXX (ffmpeg's): a USLT replaces them */
} MUS_ID3_TAGS;

/* parses the ID3v2 tag at the start of `buf` (if any) into t, and
 * returns the byte offset just past it (0 if buf doesn't start with
 * one) -- mp3_open() skips straight there, rather than letting minimp3's
 * own frame-sync search wade byte-by-byte through a multi-hundred-KB
 * embedded cover art picture looking for accidental sync-word matches.
 * Fields already set are overwritten by the frames found. */
size_t mus_id3v2_parse(MUS_ID3_TAGS *t, const unsigned char *buf, size_t len);

/* the picture and the lyrics freed, the rest left */
void mus_id3_tags_free(MUS_ID3_TAGS *t);

/* the tag's fields into info: every field but title (only when the tag
 * has one, so a filename-derived title stays otherwise) */
void mus_id3_tags_to_info(const MUS_ID3_TAGS *t, MUS_TRACK_INFO *info);

#endif
