#ifndef DAW_AUDIO_CLIP_H
#define DAW_AUDIO_CLIP_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* A file brought in as an audio clip's sample (d3d; the calls made:
 * resampled at import by c-µdsp's sinc, streamed past a head).
 *
 * A clip's sample is at the project's rate. A file at another one is
 * converted once into the cache -- NAME-HASH.RATE.wav, 32-bit float,
 * HASH from the file's path, size and time, so the same file comes back
 * to the same copy and an edited one gets a new copy -- in pieces, so a long
 * file never sits whole in memory, and written under a temporary name
 * first (a half-written copy is never taken for a whole one). Saving the
 * project copies it into its samples/ (project.c's collect). Either way
 * the sample knows its length to the frame and its waveform
 * (DAW_PEAKS), counted on the way through. */

/* `project`'s sample for the file at path at `project`'s rate: one already in
 * `project` (with its waveform made if it had none), else read or converted
 * into cache (made if missing) and loaded with a head of head frames (0:
 * whole). NULL with the reason in err. */
DAW_SAMPLE *daw_clip_sample(DAW_PROJECT *project, const char *path,
                            const char *cache, uint64_t head, char *err,
                            size_t errlen);

/* the waveform of frames frames of ch channels (interleaved) at rate, as
 * a file's is counted; NULL out of memory */
DAW_PEAKS *daw_peaks_of(const float *x, uint64_t frames, uint32_t ch,
                        uint32_t rate);

/* --- loaded behind (u1b: notes/daw-threads.md u1) ------------
 * daw_clip_sample in three: the UI's placeholder at once, the reading on
 * the loader's thread (it touches only the job), the result into the
 * placeholder back on the UI's. */
typedef struct DAW_CLIP_LOAD DAW_CLIP_LOAD;

/* the UI's: `project`'s sample for path as daw_clip_sample gives it, not read
 * yet -- one already in `project`, whole or being read (*job NULL), or a
 * placeholder added to `project` (DAW_SAMPLE.loading: no frames, its total the
 * header's at `project`'s rate -- exact for PCM, the decoder's guess else) and
 * in *job what reads it. NULL with the reason in err. */
DAW_SAMPLE *daw_clip_placeholder(DAW_PROJECT *project, const char *path,
                                 const char *cache, uint64_t head,
                                 DAW_CLIP_LOAD **job, char *err, size_t errlen);
/* the loader's thread: the file converted (or scanned) for its waveform
 * and length, its head read -- into the job only; cancel looked at
 * between pieces, progress 0..1000 (either NULL). 0 with the reason in
 * daw_clip_load_error */
int daw_clip_load_run(DAW_CLIP_LOAD *load, _Atomic int *cancel,
                      _Atomic uint32_t *progress);
/* the UI's, after run: what it read moved into the placeholder (loading
 * 0, its total the file's own); 0 if run failed (still loading: silent) */
int daw_clip_load_apply(DAW_CLIP_LOAD *load);
DAW_SAMPLE *daw_clip_load_sample(const DAW_CLIP_LOAD *load);
const char *daw_clip_load_error(const DAW_CLIP_LOAD *load);
void daw_clip_load_free(DAW_CLIP_LOAD *load);

/* $XDG_CACHE_HOME/ctui-daw/resampled (else ~/.cache/...) into buf; 0
 * when neither is set or it doesn't fit */
int daw_clip_cache_dir(char *buf, size_t cap);

/* the converted copy's path for a file at path (its name in cache); 0 if
 * the file can't be stat'ed or it doesn't fit */
int daw_clip_cache_path(const char *path, const char *cache, uint32_t rate,
                        char *buf, size_t cap);

#endif
