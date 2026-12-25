#ifndef DAW_SCORE_H
#define DAW_SCORE_H

#include <stddef.h>
#include <stdint.h>

#include "device.h"
#include "model.h"
#include "tempo.h"

/* A project's notes as the render reads them: every note of every clip
 * as an on and an off stamped with its frame (the tempo map's
 * floor(tick * num / den) from its segment), each note numbered (its on's
 * and off's id, from 1), and its clips' controller lanes as the events
 * they send (m2: below); sorted by frame, the other MIDI events before
 * the notes, an off before an on at the same frame (a note replaced on
 * its last frame), then by track (the events by kind and number: a bank's
 * CC ahead of its program), then as they were made. Built on the UI side
 * with a copy of the tempo map and the tracks' ids; read-only afterwards,
 * so the offline render and the realtime thread (engine.c) share it.
 *
 * A lane sends its value at its clip's start, then each change at its
 * resolution (daw_clip_ctl_steps) -- at its points, and between them on a
 * grid of DAW_SCORE_CTL_GRID ticks where a segment moves (a held one, a
 * program's, jumps at the next point) -- up to its clip's end or the
 * song's. A clip's SysEx (m5c) are events at their ticks, their bytes in
 * the score's pool; a chase leaves them out (a dump isn't a value held).
 * A note's expressions (m7) are DAW_EV_EXPR events with its id, from its
 * on to its off as a lane's are (its value at the on, then each change on
 * the grid), after the notes at a frame (its voice there first); a chase
 * gives a held note's own (daw_score_expr). */
#define DAW_SCORE_CTL_GRID (DAW_PPQN / 64)

typedef struct {
  int64_t frame;
  uint32_t track; /* the project's index */
  uint32_t ctl;   /* 1: c, not ev */
  uint32_t seq;   /* made in this order: the sort's last word */
  union {
    DAW_NOTE_EVENT ev;
    DAW_CTL_EVENT c;
  };
} DAW_EVENT;

typedef struct {
  DAW_EVENT *events;
  size_t n_events;
  DAW_TEMPO_MAP tempo;
  uint32_t *track_ids; /* by index */
  size_t n_tracks;
  int64_t end; /* the song's end, frames */
  /* what's sounding, every DAW_SCORE_EVERY events: where a chase starts
   * reading, so it takes a bounded time on the realtime thread */
  struct DAW_SCORE_HELD *held;
  /* the SysEx events' bytes (their data points in here) */
  uint8_t *sysex;
  size_t n_sysex;
  /* the controllers' lanes, a track's (kind, number) each: their events'
   * indices by frame, lanes[k]'s the lanes[k].n from
   * lane_at[lanes[k].first] -- what a chase reads */
  struct DAW_SCORE_LANE *lanes;
  size_t n_lanes;
  uint32_t *lane_at;
  /* the notes' expressions' events, by note id, dimension and frame: what
   * a chase reads for a held note */
  uint32_t *ex_at;
  size_t n_ex;
} DAW_SCORE;

/* the most notes a chase starts, and how far apart its marks are */
#define DAW_SCORE_CHASE 64
#define DAW_SCORE_EVERY 256

/* NULL with the reason in err */
DAW_SCORE *daw_score_build(const DAW_PROJECT *project, char *err,
                           size_t errlen);
void daw_score_free(DAW_SCORE *score);

/* the first event at or after frame (n_events: none) */
size_t daw_score_find(const DAW_SCORE *score, int64_t frame);

/* the notes sounding across frame -- begun before it, ending after it --
 * as note ons into out (at most DAW_SCORE_CHASE, the latest kept), each
 * one's track in tracks: how many. Realtime: no allocation, a bounded
 * walk */
size_t daw_score_held(const DAW_SCORE *score, int64_t frame,
                      DAW_NOTE_EVENT *out, uint32_t *tracks);

/* the controllers' values across frame: each lane's last event before it
 * into out (at most max, the first lanes' kept), its track in tracks; how
 * many. Realtime: a binary search a lane */
size_t daw_score_ctls(const DAW_SCORE *score, int64_t frame, DAW_CTL_EVENT *out,
                      uint32_t *tracks, size_t max);

/* the expressions of the `count` held notes (daw_score_held's, their tracks in
 * tracks) across frame: each one's dimensions' last event before it into
 * out (at most max), its track in out_tracks; how many. Realtime: a
 * binary search a note */
size_t daw_score_expr(const DAW_SCORE *score, int64_t frame,
                      const DAW_NOTE_EVENT *held, const uint32_t *tracks,
                      size_t count, DAW_CTL_EVENT *out, uint32_t *out_tracks,
                      size_t max);

/* what a process of up to *frames frames from frame `from` takes, from
 * events[next] on (p5: its notes at their offsets inside it): the index
 * past them; *frames cut short where more than `most` would be taken --
 * never between two on the same frame. Any before `from` are at its
 * start. */
size_t daw_score_take(const DAW_SCORE *score, size_t next, int64_t from,
                      int64_t *frames, size_t most);

#endif
