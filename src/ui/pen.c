#include "pen.h"

#include <string.h>

#include "look/paint.h"

static void draw(DAW_UI_PEN *pen) {
  if (pen->n > 0) {
    CTUI_LOOK_CANVAS look_canvas = {pen->rgba, pen->w, pen->h};
    ctui_look_paint_polyline(&look_canvas, pen->xy, pen->n, pen->width, NULL,
                             pen->rgb);
  }
}

void daw_ui_pen_begin(DAW_UI_PEN *pen, unsigned char *rgba, int w, int h,
                      double width, const unsigned char rgb[3]) {
  pen->rgba = rgba;
  pen->w = w;
  pen->h = h;
  pen->width = (float)width;
  memcpy(pen->rgb, rgb, 3);
  pen->n = 0;
  pen->straight = 0;
}

/* the slopes from (ax, ay) that pass within the tolerance of (x, y) */
static void slopes(double ax, double ay, double x, double y, double *lo,
                   double *hi) {
  *lo = (y - DAW_UI_PEN_TOL - ay) / (x - ax);
  *hi = (y + DAW_UI_PEN_TOL - ay) / (x - ax);
}

void daw_ui_pen_to(DAW_UI_PEN *pen, double x, double y) {
  if (pen->straight && x > pen->xy[2 * pen->n - 2]) {
    const double ax = pen->xy[2 * pen->n - 4];
    const double ay = pen->xy[2 * pen->n - 3];
    const double s = (y - ay) / (x - ax);

    if (s >= pen->lo && s <= pen->hi) {
      /* on the line: the end moves on */
      double lo;
      double hi;
      slopes(ax, ay, x, y, &lo, &hi);
      pen->lo = lo > pen->lo ? lo : pen->lo;
      pen->hi = hi < pen->hi ? hi : pen->hi;
      pen->xy[2 * pen->n - 2] = (float)x;
      pen->xy[2 * pen->n - 1] = (float)y;

      return;
    }
  }

  if (pen->n == DAW_UI_PEN_MAX) {
    /* full: drawn, its last point kept */
    draw(pen);
    pen->xy[0] = pen->xy[2 * pen->n - 2];
    pen->xy[1] = pen->xy[2 * pen->n - 1];
    pen->n = 1;
  }

  pen->xy[2 * pen->n] = (float)x;
  pen->xy[2 * pen->n + 1] = (float)y;
  pen->n++;
  /* a segment going right: the slopes it may go on at */
  pen->straight = pen->n >= 2 && x > pen->xy[2 * pen->n - 4];

  if (pen->straight) {
    slopes(pen->xy[2 * pen->n - 4], pen->xy[2 * pen->n - 3], x, y, &pen->lo,
           &pen->hi);
  }
}

void daw_ui_pen_color(DAW_UI_PEN *pen, const unsigned char rgb[3]) {
  if (memcmp(pen->rgb, rgb, 3) == 0) {
    return;
  }

  if (pen->n > 1) {
    draw(pen);
    pen->xy[0] = pen->xy[2 * pen->n - 2];
    pen->xy[1] = pen->xy[2 * pen->n - 1];
    pen->n = 1;
  }

  pen->straight = 0;
  memcpy(pen->rgb, rgb, 3);
}

void daw_ui_pen_lift(DAW_UI_PEN *pen) {
  draw(pen);
  pen->n = 0;
  pen->straight = 0;
}

void daw_ui_pen_disc(unsigned char *rgba, int w, int h, double x, double y,
                     double r, double r_in, const unsigned char rgb[3]) {
  CTUI_LOOK_CANVAS look_canvas = {rgba, w, h};
  ctui_look_paint_disc(&look_canvas, (float)x, (float)y, (float)r, (float)r_in,
                       NULL, rgb);
}

void daw_ui_pen_line(unsigned char *rgba, int w, int h, double x0, double y0,
                     double x1, double y1, double width,
                     const unsigned char rgb[3]) {
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, rgba, w, h, width, rgb);
  daw_ui_pen_to(&pen, x0, y0);
  daw_ui_pen_to(&pen, x1, y1);
  daw_ui_pen_lift(&pen);
}
