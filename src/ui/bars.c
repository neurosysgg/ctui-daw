#include "bars.h"

#include <math.h>
#include <string.h>

#include "engine/effects/graphiceq.h"
#include "ui/monitor.h"

/* the spectrum's scale behind: its foot to 0 dB at the bars' head */
#define FLOOR_DB (-90.0f)

int daw_ui_bars(const DAW_DEVICE *d, const DAW_PICTURE *pic, DAW_UI_BARS *out) {
  if (!d || !pic || pic->kind != DAW_PICTURE_BARS ||
      d->type != &daw_graphiceq_type || !pic->handles ||
      pic->n_band_groups != 2 || pic->n_handles % 2 ||
      pic->n_handles / 2 > DAW_UI_BARS_MAX) {
    return 0;
  }
  out->n = (int)pic->n_handles / 2;
  out->curve = d->band == 1;
  out->range = GEQ_RANGE;
  for (int k = 0; k < out->n; k++) {
    out->param[k] = pic->handles[out->curve * out->n + k];
    out->other[k] = pic->handles[(1 - out->curve) * out->n + k];
  }
  return 1;
}

const char *daw_ui_bars_name(const DAW_DEVICE *d, int c) {
  const int ms = d->params[GEQ_MODE] >= 0.5f;
  return c ? (ms ? "Side" : "Right") : (ms ? "Mid" : "Left");
}

float daw_ui_bars_hz(int k) { return 1000.0f * exp2f((float)(k - 17) / 3.0f); }

void daw_ui_bars_geo(int w, int h, int n, DAW_UI_BARS_GEO *g) {
  g->tabs = h >= 6 ? 0 : -1;
  g->axis = h >= 5 ? h - 1 : -1;
  g->plot_row = g->tabs + 1;
  g->plot_h = (g->axis >= 0 ? g->axis : h) - g->plot_row;
  /* even: 0 dB between two rows (a row spare over the frequencies) */
  g->plot_h -= g->plot_h > 1 && g->plot_h % 2;
  g->plot_h = g->plot_h < 1 ? 1 : g->plot_h;
  /* (a column clear at its right: the next group's knobs after it) */
  g->plot_col = w - 1 >= n + DAW_UI_BARS_LABEL_W ? DAW_UI_BARS_LABEL_W : 0;
  g->plot_w = w - 1 - g->plot_col;
  g->plot_w = g->plot_w > n ? n : (g->plot_w < 1 ? 1 : g->plot_w);
  g->tab_col[0] = g->plot_col;
  g->tab_w[0] = 6; /* "Right " at most, a space after */
  g->tab_col[1] = g->tab_col[0] + g->tab_w[0];
  g->tab_w[1] = 6;
}

int daw_ui_bars_col(const DAW_UI_BARS_GEO *g, int n, int k) {
  return g->plot_w >= n ? k : k * g->plot_w / n;
}

int daw_ui_bars_tab(const DAW_UI_BARS_GEO *g, int row, int col) {
  if (g->tabs < 0 || row != g->tabs) {
    return -1;
  }
  for (int c = 0; c < 2; c++) {
    if (col >= g->tab_col[c] && col < g->tab_col[c] + g->tab_w[c]) {
      return c;
    }
  }
  return -1;
}

int daw_ui_bars_eighths(float db, float range, int h) {
  float t = db / range;
  t = t < -1.0f ? -1.0f : (t > 1.0f ? 1.0f : t);
  /* the handles' scale: +-range at the top and bottom rows' middles */
  return (int)lroundf(t * (float)(h - 1) * 0.5f * 8.0f);
}

const DAW_UI_BARS_COLORS daw_ui_bars_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .spectrum = {0x24, 0x2c, 0x38},
    .grid = {0x1e, 0x22, 0x2a},
    .zero = {0x3a, 0x40, 0x4c},
    .lift = {0x30, 0x90, 0xe0},
    .cut = {0xd0, 0x60, 0x40},
    .other = {0x8a, 0x90, 0x9c},
    .focus = {0xf4, 0xf4, 0xf4},
    .off = {0x4a, 0x50, 0x5c},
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

