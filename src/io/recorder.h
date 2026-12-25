#ifndef DAW_RECORDER_H
#define DAW_RECORDER_H

#include <stddef.h>
#include <stdint.h>

#include "engine/capture.h"

/* The writer side of recording (engine/capture.h's protocol): each
 * take's lanes drained from their rings into WAV files (32-bit float,
 * the project's rate, the lane's channels) as they fill, by a thread of
 * its own -- or pumped by hand (the suites) -- and the take handed back
 * finished once the engine is done with its capture and every frame is
 * on disk. */

typedef struct DAW_RECORDER DAW_RECORDER;

typedef struct {
  DAW_CAPTURE *capture;
  char *path[DAW_CAPTURE_LANES];     /* the lanes' files */
  int64_t frames[DAW_CAPTURE_LANES]; /* written to each */
  int failed;                        /* a write failed: the reason */
  char err[256];
} DAW_TAKE;

DAW_RECORDER *daw_recorder_new(void);
/* its thread, writing every ~10 ms; 0 if it couldn't start */
int daw_recorder_start(DAW_RECORDER *recorder);
/* the thread stopped (if started), the takes' files closed, the takes
 * and their captures freed: after the engine is done with them (freed) */
void daw_recorder_free(DAW_RECORDER *recorder);

/* a take: capture `capture`'s lane k into the file paths[k] (made now, in a
 * folder that's there), at rate; the take the recorder's (`capture` with it)
 * until collected. NULL with the reason in err (nothing made, `capture` the
 * caller's again). */
DAW_TAKE *daw_recorder_add(DAW_RECORDER *recorder, DAW_CAPTURE *capture,
                           const char *const *paths, uint32_t rate, char *err,
                           size_t errlen);
/* one pass by hand: every lane drained, finished takes closed (not with
 * the thread running) */
void daw_recorder_pump(DAW_RECORDER *recorder);
/* a finished take, the caller's now (daw_take_free), NULL none */
DAW_TAKE *daw_recorder_collect(DAW_RECORDER *recorder);
/* the take, its capture and its paths freed (the files stay) */
void daw_take_free(DAW_TAKE *take);

#endif
