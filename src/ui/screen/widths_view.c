/* A stereo imager's bands on its panel (ui/widths.h): its splits ▼ on a
 * row over the bands with a ┊ line down, each band's width a bar from the
 * middle in block eighths (up lit: widened; down in the warning's colour:
 * narrowed) with ◆ at its height; the widths in figures over it (the
 * focused split's frequency instead), the frequencies under it. The
 * handles are the layout's slots (DAW_UI_SLOT_HANDLE), the focused one
 * selected. Under kitty the bands are an image (ui/widths.h's paint: to
 * the pixel), as the band display's. */

#include "screen_internal.h"

#include "ui/widths.h"

/* the eighths of a cell a bar fills from a cell's foot, and from its head */
static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇"};
static const char *const UPPER[] = {" ", "▔", "▔", "▀", "▀", "▀", "▀", "█"};

/* d's slot (the one longest unseen reused) */
static int slot(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->widths_tick;
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->widths[i].id == d->id) {
      at = i;
      break;
    }
    old = s->widths[i].seen < s->widths[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    char name[32];
    snprintf(name, sizeof name, "widths-%d", at);
    daw_screen_img_drop(&s->widths[at].img, name);
    memset(&s->widths[at], 0, sizeof s->widths[at]);
    s->widths[at].id = d->id;
  }
  s->widths[at].seen = tick;
  return at;
}

void daw_screen_widths_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "widths-%d", i);
    daw_screen_img_drop(&s->widths[i].img, name);
  }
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

/* the bands in cells */
static void cells(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d,
                  const DAW_UI_WIDTHS *wd, const DAW_UI_WIDTHS_GEO *g,
                  int focus, int row, int col, int off) {
  const int r0 = row + g->plot_row, x0 = col + g->plot_col;
  const int h = g->plot_h, up_h = h / 2, down_h = h - up_h;
  int a[IM_BANDS] = {0}, b[IM_BANDS] = {0};
  for (int band = 0; band < wd->n; band++) {
    daw_ui_widths_band(d, wd, band, g->plot_w, &a[band], &b[band]);
  }
  for (int band = 0; band < wd->n; band++) {
    const float v = d->params[wd->width[band]];
    const CTUI_CELL *st = off ? &s->dim : v >= 0.0f ? &s->accent : &s->warn;
    /* in eighths from the middle: up over up_h rows, down over down_h */
    const int e =
        (int)lround(fabs((double)v) / 100.0 * (v >= 0.0f ? up_h : down_h) * 8);
    const int from = b[band] > a[band] ? a[band] + 1 : a[band],
              to = b[band] > a[band] + 1 ? b[band] - 1 : b[band];
    for (int x = from; x <= to; x++) {
      for (int y = 0; y < (v >= 0.0f ? up_h : down_h); y++) {
        const int left = e - 8 * y;
        if (left <= 0) {
          break;
        }
        if (v >= 0.0f) {
          daw_screen_area_text(s, c, r0 + up_h - 1 - y, x0 + x,
                               left >= 8 ? "█" : LOWER[left], 1, st, 0);
        } else {
          daw_screen_area_text(s, c, r0 + up_h + y, x0 + x,
                               left >= 8 ? "█" : UPPER[left], 1, st, 0);
        }
      }
    }
    /* its handle's mark at its height in its middle */
    const double t = ((double)v + 100.0) / 200.0;
    const int y = (int)lround((t < 0.0 ? 0.0 : t > 1.0 ? 1.0 : t) * (h - 1));
    daw_screen_area_text(s, c, r0 + h - 1 - y, x0 + (a[band] + b[band]) / 2,
                         "◆", 1,
                         focus == IM_BANDS - 1 + band ? &s->sel
                         : off                        ? &s->dim
                                                      : &s->text,
                         0);
  }
  /* the splits: ┊ down the bands */
  for (int k = 0; k < wd->n - 1; k++) {
    for (int y = 0; y < h; y++) {
      daw_screen_area_text(s, c, r0 + y, x0 + a[k + 1], "┊", 1, &s->dim, 0);
    }
  }
}

