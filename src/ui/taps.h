#ifndef DAW_UI_TAPS_H
#define DAW_UI_TAPS_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/model.h"

/* A delay's repeats (device.h's DAW_PICTURE_TAPS; daw.delay): its
 * response to an impulse through its own lines -- feedback, ping pong,
 * the band and the tone in it -- over 0 .. DAW_UI_TAPS_SPAN_MS, the left's
 * repeats up from the middle, the right's down, each its loudest sample
 * on a dB scale (DAW_UI_TAPS_LO_DB .. 0) against the loudest repeat's; its
 * times as handles across (layout.h's DAW_UI_SLOT_HANDLE: the left's on the
 * left's half, the right's on the right's -- one over both while linked, none
 * while synced: then the divisions' knobs set them), its feedback one up the
 * plot. Here what the screen and the layout share; the drawing is
 * src/ui/screen/taps_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are the left's time, the
 * right's and the feedback. */

#define DAW_UI_TAPS_SPAN_MS 2000.0f
#define DAW_UI_TAPS_LO_DB (-48.0f)
#define DAW_UI_TAPS_MAX 1024

typedef struct {
  uint32_t left, right, feedback;
  int synced, linked;
  float fb_max; /* the feedback's top */
} DAW_UI_TAPS;

/* the taps `picture` of d's type: its handles; 0 when it isn't one */
int daw_ui_taps(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                DAW_UI_TAPS *out);

/* where the parts sit in a picture w x h cells: the figures' row (-1
 * none), the plot's rows (the left's half from its top, lane_h rows; the
 * right's after it) and columns, the times' row (-1 none) */
typedef struct {
  int figures;
  int plot_row, plot_h, lane_h;
  int plot_col, plot_w;
  int axis;
} DAW_UI_TAPS_GEO;
void daw_ui_taps_geo(int w, int h, DAW_UI_TAPS_GEO *taps_geo);

/* a time's place (fractional, a cell's middle its whole number) across `count`
 * cells */
double daw_ui_taps_x(float ms, int count);

/* a repeat's height (0 .. 1) for its loudest sample against the loudest
 * repeat's */
double daw_ui_taps_height(float peak);

/* d's repeats at n points across (the engine's daw_delay_response), kept:
 * worked out again only when its parameters, the tempo, the rate or n
 * change. The screen's for each one on it */
typedef struct {
  float params[32];
  double bpm;
  uint32_t rate;
  int n, valid;
  float left[DAW_UI_TAPS_MAX], right[DAW_UI_TAPS_MAX];
} DAW_UI_TAPS_RESPONSE;
const DAW_UI_TAPS_RESPONSE *
daw_ui_taps_response(DAW_UI_TAPS_RESPONSE *taps_response,
                     const DAW_DEVICE *device, uint32_t rate, double bpm,
                     int count);

/* what it's painted in: the well, the grid, the middle, a repeat, a
 * handle's line, a handle, a focused handle */
typedef struct {
  unsigned char bg[3], grid[3], mid[3], tap[3], line[3], handle[3], focus[3];
} DAW_UI_TAPS_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_TAPS_COLORS daw_ui_taps_colors;

/* the plot w x h cells of `cell_w` x ch px into rgba (every pixel written,
 * opaque), lane_h the left's rows: the grid (every 0.5 s), the middle, the
 * repeats as bars up and down from it (`taps_response` at w `cell_w` points;
 * three px wide at least), the times' lines with a triangle at their ends,
 * the feedback's triangle at the plot's end -- focus 0 left, 1 right, 2
 * feedback (-1 none); off: grey */
void daw_ui_taps_paint(const DAW_DEVICE *device, const DAW_UI_TAPS *taps,
                       const DAW_UI_TAPS_RESPONSE *taps_response, int focus,
                       int off, const DAW_UI_TAPS_COLORS *taps_colors, int w,
                       int h, int lane_h, int cell_w, int ch,
                       unsigned char *rgba);

#endif
