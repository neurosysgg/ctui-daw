#ifndef DAW_UI_CURVE_H
#define DAW_UI_CURVE_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/model.h"

/* An EQ's curve (device.h's DAW_PICTURE_CURVE; daw.eq8): its response
 * over 10 Hz .. 22 kHz by log on +-18 dB, its bands as nodes on it --
 * numbered, dim while off. A node is two handles on the picture's whole
 * plot (layout.h's DAW_UI_SLOT_HANDLE): its frequency across, its gain
 * up (a pair: a press takes the nearest node, a drag moves both); a band
 * whose shape has no gain (a cut, a notch, a band pass) has its
 * frequency's alone and sits on the curve. Here what the screen and the
 * layout share; the drawing is src/ui/screen/curve_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are each band's frequency
 * and gain, the low band's first. */

#define DAW_UI_CURVE_MAX 8
#define DAW_UI_CURVE_LO_HZ 10.0f
#define DAW_UI_CURVE_HI_HZ 22000.0f
#define DAW_UI_CURVE_DB 18.0f
/* the dB figures' column before the plot */
#define DAW_UI_CURVE_LABEL_W 4

typedef struct {
  int n; /* bands */
  /* by band, the low one's first */
  uint32_t freq[DAW_UI_CURVE_MAX], gain[DAW_UI_CURVE_MAX];
  uint32_t on[DAW_UI_CURVE_MAX], shape[DAW_UI_CURVE_MAX], q[DAW_UI_CURVE_MAX];
} DAW_UI_CURVE;

/* the curve `picture` of d's type: its bands' parameters; 0 when it isn't one
 * */
int daw_ui_curve(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                 DAW_UI_CURVE *out);

/* band b's shape has a gain (a bell, a shelf) */
int daw_ui_curve_has_gain(const DAW_DEVICE *device, const DAW_UI_CURVE *curve,
                          int b);

/* where the parts sit in a picture w x h cells: the picked band's figures'
 * row (-1 none), the plot's rows and columns (the dB figures before it, a
 * column clear after it), the frequencies' row under it (-1 none) */
typedef struct {
  int figures;
  int plot_row, plot_h, plot_col, plot_w;
  int axis;
} DAW_UI_CURVE_GEO;
void daw_ui_curve_geo(int w, int h, DAW_UI_CURVE_GEO *curve_geo);

/* d's response at hz, dB (every band on, the scale and the output in it) */
float daw_ui_curve_db(const DAW_DEVICE *device, float hz, uint32_t rate);

/* the plot's cell (from its bottom-left, fractional: a cell's middle its
 * whole number) of hz across w cells, of db up h cells -- where the
 * handles put them (layout.c's daw_ui_handle_x) */
double daw_ui_curve_x(float hz, int w);
double daw_ui_curve_y(float db, int h);

/* the response in braille across w x h cells (two dots across, four up a
 * cell), a code point a cell into cells, rows from the top: 0 a cell
 * with no dot */
void daw_ui_curve_braille(const DAW_DEVICE *device, uint32_t rate, int w, int h,
                          uint32_t *cells);

/* the spectrum behind it (ui/monitor.h's bands: DAW_MON_BANDS levels in
 * dB over 20 Hz .. 20 kHz) on its own scale, DAW_UI_CURVE_FLOOR_DB at the
 * plot's foot to 0 dB at its head: a column's height, in eighths of a
 * cell, each of w columns into eighths */
#define DAW_UI_CURVE_FLOOR_DB (-90.0f)
void daw_ui_curve_spectrum(const float *bands, int w, int h, int *eighths);

/* what it's painted in: the well, the spectrum, the grid, the 0 dB line,
 * the curve, what it lifts and cuts, a band's node on and off, the
 * selected band's ring, a focused node */
typedef struct {
  unsigned char bg[3], spectrum[3], grid[3], zero[3], line[3], lift[3], cut[3],
      node[3], off[3], ring[3], focus[3];
} DAW_UI_CURVE_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_CURVE_COLORS daw_ui_curve_colors;

/* the plot w x h cells of `cell_w` x ch px into rgba (every pixel written,
 * opaque): the spectrum behind (bands, NULL none), the grid (100 Hz, 1 k,
 * 10 k; every 6 dB), the curve and what it lifts and cuts tinted, each
 * band's node numbered -- selected the band with a ring, focus the band
 * whose node's focused (-1 none); off: grey */
void daw_ui_curve_paint(const DAW_DEVICE *device, const DAW_UI_CURVE *curve,
                        uint32_t rate, const float *bands, int selected,
                        int focus, int off,
                        const DAW_UI_CURVE_COLORS *curve_colors, int w, int h,
                        int cell_w, int ch, unsigned char *rgba);

/* the same in two layers, painted once while the curve holds: under with
 * no spectrum, over with it everywhere -- each pixel's colour hangs on its
 * own base alone, so a spectrum's picture is per column the one above its
 * top and the other from it on (daw_ui_curve_compose()) */
void daw_ui_curve_layers(const DAW_DEVICE *device, const DAW_UI_CURVE *curve,
                         uint32_t rate, int selected, int focus, int off,
                         const DAW_UI_CURVE_COLORS *curve_colors, int w, int h,
                         int cell_w, int ch, unsigned char *under,
                         unsigned char *over);
/* bands' top a px column, w * `cell_w` of them: the first row of spectrum (h *
 * ch: none; bands NULL, none anywhere) */
void daw_ui_curve_tops(const float *bands, int w, int h, int cell_w, int ch,
                       int *top);
/* the picture of tops into rgba from the layers: was the tops rgba shows
 * now (only the rows between them and top copied; NULL, or a column's -1:
 * the whole column), top's after */
void daw_ui_curve_compose(const unsigned char *under, const unsigned char *over,
                          int pw, int px_h, const int *top, int *was,
                          unsigned char *rgba);

#endif