void daw_screen_widths_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel,
                               int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_WIDTHS wd;
  if (!daw_ui_widths(d, &d->type->pictures[p->views[k].pic], &wd)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_WIDTHS_GEO g;
  daw_ui_widths_geo(p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int at = slot(s, d);
  /* the focused handle, by its index in the picture's */
  int focus = -1;
  for (int j = 0; j < 2 * IM_BANDS - 1; j++) {
    const uint32_t param =
        j < IM_BANDS - 1 ? wd.split[j] : wd.width[j - (IM_BANDS - 1)];
    const int i = slot_of(s, panel, param);
    focus = i >= 0 && i == s->focus ? j : focus;
  }
  /* the bands: an image, or cells */
  const int r0 = row + g.plot_row, x0 = col + g.plot_col;
  DAW_SCREEN_BAND_IMG *im = &s->widths[at].img;
  int cw, ch, drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(s, im, r0, x0, g.plot_w, g.plot_h, &cw, &ch);
  if (px) {
    daw_ui_widths_paint(d, &wd, focus, off, &daw_ui_widths_colors, g.plot_w,
                        g.plot_h, cw, ch, px);
    char name[32];
    snprintf(name, sizeof name, "widths-%d", at);
    drawn = daw_screen_img_put(s, c, im, name, r0, x0, g.plot_w, g.plot_h);
  }
  if (!drawn) {
    cells(s, c, d, &wd, &g, focus, row, col, off);
  }
  /* the splits' marks on their row */
  for (int j = 0; j < wd.n - 1; j++) {
    const int x =
        (int)lround(daw_ui_widths_x(d->params[wd.split[j]], g.plot_w));
    daw_screen_area_text(s, c, row + g.xover, x0 + x, "▼", 1,
                         focus == j ? &s->sel
                         : off      ? &s->dim
                                    : &s->accent,
                         0);
  }
  /* the widths, each over its band (the focused split's frequency instead
   * of the figures) */
  if (g.figures >= 0) {
    if (focus >= 0 && focus < IM_BANDS - 1) {
      char f[24];
      const float hz = d->params[wd.split[focus]];
      snprintf(f, sizeof f, hz >= 1000.0f ? "▼%.2f kHz" : "▼%.0f Hz",
               (double)(hz >= 1000.0f ? hz / 1000.0f : hz));
      const int n = (int)strlen(f) - 2;
      daw_screen_area_text(s, c, row + g.figures, x0, f, n, &s->sel, 0);
    } else {
      for (int band = 0; band < wd.n; band++) {
        int a0, a1;
        daw_ui_widths_band(d, &wd, band, g.plot_w, &a0, &a1);
        char f[16];
        snprintf(f, sizeof f, "%+.0f", (double)d->params[wd.width[band]]);
        const int n = (int)strlen(f);
        if (n > a1 - a0 + 1) {
          continue;
        }
        daw_screen_area_text(
            s, c, row + g.figures, x0 + (a0 + a1 + 1 - n) / 2, f, n,
            focus == IM_BANDS - 1 + band ? &s->sel : &s->dim, 0);
      }
    }
  }
  if (g.axis < 0) {
    return;
  }
  /* the frequencies that fit */
  static const struct {
    float hz;
    const char *name;
  } F[] = {{100.0f, "100"}, {1000.0f, "1k"}, {10000.0f, "10k"}};
  for (int j = 0; j < 3; j++) {
    const int n = (int)strlen(F[j].name);
    const int x = (int)lround(daw_ui_widths_x(F[j].hz, g.plot_w)) - n / 2;
    if (x >= 0 && x + n <= g.plot_w) {
      daw_screen_area_text(s, c, row + g.axis, x0 + x, F[j].name, n, &s->dim,
                           0);
    }
  }
}
