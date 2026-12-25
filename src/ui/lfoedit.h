#ifndef DAW_UI_LFOEDIT_H
#define DAW_UI_LFOEDIT_H

#include "engine/model.h"

/* An LFO's drawn shape (device.h's DAW_MOD_MATRIX sources[v] with
 * points: the synth's "custom"; or a rack's modulator v, an LFO, d13:
 * its shape "drawn"), edited as an automation lane is -- points
 * across one cycle (x 0..1), each a value (-1..1) and the curve of the
 * segment after it, the last's running into the first a cycle on; two at
 * one x a jump. The points are the device's parameters, kept sorted by x.
 * No drawing: the screen draws it, the suites check it. The edits change
 * the parameters only; the caller wraps them in a command (the device's
 * parameters touched first) and sends the changed ones live. */

#define DAW_UI_LFO_GRID 16 /* a cycle's grid steps */

/* source view `value` of `device` can be drawn by points */
int daw_ui_lfo_has(const DAW_DEVICE *device, int value);
/* it plays its points now (its shape the drawn one) */
int daw_ui_lfo_custom(const DAW_DEVICE *device, int value);
int daw_ui_lfo_n(const DAW_DEVICE *device, int value);
/* its shape parameter (the list, the drawn one in it) */
uint32_t daw_ui_lfo_shape(const DAW_DEVICE *device, int value);
int daw_ui_lfo_max(const DAW_DEVICE *device);
/* point i's x, y and curve */
void daw_ui_lfo_point(const DAW_DEVICE *device, int value, int i, float *x,
                      float *y, float *curve);
/* its value at x (0..1 of a cycle) as it plays: the list's shape, or its
 * points' */
float daw_ui_lfo_at(const DAW_DEVICE *device, int value, double x);

/* --- edits ---------------------------------------------------------------- */

/* the shape the drawn one: without points, the list's shape it had made
 * them first (daw_ui_lfo_from_shape); whether anything changed */
int daw_ui_lfo_make_custom(DAW_DEVICE *device, int value);
/* the points of a list shape (its value in the shape's list: sine,
 * triangle, saw up, saw down, square, random's steps), replacing them */
void daw_ui_lfo_from_shape(DAW_DEVICE *device, int value, int shape);
void daw_ui_lfo_clear(DAW_DEVICE *device, int value);
/* a point at x, y (clamped), after any already at x: its index, -1 full */
int daw_ui_lfo_insert(DAW_DEVICE *device, int value, float x, float y);
void daw_ui_lfo_remove(DAW_DEVICE *device, int value, int i);
/* point i to x, y: x kept between its neighbours' (never passing one),
 * both in range */
void daw_ui_lfo_move(DAW_DEVICE *device, int value, int i, float x, float y);
/* the segment after point i bent to curve (-1..1) */
void daw_ui_lfo_curve(DAW_DEVICE *device, int value, int i, float curve);

/* --- where ---------------------------------------------------------------- */

/* the point nearest x within `tolerance` (of a cycle), -1 none (of two at one
 * x: the later) */
int daw_ui_lfo_near(const DAW_DEVICE *device, int value, double x,
                    double tolerance);
/* the point the segment over x starts at (before the first: the last),
 * -1 none */
int daw_ui_lfo_segment(const DAW_DEVICE *device, int value, double x);
/* x on a grid of steps a cycle (0..1, rounded to the nearest) */
double daw_ui_lfo_snap(double x, int steps);

#endif
