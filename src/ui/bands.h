#ifndef DAW_UI_BANDS_H
#define DAW_UI_BANDS_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/model.h"

/* A multiband's band display (device.h's DAW_PICTURE_BANDS; daw.multiband,
 * daw.mbdynamics): the crossover's track with its splits on it, then a
 * track a band, the high band's on top, on one dB scale -- its thresholds
 * as handles, its level coming in and after its gain, live. Here what the
 * screen and the layout share: which parameter each handle is, where the
 * parts sit in the picture's cells, the readings as shown (a level held
 * and falling). The drawing is src/ui/screen/bands_view.c's.
 *
 * The picture's handles (DAW_PICTURE.handles) are its m - 1 splits, low
 * first, then two thresholds a band, the high band's first: 3 m - 1 of
 * them for m bands. A band's two are its above and below (daw.multiband:
 * pulled down over the one, lifted under the other) or its threshold and
 * its limiter's (daw.mbdynamics: pulled down over the first, harder over
 * the second, while its limiter's on). A device with a count of bands
 * (daw.mbdynamics's) shows its first that many, their splits between. */

#define DAW_UI_BANDS_MAX 4
/* the bands' scale and the crossover's */
#define DAW_UI_BANDS_LO_DB (-80.0f)
#define DAW_UI_BANDS_HI_DB 0.0f
#define DAW_UI_BANDS_LO_HZ 20.0f
#define DAW_UI_BANDS_HI_HZ 20000.0f
/* a band's name before its track */
#define DAW_UI_BANDS_NAME_W 5

/* none of a band's: no such parameter */
#define DAW_UI_BANDS_NONE UINT32_MAX

typedef struct {
  int n; /* bands shown */
  uint32_t split[DAW_UI_BANDS_MAX - 1];
  /* by band, the low one's first: its above threshold (or its only), its
   * below (NONE: none), its limiter's threshold and the switch turning
   * the limiter on (NONE: none) */
  uint32_t above[DAW_UI_BANDS_MAX], below[DAW_UI_BANDS_MAX];
  uint32_t lim[DAW_UI_BANDS_MAX], lim_on[DAW_UI_BANDS_MAX];
} DAW_UI_BANDS;

/* the band display `picture` of d's type: its parameters, its bands as d's
 * count says; 0 when it isn't one (or its handles don't say one) */
int daw_ui_bands(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                 DAW_UI_BANDS *out);

/* d's band of its parameter i (one of a band display's thresholds, a
 * curve's node's, a graphic EQ's curve's), -1 none; and the band picked (a band
 * display's or a curve's) and the groups hidden for it -- the curve's too */
int daw_ui_bands_band_of(const DAW_DEVICE *device, uint32_t i);

/* the band whose knobs d's panel shows (DAW_DEVICE.band within its bands
 * shown), -1 none (no band display naming its bands' groups) */
int daw_ui_bands_selected(const DAW_DEVICE *device);

/* group g of d's: a band's whose knobs aren't shown (not the selected
 * band's) */
int daw_ui_bands_hidden(const DAW_DEVICE *device, uint32_t g);

/* a band's name, by its index of `count` (low first): "All" for one, "Low",
 * "High" for two, "Low", "Mid", "High" for three; "Low", "LMid", "HMid", "High"
 * for four */
const char *daw_ui_bands_name(int band, int count);

/* where the parts sit in a picture w x h cells, rows from its top: the
 * crossover's track (its splits' values on the row under it when labels),
 * each band's first row (by band, the low one's index 0; the high one's
 * on top) and the rows a band takes -- 1 its track, 2 the level after its
 * gain under it, 3 its thresholds and its gain under that --, the scale's
 * row (-1 none); the tracks' columns from track_col, track_w across */
typedef struct {
  int xover, labels;
  int band[DAW_UI_BANDS_MAX];
  int lines;
  int axis;
  int track_col, track_w;
} DAW_UI_BANDS_GEO;
void daw_ui_bands_geo(int count, int w, int h, DAW_UI_BANDS_GEO *bands_geo);

/* a level's meter zone: 0 below DAW_UI_BANDS_WARM_DB (green), 1 below
 * DAW_UI_BANDS_HOT_DB (yellow), 2 at or over it (red) */
#define DAW_UI_BANDS_WARM_DB (-12.0f)
#define DAW_UI_BANDS_HOT_DB (-3.0f)
int daw_ui_bands_zone(float db);

/* what a band's picture is painted in: the well, the unlit track, the
 * zones' three, the lift (under its below; what its gain adds) and the
 * squash (over its above), the limit (over its limiter's), what its gain
 * takes off, a focused handle */
typedef struct {
  unsigned char bg[3], track[3], zone[3][3], lift[3], squash[3], limit[3],
      taken[3], focus[3];
} DAW_UI_BANDS_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_BANDS_COLORS daw_ui_bands_colors;

/* a band's bars as pixels, its track's cols x rows cells (rows 1: the
 * level coming in; 2: the level after its gain under it) of cw x ch px
 * into rgba (every pixel written, opaque): the zones past its thresholds
 * tinted, the bars in their meter zones, its below a line and a ▲ at the
 * first row's foot, its above a line and a ▼ at its head, its limiter's
 * too (the zone past it tinted while on) -- where the cells' handles
 * would be (a cell's middle its column), focus 1 the above's lit, 2 the
 * below's, 3 the limiter's; off: in the track's grey */
typedef struct {
  float level, gain;  /* dB; level -INFINITY none */
  float above, below; /* below -INFINITY: none */
  int focus, off;
  float lim;  /* its limiter's threshold, dB */
  int lim_is; /* 0 no limiter, 1 one on, 2 one off */
} DAW_UI_BAND_PAINT;
void daw_ui_bands_paint(const DAW_UI_BAND_PAINT *paint,
                        const DAW_UI_BANDS_COLORS *bands_colors, int cols,
                        int rows, int cell_w, int ch, unsigned char *rgba);

/* the readings as shown, the screen's for each band display on it */
typedef struct {
  float level[DAW_UI_BANDS_MAX]; /* dB, held and falling; -INFINITY none */
  float gain[DAW_UI_BANDS_MAX];  /* dB its compressor puts on */
  uint32_t blocks;               /* the instance's, at the last reading */
  double still;                  /* seconds they haven't moved */
  int live;                      /* any reading yet */
} DAW_UI_BANDS_SHOWN;

/* dt seconds on: state the instance's (daw_plan_state; NULL not playing:
 * what's shown falls away), `type` its type */
void daw_ui_bands_update(DAW_UI_BANDS_SHOWN *bands_shown,
                         const DAW_DEVICE_TYPE *type, const void *state,
                         double dt);

#endif
