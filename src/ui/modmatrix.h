#ifndef DAW_UI_MODMATRIX_H
#define DAW_UI_MODMATRIX_H

#include "engine/model.h"

/* A device's modulation matrix on the screen (device.h's
 * DAW_MOD_MATRIX: the synth's sixteen rows), Serum's way: a source's
 * handle dropped on a knob makes a row onto it, a modulated knob shows
 * the sweep its rows give it, the table lists the rows in use. No
 * drawing: the screen draws it, the suites check it. The edits change
 * the device's parameters only; the caller wraps them in a command
 * (daw_edit_touch_params first) and sends the changed ones live. */

/* row r's parameters: its source, destination, amount (indices) */
uint32_t daw_ui_mod_src(const DAW_DEVICE *device, int row);
/* whether `row` has a source (it moves something) */
int daw_ui_mod_on(const DAW_DEVICE *device, int row);

/* the rows the table shows into out (cap of them): those with a source,
 * in order, then the first without one (where a new one goes): how many */
int daw_ui_mod_shown(const DAW_DEVICE *device, int *out, int cap);

/* the rows with a source moving knob param into out: how many */
int daw_ui_mod_rows_on(const DAW_DEVICE *device, uint32_t param, int *out,
                       int cap);

/* the row from source src onto knob param, -1 none */
int daw_ui_mod_find(const DAW_DEVICE *device, int src, uint32_t param);

/* source src onto knob param: its row when there's one already (*added
 * 0), else the first row without a source set to it at `amount` (*added
 * 1); -1 when param can't be moved or every row is taken */
int daw_ui_mod_add(DAW_DEVICE *device, int src, uint32_t param, float amount,
                   int *added);

/* `row` emptied: no source, the first destination, no amount */
void daw_ui_mod_clear(DAW_DEVICE *device, int row);

/* the sweep (0..1 of its travel) the rows give knob param around its
 * travel at norm, clamped: 0 when nothing moves it */
int daw_ui_mod_range(const DAW_DEVICE *device, uint32_t param, double norm,
                     double *lo, double *hi);

/* source view `value`'s shape (device.h's sources[`value`]): `count` values
 * across, an LFO's cycle (-1..1) or the envelope's attack, decay, a held
 * sustain and release (0..1) */
void daw_ui_mod_shape(const DAW_DEVICE *device, int value, float *out,
                      int count);

/* source view v's name ("LFO 1", "Env 2": its group's) */
const char *daw_ui_mod_view_name(const DAW_DEVICE *device, int value);

#endif
