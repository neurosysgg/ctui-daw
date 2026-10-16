#ifndef DAW_RENDER_H
#define DAW_RENDER_H

#include <stddef.h>
#include <stdint.h>

#include "model.h"
#include "plan.h"
#include "score.h"

/* The offline render: a project from its start to its end plus a tail
 * (a delay's repeats, a release), faster than realtime. A block is cut
 * at every event of the score, so a note starts on its exact frame
 * whatever the block size. The realtime engine (engine.c) plays the
 * same plan and score the same way; tests/engine_test.c checks the two
 * give the same bits. */

typedef struct {
  DAW_PLAN *plan;
  DAW_SCORE *score;
  size_t next;
  uint32_t rate;
  int64_t pos, song_end, end; /* frames */
  const struct DAW_HOST *host;
} DAW_RENDER;

/* 0 and the reason in err on failure */
int daw_render_open(DAW_RENDER *r, const DAW_PROJECT *p, uint32_t tail_ms,
                    char *err, size_t errlen);
/* the same with the host's services (stream.h: streamed samples, its
 * pump run before every block); host outlives the render */
int daw_render_open_host(DAW_RENDER *r, const DAW_PROJECT *p, uint32_t tail_ms,
                         const struct DAW_HOST *host, char *err, size_t errlen);
void daw_render_close(DAW_RENDER *r);

/* the next frames, up to max (any size), into out (interleaved stereo);
 * the number rendered, 0 at the end */
size_t daw_render_next(DAW_RENDER *r, float *out, size_t max);

#endif
