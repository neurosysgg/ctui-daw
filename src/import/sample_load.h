#ifndef DAW_SAMPLE_LOAD_H
#define DAW_SAMPLE_LOAD_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* the frames of a sample kept in memory before the rest streams: ~1.4 s
 * at 48 kHz (a piano of 88 notes in ~46 MB of floats, not ~500) */
#define DAW_SAMPLE_HEAD 65536

/* a sampler's one file is kept whole up to this (~3 min at 48 kHz): it
 * reverses, and normalizes by its true peak; past it the head as any */
#define DAW_SAMPLE_ONE_FILE (1ull << 23)

/* path's sample in p: the one already read (the same path), else read
 * now (src/io/audio.c: its first head frames, 0 whole; one longer than
 * that is streamed past its head, engine/stream.h -- unless it has a
 * loop of its own, read whole to go round in memory), its smpl chunk's
 * root and loop with it. NULL with the reason in err. */
/* p's stand-in for a file that won't read (DAW_SAMPLE.missing), one a
 * path: *fresh 1 when it's new; NULL out of memory */
DAW_SAMPLE *daw_sample_missing(DAW_PROJECT *project, const char *path,
                               int *fresh);
DAW_SAMPLE *daw_sample_load(DAW_PROJECT *project, const char *path,
                            uint64_t head, char *err, size_t errlen);

/* path's sample read whole with every channel (a convolver's response:
 * true stereo's four, d12) -- one already read so, else read now; NULL
 * with the reason in err */
DAW_SAMPLE *daw_sample_load_ir(DAW_PROJECT *project, const char *path,
                               char *err, size_t errlen);

/* --- read behind (u1c) ------------------------------------------------
 * daw_sample_load_ir in two: a placeholder at once (DAW_SAMPLE.loading:
 * its rate, channels and length the header's, no frames; one already
 * read or being read returned as it is, *fresh 0), filled on the UI
 * thread from what the loader's thread read (daw_audio_load_all). */
DAW_SAMPLE *daw_sample_ir_placeholder(DAW_PROJECT *project, const char *path,
                                      int *fresh, char *err, size_t errlen);
/* `sample` (the placeholder) given frames (`count` of them, info's channels and
 * rate; `sample` owns them now), loading 0 */
void daw_sample_ir_fill(DAW_SAMPLE *sample, float *frames, uint64_t count,
                        uint32_t rate, uint32_t channels);

#endif
