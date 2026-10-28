#ifndef DAW_EQ3_H
#define DAW_EQ3_H

#include "engine/device.h"

/* daw.eq3 (v4d2, ctui-wm's notes/vst-replace.md): Ableton's EQ Three, a
 * DJ mixer's -- the input split in three at two frequencies by c-µdsp's
 * Linkwitz-Riley crossover (24 dB an octave; Ableton's 48 left out), a
 * gain a band (its bottom silence, its top +24 dB) and a switch to kill it, the
 * bands summed. Flat, it passes the input's level with its phase turned (the
 * crossover's allpasses). Gains glide, kills too; the frequencies glide
 * a control period at a time, the crossover retuned along.
 *
 * Its shape "shelves" is Kilohearts' 3-Band EQ instead (measured through
 * the plugin: ctui-wm's notes/render-tests.md): the mid a gain over it
 * all, a low shelf at the low split and a high shelf at the high one
 * (c-µdsp's, Q 0.6: the plugin's to -124 dB) at the low's and the
 * high's gains less the mid's -- little phase, no crossover. A kill
 * there takes the low or the high to the shelves' floor (-30 dB under
 * the mid), not to silence; the mid's silences it all. */

enum {
  EQ3_LOW,
  EQ3_MID,
  EQ3_HIGH,
  EQ3_FREQ_LOW,
  EQ3_FREQ_HIGH,
  EQ3_LOW_ON,
  EQ3_MID_ON,
  EQ3_HIGH_ON,
  EQ3_SHAPE,
  EQ3_PARAMS
};

/* EQ3_SHAPE's */
enum { DAW_EQ3_CROSSOVER, DAW_EQ3_SHELVES };

/* a gain at its bottom: silence; its top (Ableton's is +6, Kilohearts'
 * 3-Band EQ's +16) */
#define DAW_EQ3_FLOOR_DB -70.0f
#define DAW_EQ3_TOP_DB 24.0f

extern const DAW_DEVICE_TYPE daw_eq3_type;

#endif
