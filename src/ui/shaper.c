#include "shaper.h"

#include <math.h>
#include <string.h>

#include "bands.h"
#include "engine/effects/effects.h"
#include "pen.h"

/* how fast a level shown falls, and how long readings may stand before
 * they're taken for none (the band display's) */
#define FALL_DB_S 24.0f
#define STILL_S 0.25

int daw_ui_shaper(const DAW_DEVICE *d, const DAW_PICTURE *pic,
                  DAW_UI_SHAPER *out) {
  if (!d || !pic || pic->kind != DAW_PICTURE_SHAPER ||
      d->type != &daw_saturator_type || !pic->handles || pic->n_handles != 2) {
    return 0;
  }
  out->drive = pic->handles[0];
  out->bias = pic->handles[1];
  return 1;
}

void daw_ui_shaper_geo(int w, int h, DAW_UI_SHAPER_GEO *g) {
  g->axis = h >= 5 ? h - 1 : -1;
  g->figures = h >= 7 ? 0 : -1;
  g->plot_row = g->figures + 1;
  g->plot_h = (g->axis >= 0 ? g->axis : h) - g->plot_row;
  g->plot_h = g->plot_h < 1 ? 1 : g->plot_h;
  g->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  g->plot_w = w - 1 < 2 ? 2 : w - 1;
}

float daw_ui_shaper_out(const DAW_DEVICE *d, float in, int c) {
  return daw_saturator_curve(d->params, in, c);
}

double daw_ui_shaper_at(float v, int n) {
  double t = ((double)v + 1.0) / 2.0;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (n - 1);
}

const char *daw_ui_shaper_curve_name(const DAW_DEVICE *d) {
  const DAW_PARAM_INFO *ci = &d->type->params[SAT_CURVE];
  const int kind = (int)d->params[SAT_CURVE];
  return ci->labels && kind >= 0 && kind <= (int)ci->max ? ci->labels[kind]
                                                         : "";
}

int daw_ui_shaper_spread(const DAW_DEVICE *d) {
  return d->params[SAT_SPREAD] != 0.0f;
}

/* the sample at a place across n cells (a cell's middle its whole number) */
static float in_at(double x, int n) {
  return (float)(n > 1 ? 2.0 * x / (n - 1) - 1.0 : 0.0);
}

/* a braille cell's dot (dx 0..1 across, dy 0..3 down) */
static uint32_t dot(int dx, int dy) {
  static const uint32_t BITS[2][4] = {{0x01, 0x02, 0x04, 0x40},
                                      {0x08, 0x10, 0x20, 0x80}};
  return BITS[dx][dy];
}

void daw_ui_shaper_braille(const DAW_DEVICE *d, int c, int w, int h,
                           uint32_t *cells) {
  memset(cells, 0, (size_t)w * (size_t)h * sizeof *cells);
  int last = -1;
  for (int j = 0; j < 2 * w; j++) {
    const float in = in_at((j + 0.5) / 2.0 - 0.5, w);
    const float out = c < 0 ? in : daw_ui_shaper_out(d, in, c);
    const double up = isfinite(out) ? daw_ui_shaper_at(out, h) : 0.0;
    /* a cell's middle is its whole number: from the top, in dots */
    int k = (int)floor((h - 0.5 - up) * 4.0);
    k = k < 0 ? 0 : (k > 4 * h - 1 ? 4 * h - 1 : k);
    /* down or up to the last column's: the line unbroken */
    int a = last < 0 ? k : (last < k ? last + 1 : k),
        b = last < 0 ? k : (last > k ? last - 1 : k);
    a = a > k ? k : a;
    b = b < k ? k : b;
    for (int y = a; y <= b; y++) {
      cells[(size_t)(y / 4) * (size_t)w + (size_t)(j / 2)] |= dot(j % 2, y % 4);
    }
    last = k;
  }
  for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
    cells[i] = cells[i] ? 0x2800 + cells[i] : 0;
  }
}

static float db_of(float gain) {
  return gain > 0.0f ? 20.0f * log10f(gain) : -INFINITY;
}

void daw_ui_shaper_update(DAW_UI_SHAPER_SHOWN *v, const void *state,
                          double dt) {
  DAW_SAT_READING r = {0.0f, v->blocks};
  if (state) {
    daw_saturator_read(state, &r);
  }
  const int moved = state && (!v->live || r.blocks != v->blocks);
  v->still = moved ? 0.0 : v->still + dt;
  v->blocks = r.blocks;
  const int fresh = state && v->still < STILL_S;
  const float fall = (float)(FALL_DB_S * dt);
  const float now = fresh ? db_of(r.level) : -INFINITY;
  const float held = v->live ? v->level - fall : -INFINITY;
  v->level = now > held ? now : held;
  if (v->level < -90.0f) {
    v->level = -INFINITY;
  }
  v->live = 1;
}

float daw_ui_shaper_peak(const DAW_UI_SHAPER_SHOWN *v) {
  if (!v || !isfinite(v->level)) {
    return 0.0f;
  }
  const float p = powf(10.0f, v->level / 20.0f);
  return p > 1.0f ? 1.0f : p;
}

const DAW_UI_SHAPER_COLORS daw_ui_shaper_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .dry = {0x3a, 0x40, 0x4c},
    .line = {0xc8, 0xd0, 0xdc},
    .right = {0x68, 0x70, 0x80},
    .swept = {0x16, 0x1e, 0x1a},
    .handle = {0x30, 0x90, 0xe0},
    .focus = {0xf4, 0xf4, 0xf4},
};

typedef struct {
  unsigned char *rgba;
  int w, h; /* px */
} PX;

