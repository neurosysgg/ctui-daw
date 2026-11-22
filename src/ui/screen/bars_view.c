/* A graphic EQ's bars on its panel (ui/bars.h): its curves' tabs over
 * them (the shown one lit, the focused band's figures at the row's end),
 * the shown curve's bands as bars up or down from 0 dB -- a lift in the
 * accent, a cut in the warning's colour, the focused band selected --, the
 * other curve's bands dim dots behind, the output's spectrum behind those
 * (its tap, watched while drawn, as the Parametric EQ's), the dB figures
 * before them and the frequencies under them. The bands are the layout's
 * handle slots (.draw: a drag across them draws the curve). Under kitty
 * the bars are an image (ui/bars.h's paint: to the pixel). */

#include "screen_internal.h"

#include "engine/effects/graphiceq.h"
#include "ui/bars.h"

/* the eighths of a cell a bar fills from a cell's foot, and from its head */
static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇"};
static const char *const UPPER[] = {" ", "▔", "▔", "▔", "▀", "▀", "▀", "▀"};

/* d's slot (the one longest unseen reused) */
static int bars_slot(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->bars_tick;
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->bars[i].id == d->id) {
      at = i;
      break;
    }
    old = s->bars[i].seen < s->bars[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    char name[32];
    snprintf(name, sizeof name, "bars-%d", at);
    daw_screen_img_drop(&s->bars[at].img, name);
    daw_mon_view_free(s->bars[at].spectrum);
    s->bars[at].spectrum = daw_mon_view_new(&daw_mon_spectrum_type);
    s->bars[at].id = d->id;
    s->bars[at].last_ms = daw_screen_now_ms();
  }
  s->bars[at].seen = tick;
  return at;
}

void daw_screen_bars_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "bars-%d", i);
    daw_screen_img_drop(&s->bars[i].img, name);
    daw_mon_view_free(s->bars[i].spectrum);
    s->bars[i].spectrum = NULL;
  }
}

/* slot's spectrum on: the instance's tap watched for half a second more
 * and read (none playing: silence, what's shown falling away); its bands,
 * NULL none */
static const float *spectrum(SCREEN *s, int slot, const DAW_DEVICE *d,
                             uint32_t rate) {
  DAW_MON_VIEW *v = s->bars[slot].spectrum;
  if (!v) {
    return NULL;
  }
  const long long now = daw_screen_now_ms();
  double dt = (double)(now - s->bars[slot].last_ms) / 1000.0;
  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  s->bars[slot].last_ms = now;
  const void *st = d->bypass ? NULL : daw_screen_instance(s, d);
  static float x[2 * DAW_MON_TAP_FRAMES];
  if (st) {
    DAW_MON_TAP *tap = daw_graphiceq_tap(st);
    daw_mon_tap_watch(tap, rate / 2);
    daw_mon_tap_read(tap, x, DAW_MON_TAP_FRAMES);
  }
  daw_mon_view_feed(v, st ? x : NULL, DAW_MON_TAP_FRAMES, rate, dt);
  return daw_mon_view_bands(v);
}

/* the picture k of panel's geometry and bars, 0 none */
static int bars_of(const SCREEN *s, int panel, int k, DAW_UI_BARS *b,
                   DAW_UI_BARS_GEO *g) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  if (!d || k < 0 || k >= p->n_views || p->views[k].pic < 0 ||
      !daw_ui_bars(d, &d->type->pictures[p->views[k].pic], b)) {
    return 0;
  }
  daw_ui_bars_geo(p->views[k].w, p->views[k].h, b->n, g);
  return 1;
}

int daw_screen_bars_click(SCREEN *s, int panel, int pic, int row, int col) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  for (int k = 0; k < p->n_views; k++) {
    DAW_UI_BARS b;
    DAW_UI_BARS_GEO g;
    if (p->views[k].pic != pic || !bars_of(s, panel, k, &b, &g)) {
      continue;
    }
    const int c =
        daw_ui_bars_tab(&g, row - p->views[k].row, col - p->views[k].col);
    if (c >= 0) {
      /* (the focus off its bands: a focused one would pick its curve back) */
      p->dev->band = c;
      s->focus = -1;
    }
    return 1;
  }
  return 0;
}

/* the panel's slot for param, -1 none */
static int slot_of(const SCREEN *s, int panel, uint32_t param) {
  for (int i = 0; i < s->lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &s->lo.slot[i];
    if (sl->panel == panel && sl->kind == DAW_UI_SLOT_HANDLE &&
        sl->param == param) {
      return i;
    }
  }
  return -1;
}

