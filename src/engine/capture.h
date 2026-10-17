#ifndef DAW_CAPTURE_H
#define DAW_CAPTURE_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

/* Recording (d4b): the armed tracks' inputs as the realtime side
 * captures them, handed to a writer outside the engine (io/recorder.c:
 * a thread, WAV files). The memory and the protocol only -- no I/O, no
 * locks, as stream.h's slots: each side owns its fields.
 *
 * A capture is the UI side's: made for a take, a lane for each armed
 * track (its input slots, a ring), handed to the engine
 * (daw_engine_record) and freed only once `done` is set and the writer
 * has drained it. The engine writes every lane's frames while the
 * transport plays (the count-in past), and goes on `tail` frames after
 * the transport stops or the capture's taken back -- the round trip's
 * worth, so what was played to the last frames comes in too -- then sets
 * `done` and lets it go. A lane's ring full (the writer behind) drops
 * the frames and counts them in `lost`.
 *
 * The file and the timeline: lane frame j was captured while the engine
 * played timeline frame pos(j); the marks say where -- from mark k's
 * `file` frame on, pos runs on from its `pos` (the start, each loop
 * pass, a locate). What the performer played along to timeline frame q
 * reaches the input `latency` frames after q left the engine (out to the
 * speakers, back through the interface): daw_capture_segments puts lane
 * frame j + latency at pos(j). */

#define DAW_CAPTURE_LANES 16
#define DAW_CAPTURE_MARKS 1024
#define DAW_CAPTURE_RING (1u << 18) /* frames a lane holds: 5.5 s at 48k */

typedef struct {
  uint32_t track_id;
  int slot[2];              /* the input slots (slot[1] -1: mono) */
  uint32_t channels;        /* 1 or 2: the file's */
  int64_t latency;          /* frames: out + in + the manual offset */
  float *ring;              /* DAW_CAPTURE_RING frames, interleaved */
  _Atomic uint64_t written; /* frames: the engine's */
  _Atomic uint64_t read;    /* frames: the writer's */
  _Atomic uint64_t lost;    /* frames dropped, the ring full */
} DAW_CAPTURE_LANE;

typedef struct {
  uint64_t file; /* the lanes' frame */
  int64_t pos;   /* the timeline's frame there */
} DAW_CAPTURE_MARK;

typedef struct {
  DAW_CAPTURE_LANE lane[DAW_CAPTURE_LANES];
  uint32_t n_lanes;
  uint32_t tail; /* frames captured after the stop */
  /* the engine's: where the frames sit on the timeline, how many were
   * captured while playing (the tail's come after), and that it's done
   * (release: everything before it written) */
  DAW_CAPTURE_MARK mark[DAW_CAPTURE_MARKS];
  _Atomic uint32_t n_marks;
  _Atomic uint64_t played;
  _Atomic uint32_t done;
} DAW_CAPTURE;

/* the UI side's: n lanes (<= DAW_CAPTURE_LANES), their rings; the lanes'
 * track, slots, channels and latency, and the tail, are the caller's to
 * fill before it's handed over. NULL out of memory. */
DAW_CAPTURE *daw_capture_new(uint32_t n);
void daw_capture_free(DAW_CAPTURE *c);

/* realtime: frames of each lane from the input slots in (NULL silent) */
void daw_capture_write(DAW_CAPTURE *c, const float *const *in, uint32_t frames);

/* the writer's: up to max frames of lane k into out (interleaved, the
 * lane's channels), the ring's room given back; how many */
size_t daw_capture_read(DAW_CAPTURE *c, uint32_t k, float *out, size_t max);

/* a stretch of the take on the timeline: frames [offset, offset +
 * length) of the lane's file sounding from timeline frame pos */
typedef struct {
  int64_t pos;
  int64_t offset, length;
} DAW_CAPTURE_SEGMENT;

/* lane k's take as segments (at most max), in the order played -- a
 * later one over an earlier where they overlap (a loop's passes) --,
 * `frames` the lane's file holds; after done. How many. */
size_t daw_capture_segments(const DAW_CAPTURE *c, uint32_t k, int64_t frames,
                            DAW_CAPTURE_SEGMENT *out, size_t max);

#endif
