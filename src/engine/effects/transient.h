#ifndef DAW_TRANSIENT_H
#define DAW_TRANSIENT_H

#include <stdatomic.h>

#include "engine/device.h"

/* daw.transient (v4d6, notes/vst-replace.md): a transient
 * shaper, Kilohearts' Transient Shaper measured through tools/winhost and
 * modelled (the corpus' setups on drums 0.28 dB rms off the plugin; its
 * followers and pump refitted on tones and a snare too, session 89):
 *
 * - the onset: the louder channel's |x| through a fast pair of linear
 *   followers against a slow one following it; their ratio through the
 *   measured curve (nothing under 1.7 x, all from 8.7 x), held -- up at
 *   once, down over 41 ms;
 * - attack: +-0.26 dB held, up to +-18.06 (8 x) on an onset;
 * - sustain: +-17.93 dB, cut by the onset's state falling over 172 ms
 *   (the measured curve, near T / (2 - T)) -- a held level gets it all;
 * - pump: a dip after an onset, the state falling over 133 ms against the
 *   onset's own (-16.7 dB at 69 ms at 100 %);
 * - speed divides those falls (the followers stay), 0.2 .. 5; nothing
 *   counts as an onset under -50 dB, nothing at all under -120.
 *
 * The three gains add in dB. Clip limits the output as the plugin does
 * (unity to 0.9, then 1 - 0.1 / (1 + k + k^2), k = (|x| - 0.9) / 0.1); an
 * output gain and a dry / wet after. The knobs glide; the times move at
 * once. */

enum {
  TS_ATTACK,
  TS_SUSTAIN,
  TS_SPEED,
  TS_PUMP,
  TS_CLIP,
  TS_OUTPUT,
  TS_MIX,
  TS_PARAMS
};

extern const DAW_DEVICE_TYPE daw_transient_type;

/* its panel's: the level it follows and the gain it puts on, an entry
 * each DAW_TS_TRACE_FRAMES (the follower's peak, the gain farthest from 0
 * dB), the last DAW_TS_TRACE of them -- written only while watched (the
 * UI side sets watch to the frames it wants them for yet, process()
 * counts it down); written counts the entries ever written */
#define DAW_TS_TRACE 128
#define DAW_TS_TRACE_FRAMES 256
typedef struct {
  _Atomic uint32_t watch;
  _Atomic uint32_t written;
  _Atomic uint32_t level[DAW_TS_TRACE], gain[DAW_TS_TRACE];
  float peak, far; /* the entry being made */
  uint32_t frames;
  int on; /* this block's */
} DAW_TS_TRACE_RING;

/* an instance's trace */
DAW_TS_TRACE_RING *daw_transient_trace(const void *state);
/* the UI side's: watched for frames more */
void daw_transient_watch(DAW_TS_TRACE_RING *trace, uint32_t frames);
/* from any thread: the last `count` entries (count <= DAW_TS_TRACE), oldest
 * first, as gains (the level) and dB (the gain); the entries ever written */
uint32_t daw_transient_trace_read(const DAW_TS_TRACE_RING *trace, float *level,
                                  float *gain_db, uint32_t count);

/* what the parameters do to a hit (the panel's picture): a level jumping to
 * -6 dB after 10 ms of silence and falling 60 dB a second, through the
 * device's own followers at rate; `count` points over span_ms from the jump,
 * the hit's level (dB) and its level shaped (dB, the gain at its farthest
 * from 0 dB over a point's frames, the output gain and mix aside). 0: no room
 * for it */
int daw_transient_response(const float *params, uint32_t rate, int count,
                           float span_ms, float *hit_db, float *shaped_db);

#endif
