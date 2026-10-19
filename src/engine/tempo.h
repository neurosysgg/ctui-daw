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
  uint32_t beats_per_bar; /* the meter's numerator: beats a bar */
  uint32_t beat_unit;     /* its denominator (1 .. 32, a power of two): a
                             beat is a 1/beat_unit note -- 3/4, 6/8 */
} DAW_TEMPO_SEG;

/* a beat of s and a bar of it, in ticks (a 4 beat_unit: DAW_PPQN a beat) */
static inline int64_t daw_tempo_seg_beat(const DAW_TEMPO_SEG *s) {
  return (int64_t)DAW_PPQN * 4 / (s->beat_unit ? s->beat_unit : 4);
}
static inline int64_t daw_tempo_seg_bar(const DAW_TEMPO_SEG *s) {
  return (int64_t)s->beats_per_bar * daw_tempo_seg_beat(s);
}
/* whether n/d is a meter a segment can have: 1..64 beats of a 1, 2, 4,
 * 8, 16 or 32nd note */
int daw_tempo_meter_ok(uint32_t n, uint32_t d);
/* t in thousandths of a BPM (quarter notes) at rate, rounded: the inverse
 * of daw_tempo_bpm (an imported song's own rate comes out near it) */
uint32_t daw_tempo_bpm_milli(DAW_TEMPO t, uint32_t rate);

typedef struct {
  DAW_TEMPO_SEG *segs; /* by tick */
  size_t n, cap;
} DAW_TEMPO_MAP;

/* one segment at 0 (4/4); 0 out of memory */
int daw_tempo_map_init(DAW_TEMPO_MAP *m, DAW_TEMPO t);
void daw_tempo_map_fini(DAW_TEMPO_MAP *m);
int daw_tempo_map_copy(DAW_TEMPO_MAP *dst, const DAW_TEMPO_MAP *src);

/* a segment from tick on (replacing one starting there; the later ones'
 * frames follow), in beats_per_bar/4 or beats_per_bar/beat_unit; 0 for a
 * tick < 0, no tempo, a meter that isn't one, or out of memory */
int daw_tempo_map_set(DAW_TEMPO_MAP *m, int64_t tick, DAW_TEMPO t,
                      uint32_t beats_per_bar);
int daw_tempo_map_set_meter(DAW_TEMPO_MAP *m, int64_t tick, DAW_TEMPO t,
                            uint32_t beats_per_bar, uint32_t beat_unit);
/* segment i (not the first) taken out, the one before it going on in its
 * place; 0 if there's none */
int daw_tempo_map_remove(DAW_TEMPO_MAP *m, size_t i);

/* the segment tick is in (the first for a tick before 0) */
const DAW_TEMPO_SEG *daw_tempo_map_at(const DAW_TEMPO_MAP *m, int64_t tick);

int64_t daw_tempo_map_frame(const DAW_TEMPO_MAP *m, int64_t tick);

/* the first tick at or after frame */
int64_t daw_tempo_map_tick(const DAW_TEMPO_MAP *m, int64_t frame);

/* the first beat (a beat_unit note from its segment's start) at or after
 * tick, and whether it starts a bar */
int64_t daw_tempo_map_beat(const DAW_TEMPO_MAP *m, int64_t tick, int *bar);

/* tick as bar, beat (both from 1) and the ticks into the beat; a
 * segment starts a bar. Before 0: bar 1, beat 1. */
void daw_tempo_map_bbt(const DAW_TEMPO_MAP *m, int64_t tick, int64_t *bar,
                       int64_t *beat, int64_t *rest);

#endif
