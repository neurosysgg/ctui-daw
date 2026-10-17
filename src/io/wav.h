#ifndef DAW_WAV_H
#define DAW_WAV_H

#include <stddef.h>
#include <stdint.h>

/* A sample decoded whole (audio.h's decoders) and a render (libsndfile)
 * written as it comes. Outside the engine (src/engine/ does no I/O). */

/* decodes path into *frames (malloc'd, interleaved float, its first two
 * channels at most); 0 with the reason in err on failure */
int daw_wav_load(const char *path, float **frames, uint32_t *frame_count,
                 uint32_t *rate, uint32_t *channels, char *err, size_t errlen);

/* float -> 16-bit as µOS's utracker writes it (wavout.c): clamped to
 * [-1, 1] first (its mixer's clamp), times 32767, rounded half away from
 * zero. No dither (d5) -- a render that's compared to the bit against
 * another implementation can't have any. */
void daw_pcm16(const float *in, int16_t *out, size_t n);

typedef enum {
  DAW_WAV_PCM16,
  DAW_WAV_FLOAT,
} DAW_WAV_FORMAT;

typedef struct DAW_WAV_WRITER DAW_WAV_WRITER;

DAW_WAV_WRITER *daw_wav_create(const char *path, uint32_t rate,
                               DAW_WAV_FORMAT fmt, char *err, size_t errlen);
/* the same with 1 or 2 channels (daw_wav_create's: 2) */
DAW_WAV_WRITER *daw_wav_create_channels(const char *path, uint32_t rate,
                                        uint32_t channels, DAW_WAV_FORMAT fmt,
                                        char *err, size_t errlen);
/* frames interleaved frames (its channels each); 0 on a write error */
int daw_wav_write(DAW_WAV_WRITER *w, const float *frames, size_t n);
/* 0 if anything failed on the way */
int daw_wav_close(DAW_WAV_WRITER *w);

#endif
