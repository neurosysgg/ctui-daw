#ifndef DAW_DUCK_H
#define DAW_DUCK_H

#include "engine/device.h"

/* daw.duck (session 91; the user's call: a sidechain drop-in for
 * LFOTool's ducks, keyed by the kick's audio): its sidechain input's
 * onsets (c-µdsp's onset.h: a threshold, a guard between two) each play
 * its curve once -- a cycle of a division (synced) or of ms --, the gain
 * the curve's level times the depth; before the first onset and after a
 * cycle ends it rests at the curve's end (no duck where no kick plays,
 * nothing pumping on). The curve is drawn by points (the LFO editor's: x
 * 0..1 of the cycle, y -1..1 the level from 0 to 1, a curve each; past
 * the last the graph holds it) -- by default from silence back to unity,
 * steep first (1 - (1 - t)^3); an LFOTool's graph is fitted into them on
 * import. No latency; the depth glides. */

enum {
  DUCK_DEPTH,
  DUCK_SYNC,
  DUCK_DIV,
  DUCK_LENGTH,
  DUCK_THRESHOLD,
  DUCK_GUARD,
  DUCK_SHAPE,
  DUCK_POINTS, /* a count, then 32 points of x, y, curve */
  DUCK_PARAMS = DUCK_POINTS + 1 + 3 * 32,
};

#define DUCK_MAX_POINTS 32
/* the shape: always drawn (a list of one, for the LFO editor's "custom") */
enum { DUCK_SHAPE_DRAWN, DUCK_SHAPES_N };

extern const DAW_DEVICE_TYPE daw_duck_type;

#endif
