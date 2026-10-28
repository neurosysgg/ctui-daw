#ifndef DAW_UI_IRVIEW_H
#define DAW_UI_IRVIEW_H

#include <stddef.h>

#include "engine/model.h"

/* A convolver's response as its panel draws it (d12): the file's level
 * across what's kept of it -- start to end, reversed, its attack and
 * decay applied, as engine/effects/convolver.c makes it -- in dots columns of
 * 0..1 (-60 .. 0 dB of the loudest), and what to call it. No drawing
 * here: the screen draws it, the suites check it. */

/* the device's response's levels into y (dots of them); 0 if it has none
 * (no file, or one that didn't load) */
int daw_ui_ir_levels(const DAW_DEVICE *d, float *y, int dots);

/* its file's name without the folder or the extension ("Large Hall"),
 * and "4.5s TS" (mono, st: stereo, TS: true stereo) as kept, size and
 * the cut applied */
void daw_ui_ir_name(const DAW_DEVICE *d, char *name, size_t cap);
void daw_ui_ir_what(const DAW_DEVICE *d, char *what, size_t cap);

#endif
