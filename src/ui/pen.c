#include "pen.h"

#include <string.h>

#include "look/paint.h"

static void draw(DAW_UI_PEN *p) {
  if (p->n > 0) {
    CTUI_LOOK_CANVAS cv = {p->rgba, p->w, p->h};
    ctui_look_paint_polyline(&cv, p->xy, p->n, p->width, NULL, p->rgb);
  }
}

void daw_ui_pen_begin(DAW_UI_PEN *p, unsigned char *rgba, int w, int h,
                      double width, const unsigned char rgb[3]) {
  p->rgba = rgba;
  p->w = w;
  p->h = h;
  p->width = (float)width;
  memcpy(p->rgb, rgb, 3);
  p->n = 0;
}

void daw_ui_pen_to(DAW_UI_PEN *p, double x, double y) {
  if (p->n == DAW_UI_PEN_MAX) { /* full: drawn, its last point kept */
    draw(p);
    p->xy[0] = p->xy[2 * p->n - 2];
    p->xy[1] = p->xy[2 * p->n - 1];
    p->n = 1;
  }
  p->xy[2 * p->n] = (float)x;
  p->xy[2 * p->n + 1] = (float)y;
  p->n++;
}

void daw_ui_pen_color(DAW_UI_PEN *p, const unsigned char rgb[3]) {
  if (memcmp(p->rgb, rgb, 3) == 0) {
    return;
  }
  if (p->n > 1) {
    draw(p);
    p->xy[0] = p->xy[2 * p->n - 2];
    p->xy[1] = p->xy[2 * p->n - 1];
    p->n = 1;
  }
  memcpy(p->rgb, rgb, 3);
}

void daw_ui_pen_lift(DAW_UI_PEN *p) {
  draw(p);
  p->n = 0;
}

void daw_ui_pen_disc(unsigned char *rgba, int w, int h, double x, double y,
                     double r, double r_in, const unsigned char rgb[3]) {
  CTUI_LOOK_CANVAS cv = {rgba, w, h};
  ctui_look_paint_disc(&cv, (float)x, (float)y, (float)r, (float)r_in, NULL,
                       rgb);
}

void daw_ui_pen_line(unsigned char *rgba, int w, int h, double x0, double y0,
                     double x1, double y1, double width,
                     const unsigned char rgb[3]) {
  DAW_UI_PEN p;
  daw_ui_pen_begin(&p, rgba, w, h, width, rgb);
  daw_ui_pen_to(&p, x0, y0);
  daw_ui_pen_to(&p, x1, y1);
  daw_ui_pen_lift(&p);
}
