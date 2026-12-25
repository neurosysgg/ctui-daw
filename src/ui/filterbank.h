#ifndef DAW_UI_FILTERBANK_H
#define DAW_UI_FILTERBANK_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/effects/vocoder.h"
#include "engine/model.h"

/* A vocoder's filterbank (device.h's DAW_PICTURE_FILTERBANK; daw.vocoder):
 * its bands at their centres over 20 Hz .. 20 kHz by log, each a bar of
 * the modulator's envelope there, live, on the gate's scale (-70 .. 0
 * dB) -- those under the gate dim: silenced --; its low and high as
 * handles across the plot (layout.h's DAW_UI_SLOT_HANDLE), its gate one
 * up it. Here what the screen and the layout share; the drawing is
 * src/ui/screen/fbank_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are its low, its high and
 * its gate. */

#define DAW_UI_FBANK_LO_HZ 20.0f
#define DAW_UI_FBANK_HI_HZ 20000.0f
#define DAW_UI_FBANK_LO_DB DAW_VOCODER_OFF_DB
#define DAW_UI_FBANK_HI_DB 0.0f

typedef struct {
  uint32_t low, high, gate;
} DAW_UI_FBANK;

/* the filterbank `picture` of d's type: its handles; 0 when it isn't one */
int daw_ui_fbank(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                 DAW_UI_FBANK *out);

/* where the parts sit in a picture w x h cells: the figures' row (-1
 * none), the plot's rows and columns, the frequencies' row (-1 none) */
typedef struct {
  int figures;
  int plot_row, plot_h, plot_col, plot_w;
  int axis;
} DAW_UI_FBANK_GEO;
void daw_ui_fbank_geo(int w, int h, DAW_UI_FBANK_GEO *fbank_geo);

/* the plot's place (fractional, a cell's middle its whole number) of hz
 * across w cells, of dB up h -- where the handles put them */
double daw_ui_fbank_x(float hz, int w);
double daw_ui_fbank_y(float db, int h);

/* the readings as shown, the screen's for each one on it: each band's
 * envelope held and falling (dB; -INFINITY none) */
typedef struct {
  int n; /* bands, at the last reading */
  float level[DAW_VOCODER_BANDS];
  uint32_t blocks; /* the instance's, at the last reading */
  double still;    /* seconds they haven't moved */
  int live;        /* any reading yet */
} DAW_UI_FBANK_SHOWN;

/* dt seconds on: state the instance's (NULL not playing: what's shown
 * falls away) */
void daw_ui_fbank_update(DAW_UI_FBANK_SHOWN *fbank_shown, const void *state,
                         double dt);

/* each of w columns: the loudest of d's bands whose centre falls in it
 * (dB, as shown; -INFINITY: none shown, or no band there) and whether a
 * band's there at all */
void daw_ui_fbank_columns(const DAW_DEVICE *device,
                          const DAW_UI_FBANK_SHOWN *fbank_shown, int w,
                          float *db, int *band);

/* what it's painted in: the well, the grid, a band's unlit foot, its bar,
 * one under the gate, the gate's line and the range's, the range's
 * outside, a focused handle */
typedef struct {
  unsigned char bg[3], grid[3], foot[3], bar[3], gated[3], gate[3], range[3],
      outside[3], focus[3];
} DAW_UI_FBANK_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_FBANK_COLORS daw_ui_fbank_colors;

/* the plot w x h cells of `cell_w` x ch px into rgba (every pixel written,
 * opaque): outside the bank's range shaded, the grid (100 Hz, 1 k,
 * 10 k), each band a bar at its centre up to its level, the gate's line,
 * the low and high lines with their triangles -- focus 0 low, 1 high, 2
 * the gate (-1 none); off: grey */
void daw_ui_fbank_paint(const DAW_DEVICE *device, const DAW_UI_FBANK *fbank,
                        const DAW_UI_FBANK_SHOWN *fbank_shown, int focus,
                        int off, const DAW_UI_FBANK_COLORS *fbank_colors, int w,
                        int h, int cell_w, int ch, unsigned char *rgba);

#endif
