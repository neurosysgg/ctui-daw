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
 * One tempo for the whole song in d0; the tempo map (segments, each a
 * rational from its start) comes with the transport in d1. */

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

#endif
