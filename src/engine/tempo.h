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
 * den = 120000 * DAW_PPQN; an imported utracker song keeps its own
 * Q16 frames-per-tick as num (src/import/utrk.c), so its notes land on exactly
 * the frames utracker's engine fires them on.
 *
 * A song's tempo is a map of such rates (DAW_TEMPO_MAP): segments, each
 * a rational from its start tick, its start frame where the segment
 * before it reaches that tick. One segment at 0 is the d0 tempo, frame
 * for frame.
 *
 * A point -- a segment someone made: the project's, the transport's, an
 * import's -- can ramp: the tempo goes linearly in BPM over the ticks
 * to the next point's. A ramp plays as exact steps every
 * DAW_TEMPO_STEP ticks (a 128th note; longer past DAW_TEMPO_RAMP_STEPS
 * of them; the first half a step in), each a segment of the map with
 * `step` set, its rate the line's at its middle: every tick is still one exact
 * frame, and what looks frames up needs to know nothing about ramps. What walks
 * the points (the ruler, the menus, a file) skips the steps; the map remakes
 * them after each change. */

#include <stddef.h>

#define DAW_PPQN 960

typedef struct {
  uint64_t num; /* frames per tick = num / den */
  uint64_t den;
} DAW_TEMPO;

/* bpm in thousandths (120000 = 120 BPM); 0 if either is 0 */
DAW_TEMPO daw_tempo_bpm(uint32_t bpm_milli, uint32_t rate);

int64_t daw_tempo_frame(DAW_TEMPO tempo, int64_t tick);

/* the first tick at or after frame */
int64_t daw_tempo_tick(DAW_TEMPO tempo, int64_t frame);

typedef struct {
  int64_t tick;  /* where it starts (the first segment: 0) */
  int64_t frame; /* the frame of that tick */
  DAW_TEMPO rate;
  uint32_t beats_per_bar; /* the meter's numerator: beats a bar */
  uint32_t beat_unit;     /* its denominator (1 .. 32, a power of two): a
                             beat is a 1/beat_unit note -- 3/4, 6/8 */
  uint32_t ramp;          /* a point: ramps to the next point's tempo */
  uint32_t step;          /* not a point: one of a ramp's steps */
} DAW_TEMPO_SEG;

#define DAW_TEMPO_STEP 30         /* a ramp's step, ticks: a 128th note */
#define DAW_TEMPO_RAMP_STEPS 4096 /* at most so many steps a ramp */

/* a beat of `seg` and a bar of it, in ticks (a 4 beat_unit: DAW_PPQN a beat) */
static inline int64_t daw_tempo_seg_beat(const DAW_TEMPO_SEG *seg) {
  return (int64_t)DAW_PPQN * 4 / (seg->beat_unit ? seg->beat_unit : 4);
}
static inline int64_t daw_tempo_seg_bar(const DAW_TEMPO_SEG *seg) {
  return (int64_t)seg->beats_per_bar * daw_tempo_seg_beat(seg);
}
/* whether n/d is a meter a segment can have: 1..64 beats of a 1, 2, 4,
 * 8, 16 or 32nd note */
int daw_tempo_meter_ok(uint32_t count, uint32_t d);
/* `tempo` in thousandths of a BPM (quarter notes) at rate, rounded: the inverse
 * of daw_tempo_bpm (an imported song's own rate comes out near it) */
uint32_t daw_tempo_bpm_milli(DAW_TEMPO tempo, uint32_t rate);

typedef struct DAW_TEMPO_MAP {
  DAW_TEMPO_SEG *segs; /* by tick */
  size_t n, cap;
} DAW_TEMPO_MAP;

/* one segment at 0 (4/4); 0 out of memory */
int daw_tempo_map_init(DAW_TEMPO_MAP *tempo_map, DAW_TEMPO tempo);
void daw_tempo_map_fini(DAW_TEMPO_MAP *tempo_map);
int daw_tempo_map_copy(DAW_TEMPO_MAP *dst, const DAW_TEMPO_MAP *src);

/* a point from tick on (replacing one starting there, its ramp kept; the
 * later ones' frames follow), in beats_per_bar/4 or
 * beats_per_bar/beat_unit; 0 for a tick < 0, no tempo, a meter that
 * isn't one, or out of memory */
int daw_tempo_map_set(DAW_TEMPO_MAP *tempo_map, int64_t tick, DAW_TEMPO tempo,
                      uint32_t beats_per_bar);
int daw_tempo_map_set_meter(DAW_TEMPO_MAP *tempo_map, int64_t tick,
                            DAW_TEMPO tempo, uint32_t beats_per_bar,
                            uint32_t beat_unit);
/* point segs[i] (not the first, not a step) taken out, the one before it
 * going on in its place; 0 if there's none */
int daw_tempo_map_remove(DAW_TEMPO_MAP *tempo_map, size_t i);
/* whether the point at tick ramps to the next one; 0 if no point starts
 * there, or out of memory (the ramp then stays a step) */
int daw_tempo_map_set_ramp(DAW_TEMPO_MAP *tempo_map, int64_t tick, int on);

/* the segment tick is in (the first for a tick before 0): its rate is
 * the tempo there, a ramp's step's too */
const DAW_TEMPO_SEG *daw_tempo_map_at(const DAW_TEMPO_MAP *tempo_map,
                                      int64_t tick);
/* the point tick is in (a ramp's own for its steps): where its bars
 * start */
const DAW_TEMPO_SEG *daw_tempo_map_point(const DAW_TEMPO_MAP *tempo_map,
                                         int64_t tick);
/* the point after `seg` (a point or a step), NULL past the last */
const DAW_TEMPO_SEG *daw_tempo_map_next(const DAW_TEMPO_MAP *tempo_map,
                                        const DAW_TEMPO_SEG *seg);

int64_t daw_tempo_map_frame(const DAW_TEMPO_MAP *tempo_map, int64_t tick);

/* the first tick at or after frame */
int64_t daw_tempo_map_tick(const DAW_TEMPO_MAP *tempo_map, int64_t frame);

/* the first beat (a beat_unit note from its segment's start) at or after
 * tick, and whether it starts a bar */
int64_t daw_tempo_map_beat(const DAW_TEMPO_MAP *tempo_map, int64_t tick,
                           int *bar);

/* tick as bar, beat (both from 1) and the ticks into the beat; a
 * segment starts a bar. Before 0: bar 1, beat 1. */
void daw_tempo_map_bbt(const DAW_TEMPO_MAP *tempo_map, int64_t tick,
                       int64_t *bar, int64_t *beat, int64_t *rest);

#endif
