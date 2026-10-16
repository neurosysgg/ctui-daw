#ifndef MUS_PLAYER_DECODERS_FLAC_H
#define MUS_PLAYER_DECODERS_FLAC_H

#include "decoder.h"

#include <FLAC/stream_decoder.h>

/* wraps libFLAC's stream decoder (a system lib, not a hand-rolled
 * bitstream parser -- FLAC's LPC/Rice-coded frames are a correctness-
 * critical, decades-hardened format not worth re-implementing, the same
 * reasoning that already has this project link libasound for output
 * instead of talking to /dev/snd directly). libFLAC's write_callback
 * hands over one whole frame (up to the stream's max blocksize) per
 * call; decode() is a pull interface that can be asked for any
 * out_frames, so carry buffers whatever a callback produced but
 * decode() hasn't handed back yet. Caller owns a zeroed
 * MUS_FLAC_DECODER and passes it to mus_flac_decoder_make(); the
 * MUS_DECODER handed back is only valid as long as that
 * MUS_FLAC_DECODER outlives it. */
typedef struct MUS_FLAC_DECODER {
  FLAC__StreamDecoder *dec;
  int channels;
  int bits_per_sample;
  int sample_rate;
  FLAC__uint64 total_samples;
  int had_error;
  int eof;

  float *carry;       /* interleaved floats a write_callback produced but
                       * decode() hasn't returned to the caller yet */
  size_t carry_cap;   /* capacity, in interleaved samples (frames *
                       * channels) -- both factors matter, since channel
                       * count is per-frame header data in FLAC, not a
                       * stream-wide constant */
  size_t carry_count; /* valid frames currently in carry */
  size_t carry_head;  /* frames already consumed from the front */

  /* stashed off VORBIS_COMMENT blocks by flac_metadata(), copied into
   * MUS_TRACK_INFO by flac_open() once metadata processing finishes --
   * empty string/0 if the file carries no Vorbis comments, or lacks that
   * particular tag. title_tag is kept separate from the filename-derived
   * fallback flac_open() already computes, so it only overrides that
   * fallback when actually present. */
  char title_tag[128];
  char artist[128];
  char album[128];
  char album_artist[128];
  char genre[64];
  char date[32];
  int track_number;
  int disc_number;
  MUS_REPLAYGAIN rg; /* REPLAYGAIN_* tags */

  /* stashed off a PICTURE block, if any -- prefers
   * FLAC__STREAM_METADATA_PICTURE_TYPE_FRONT_COVER, else keeps the first
   * picture seen (see flac_metadata()). Owned by this struct, freed in
   * flac_close(); exposed to player-core via flac_get_cover(). */
  unsigned char *picture_data;
  size_t picture_len;
  char picture_mime[64];
  /* the first LYRICS / UNSYNCEDLYRICS comment, as stored; owned, freed
   * in flac_close() (flac_get_lyrics()) */
  char *lyrics;
  size_t lyrics_len;
} MUS_FLAC_DECODER;

MUS_DECODER mus_flac_decoder_make(MUS_FLAC_DECODER *state);

#endif
