#ifndef DAW_RENDER_H
#define DAW_RENDER_H

#include <stddef.h>
#include <stdint.h>

#include "model.h"
#include "plan.h"

/* The offline render: a project from its start to its end plus a tail
 * (a delay's repeats, a release), faster than realtime. The project's
 * notes become a list of frame-stamped events per track; a block is cut
 * at every event, so a note starts on its exact frame whatever the
 * block size (an event's frame is the tempo's floor(tick * num / den)),
 * and an off goes before an on at the same frame (a note replaced on
 * its last frame). The same engine the realtime thread will run (d1):
 * a bounce, a freeze and the golden-render tests are this. */

typedef struct {
  int64_t frame;
  uint32_t track;
  DAW_NOTE_EVENT ev;
} DAW_EVENT;

typedef struct {
  DAW_PLAN *plan;
  DAW_EVENT *events; /* sorted by frame, offs first */
  size_t n_events, next;
  int64_t pos, song_end, end; /* frames */
} DAW_RENDER;

/* 0 and the reason in err on failure */
int daw_render_open(DAW_RENDER *r, const DAW_PROJECT *p, uint32_t tail_ms,
                    char *err, size_t errlen);
void daw_render_close(DAW_RENDER *r);

/* the next frames, up to max (any size), into out (interleaved stereo);
 * the number rendered, 0 at the end */
size_t daw_render_next(DAW_RENDER *r, float *out, size_t max);

#endif
