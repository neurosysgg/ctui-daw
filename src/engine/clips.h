#ifndef DAW_CLIPS_H
#define DAW_CLIPS_H

#include <stddef.h>
#include <stdint.h>

#include "device.h"
#include "model.h"
#include "stream.h"

/* An audio track's clips as the render plays them (d3d; decided:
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
  /* a warped clip's (d7): offset's fraction (of 2^32), and the sample's
   * frames a timeline frame (32.32) -- DAW_CLIP_STEP_ONE and 0 at its own
   * speed. A warped clip is a region per tempo segment it spans, each at
   * one speed, its position exact at its start */
  uint32_t frac;
  uint64_t step;
  float gain; /* linear */
  int64_t fade_in, fade_out;
  float k_in, k_out;            /* their curves' (daw_clip_fade_k) */
  int64_t clip_start, clip_end; /* the clip's frames: its fades' edges */
  uint32_t fx; /* DAW_CLIP_*: reversed, offset's a frame of the mirror */
} DAW_AUDIO_REGION;

#define DAW_CLIP_STEP_ONE (1ull << 32)
/* faster than this a warped stretch is silent (the window it reads past
 * what a block holds) */
#define DAW_CLIP_SPEED_MAX 8

/* the BPM thousandths a warped clip of frames' length at rate guesses:
 * the power-of-two beats (1 .. 256) nearest 120 BPM (Ableton's guess
 * for a loop); 0 for a file too long or too short to be one (past 8
 * bars at 60 BPM, under a beat at 240) */
uint32_t daw_clip_guess_bpm(uint64_t frames, uint32_t rate);

/* audio clip c's own level, linear: its gain, its normalizing; no sign,
 * no fades */
float daw_clip_level(const DAW_CLIP *clip);

/* the sample's frame (fractional) at timeline `frame` of audio `clip` on map
 * `tempo_map`: offset + (frame - its start) at its own speed, the beats since
 * its start times its frames a beat when warped -- what the waveforms draw
 * from (the player's are exact). Here and below, a reversed clip's frames are
 * the mirror's (DAW_CLIP.fx) */
double daw_clip_source(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                       int64_t frame);
/* the timeline frame where c's sample runs out (from its offset on);
 * INT64_MAX when its length isn't known */
int64_t daw_clip_sample_end(const DAW_CLIP *clip,
                            const DAW_TEMPO_MAP *tempo_map);
/* the sample's frame audio `clip` plays at tick (whole: a warped one's
 * fraction dropped) -- a split's, a trim's new offset */
int64_t daw_clip_offset_at(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                           int64_t tick);
/* the first tick at which `clip` plays its sample's frame (before its start
 * too: where the sample would begin) */
int64_t daw_clip_tick_of(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                         int64_t frame);

typedef struct DAW_CLIP_PLAYER DAW_CLIP_PLAYER;

/* the UI side's: a player streaming through streams (NULL: streamed
 * samples play their heads only); NULL out of memory */
DAW_CLIP_PLAYER *daw_clip_player_new(DAW_STREAMS *streams);
/* its slots let go: once the realtime side is done with it */
void daw_clip_player_free(DAW_CLIP_PLAYER *player);

/* track t's clips as regions (malloc'd, by start; none: NULL, 0) on the tempo
 * map `tempo_map`, cut at the song's end (frames) -- a sample still loading
 * left out (u1b); 0 out of memory */
int daw_clips_regions(const DAW_TRACK *track, const DAW_TEMPO_MAP *tempo_map,
                      int64_t song_end, DAW_AUDIO_REGION **out, size_t *count);

/* realtime: the slots the regions will read from the transport's frame
 * on claimed (what process does first) */
void daw_clips_cue(DAW_CLIP_PLAYER *player, const DAW_AUDIO_REGION *region,
                   size_t count, const DAW_TRANSPORT *transport);

/* realtime: frames of the regions at the transport into out
 * (interleaved stereo, overwritten; silence stopped), the slots for
 * what comes next claimed */
void daw_clips_process(DAW_CLIP_PLAYER *player, const DAW_AUDIO_REGION *region,
                       size_t count, float *out, uint32_t frames,
                       const DAW_TRANSPORT *transport);

#endif
