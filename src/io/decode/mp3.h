#ifndef MUS_PLAYER_DECODERS_MP3_H
#define MUS_PLAYER_DECODERS_MP3_H

#include "decoder.h"
#include "id3.h"

#include "minimp3.h"

#include <stddef.h>
#include <stdint.h>

/* delegates to vendored vendor/minimp3/minimp3.h (single-header, CC0,
 * decode-only) for the actual MPEG bitstream/Huffman/IMDCT machinery --
 * same "hand-roll the simplest parser, vendor the rest" precedent
 * png.h/jpeg.h already set for cover art, not this project's usual
 * WAV-before-FLAC hand-rolled-first approach; real MP3 decode is squarely
 * in "decades-hardened format not worth re-implementing" territory (see
 * flac.h's own reasoning for libFLAC). Tag parsing (ID3v2) is hand-rolled
 * in mp3.c though -- minimp3 only skips ID3v2, it doesn't read it, and
 * TLV frame parsing is plain, no-codec-math work, same league as
 * flac.c's own VORBIS_COMMENT parsing.
 *
 * minimp3's low-level mp3dec_decode_frame() is a pull-one-frame-at-a-time
 * interface fed from an in-memory buffer; unlike wav.c's chunked FILE*
 * streaming (WAV is uncompressed and can be arbitrarily large) or
 * flac.c's file-streaming libFLAC decoder, mp3.c loads the whole
 * (compressed, so realistically bounded) file into file_buf once at
 * open() -- simpler than reimplementing minimp3_ex.h's own refill-buffer
 * dance for a bounded win. Caller owns a zeroed MUS_MP3_DECODER and
 * passes it to mus_mp3_decoder_make(); the MUS_DECODER handed back is
 * only valid as long as that MUS_MP3_DECODER outlives it. */
/* a stream's input (mus_mp3_decoder_make_stream()): up to n bytes into
 * buf, never waiting -- how many (0: none yet), or -1 once nothing more
 * will come */
typedef long (*MUS_MP3_PULL)(void *ctx, unsigned char *buf, size_t n);

typedef struct MUS_MP3_DECODER {
  mp3dec_t dec;
  int channels;
  /* the channel count open() reported in MUS_AUDIO_FORMAT, i.e. the one
   * the caller sized its decode buffer from -- fixed for the whole
   * stream, unlike `channels` above, which mp3_decode() re-reads from
   * each frame header. A frame disagreeing with this ends the stream
   * rather than overflowing the caller's buffer (see mp3_decode()). */
  int stream_channels;
  int bitrate_kbps; /* last-decoded frame's bitrate -- exact for CBR,
                     * a reasonable instantaneous reading for VBR */

  unsigned char *file_buf;
  size_t file_len;
  size_t file_pos; /* bytes of file_buf already consumed */

  float *carry;       /* interleaved floats a decode_frame() call produced
                       * but decode() hasn't returned to the caller yet */
  size_t carry_cap;   /* capacity, in interleaved samples (frames *
                       * channels) -- both factors matter, since
                       * mp3_decode() re-reads channels from every frame's
                       * own header */
  size_t carry_count; /* valid frames currently in carry */
  size_t carry_head;  /* frames already consumed from the front */

  int eof;

  /* the ID3v2 tag's fields and picture (id3.c), copied into
   * MUS_TRACK_INFO by mp3_open() once tag parsing finishes; the title
   * only overrides the filename-derived fallback when present (same
   * convention as flac.h's title_tag). The picture is exposed to
   * player-core via mp3_get_cover(), freed in mp3_close(). */
  MUS_ID3_TAGS tags;

  /* set by mus_mp3_decoder_make_tags_only() -- see its doc comment. Not
   * a caller-settable knob: the two make() functions are the whole
   * interface to it. */
  int tags_only;

  /* every audio frame open()'s scan found: where its header is in
   * file_buf and its first sample (per channel, counted before trimming)
   * -- seek() finds its frame here. A Xing/Info/VBRI frame isn't one. */
  uint32_t *frame_off;
  uint64_t *frame_start;
  size_t frame_count;

  /* gapless: the LAME tag's encoder delay (+ the decoder's 529) is
   * trimmed off the front and its padding off the end, so decode() gives
   * exactly the samples that were encoded. Without a LAME tag both are 0. */
  uint64_t trim_front;
  uint64_t total;   /* playable samples per channel, after trimming */
  uint64_t pos;     /* the next playable sample decode() hands out */
  uint64_t discard; /* decoded samples still to drop (trim_front at open,
                     * the way into the target frame after a seek) */

  /* a stream (mus_mp3_decoder_make_stream()): file_buf is a window of
   * file_cap bytes the pull refills, file_pos..file_len what's unread in
   * it. No prescan (no length, no index, so no seek), no tags, no
   * gapless trim: a radio station has none of them. */
  MUS_MP3_PULL pull;
  void *pull_ctx;
  size_t file_cap;
  int pull_ended; /* the pull said -1 */
  int stalled;    /* the last decode() came up short for want of input */
} MUS_MP3_DECODER;

MUS_DECODER mus_mp3_decoder_make(MUS_MP3_DECODER *state);

/* Same MUS_DECODER as mus_mp3_decoder_make(), except open() skips the
 * whole-file header scan that computes an exact duration -- so
 * info->duration_sec is an estimate (a Xing / Info frame's count, else
 * the file's size at the first frame's bitrate: exact with a Xing frame
 * or for CBR, a guess for VBR without one), and calling decode() on the result is
 * a programming error (there's a working decoder behind it, but nothing
 * has established that the file is decodable past its first frame).
 *
 * Exists because MP3 has no STREAMINFO-equivalent duration field, so the
 * normal open() has to walk every frame header in the file to find one
 * -- fine once per track *play*, but playlist_sort.c's
 * mus_playlist_meta_load() pays it once per track just to read
 * artist/album/track_number for a group/sort mode, across a whole
 * library, on a keypress. The tags themselves are in the ID3v2 tag at the
 * front of the file; nothing past it needs reading for that job. */
MUS_DECODER mus_mp3_decoder_make_tags_only(MUS_MP3_DECODER *state);

/* Same MUS_DECODER, fed from a stream (internet radio) by pull instead
 * of a file: open()'s path only names it (the title's fallback), and
 * needs the stream's first frames already there (player-core opens it
 * once its prebuffer is in: -1 otherwise). decode() never waits: input
 * that hasn't come yet makes it come up short with stalled() true; the
 * pull's -1 is the end. No seek. */
MUS_DECODER mus_mp3_decoder_make_stream(MUS_MP3_DECODER *state, MUS_MP3_PULL pull,
                                        void *ctx);

#endif
