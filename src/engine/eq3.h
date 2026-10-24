#ifndef DAW_EQ3_H
#define DAW_EQ3_H

#include "device.h"

/* daw.eq3 (v4d2, ctui-wm's notes/vst-replace.md): Ableton's EQ Three, a
 * DJ mixer's -- the input split in three at two frequencies by c-µdsp's
 * Linkwitz-Riley crossover (24 dB an octave; Ableton's 48 left out), a
 * gain a band (its bottom silence, its top +24 dB) and a switch to kill it, the
 * bands summed. Flat, it passes the input's level with its phase turned (the
 * crossover's allpasses). Gains glide, kills too; the frequencies glide
 * a control period at a time, the crossover retuned along. Kilohearts'
 * 3-Band EQ is the same thing. */

enum {
  EQ3_LOW,
  EQ3_MID,
  EQ3_HIGH,
  EQ3_FREQ_LOW,
  EQ3_FREQ_HIGH,
  EQ3_LOW_ON,
  EQ3_MID_ON,
  EQ3_HIGH_ON,
  EQ3_PARAMS
};

/* a gain at its bottom: silence; its top (Ableton's is +6, Kilohearts'
 * 3-Band EQ's guessed +24: its macros' ends fit inside ours) */
#define DAW_EQ3_FLOOR_DB -70.0f
#define DAW_EQ3_TOP_DB 24.0f

extern const DAW_DEVICE_TYPE daw_eq3_type;

#endif
