#ifndef DAW_UI_STEPS_H
#define DAW_UI_STEPS_H

#include <stdint.h>

#include "engine/device.h"
#include "engine/midifx/midifx.h"
#include "engine/model.h"

/* An arpeggiator's pattern (device.h's DAW_PICTURE_STEPS;
 * daw.arpeggiator): what it plays of a Cmaj7 held for two bars at 120 BPM
 * (the engine's daw_arp_pattern: its own code), as a piano roll -- its
 * notes as bars at their pitches, their lengths the gate, brighter the
 * louder --, the pitches it reaches fitted to the rows (an octave at
 * least). No handles: its knobs set it. Here what the screen shares; the
 * drawing is src/ui/screen/steps_view.c's. */

#define DAW_UI_STEPS_BEATS 8.0
#define DAW_UI_STEPS_MAX 256

/* d's pattern, kept: worked out again only when its parameters or the
 * rate change. The screen's for each one on it */
typedef struct {
  float params[32];
  uint32_t rate;
  int valid;
  size_t n;
  int lo, hi; /* the pitches the rows show, lo .. hi */
  DAW_ARP_STEP step[DAW_UI_STEPS_MAX];
} DAW_UI_STEPS;
const DAW_UI_STEPS *daw_ui_steps(DAW_UI_STEPS *steps, const DAW_DEVICE *device,
                                 uint32_t rate);

/* the steps `picture` of d's type; 0 when it isn't one */
int daw_ui_steps_is(const DAW_DEVICE *device, const DAW_PICTURE *picture);

/* where the parts sit in a picture w x h cells: the figures' row (-1
 * none), the roll's rows and columns, the bars' row (-1 none) */
typedef struct {
  int figures;
  int plot_row, plot_h, plot_col, plot_w;
  int axis;
} DAW_UI_STEPS_GEO;
void daw_ui_steps_geo(int w, int h, DAW_UI_STEPS_GEO *steps_geo);

/* a beat's place across `count` cells (0 its left edge, `count` the right's); a
 * pitch's row-halves up from the foot of h rows (0 the lowest half) */
double daw_ui_steps_x(double beat, int count);
int daw_ui_steps_half(const DAW_UI_STEPS *steps, int pitch, int h);

/* what it's painted in: the well, a beat's line, a bar's, a C's row, a
 * note at full velocity (at none: the well) */
typedef struct {
  unsigned char bg[3], beat[3], bar[3], octave[3], note[3];
} DAW_UI_STEPS_COLORS;
/* the palette's (palette.c: made again when it changes) */
extern DAW_UI_STEPS_COLORS daw_ui_steps_colors;

/* the roll w x h cells of `cell_w` x ch px into rgba (every pixel written,
 * opaque); off: grey */
void daw_ui_steps_paint(const DAW_UI_STEPS *steps, int off,
                        const DAW_UI_STEPS_COLORS *steps_colors, int w, int h,
                        int cell_w, int ch, unsigned char *rgba);

#endif
