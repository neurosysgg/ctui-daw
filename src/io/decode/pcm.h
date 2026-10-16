#ifndef MUS_PLAYER_DECODERS_PCM_H
#define MUS_PLAYER_DECODERS_PCM_H

#include "decoder.h"
#include "id3.h"

#include <stdio.h>

/* uncompressed audio at a fixed place in a file: WAV's "data" chunk
 * (wav.c), AIFF's "SSND" (aiff.c). Each container's open() parses its
 * header into this state and finishes with mus_pcm_open_done(); decode,
 * seek, close and the cover are shared. Caller owns a zeroed
 * MUS_PCM_DECODER and passes it to mus_wav_decoder_make() /
 * mus_aiff_decoder_make(); the MUS_DECODER handed back is only valid as
 * long as that state outlives it. No dependency on ctui. */
typedef enum {
  MUS_PCM_INT,   /* signed integer, 1-4 bytes */
  MUS_PCM_UINT8, /* WAV's 8-bit: unsigned, centred at 128 */
  MUS_PCM_FLOAT, /* IEEE float, 4 or 8 bytes */
} MUS_PCM_ENCODING;

typedef struct MUS_PCM_DECODER {
  FILE *f;
  long data_start;
  long data_size;      /* bytes of whole frames in the data */
  long data_remaining; /* bytes left still to decode */
  int channels;
  int bits_per_sample; /* as the header says (12 in 2 bytes: 12) */
  int bytes_per_sample;
  int big_endian;
  MUS_PCM_ENCODING encoding;

  /* the container's tags: an ID3v2 chunk's, else the native ones (WAV's
   * LIST/INFO, AIFF's NAME/AUTH) filling what it lacks; the picture is
   * the ID3 tag's APIC */
  MUS_ID3_TAGS tags;

  /* ctui-daw: WAV's "smpl" chunk (format.h's MUS_TRACK_INFO fields),
   * copied into info by mus_pcm_open_done() */
  int has_root, root_note, fine_cents, has_loop;
  unsigned long loop_start, loop_end;
  /* ctui-daw: an Ogg Vorbis stream in the data chunk (format tags
   * 0x674f-0x6771, FL Studio's): where it is, for the Ogg decoder
   * (wav_open() then fails with MUS_WAV_OGG) */
  long ogg_start, ogg_size;

  unsigned char *scratch; /* realloc-grown raw-byte staging buffer for
                           * decode(); grows once to the caller's chunk
                           * size and is reused every tick after that,
                           * instead of malloc/free per call. */
  size_t scratch_cap;
} MUS_PCM_DECODER;

/* the largest tag chunk read (an ID3 tag with its picture); a larger one
 * is skipped */
#define MUS_PCM_TAG_MAX (16L << 20)

/* reads an ID3v2 chunk's size bytes at the file's position into
 * state->tags (the fields it has overwrite) */
void mus_pcm_read_id3(MUS_PCM_DECODER *state, long size);

/* a native tag's text (up to a NUL, trailing spaces off) into dst as
 * UTF-8 (tagtext.h: as it is when it's UTF-8, else Windows-1252) */
void mus_pcm_text(char *dst, size_t cap, const unsigned char *src, size_t len);

/* the fields of from that into lacks, copied in (an ID3 tag's over the
 * native ones) */
void mus_pcm_tags_fill(MUS_ID3_TAGS *into, const MUS_ID3_TAGS *from);

/* the header parsed (channels, bits, encoding, big_endian, data_start;
 * data_size the data's bytes as the header says): checks the format,
 * clamps the data to the file and whole frames, seeks to its start and
 * fills fmt and info (title the tag's, else the file's name). 0, or -1
 * with the file closed and the tags freed. */
int mus_pcm_open_done(MUS_PCM_DECODER *state, const char *path, long sample_rate,
                      MUS_AUDIO_FORMAT *fmt, MUS_TRACK_INFO *info);

/* closes the file, frees the scratch and the tags */
void mus_pcm_free(MUS_PCM_DECODER *state);

/* a decoder over state with this open() */
MUS_DECODER mus_pcm_decoder(MUS_PCM_DECODER *state,
                            int (*open)(void *state, const char *path, MUS_AUDIO_FORMAT *fmt,
                                        MUS_TRACK_INFO *info));

#endif