/* dB's px down from the top of h rows of ch: the handles' scale */
static double y_of(float db, float range, int h, int ch) {
  double t = ((double)db + range) / (2.0 * range);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return (h - 0.5 - t * (h - 1)) * ch;
}

/* the band (fractional, its centre's whole) at px x of cw */
static double band_at(const DAW_UI_BARS_GEO *g, int n, double x, int cw) {
  const double c = x / cw;
  return g->plot_w >= n ? c - 0.5 : c * n / g->plot_w - 0.5;
}

void daw_ui_bars_paint(const DAW_DEVICE *d, const DAW_UI_BARS *b,
                       const DAW_UI_BARS_GEO *g, const float *bands, int focus,
                       int off, const DAW_UI_BARS_COLORS *k, int cw, int ch,
                       unsigned char *rgba) {
  const int h = g->plot_h;
  const PX p = {rgba, g->plot_w * cw, h * ch};
  const double zero = y_of(0.0f, b->range, h, ch);
  for (int x = 0; x < p.w; x++) {
    /* the spectrum: a column of px up from the foot */
    int top = p.h;
    if (bands) {
      const double kb = band_at(g, b->n, x + 0.5, cw);
      float hz = 1000.0f * exp2f((float)(kb - 17.0) / 3.0f);
      /* (the outer bands' halves past the analysis's ends: its last) */
      hz = hz < 20.0f ? 20.0f : (hz > 20000.0f ? 20000.0f : hz);
      {
        double t = (bands[daw_mon_band_at(hz)] - FLOOR_DB) / -FLOOR_DB;
        t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
        top = (int)lround(p.h - t * p.h);
      }
    }
    for (int y = 0; y < p.h; y++) {
      put(&p, x, y, y >= top ? k->spectrum : k->bg);
    }
  }
  /* the grid: every 8 dB, 0 dB brighter */
  for (int step = 0; -b->range + 8.0f * (float)step <= b->range; step++) {
    const float db = -b->range + 8.0f * (float)step;
    const int y = (int)lround(y_of(db, b->range, h, ch));
    for (int x = 0; x < p.w; x++) {
      put(&p, x, y, db == 0.0f ? k->zero : k->grid);
    }
  }
  /* the bars: from 0 dB to each band's, a px clear each side */
  for (int j = 0; j < b->n; j++) {
    const float db = d->params[b->param[j]];
    const int c = daw_ui_bars_col(g, b->n, j);
    const double y = y_of(db, b->range, h, ch);
    const unsigned char *col = j == focus ? k->focus
                               : off      ? k->off
                               : db >= 0  ? k->lift
                                          : k->cut;
    const int y0 = (int)lround(y < zero ? y : zero),
              y1 = (int)lround(y < zero ? zero : y);
    const int m = cw >= 6 ? 1 : 0;
    for (int yy = y0; yy <= y1; yy++) {
      for (int x = c * cw + m; x < (c + 1) * cw - m; x++) {
        put(&p, x, yy, col);
      }
    }
  }
  /* the other curve: a line through its bands' centres */
  double lx = -1.0, ly = 0.0;
  for (int j = 0; j < b->n; j++) {
    const double x = (daw_ui_bars_col(g, b->n, j) + 0.5) * cw,
                 y = y_of(d->params[b->other[j]], b->range, h, ch);
    if (lx >= 0.0) {
      const int n = (int)ceil(fmax(fabs(x - lx), fabs(y - ly))) + 1;
      for (int i = 0; i <= n; i++) {
        put(&p, (int)lround(lx + (x - lx) * i / n),
            (int)lround(ly + (y - ly) * i / n), off ? k->off : k->other);
      }
    }
    lx = x;
    ly = y;
  }
}
