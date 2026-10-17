#ifndef DAW_CLIPS_H
#define DAW_CLIPS_H

#include <stddef.h>
#include <stdint.h>

#include "device.h"
#include "model.h"
#include "stream.h"

/* An audio track's clips as the render plays them (d3d; the user's call:
 * rendered into the track's buffer as its source, before its devices).
 *
 * The plan compiles each audio track's clips into regions in frames
 * (the tempo map's, as the score's notes) and keeps a player for the
 * track: the realtime side's state, carried from plan to plan like a
 * device instance, so an edit while it plays doesn't drop what's
 * streaming. A region's sample plays from its head in memory and past
 * it from stream.h's slots, which the player claims ahead of need --
 * the stretch past the head, the next region, the loop's start when its
 * end is near -- and, stopped, at the playhead, so play starts with
 * them filled. A jump nothing saw coming (a locate while playing) waits
 * for the reader: a few ms of silence, counted as underruns. */

typedef struct {
  int64_t start, end; /* frames on the timeline, [start, end) */
  const DAW_SAMPLE *sample;
  int64_t offset; /* the sample's frame at start */
  float gain;     /* linear */
  int64_t fade_in, fade_out;
} DAW_AUDIO_REGION;

typedef struct DAW_CLIP_PLAYER DAW_CLIP_PLAYER;

/* the UI side's: a player streaming through streams (NULL: streamed
 * samples play their heads only); NULL out of memory */
DAW_CLIP_PLAYER *daw_clip_player_new(DAW_STREAMS *streams);
/* its slots let go: once the realtime side is done with it */
void daw_clip_player_free(DAW_CLIP_PLAYER *pl);

/* track t's clips as regions (malloc'd, by start; none: NULL, 0) on the
 * tempo map m, cut at the song's end (frames); 0 out of memory */
int daw_clips_regions(const DAW_TRACK *t, const DAW_TEMPO_MAP *m,
                      int64_t song_end, DAW_AUDIO_REGION **out, size_t *n);

/* realtime: the slots the regions will read from the transport's frame
 * on claimed (what process does first) */
void daw_clips_cue(DAW_CLIP_PLAYER *pl, const DAW_AUDIO_REGION *r, size_t n,
                   const DAW_TRANSPORT *tr);

/* realtime: frames of the regions at the transport into out
 * (interleaved stereo, overwritten; silence stopped), the slots for
 * what comes next claimed */
void daw_clips_process(DAW_CLIP_PLAYER *pl, const DAW_AUDIO_REGION *r,
                       size_t n, float *out, uint32_t frames,
                       const DAW_TRANSPORT *tr);

#endif
