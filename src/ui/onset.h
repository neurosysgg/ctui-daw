#ifndef DAW_UI_ONSET_H
#define DAW_UI_ONSET_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/effects/transient.h"
#include "engine/model.h"

/* A transient shaper's picture (device.h's DAW_PICTURE_TRANSIENT;
 * daw.transient): what it does to a hit -- a level jumping to -6 dB and
 * falling 60 dB a second, dim, and the same shaped by the device's own
 * followers, over DAW_UI_ONSET_SPAN_MS on DAW_UI_ONSET_LO_DB .. HI_DB --,
 * its attack, pump and sustain as handles up the plot, each over its own
 * stretch of it (the onset, the dip after it, the tail: layout.h's
 * DAW_UI_SLOT_HANDLE; the pump's down as it deepens); under it, live while
 * watched, the gain it puts on over the last moments (+-18 dB about its
 * middle, the level it follows dim behind). Here what the screen and the
 * layout share; the drawing is src/ui/screen/onset_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are the attack, the pump
 * and the sustain. */

#define DAW_UI_ONSET_SPAN_MS 400.0f
#define DAW_UI_ONSET_LO_DB (-54.0f)
#define DAW_UI_ONSET_HI_DB 12.0f
/* the history's gain scale either way, its level's foot */
#define DAW_UI_ONSET_GAIN_DB 18.0f
#define DAW_UI_ONSET_FLOOR_DB (-60.0f)

typedef struct {
  uint32_t attack, pump, sustain;
} DAW_UI_ONSET;

/* the transient `picture` of d's type: its handles; 0 when it isn't one */
int daw_ui_onset(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                 DAW_UI_ONSET *onset);

/* where the parts sit in a picture w x h cells, rows from its top (-1
 * none): the figures; the shape's rows; its scale's row; the history's
 * rows; the columns of both, and where the attack's stretch ends and the
 * pump's (the sustain's to the end) */
typedef struct {
  int figures;
  int shape_row, shape_h;
  int axis;
  int hist_row, hist_h;
  int col, w;
  int pump_col, sustain_col;
} DAW_UI_ONSET_GEO;
void daw_ui_onset_geo(int w, int h, DAW_UI_ONSET_GEO *onset_geo);

/* the shape's place (fractional, a cell's middle its whole number) of a
 * level (dB) up its h rows */
double daw_ui_onset_y(float db, int h);

/* d's response at `count` points across the shape (the engine's
 * daw_transient_response): 0 none */
int daw_ui_onset_response(const DAW_DEVICE *device, uint32_t rate, int count,
                          float *hit_db, float *shaped_db);

/* the readings as shown, the screen's for each one on it: the history,
 * oldest first (the level a gain, the gain dB) */
typedef struct {
  float level[DAW_TS_TRACE], gain[DAW_TS_TRACE];
  uint32_t written; /* the instance's, at the last reading */
  double still;     /* seconds it hasn't moved */
  int live;         /* readings coming */
} DAW_UI_ONSET_SHOWN;

/* dt seconds on: state the instance's (NULL not playing: the history
 * stops, then goes); asks the instance for half a second more */
void daw_ui_onset_update(DAW_UI_ONSET_SHOWN *onset_shown, const void *state,
                         uint32_t rate, double dt);

/* the newest gain in the history (dB; 0 none shown) */
float daw_ui_onset_gain_now(const DAW_UI_ONSET_SHOWN *onset_shown);

/* what it's painted in: the well, the grid, the hit, the shaped, a boost,
 * a cut, the level behind the history, the stretches' tint, a handle, a
 * focused handle */
typedef struct {
  unsigned char bg[3], grid[3], hit[3], line[3], lift[3], cut[3], level[3],
      zone[3], handle[3], focus[3];
} DAW_UI_ONSET_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_ONSET_COLORS daw_ui_onset_colors;

/* the shape w x h cells of `cell_w` x ch px into rgba (every pixel written,
 * opaque): the pump's stretch tinted, the grid (every 12 dB), the hit dim,
 * the shaped over it -- lit where it's above the hit, the cut's colour
 * under --, the handles (focus 0 attack, 1 pump, 2 sustain; -1 none) as
 * discs at their heights in their stretches' middles; off: grey.
 * pump_col, sustain_col the geometry's, less its col */
void daw_ui_onset_paint_shape(const DAW_DEVICE *device,
                              const DAW_UI_ONSET *onset, uint32_t rate,
                              int focus, int off,
                              const DAW_UI_ONSET_COLORS *onset_colors,
                              int pump_col, int sustain_col, int w, int h,
                              int cell_w, int ch, unsigned char *rgba);

/* the history w x h cells of `cell_w` x ch px into rgba (every pixel written,
 * opaque): the newest at the right, the level as bars from the foot, the
 * gain a line about the middle (a boost lit, a cut red, none grey) */
void daw_ui_onset_paint_history(const DAW_UI_ONSET_SHOWN *onset_shown, int off,
                                const DAW_UI_ONSET_COLORS *onset_colors, int w,
                                int h, int cell_w, int ch, unsigned char *rgba);

#endif
