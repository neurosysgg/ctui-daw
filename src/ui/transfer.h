#ifndef DAW_UI_TRANSFER_H
#define DAW_UI_TRANSFER_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/model.h"

/* A dynamics device's transfer curve (device.h's DAW_PICTURE_TRANSFER;
 * engine/effects/dynamics.h's family: the Compressor, the Feedback
 * Compressor, the Gate, the Dynamics, the Limiter, the Mastering
 * Limiter): the level out against the level in, one dB scale both ways
 * from the type's foot to 0 dB, the unity line under it; its thresholds
 * as handles across the plot (layout.h's DAW_UI_SLOT_HANDLE), a ceiling
 * one up it; live, the level coming in as a dot on the curve and the gain
 * it puts on in a meter beside it. Here what the screen and the layout
 * share; the drawing is src/ui/screen/transfer_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are what the type has: a
 * threshold (the compressors', the gate's), the low and high thresholds
 * (the Dynamics'), a ceiling (the limiters'). */

#define DAW_UI_TRANSFER_MAX 2
#define DAW_UI_TRANSFER_HI_DB 0.0f
/* the meter's scale: its gain from 0 to this many dB either way */
#define DAW_UI_TRANSFER_METER_DB 24.0f
/* the meter's columns (a gap, then its bar), before the clear one */
#define DAW_UI_TRANSFER_METER_W 3

/* what a handle is: a threshold the curve bends at over it (pulling down
 * above it), one it acts under (the gate's, the Dynamics' low), a ceiling
 * the output stops at (up the plot, not across) */
typedef enum {
  DAW_UI_TRANSFER_ABOVE,
  DAW_UI_TRANSFER_BELOW,
  DAW_UI_TRANSFER_CEILING,
} DAW_UI_TRANSFER_KIND;

/* none: no such parameter */
#define DAW_UI_TRANSFER_NONE UINT32_MAX

typedef struct {
  int n; /* handles */
  uint32_t param[DAW_UI_TRANSFER_MAX];
  DAW_UI_TRANSFER_KIND kind[DAW_UI_TRANSFER_MAX];
  float lo_db; /* the plot's foot, both ways */
  /* the gate's return: it closes that far under its threshold (NONE) */
  uint32_t ret;
} DAW_UI_TRANSFER;

/* the transfer curve `picture` of d's type: its handles; 0 when it isn't one */
int daw_ui_transfer(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                    DAW_UI_TRANSFER *out);

/* where the parts sit in a picture w x h cells: the figures' row (-1
 * none), the plot's rows and columns, the meter's bar's column (-1 none:
 * too narrow) and the scale's row under them (-1 none) */
typedef struct {
  int figures;
  int plot_row, plot_h, plot_col, plot_w;
  int meter_col;
  int axis;
} DAW_UI_TRANSFER_GEO;
void daw_ui_transfer_geo(int w, int h, DAW_UI_TRANSFER_GEO *transfer_geo);

/* d's level out (dB) for a steady level in (dB) */
float daw_ui_transfer_db(const DAW_DEVICE *device, float in_db);

/* the plot's place (fractional, a cell's middle its whole number) of a
 * level across w cells or up h cells, on tr's scale -- where the handles
 * put it (layout.c's daw_ui_handle_x) */
double daw_ui_transfer_at(const DAW_UI_TRANSFER *transfer, float db, int count);

/* the curve (unity 0) or the unity line (1) in braille across w x h
 * cells (two dots across, four up a cell), a code point a cell into
 * cells, rows from the top: 0 a cell with no dot */
void daw_ui_transfer_braille(const DAW_DEVICE *device,
                             const DAW_UI_TRANSFER *transfer, int unity, int w,
                             int h, uint32_t *cells);

/* which way the curve moves a level past handle `idx`: -1 down (a
 * compression, a gate's cut), 1 up (an upward compression), 0 neither */
int daw_ui_transfer_way(const DAW_DEVICE *device,
                        const DAW_UI_TRANSFER *transfer, int idx);

/* the meter's bar for a gain (dB): eighths of a cell down from its top,
 * h cells for DAW_UI_TRANSFER_METER_DB */
int daw_ui_transfer_meter(float gain_db, int h);

/* the readings as shown, the screen's for each one on it: the level held
 * and falling (dB; -INFINITY none), the gain (dB; -INFINITY all of it
 * taken: a gate shut at no floor) */
typedef struct {
  float level, gain;
  uint32_t blocks; /* the instance's, at the last reading */
  double still;    /* seconds they haven't moved */
  int live;        /* any reading yet */
  int fresh;       /* readings coming (the gain's a reading, not a fall) */
} DAW_UI_TRANSFER_SHOWN;

/* dt seconds on: state the instance's (NULL not playing: what's shown
 * falls away), `type` its type */
void daw_ui_transfer_update(DAW_UI_TRANSFER_SHOWN *transfer_shown,
                            const DAW_DEVICE_TYPE *type, const void *state,
                            double dt);

/* what it's painted in: the well, the grid, the unity line, the curve,
 * the squash (where it pulls down) and the lift (up), the limit (over a
 * ceiling), the meter's unlit track, a focused handle */
typedef struct {
  unsigned char bg[3], grid[3], unity[3], line[3], squash[3], lift[3], limit[3],
      track[3], focus[3];
} DAW_UI_TRANSFER_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_TRANSFER_COLORS daw_ui_transfer_colors;

/* the plot and the meter, from the plot's first column to the meter's
 * last (w cells; the meter's past plot_w), h cells of `cell_w` x ch px into
 * rgba (every pixel written, opaque): the grid (every 12 dB), the unity
 * line, the zones past the handles tinted the way they move a level, the
 * curve, the handles as lines (a threshold's triangle at its end, focus
 * the focused one's index, -1 none), the gate's return dashed, the level
 * as a disc on the curve in its meter zone (level -INFINITY none), the
 * meter's bar; off: grey */
void daw_ui_transfer_paint(const DAW_DEVICE *device,
                           const DAW_UI_TRANSFER *transfer,
                           const DAW_UI_TRANSFER_SHOWN *transfer_shown,
                           int focus, int off,
                           const DAW_UI_TRANSFER_COLORS *transfer_colors,
                           int plot_w, int meter, int w, int h, int cell_w,
                           int ch, unsigned char *rgba);

#endif
