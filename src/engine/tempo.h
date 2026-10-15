#ifndef DAW_TEMPO_H
#define DAW_TEMPO_H

#include <stdint.h>

/* Musical time: ticks at DAW_PPQN per quarter note, and a tempo that
 * turns them into frames.
 *
 * The tempo is an exact rational, frames per tick = num / den, and a
 * tick's frame is floor(tick * num / den) computed in 128 bits: no
 * accumulated rounding at any length, and any song's frame positions
 * are one division away. 120 BPM at 48 kHz is num = 48000 * 60 * 1000,
 * den = 120000 * DAW_PPQN; an imported µOS tracker song keeps its own
 * Q16 frames-per-tick as num (import.c), so its notes land on exactly
 * the frames µOS's engine fires them on.
 *
 * A song's tempo is a map of such rates (DAW_TEMPO_MAP): segments, each
 * a rational from its start tick, its start frame where the segment
 * before it reaches that tick. One segment at 0 is the d0 tempo, frame
 * for frame. Tempo steps only; ramps later. */

#include <stddef.h>

#define DAW_PPQN 960

typedef struct {
  uint64_t num; /* frames per tick = num / den */
  uint64_t den;
} DAW_TEMPO;

/* bpm in thousandths (120000 = 120 BPM); 0 if either is 0 */
DAW_TEMPO daw_tempo_bpm(uint32_t bpm_milli, uint32_t rate);

int64_t daw_tempo_frame(DAW_TEMPO t, int64_t tick);

/* the first tick at or after frame */
int64_t daw_tempo_tick(DAW_TEMPO t, int64_t frame);

typedef struct {
  int64_t tick;  /* where it starts (the first segment: 0) */
  int64_t frame; /* the frame of that tick */
  DAW_TEMPO rate;
  uint32_t beats_per_bar; /* quarter notes; the metronome's accent */
} DAW_TEMPO_SEG;

typedef struct {
  DAW_TEMPO_SEG *segs; /* by tick */
  size_t n, cap;
} DAW_TEMPO_MAP;

/* one segment at 0 (4 beats a bar); 0 out of memory */
int daw_tempo_map_init(DAW_TEMPO_MAP *m, DAW_TEMPO t);
void daw_tempo_map_fini(DAW_TEMPO_MAP *m);
int daw_tempo_map_copy(DAW_TEMPO_MAP *dst, const DAW_TEMPO_MAP *src);

/* a segment from tick on (replacing one starting there; the later ones'
 * frames follow); 0 for a tick < 0, no tempo, or out of memory */
int daw_tempo_map_set(DAW_TEMPO_MAP *m, int64_t tick, DAW_TEMPO t,
                      uint32_t beats_per_bar);

/* the segment tick is in (the first for a tick before 0) */
const DAW_TEMPO_SEG *daw_tempo_map_at(const DAW_TEMPO_MAP *m, int64_t tick);

int64_t daw_tempo_map_frame(const DAW_TEMPO_MAP *m, int64_t tick);

/* the first tick at or after frame */
int64_t daw_tempo_map_tick(const DAW_TEMPO_MAP *m, int64_t frame);

/* the first beat (a quarter note from its segment's start) at or after
 * tick, and whether it starts a bar */
int64_t daw_tempo_map_beat(const DAW_TEMPO_MAP *m, int64_t tick, int *bar);

/* tick as bar, beat (both from 1) and the ticks into the beat; a
 * segment starts a bar. Before 0: bar 1, beat 1. */
void daw_tempo_map_bbt(const DAW_TEMPO_MAP *m, int64_t tick, int64_t *bar,
                       int64_t *beat, int64_t *rest);

#endif
