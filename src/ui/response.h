#ifndef DAW_UI_RESPONSE_H
#define DAW_UI_RESPONSE_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/model.h"

/* A device's frequency response (device.h's DAW_PICTURE_RESPONSE;
 * daw.multifx): an impulse through its EQ and its filter as set (the
 * engine's daw_multifx_response), over 20 Hz .. 20 kHz by log on
 * +-DAW_UI_RESPONSE_DB, raised tinted blue, cut red; its shelves as nodes
 * on the plot (a pair of handles each, layout.h's DAW_UI_SLOT_HANDLE: the
 * frequency across, the gain up -- the Parametric EQ's), its filter's
 * frequencies (the comb's one, or the formants' five) as handles across a
 * row of their own over it. Here what the screen and the layout share; the
 * drawing is src/ui/screen/response_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are the low shelf's
 * frequency and gain, the high's, the comb's frequency and the formants'
 * five. */

#define DAW_UI_RESPONSE_LO_HZ 20.0f
#define DAW_UI_RESPONSE_HI_HZ 20000.0f
#define DAW_UI_RESPONSE_DB 24.0f
#define DAW_UI_RESPONSE_MAX 1024
#define DAW_UI_RESPONSE_FORMANTS 5

typedef struct {
  uint32_t freq[2], gain[2]; /* the shelves: low, high */
  uint32_t comb, formant[DAW_UI_RESPONSE_FORMANTS];
  int eq_on, filter_on, bank; /* the formants (else the comb) */
} DAW_UI_RESPONSE;

/* the response `picture` of d's type: its handles, its modules as set; 0 when
 * it isn't one */
int daw_ui_response(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                    DAW_UI_RESPONSE *out);

/* where the parts sit in a picture w x h cells: the figures' row (-1
 * none), the filter's row, the plot's rows and columns, the frequencies'
 * row (-1 none) */
typedef struct {
  int figures;
  int strip;
  int plot_row, plot_h;
  int plot_col, plot_w;
  int axis;
} DAW_UI_RESPONSE_GEO;
void daw_ui_response_geo(int w, int h, DAW_UI_RESPONSE_GEO *response_geo);

/* a frequency's place (fractional, a cell's middle its whole number)
 * across `count` cells, by log; a level's up `count` */
double daw_ui_response_x(float hz, int count);
double daw_ui_response_y(float db, int count);

/* d's response at n points across, kept: worked out again only when its
 * parameters, the rate or n change. The screen's for each one on it */
typedef struct {
  float params[48];
  uint32_t rate;
  int n, valid;
  float db[DAW_UI_RESPONSE_MAX];
} DAW_UI_RESPONSE_KEPT;
const DAW_UI_RESPONSE_KEPT *
daw_ui_response_kept(DAW_UI_RESPONSE_KEPT *response_kept,
                     const DAW_DEVICE *device, uint32_t rate, int count);

/* what it's painted in: the well, the grid, 0 dB, the curve, a lift, a
 * cut, a filter's frequency's line, a node, a focused one */
typedef struct {
  unsigned char bg[3], grid[3], zero[3], line[3], lift[3], cut[3], mark[3],
      node[3], focus[3];
} DAW_UI_RESPONSE_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_RESPONSE_COLORS daw_ui_response_colors;

/* the plot w x h cells of `cell_w` x ch px into rgba (every pixel written,
 * opaque): the grid (100 Hz, 1 k, 10 k; every 12 dB), the filter's
 * frequencies' lines (dim while it's off), the curve (`response_kept` at w
 * `cell_w` points) with what's raised and cut tinted, the shelves' nodes (dim
 * while the EQ's off) -- focus the focused handle's index in the picture's
 * (-1 none); off: grey */
void daw_ui_response_paint(const DAW_DEVICE *device,
                           const DAW_UI_RESPONSE *response,
                           const DAW_UI_RESPONSE_KEPT *response_kept, int focus,
                           int off,
                           const DAW_UI_RESPONSE_COLORS *response_colors, int w,
                           int h, int cell_w, int ch, unsigned char *rgba);

#endif
