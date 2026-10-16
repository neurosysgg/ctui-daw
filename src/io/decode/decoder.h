#ifndef MUS_PLAYER_DECODER_H
#define MUS_PLAYER_DECODER_H

#include "format.h"

#include <stddef.h>
#include <stdint.h>

/* file -> normalized frames + metadata. One implementation per format (see
 * decoders/wav.c). Only ever called from player-core's own decode thread. */
typedef struct MUS_DECODER {
  void *state;

  /* opens path, fills fmt/info. Returns 0 on success, -1 on failure
   * (malformed/unsupported file) -- logged by the implementation, not
   * fatal. */
  int (*open)(void *state, const char *path, MUS_AUDIO_FORMAT *fmt,
             MUS_TRACK_INFO *info);

  /* decodes up to out_frames frames (fmt.channels floats each, interleaved)
   * into out. Returns frames actually decoded; 0 means EOF. */
  size_t (*decode)(void *state, float *out, size_t out_frames);

  void (*close)(void *state);

  /* optional -- NULL if this format never carries embedded art (e.g.
   * wav.c). Only ever called between a successful open() and close().
   * Returns 0 and fills data/len/mime (mime null-terminated, up to 63
   * chars) if this file has embedded cover art, -1 if none. The
   * returned data pointer is owned by the decoder and only valid until
   * close(). */
  int (*get_cover)(void *state, const unsigned char **data, size_t *len,
                   char mime[64]);
  /* optional -- NULL if this format can't seek. The next decode() starts
   * at frame (per channel, from the start of the audio); a frame past the
   * end gives EOF. Returns 0, or -1 when the seek failed (the decoder may
   * then be at EOF, never past it). Only between open() and close(). */
  int (*seek)(void *state, uint64_t frame);
  /* optional -- NULL if this decoder reads a file (its input is all
   * there). For one fed from a stream: whether the last decode() came up
   * short because its input hasn't come yet -- a stall, not the end; a
   * later decode() goes on where it stopped. */
  int (*stalled)(void *state);
  /* optional -- NULL if it never can. Called at the end of a track
   * (decode() gave 0) with the path the list plays next: when that one
   * starts exactly where this one ended in the same input (a CUE sheet's
   * next track of the same image), the decoder becomes it -- fills info
   * as open() would, the format unchanged -- and returns 0; the player
   * goes on decoding, no close, reopen or seek. -1 otherwise, the
   * decoder as it was (closed and the next opened as usual). */
  int (*follow)(void *state, const char *next_path, MUS_TRACK_INFO *info);
  /* optional -- NULL if this format never carries lyrics. Like
   * get_cover(): 0 and the file's lyrics as stored (text, len bytes, not
   * NUL-terminated, UTF-8 or a legacy code page; LRC or plain: lyrics.h
   * reads either), owned by the decoder until close(); -1 if it has
   * none. */
  int (*get_lyrics)(void *state, const char **text, size_t *len);
} MUS_DECODER;

#endif
