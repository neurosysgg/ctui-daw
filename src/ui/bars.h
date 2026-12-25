#ifndef DAW_UI_BARS_H
#define DAW_UI_BARS_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/model.h"

/* A graphic EQ's bands as bars (device.h's DAW_PICTURE_BARS;
 * daw.graphiceq): one curve at a time -- A or B, picked from its tabs
 * (named by its mode: Mid / Side, Left / Right), the other dim behind --,
 * each band a bar up or down from 0 dB and a handle up its column
 * (layout.h's DAW_UI_SLOT_HANDLE, .draw: a drag across the bars sets each
 * it passes, drawing the curve); the output's spectrum behind. Here what
 * the screen and the layout share; the drawing is
 * src/ui/screen/bars_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are each curve's bands, the
 * low band first, A's then B's; its band groups A's and B's (the selected
 * curve DAW_DEVICE.band). */

#define DAW_UI_BARS_MAX 31
/* the dB figures' column before the bars */
#define DAW_UI_BARS_LABEL_W 4

typedef struct {
  int n;     /* bands a curve */
  int curve; /* the one shown: 0 A, 1 B */
  /* by band, the low one's first: the shown curve's, the other's */
  uint32_t param[DAW_UI_BARS_MAX], other[DAW_UI_BARS_MAX];
  float range; /* a band's dB either way */
} DAW_UI_BARS;

/* the bars `picture` of d's type, its curve d's band; 0 when it isn't one */
int daw_ui_bars(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                DAW_UI_BARS *out);

/* curve c's name by d's mode: "Mid", "Side" or "Left", "Right" */
const char *daw_ui_bars_name(const DAW_DEVICE *device, int c);

/* band k's centre (Hz: a third of an octave apart, 1 kHz the 18th) */
float daw_ui_bars_hz(int idx);

/* where the parts sit in a picture w x h cells: the tabs' row (the
 * curves' names, the focused band's figures at its end; -1 none), the
 * bars' rows (an even number: 0 dB between two) and their first column
 * (the dB figures before it), the frequencies' row (-1 none); the tabs'
 * columns and widths */
typedef struct {
  int tabs;
  int plot_row, plot_h, plot_col, plot_w;
  int axis;
  int tab_col[2], tab_w[2];
} DAW_UI_BARS_GEO;
void daw_ui_bars_geo(int w, int h, int count, DAW_UI_BARS_GEO *bars_geo);

/* band k's column from the bars' first (`count` bands across plot_w: one each,
 * or shared when they don't fit) */
int daw_ui_bars_col(const DAW_UI_BARS_GEO *bars_geo, int count, int idx);

/* the curve tab at (row, col) of the picture, -1 none */
int daw_ui_bars_tab(const DAW_UI_BARS_GEO *bars_geo, int row, int col);

/* a bar to dB on range either way across h rows (even): eighths of a cell
 * from 0 dB, up (> 0) or down (< 0) */
int daw_ui_bars_eighths(float db, float range, int h);

/* what it's painted in: the well, the spectrum, the grid, the 0 dB line,
 * a band lifted, cut, the other curve, a focused band, off */
typedef struct {
  unsigned char bg[3], spectrum[3], grid[3], zero[3], lift[3], cut[3], other[3],
      focus[3], off[3];
} DAW_UI_BARS_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_BARS_COLORS daw_ui_bars_colors;

/* the bars w x h cells of `cell_w` x ch px into rgba (every pixel written,
 * opaque): the spectrum behind (bands, ui/monitor.h's; NULL none), the
 * grid (every 8 dB), each band's bar from 0 dB in its column, the other
 * curve a line through its bands, focus the focused band (-1 none); off:
 * grey */
void daw_ui_bars_paint(const DAW_DEVICE *device, const DAW_UI_BARS *bars,
                       const DAW_UI_BARS_GEO *bars_geo, const float *bands,
                       int focus, int off,
                       const DAW_UI_BARS_COLORS *bars_colors, int cell_w,
                       int ch, unsigned char *rgba);

#endif
