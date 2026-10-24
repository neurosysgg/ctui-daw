#ifndef DAW_SCORE_H
#define DAW_SCORE_H

#include <stddef.h>
#include <stdint.h>

#include "device.h"
#include "model.h"
#include "tempo.h"

/* A project's notes as the render reads them: every note of every clip
 * as an on and an off stamped with its frame (the tempo map's
 * floor(tick * num / den) from its segment), sorted by frame, an off
 * before an on at the same frame (a note replaced on its last frame),
 * then by track. Built on the UI side with a copy of the tempo map and
 * the tracks' ids; read-only afterwards, so the offline render and the
 * realtime thread (engine.c) share it. */

typedef struct {
  int64_t frame;
  uint32_t track; /* the project's index */
  DAW_NOTE_EVENT ev;
} DAW_EVENT;

typedef struct {
  DAW_EVENT *events;
  size_t n_events;
  DAW_TEMPO_MAP tempo;
  uint32_t *track_ids; /* by index */
  size_t n_tracks;
  int64_t end; /* the song's end, frames */
} DAW_SCORE;

/* NULL with the reason in err */
DAW_SCORE *daw_score_build(const DAW_PROJECT *p, char *err, size_t errlen);
void daw_score_free(DAW_SCORE *s);

/* the first event at or after frame (n_events: none) */
size_t daw_score_find(const DAW_SCORE *s, int64_t frame);

/* what a process of up to *frames frames from frame `from` takes, from
 * events[next] on (p5: its notes at their offsets inside it): the index
 * past them; *frames cut short where more than `most` would be taken --
 * never between two on the same frame. Any before `from` are at its
 * start. */
size_t daw_score_take(const DAW_SCORE *s, size_t next, int64_t from,
                      int64_t *frames, size_t most);

#endif
