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
 * give the same bits. A plan with latency (d9b) is rendered that far
 * ahead, its first frames dropped: frame 0 out is the song's frame 0. */

/* the most stems a render gives (the meters' tracks) */
#define DAW_RENDER_STEMS 256

typedef struct {
  DAW_PLAN *plan;
  DAW_SCORE *score;
  size_t next;
  uint32_t rate;
  int64_t pos, song_end, end; /* frames, the output's */
  int64_t lat; /* the plan's latency: what goes in is lat ahead of pos */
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
/* the same with the stems (d5d; plan.h's daw_plan_stems): stems[i] (n
 * of them, NULL: none) gets track i's for the same frames */
size_t daw_render_next_stems(DAW_RENDER *r, float *out, float *const *stems,
                             size_t n, size_t max);
/* the render placed at frame start (from the song's start: what plays
 * before it rendered and dropped, so a delay's or a reverb's tail is in)
 * and ending at frame end (no later than the song's end plus its tail) */
void daw_render_range(DAW_RENDER *r, int64_t start, int64_t end);

#endif
