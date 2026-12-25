#ifndef DAW_UI_DECAY_H
#define DAW_UI_DECAY_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/model.h"

/* A reverb's decay (device.h's DAW_PICTURE_DECAY; daw.reverb): its tail's
 * energy after an impulse through its own lines, by log time from
 * DAW_UI_DECAY_LO_MS to HI_MS on DAW_UI_DECAY_LO_DB .. 0 -- the wet whole,
 * and its highs dim under it (the damping: they fall faster) --, worked out
 * over its first seconds and carried on past them at the decay's slope;
 * its predelay a handle across the upper half (layout.h's
 * DAW_UI_SLOT_HANDLE), its decay one across the lower (where the tail's 60
 * dB down). Here what the screen and the layout share; the drawing is
 * src/ui/screen/decay_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are the predelay (ms) and
 * the decay (s). */

#define DAW_UI_DECAY_LO_MS 1.0f
#define DAW_UI_DECAY_HI_MS 60000.0f
#define DAW_UI_DECAY_LO_DB (-72.0f)
#define DAW_UI_DECAY_MAX 1024

typedef struct {
  uint32_t predelay, decay;
} DAW_UI_DECAY;

/* the decay `picture` of d's type: its handles; 0 when it isn't one */
int daw_ui_decay(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                 DAW_UI_DECAY *out);

/* where the parts sit in a picture w x h cells: the figures' row (-1
 * none), the plot's rows (the upper half's lane_h of them) and columns,
 * the times' row (-1 none) */
typedef struct {
  int figures;
  int plot_row, plot_h, lane_h;
  int plot_col, plot_w;
  int axis;
} DAW_UI_DECAY_GEO;
void daw_ui_decay_geo(int w, int h, DAW_UI_DECAY_GEO *decay_geo);

/* a time's place (fractional, a cell's middle its whole number) across `count`
 * cells, by log; a level's up `count` */
double daw_ui_decay_x(float ms, int count);
double daw_ui_decay_y(float db, int count);

/* d's decay at n points across (the engine's daw_reverb_response, carried
 * on past what it works out at the decay's slope), kept: worked out again
 * only when its parameters, the rate or n change. The screen's for each
 * one on it */
typedef struct {
  float params[32];
  uint32_t rate;
  int n, valid;
  float worked; /* ms: where the engine's ends, the slope's begins */
  float whole[DAW_UI_DECAY_MAX], highs[DAW_UI_DECAY_MAX];
} DAW_UI_DECAY_RESPONSE;
const DAW_UI_DECAY_RESPONSE *
daw_ui_decay_response(DAW_UI_DECAY_RESPONSE *decay_response,
                      const DAW_DEVICE *device, uint32_t rate, int count);

/* point i's time (ms: its stretch's end) of `count` */
float daw_ui_decay_ms(int i, int count);

/* what it's painted in: the well, the grid, the tail, its highs, the fill
 * under the tail, a handle's line, a handle, a focused handle */
typedef struct {
  unsigned char bg[3], grid[3], tail[3], highs[3], fill[3], line[3], handle[3],
      focus[3];
} DAW_UI_DECAY_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_DECAY_COLORS daw_ui_decay_colors;

/* the plot w x h cells of `cell_w` x ch px into rgba (every pixel written,
 * opaque), lane_h the upper half's rows: the grid (every decade, every 24
 * dB), the tail filled under its line (`decay_response` at w `cell_w` points;
 * the carried-on part dotted), its highs' line, the handles' lines with a
 * triangle at their ends (the predelay's at the head, the decay's at the
 * foot) -- focus 0 the predelay, 1 the decay (-1 none); off: grey */
void daw_ui_decay_paint(const DAW_DEVICE *device, const DAW_UI_DECAY *decay,
                        const DAW_UI_DECAY_RESPONSE *decay_response, int focus,
                        int off, const DAW_UI_DECAY_COLORS *decay_colors, int w,
                        int h, int lane_h, int cell_w, int ch,
                        unsigned char *rgba);

#endif
