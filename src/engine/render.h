#ifndef DAW_RENDER_H
#define DAW_RENDER_H

#include <stddef.h>
#include <stdint.h>

#include "engine/plan/plan.h"
#include "model.h"
#include "score.h"

/* The offline render: a project from its start to its end plus a tail
 * (a delay's repeats, a release), faster than realtime. A block is cut
 * at every event of the score, so a note starts on its exact frame
 * whatever the block size. The realtime engine (engine.c) plays the
 * same plan and score the same way; tests/engine_test.c checks the two
 * give the same bits. A plan with latency (d9b) is rendered that far
 * ahead, its first frames dropped: frame 0 out is the song's frame 0.
 * The blocks go in on the song's own grid (DAW_MAX_BLOCK frames from
 * its start, cut only at its end or where the score needs it), whatever
 * the latency, a range's start or what a caller asks for at a time: a
 * plugin whose sound moves with its blocks (Serum 2's, measured) then
 * plays a song the same in every render. What a block gives before the
 * frames asked for is dropped, what it gives past them carried. */

/* the most stems a render gives (the meters' tracks) */
#define DAW_RENDER_STEMS 256

typedef struct {
  DAW_PLAN *plan;
  /* split (daw_render_open_split): the ahead plan, run first each block,
   * plan around it taking its slots (NULL: plan alone) */
  DAW_PLAN *ahead;
  const float **slots;
  DAW_SCORE *score;
  size_t next;
  uint32_t rate;
  int64_t pos, song_end, end; /* frames, the output's */
  int64_t lat;  /* the plan's latency: what goes in is lat ahead of pos */
  int64_t from; /* the output's frames before it dropped */
  /* 1: a block ends where a call's frames do, so what's changed between
   * calls (a live edit) lands on that frame -- off the song's grid */
  int cut;
  const struct DAW_HOST *host;
  /* a block's frames not handed out yet: its main mix, its stems (n
   * of them, room for cap), from off up to len */
  float carry[DAW_MAX_BLOCK * 2];
  float *carry_stems;
  size_t carry_n, carry_cap;
  uint32_t carry_off, carry_len;
} DAW_RENDER;

/* 0 and the reason in err on failure */
int daw_render_open(DAW_RENDER *render, const DAW_PROJECT *project,
                    uint32_t tail_ms, char *err, size_t errlen);
/* the same with the host's services (stream.h: streamed samples, its
 * pump run before every block); host outlives the render */
int daw_render_open_host(DAW_RENDER *render, const DAW_PROJECT *project,
                         uint32_t tail_ms, const struct DAW_HOST *host,
                         char *err, size_t errlen);
/* the same played as the engine plays ahead (notes/
 * daw-threads.md "a"): the project in two plans, the tracks that can be
 * ahead in one, each block that one first, then the rest taking its
 * slots -- the same bits as one plan (the suites', dawbench --split) */
int daw_render_open_split(DAW_RENDER *render, const DAW_PROJECT *project,
                          uint32_t tail_ms, const struct DAW_HOST *host,
                          char *err, size_t errlen);
void daw_render_close(DAW_RENDER *render);

/* the next frames, up to max (any size), into out (interleaved stereo);
 * the number rendered, 0 at the end */
size_t daw_render_next(DAW_RENDER *render, float *out, size_t max);
/* the same with the stems (d5d; plan.h's daw_plan_stems): stems[i] (`count`
 * of them, NULL: none) gets track i's for the same frames */
size_t daw_render_next_stems(DAW_RENDER *render, float *out,
                             float *const *stems, size_t count, size_t max);
/* the render placed at frame start (from the song's start: what plays
 * before it rendered and dropped, so a delay's or a reverb's tail is in)
 * and ending at frame end (no later than the song's end plus its tail) */
void daw_render_range(DAW_RENDER *render, int64_t start, int64_t end);

#endif