/* the bars in cells: the spectrum, the other curve, the shown one */
static void cells(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d,
                  const DAW_UI_BARS *b, const DAW_UI_BARS_GEO *g,
                  const float *bands, int focus, int r0, int x0, int off) {
  const int h = g->plot_h, half = h / 2;
  if (bands && h <= 64) {
    for (int k = 0; k < b->n; k++) {
      const float hz = daw_ui_bars_hz(k);
      const float lv =
          bands[daw_mon_band_at(hz < 20.0f ? 20.0f : (hz > 2e4f ? 2e4f : hz))];
      double t = (lv + 90.0) / 90.0;
      t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
      const int e = (int)lround(t * h * 8);
      for (int y = 0; y < h; y++) {
        const int left = e - 8 * (h - 1 - y);
        if (left > 0) {
          daw_screen_area_text(s, c, r0 + y, x0 + daw_ui_bars_col(g, b->n, k),
                               left >= 8 ? "█" : LOWER[left], 1, &s->spec, 0);
        }
      }
    }
  }
  for (int k = 0; k < b->n; k++) {
    const int x = x0 + daw_ui_bars_col(g, b->n, k);
    /* the other curve's band: a dot at its row */
    const double up =
        (d->params[b->other[k]] + b->range) / (2.0 * b->range) * (h - 1);
    daw_screen_area_text(s, c, r0 + h - 1 - (int)lround(up), x, "•", 1, &s->dim,
                         0);
    const float db = d->params[b->param[k]];
    const int e = daw_ui_bars_eighths(db, b->range, h);
    const CTUI_CELL *st = k == focus ? &s->sel
                          : off      ? &s->dim
                          : e >= 0   ? &s->accent
                                     : &s->warn;
    if (e == 0) {
      daw_screen_area_text(s, c, r0 + half - 1, x, "▁", 1,
                           k == focus ? &s->sel : &s->dim, 0);
    }
    for (int i = 0; e > 0 && i < half && e - 8 * i > 0; i++) {
      const int left = e - 8 * i;
      daw_screen_area_text(s, c, r0 + half - 1 - i, x,
                           left >= 8 ? "█" : LOWER[left], 1, st, 0);
    }
    for (int i = 0; e < 0 && i < h - half && -e - 8 * i > 0; i++) {
      const int left = -e - 8 * i;
      daw_screen_area_text(s, c, r0 + half + i, x,
                           left >= 8 ? "█" : UPPER[left], 1, st, 0);
    }
  }
}

void daw_screen_bars_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_BARS b;
  DAW_UI_BARS_GEO g;
  if (!bars_of(s, panel, k, &b, &g)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int r0 = row + g.plot_row, x0 = col + g.plot_col;
  int focus = -1;
  for (int j = 0; j < b.n; j++) {
    const int i = slot_of(s, panel, b.param[j]);
    focus = i >= 0 && i == s->focus ? j : focus;
  }
  const int slot = bars_slot(s, d);
  const float *bands = spectrum(s, slot, d, s->p->rate);
  DAW_SCREEN_BAND_IMG *im = &s->bars[slot].img;
  int cw, ch, drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(s, im, r0, x0, g.plot_w, g.plot_h, &cw, &ch);
  if (px) {
    daw_ui_bars_paint(d, &b, &g, bands, focus, off, &daw_ui_bars_colors, cw, ch,
                      px);
    char name[32];
    snprintf(name, sizeof name, "bars-%d", slot);
    drawn = daw_screen_img_put(s, c, im, name, r0, x0, g.plot_w, g.plot_h);
  }
  if (!drawn) {
    cells(s, c, d, &b, &g, bands, focus, r0, x0, off);
  }
  /* the dB figures: the top, 0 dB (the row over it), the foot */
  if (g.plot_col > 0) {
    char top[8], foot[8];
    snprintf(top, sizeof top, "+%d", (int)b.range);
    snprintf(foot, sizeof foot, "-%d", (int)b.range);
    daw_screen_area_text(s, c, r0, col, top, DAW_UI_BARS_LABEL_W - 1, &s->dim,
                         0);
    daw_screen_area_text(s, c, r0 + g.plot_h / 2 - (g.plot_h > 2), col, "0",
                         DAW_UI_BARS_LABEL_W - 1, &s->dim, 0);
    daw_screen_area_text(s, c, r0 + g.plot_h - 1, col, foot,
                         DAW_UI_BARS_LABEL_W - 1, &s->dim, 0);
  }
  /* the tabs, the focused band's figures */
  if (g.tabs >= 0) {
    for (int cv = 0; cv < 2; cv++) {
      daw_screen_area_text(
          s, c, row + g.tabs, col + g.tab_col[cv], daw_ui_bars_name(d, cv),
          g.tab_w[cv] - 1,
          cv == b.curve ? (off ? &s->text : &s->accent) : &s->dim, 0);
    }
    if (focus >= 0) {
      char v[32], fig[64];
      daw_screen_param_text(s, d, b.param[focus], d->params[b.param[focus]], v,
                            sizeof v);
      snprintf(fig, sizeof fig, "%s  %s",
               d->type->params[b.param[focus]].short_name, v);
      const int n = (int)strlen(fig), end = g.plot_col + g.plot_w;
      if (g.tab_col[1] + g.tab_w[1] + n <= end) {
        daw_screen_area_text(s, c, row + g.tabs, col + end - n, fig, n, &s->sel,
                             0);
      }
    }
  }
  if (g.axis < 0) {
    return;
  }
  /* the frequencies: 20, 100, 1k, 10k under their bands */
  static const struct {
    int band;
    const char *s;
  } TICKS[] = {{0, "20"}, {7, "100"}, {17, "1k"}, {27, "10k"}};
  daw_screen_area_text(s, c, row + g.axis, col, "Hz", g.plot_col, &s->dim, 0);
  int free = 0;
  for (size_t i = 0; i < sizeof TICKS / sizeof *TICKS; i++) {
    const int n = (int)strlen(TICKS[i].s);
    int x = daw_ui_bars_col(&g, b.n, TICKS[i].band);
    x = x < free ? free : x;
    if (x + n <= g.plot_w) {
      daw_screen_area_text(s, c, row + g.axis, x0 + x, TICKS[i].s, n, &s->dim,
                           0);
    }
    free = x + n + 1;
  }
}
