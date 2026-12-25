#ifndef DAW_UI_LEVELS_H
#define DAW_UI_LEVELS_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/model.h"

/* A gain tool's levels (device.h's DAW_PICTURE_LEVELS; daw.utility): its
 * peaks in and out, left and right, as bars on one dB scale (-60 .. +6,
 * in their meter zones), live while the panel watches them; under them
 * its gain (-70 .. +35 dB) and its balance (-1 .. 1) as handles on tracks
 * of their own (layout.h's DAW_UI_SLOT_HANDLE). Here what the screen and
 * the layout share; the drawing is src/ui/screen/levels_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are the gain and the
 * balance. */

#define DAW_UI_LEVELS_LO_DB (-60.0f)
#define DAW_UI_LEVELS_HI_DB 6.0f
/* the label column's width ("out ") */
#define DAW_UI_LEVELS_LABEL 4

typedef struct {
  uint32_t gain, balance;
  float gain_lo, gain_hi; /* the gain's range */
} DAW_UI_LEVELS;

/* the levels `picture` of d's type: its handles; 0 when it isn't one */
int daw_ui_levels(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                  DAW_UI_LEVELS *out);

/* where the parts sit in a picture w x h cells, rows from its top (-1
 * none): the figures, the four bars (in left, in right, out left, out
 * right), the scale under them, the gain's track and the balance's; the
 * bars' and tracks' columns */
typedef struct {
  int figures;
  int bar[4];
  int scale;
  int gain, balance;
  int col, w;
} DAW_UI_LEVELS_GEO;
void daw_ui_levels_geo(int w, int h, DAW_UI_LEVELS_GEO *levels_geo);

/* a level's place (fractional, a cell's middle its whole number) across
 * the bars' `count` cells */
double daw_ui_levels_x(float db, int count);

/* a bar's fill for a level: eighths of a cell from its left, `count` cells */
int daw_ui_levels_fill(float db, int count);

/* the readings as shown, the screen's for each one on it: each peak held
 * and falling (dB; -INFINITY none) */
typedef struct {
  float level[4];
  uint32_t blocks; /* the instance's, at the last reading */
  double still;    /* seconds they haven't moved */
  int live;        /* any reading yet */
} DAW_UI_LEVELS_SHOWN;

/* dt seconds on: state the instance's (NULL not playing: what's shown
 * falls away); asks the instance for half a second more of them */
void daw_ui_levels_update(DAW_UI_LEVELS_SHOWN *levels_shown, const void *state,
                          uint32_t rate, double dt);

/* what it's painted in: the well, the grid, a bar's unlit track, a
 * handle's track, a handle, a focused handle (the zones the band
 * display's) */
typedef struct {
  unsigned char bg[3], grid[3], track[3], line[3], handle[3], focus[3];
} DAW_UI_LEVELS_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_LEVELS_COLORS daw_ui_levels_colors;

/* the bars' rows (from the first bar's to the last's) w x h cells of `cell_w` x
 * ch px into rgba (every pixel written, opaque), the bars' columns only:
 * each bar's lit part in its meter zones over its track, a gap between
 * in and out, the grid (every 12 dB, 0 brighter); off: grey. rows: the
 * geometry's bar rows less the first's */
void daw_ui_levels_paint(const DAW_UI_LEVELS_SHOWN *levels_shown,
                         const int *rows, int off,
                         const DAW_UI_LEVELS_COLORS *levels_colors, int w,
                         int h, int cell_w, int ch, unsigned char *rgba);

#endif
