#ifndef DAW_UI_SHAPER_H
#define DAW_UI_SHAPER_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/model.h"

/* A saturator's curve (device.h's DAW_PICTURE_SHAPER; daw.saturator): a
 * sample out against a sample in, -1 .. 1 both ways (full scale), the
 * dry line under it -- the right's curve dim beside the left's when a
 * spread parts them; its drive a handle up the plot (layout.h's
 * DAW_UI_SLOT_HANDLE, -12 .. 36 dB), its bias one across it (-1 .. 1, at
 * the input it adds); live, the input's peak as the stretch of the curve
 * the signal sweeps, lit in its meter zone. Here what the screen and the
 * layout share; the drawing is src/ui/screen/shaper_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are the drive and the
 * bias. */

#define DAW_UI_SHAPER_LO_DB (-12.0f)
#define DAW_UI_SHAPER_HI_DB 36.0f

typedef struct {
  uint32_t drive, bias;
} DAW_UI_SHAPER;

/* the shaper `picture` of d's type: its handles; 0 when it isn't one */
int daw_ui_shaper(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                  DAW_UI_SHAPER *out);

/* where the parts sit in a picture w x h cells: the figures' row (-1
 * none), the plot's rows and columns, the scale's row (-1 none) */
typedef struct {
  int figures;
  int plot_row, plot_h, plot_col, plot_w;
  int axis;
} DAW_UI_SHAPER_GEO;
void daw_ui_shaper_geo(int w, int h, DAW_UI_SHAPER_GEO *shaper_geo);

/* d's sample out for a steady sample in on channel c (0 left, 1 right) */
float daw_ui_shaper_out(const DAW_DEVICE *device, float in, int c);

/* the plot's place (fractional, a cell's middle its whole number) of a
 * sample (-1 .. 1, clamped) across, or up, `count` cells */
double daw_ui_shaper_at(float value, int count);

/* the name of d's curve ("soft", "fold", ...) */
const char *daw_ui_shaper_curve_name(const DAW_DEVICE *device);

/* whether d's two channels have curves of their own (a spread) */
int daw_ui_shaper_spread(const DAW_DEVICE *device);

/* channel c's curve (c -1: the dry line) in braille across w x h cells
 * (two dots across, four up a cell), a code point a cell into cells,
 * rows from the top: 0 a cell with no dot */
void daw_ui_shaper_braille(const DAW_DEVICE *device, int c, int w, int h,
                           uint32_t *cells);

/* the readings as shown, the screen's for each one on it: the input's
 * peak held and falling (dB; -INFINITY none) */
typedef struct {
  float level;
  uint32_t blocks; /* the instance's, at the last reading */
  double still;    /* seconds they haven't moved */
  int live;        /* any reading yet */
} DAW_UI_SHAPER_SHOWN;

/* dt seconds on: state the instance's (NULL not playing: what's shown
 * falls away) */
void daw_ui_shaper_update(DAW_UI_SHAPER_SHOWN *shaper_shown, const void *state,
                          double dt);

/* the input's peak as a sample's value (0 none) */
float daw_ui_shaper_peak(const DAW_UI_SHAPER_SHOWN *shaper_shown);

/* what it's painted in: the well, the grid, the dry line, the curve, the
 * right's (a spread), the stretch the signal sweeps, a handle, a focused
 * handle */
typedef struct {
  unsigned char bg[3], grid[3], dry[3], line[3], right[3], swept[3], handle[3],
      focus[3];
} DAW_UI_SHAPER_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_SHAPER_COLORS daw_ui_shaper_colors;

/* the plot w x h cells of `cell_w` x ch px into rgba (every pixel written,
 * opaque): the grid (0 and +-0.5 both ways), the dry line, the stretch the
 * input sweeps tinted and its curve in its meter zone, the right's curve
 * dim (a spread), the curve, the bias a line down with a triangle at its
 * head, the drive a triangle at the plot's end -- focus 0 the drive, 1
 * the bias (-1 none); off: grey */
void daw_ui_shaper_paint(const DAW_DEVICE *device, const DAW_UI_SHAPER *shaper,
                         const DAW_UI_SHAPER_SHOWN *shaper_shown, int focus,
                         int off, const DAW_UI_SHAPER_COLORS *shaper_colors,
                         int w, int h, int cell_w, int ch, unsigned char *rgba);

#endif
