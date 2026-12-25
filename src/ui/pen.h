#ifndef DAW_UI_PEN_H
#define DAW_UI_PEN_H

/* The device views' lines and discs anti-aliased. A line's points gathered as a
 * painter walks its curve, drawn by ctui's polyline (look/paint.h) a run at a
 * time -- a run ends where the colour changes (the next one starting at
 * its last point) or the pen lifts (a gap). Coordinates in px, a pixel's
 * centre at its whole numbers. A point on the straight line from the
 * one before the last (within DAW_UI_PEN_TOL px up or down, going right)
 * replaces the last: a ramp a px at a time is one segment. No allocation:
 * a run longer than the pen holds is drawn in pieces. pen.c is the only file
 * here over ctui. */

#define DAW_UI_PEN_MAX 512
#define DAW_UI_PEN_TOL 0.1

typedef struct {
  unsigned char *rgba; /* w x h RGBA */
  int w, h;
  float width;
  unsigned char rgb[3];
  int n;
  int straight; /* the last segment's slopes through every point it
                 * replaced, lo..hi: a next point inside them replaces
                 * its end */
  double lo, hi;
  float xy[2 * DAW_UI_PEN_MAX];
} DAW_UI_PEN;

void daw_ui_pen_begin(DAW_UI_PEN *pen, unsigned char *rgba, int w, int h,
                      double width, const unsigned char rgb[3]);
/* on to (x, y): a line from the last point, or the first point */
void daw_ui_pen_to(DAW_UI_PEN *pen, double x, double y);
/* the lines from here in rgb (the run so far drawn in the last; its last
 * point, where the next starts, the new colour's) */
void daw_ui_pen_color(DAW_UI_PEN *pen, const unsigned char rgb[3]);
/* the run so far drawn; the next point starts afresh */
void daw_ui_pen_lift(DAW_UI_PEN *pen);

/* one line, (x0, y0) to (x1, y1) */
void daw_ui_pen_line(unsigned char *rgba, int w, int h, double x0, double y0,
                     double x1, double y1, double width,
                     const unsigned char rgb[3]);

/* a disc of radius r around (x, y), hollow inside r_in (0: whole; a ring
 * between the two), anti-aliased */
void daw_ui_pen_disc(unsigned char *rgba, int w, int h, double x, double y,
                     double r, double r_in, const unsigned char rgb[3]);

#endif
