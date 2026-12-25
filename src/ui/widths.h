#ifndef DAW_UI_WIDTHS_H
#define DAW_UI_WIDTHS_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/effects/imager.h"
#include "engine/model.h"

/* A stereo imager's bands (device.h's DAW_PICTURE_WIDTHS; daw.imager):
 * over 20 Hz .. 20 kHz by log, its bands as many as it has, split where
 * its splits are -- handles across a row of their own on top (layout.h's
 * DAW_UI_SLOT_HANDLE) --, each band's width a bar from the middle (0) up
 * to twice as wide (+100) or down to mono (-100), a handle up the band's
 * own stretch of the plot. Here what the screen and the layout share; the
 * drawing is src/ui/screen/widths_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are the splits, then the
 * widths, low first. */

#define DAW_UI_WIDTHS_LO_HZ 20.0f
#define DAW_UI_WIDTHS_HI_HZ 20000.0f

typedef struct {
  int n; /* bands */
  uint32_t split[IM_BANDS - 1], width[IM_BANDS];
} DAW_UI_WIDTHS;

/* the widths `picture` of d's type: its handles, its bands as set; 0 when it
 * isn't one */
int daw_ui_widths(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                  DAW_UI_WIDTHS *out);

/* where the parts sit in a picture w x h cells: the figures' row (-1
 * none), the splits' row, the widths' rows, the columns, the frequencies'
 * row (-1 none) */
typedef struct {
  int figures;
  int xover;
  int plot_row, plot_h;
  int plot_col, plot_w;
  int axis;
} DAW_UI_WIDTHS_GEO;
void daw_ui_widths_geo(int w, int h, DAW_UI_WIDTHS_GEO *widths_geo);

/* a frequency's place (fractional, a cell's middle its whole number)
 * across `count` cells, by log */
double daw_ui_widths_x(float hz, int count);

/* band b's columns of `count`: from *a to *b inclusive (its splits' places,
 * each band at least a column) */
void daw_ui_widths_band(const DAW_DEVICE *device, const DAW_UI_WIDTHS *widths,
                        int band, int count, int *a, int *bits);

/* what it's painted in: the well, the grid, the middle, a band's tint
 * (every other one), a widened band, a narrowed one, a split's line, a
 * handle, a focused handle */
typedef struct {
  unsigned char bg[3], grid[3], mid[3], alt[3], wide[3], narrow[3], line[3],
      handle[3], focus[3];
} DAW_UI_WIDTHS_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_WIDTHS_COLORS daw_ui_widths_colors;

/* the widths' rows w x h cells of `cell_w` x ch px into rgba (every pixel
 * written, opaque): every other band tinted, the grid (100 Hz, 1 k, 10
 * `widths_colors`), the middle, each band's bar (widened lit, narrowed red),
 * the splits' lines, each width's disc at its height in its band's middle --
 * focus the focused handle's index in the picture's (-1 none); off: grey */
void daw_ui_widths_paint(const DAW_DEVICE *device, const DAW_UI_WIDTHS *widths,
                         int focus, int off,
                         const DAW_UI_WIDTHS_COLORS *widths_colors, int w,
                         int h, int cell_w, int ch, unsigned char *rgba);

#endif
