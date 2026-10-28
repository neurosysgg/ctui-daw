#ifndef DAW_TRANSIENT_H
#define DAW_TRANSIENT_H

#include "engine/device.h"

/* daw.transient (v4d6, ctui-wm's notes/vst-replace.md): a transient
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

#endif