static void put(const PX *p, int x, int y, const unsigned char c[3]) {
  if (x >= 0 && x < p->w && y >= 0 && y < p->h) {
    unsigned char *o = p->rgba + 4 * ((size_t)y * (size_t)p->w + (size_t)x);
    o[0] = c[0];
    o[1] = c[1];
    o[2] = c[2];
    o[3] = 0xff;
  }
}

/* a line from (x0, y0) to (x1, y1), lw px thick */
static void line(const PX *p, double x0, double y0, double x1, double y1,
                 int lw, const unsigned char c[3]) {
  const double dx = x1 - x0, dy = y1 - y0;
  const int n = (int)ceil(fmax(fabs(dx), fabs(dy))) + 1;
  for (int i = 0; i <= n; i++) {
    const double x = x0 + dx * i / n, y = y0 + dy * i / n;
    for (int a = 0; a < lw; a++) {
      for (int b = 0; b < lw; b++) {
        put(p, (int)floor(x - lw / 2.0 + a + 0.5),
            (int)floor(y - lw / 2.0 + b + 0.5), c);
      }
    }
  }
}

/* channel c's curve a point a px across, anti-aliased; only the px whose
 * input is within +-lim (all: 2) */
static void curve(const PX *p, const DAW_DEVICE *d, int c, int w, int h, int cw,
                  int ch, int lw, float lim, const unsigned char col[3]) {
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, p->rgba, p->w, p->h, lw, col);
  for (int x = 0; x < p->w; x++) {
    const float in = in_at((x + 0.5) / cw - 0.5, w);
    const float out = daw_ui_shaper_out(d, in, c);
    const double y =
        (h - 0.5 - (isfinite(out) ? daw_ui_shaper_at(out, h) : 0.0)) * ch;
    if (fabsf(in) <= lim) {
      daw_ui_pen_to(&pen, x, y);
    } else {
      daw_ui_pen_lift(&pen);
    }
  }
  daw_ui_pen_lift(&pen);
}

void daw_ui_shaper_paint(const DAW_DEVICE *d, const DAW_UI_SHAPER *sh,
                         const DAW_UI_SHAPER_SHOWN *v, int focus, int off,
                         const DAW_UI_SHAPER_COLORS *k, int w, int h, int cw,
                         int ch, unsigned char *rgba) {
  const PX p = {rgba, w * cw, h * ch};
#define PX_X(s) ((daw_ui_shaper_at((s), w) + 0.5) * cw)
#define PX_Y(s) ((h - 0.5 - daw_ui_shaper_at((s), h)) * ch)
  /* the stretch the input sweeps: its columns tinted */
  const float peak = off ? 0.0f : daw_ui_shaper_peak(v);
  const double sx0 = PX_X(-peak), sx1 = PX_X(peak);
  for (int y = 0; y < p.h; y++) {
    for (int x = 0; x < p.w; x++) {
      const int in = peak > 0.0f && x + 0.5 >= sx0 && x + 0.5 <= sx1;
      put(&p, x, y, in ? k->swept : k->bg);
    }
  }
  /* the grid: 0 and +-0.5, both ways */
  for (int i = -1; i <= 1; i++) {
    const int gx = (int)lround(PX_X(0.5f * (float)i)),
              gy = (int)lround(PX_Y(0.5f * (float)i));
    for (int y = 0; y < p.h; y++) {
      put(&p, gx, y, k->grid);
    }
    for (int x = 0; x < p.w; x++) {
      put(&p, x, gy, k->grid);
    }
  }
  daw_ui_pen_line(rgba, p.w, p.h, PX_X(-1.0f), PX_Y(-1.0f), PX_X(1.0f),
                  PX_Y(1.0f), 1.0, k->dry);
  const int lw = cw >= 8 ? 2 : 1;
  if (daw_ui_shaper_spread(d)) {
    curve(&p, d, 1, w, h, cw, ch, lw, 2.0f, off ? k->dry : k->right);
  }
  curve(&p, d, 0, w, h, cw, ch, lw, 2.0f, off ? k->dry : k->line);
  if (peak > 0.0f) {
    const unsigned char *zc =
        daw_ui_bands_colors.zone[daw_ui_bands_zone(v->level)];
    curve(&p, d, 0, w, h, cw, ch, lw + 1, peak, zc);
  }
  /* the bias: a line down with a triangle at its head; the drive a
   * triangle at the plot's end, a tick across from it */
  const int th = ch / 2 > 2 ? ch / 2 : 2;
  const unsigned char *bc = focus == 1 ? k->focus : off ? k->dry : k->handle;
  const double bx = PX_X(d->params[sh->bias]);
  for (int y = 0; y < p.h; y += 2) {
    put(&p, (int)lround(bx), y, bc);
  }
  for (int t = 0; t < th; t++) {
    const int half = (th - t) * cw / (2 * th) + 1;
    for (int dx = -half; dx <= half; dx++) {
      put(&p, (int)lround(bx) + dx, t, bc);
    }
  }
  const unsigned char *dc = focus == 0 ? k->focus : off ? k->dry : k->handle;
  double t = ((double)d->params[sh->drive] - DAW_UI_SHAPER_LO_DB) /
             ((double)DAW_UI_SHAPER_HI_DB - DAW_UI_SHAPER_LO_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  const double dy = (h - 0.5 - t * (h - 1)) * ch;
  line(&p, p.w - cw, dy, p.w - 1, dy, 1, dc);
  for (int tt = 0; tt < th; tt++) {
    const int half = (th - tt) * ch / (3 * th) + 1;
    for (int ddy = -half; ddy <= half; ddy++) {
      put(&p, p.w - 1 - tt, (int)lround(dy) + ddy, dc);
    }
  }
#undef PX_X
#undef PX_Y
}
