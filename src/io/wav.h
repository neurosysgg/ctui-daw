#ifndef DAW_WAV_H
#define DAW_WAV_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* A sample decoded whole (audio.h's decoders) and a render (libsndfile)
 * written as it comes. Outside the engine (src/engine/ does no I/O). */

/* decodes path into *frames (malloc'd, interleaved float, its first two
 * channels at most); 0 with the reason in err on failure */
int daw_wav_load(const char *path, float **frames, uint32_t *frame_count,
                 uint32_t *rate, uint32_t *channels, char *err, size_t errlen);

/* float -> 16-bit as utracker writes it (wavout.c): clamped to
 * [-1, 1] first (its mixer's clamp), times 32767, rounded half away from
 * zero. No dither (d5) -- a render that's compared to the bit against
 * another implementation can't have any. */
void daw_pcm16(const float *in, int16_t *out, size_t count);

/* float -> 24-bit the same way (times 8388607), as libsndfile's int
 * writer takes it: in the top 24 bits of an int32 */
void daw_pcm24(const float *in, int32_t *out, size_t count);

typedef enum {
  DAW_WAV_PCM16,
  DAW_WAV_FLOAT,
  DAW_WAV_PCM24,
} DAW_WAV_FORMAT;

typedef struct DAW_WAV_WRITER DAW_WAV_WRITER;

DAW_WAV_WRITER *daw_wav_create(const char *path, uint32_t rate,
                               DAW_WAV_FORMAT fmt, char *err, size_t errlen);
/* the same with 1 or 2 channels (daw_wav_create's: 2) */
DAW_WAV_WRITER *daw_wav_create_channels(const char *path, uint32_t rate,
                                        uint32_t channels, DAW_WAV_FORMAT fmt,
                                        char *err, size_t errlen);
/* the same as a WAV or (flac) a FLAC file -- FLAC has no float: refused */
DAW_WAV_WRITER *daw_wav_create_file(const char *path, uint32_t rate,
                                    uint32_t channels, DAW_WAV_FORMAT fmt,
                                    int flac, char *err, size_t errlen);
/* where a file meant for path is written until it's whole, so a stopped or
 * failed run leaves what path held: beside it, renamed by daw_wav_commit; path
 * itself when that's a link or no file (/dev/null: nothing to replace) */
void daw_wav_part(const char *path, char *out, size_t cap);
/* part on disk and over path; 0 with the reason in err and part removed */
int daw_wav_commit(const char *part, const char *path, char *err,
                   size_t errlen);
/* the song's info as w's tags (model.h's DAW_INFO; a WAV's LIST/INFO
 * chunk, a FLAC's Vorbis comments; the URL has no place in either), title
 * in place of its own (NULL: its own), software the program's name; before
 * the first frames. 0 if one was refused */
int daw_wav_tags(DAW_WAV_WRITER *writer, char *const info[DAW_INFO_FIELDS],
                 const char *title, const char *software);
/* frames interleaved frames (its channels each); 0 on a write error */
int daw_wav_write(DAW_WAV_WRITER *writer, const float *frames, size_t count);
/* 0 if anything failed on the way */
int daw_wav_close(DAW_WAV_WRITER *writer);

/* sample smp's frames [first, first + count) of its file into a new float
 * WAV at path (its rate and channels: the same values, bit for bit) --
 * from memory when it holds them, else read from its file; written beside
 * path and renamed when whole. 0 with the reason in err */
int daw_wav_crop(const DAW_SAMPLE *sample, uint64_t first, uint64_t count,
                 const char *path, char *err, size_t errlen);

#endif
