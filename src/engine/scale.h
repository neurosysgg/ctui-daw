#ifndef DAW_SCALE_H
#define DAW_SCALE_H

#include <stdint.h>

/* Keys and scales (Ableton 12's scale awareness): a scale is the
 * semitones above its root it takes, a bit each (bit 0 the root). A
 * song's key is a root (0 C .. 11 B) and a scale; scale 0 is none (every
 * pitch in key). The piano roll shades what's out of key and, locked to
 * it, keeps notes in it (ui/roll.h's _key calls). Data only: no I/O. */

typedef struct {
  const char *name; /* "Major" */
  uint16_t mask;    /* bit i: i semitones above the root */
} DAW_KEY_SCALE;

#define DAW_SCALES 15
extern const DAW_KEY_SCALE daw_scales[DAW_SCALES];

/* the scale named name (as daw_scales has it, any case), -1 none */
int daw_scale_find(const char *name);
/* a root's name: "C", "C#" .. "B" */
const char *daw_key_name(int root);

/* whether pitch is in root's scale (any pitch is in scale 0) */
int daw_scale_in(int root, int scale, int pitch);
/* pitch in key: itself when it is, else the nearest one above (dir > 0),
 * below (dir < 0) or either (0: below on a tie); -1 past 0..127 */
int daw_scale_snap(int root, int scale, int pitch, int dir);
/* pitch steps degrees of the scale up (> 0) or down: a pitch out of key
 * takes its first step to the next one in key that way; -1 past 0..127 */
int daw_scale_step(int root, int scale, int pitch, int steps);

#endif
