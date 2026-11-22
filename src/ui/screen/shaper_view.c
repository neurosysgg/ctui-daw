/* A saturator's curve on its panel (ui/shaper.h): a sample out against in,
 * -1 .. 1 both ways, in braille -- the dry line dim under it, the right's
 * curve dim beside it when a spread parts them --, the stretch the input
 * sweeps lit in its meter zone; its bias ▼ over the plot with a dotted
 * line down, its drive ◀ at the plot's end. The drive, the bias and the
 * input's peak in figures over it, the scale under it. The handles are
 * the layout's slots (DAW_UI_SLOT_HANDLE), the focused one selected.
 * Under kitty the plot is an image (ui/shaper.h's paint: to the pixel),
 * as the band display's. */

#include "screen_internal.h"

#include "ui/shaper.h"

/* d's readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->shapers_tick, now = daw_screen_now_ms();
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->shapers[i].id == d->id) {
      at = i;
      break;
    }
    old = s->shapers[i].seen < s->shapers[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    char name[32];
    snprintf(name, sizeof name, "shaper-%d", at);
    daw_screen_img_drop(&s->shapers[at].img, name);
    memset(&s->shapers[at], 0, sizeof s->shapers[at]);
    s->shapers[at].id = d->id;
    s->shapers[at].last_ms = now;
  }
  s->shapers[at].seen = tick;
  double dt = (double)(now - s->shapers[at].last_ms) / 1000.0;
  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  s->shapers[at].last_ms = now;
  daw_ui_shaper_update(&s->shapers[at].v,
                       d->bypass ? NULL : daw_screen_instance(s, d), dt);
  return at;
}

void daw_screen_shaper_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "shaper-%d", i);
    daw_screen_img_drop(&s->shapers[i].img, name);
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

/* a code point as UTF-8 */
static void utf8(uint32_t u, char out[5]) {
  out[0] = (char)(0xe0 | (u >> 12));
  out[1] = (char)(0x80 | ((u >> 6) & 0x3f));
  out[2] = (char)(0x80 | (u & 0x3f));
  out[3] = 0;
}

/* the plot in cells */
static void cells(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d,
                  const DAW_UI_SHAPER *sh, const DAW_UI_SHAPER_GEO *g,
                  const DAW_UI_SHAPER_SHOWN *v, int focus, int row, int col,
                  int off) {
  const int r0 = row + g->plot_row, x0 = col + g->plot_col;
  const int w = g->plot_w, h = g->plot_h;
  uint32_t left[128 * 64], right[128 * 64], dry[128 * 64];
  if ((size_t)w * (size_t)h > sizeof left / sizeof *left) {
    return;
  }
  const int spread = daw_ui_shaper_spread(d);
  daw_ui_shaper_braille(d, 0, w, h, left);
  daw_ui_shaper_braille(d, -1, w, h, dry);
  if (spread) {
    daw_ui_shaper_braille(d, 1, w, h, right);
  }
  /* the stretch the input sweeps: its columns */
  const float peak = off ? 0.0f : daw_ui_shaper_peak(v);
  const int s0 = (int)lround(daw_ui_shaper_at(-peak, w)),
            s1 = (int)lround(daw_ui_shaper_at(peak, w));
  const int bias = (int)lround(daw_ui_shaper_at(d->params[sh->bias], w));
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = (size_t)y * (size_t)w + (size_t)x;
      const int swept = peak > 0.0f && x >= s0 && x <= s1;
      char b[5];
      if (left[i]) {
        utf8(left[i], b);
        daw_screen_area_text(s, c, r0 + y, x0 + x, b, 1,
                             off     ? &s->dim
                             : swept ? &s->zone[daw_ui_bands_zone(v->level)]
                                     : &s->text,
                             0);
      } else if (spread && right[i]) {
        utf8(right[i], b);
        daw_screen_area_text(s, c, r0 + y, x0 + x, b, 1, &s->dim, 0);
      } else if (dry[i]) {
        utf8(dry[i], b);
        daw_screen_area_text(s, c, r0 + y, x0 + x, b, 1, &s->dim, 0);
      } else if (x == bias) {
        daw_screen_area_text(s, c, r0 + y, x0 + x, "┊", 1,
                             off ? &s->dim : &s->accent, 0);
      }
    }
  }
  /* the handles' marks */
  daw_screen_area_text(s, c, r0, x0 + bias, "▼", 1,
                       focus == 1 ? &s->sel
                       : off      ? &s->dim
                                  : &s->accent,
                       0);
  double t = ((double)d->params[sh->drive] - DAW_UI_SHAPER_LO_DB) /
             ((double)DAW_UI_SHAPER_HI_DB - DAW_UI_SHAPER_LO_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  const int dy = (int)lround(t * (h - 1));
  daw_screen_area_text(s, c, r0 + h - 1 - dy, x0 + w - 1, "◀", 1,
                       focus == 0 ? &s->sel
                       : off      ? &s->dim
                                  : &s->accent,
                       0);
}

void daw_screen_shaper_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel,
                               int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_SHAPER sh;
  if (!daw_ui_shaper(d, &d->type->pictures[p->views[k].pic], &sh)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_SHAPER_GEO g;
  daw_ui_shaper_geo(p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int slot = shown(s, d);
  const DAW_UI_SHAPER_SHOWN *v = &s->shapers[slot].v;
  const int di = slot_of(s, panel, sh.drive), bi = slot_of(s, panel, sh.bias);
  const int focus = di >= 0 && di == s->focus   ? 0
                    : bi >= 0 && bi == s->focus ? 1
                                                : -1;
  /* the plot: an image, or cells */
  const int r0 = row + g.plot_row, x0 = col + g.plot_col;
  DAW_SCREEN_BAND_IMG *im = &s->shapers[slot].img;
  int cw, ch, drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(s, im, r0, x0, g.plot_w, g.plot_h, &cw, &ch);
  if (px) {
    daw_ui_shaper_paint(d, &sh, v, focus, off, &daw_ui_shaper_colors, g.plot_w,
                        g.plot_h, cw, ch, px);
    char name[32];
    snprintf(name, sizeof name, "shaper-%d", slot);
    drawn = daw_screen_img_put(s, c, im, name, r0, x0, g.plot_w, g.plot_h);
  }
  if (!drawn) {
    cells(s, c, d, &sh, &g, v, focus, row, col, off);
  }
  /* the drive and the bias, the input's peak at the end */
  if (g.figures >= 0) {
    char fd[24], fb[24];
    snprintf(fd, sizeof fd, "◀%+.1f", (double)d->params[sh.drive]);
    snprintf(fb, sizeof fb, "▼%+.2f", (double)d->params[sh.bias]);
    /* (columns, not bytes: a mark is one) */
    const int nd = (int)strlen(fd) - 2, nb = (int)strlen(fb) - 2;
    int at = 0;
    if (nd + 1 + nb <= g.plot_w) {
      daw_screen_area_text(s, c, row + g.figures, x0, fd, nd,
                           focus == 0 ? &s->sel : &s->dim, 0);
      daw_screen_area_text(s, c, row + g.figures, x0 + nd + 1, fb, nb,
                           focus == 1 ? &s->sel : &s->dim, 0);
      at = nd + 1 + nb;
    }
    char in[24];
    const int live = !off && isfinite(v->level);
    snprintf(in, sizeof in, live ? "in %.1f" : "in --", (double)v->level);
    const int il = (int)strlen(in);
    if (at + 1 + il <= g.plot_w) {
      daw_screen_area_text(
          s, c, row + g.figures, x0 + g.plot_w - il, in, il,
          live ? &s->zone[daw_ui_bands_zone(v->level)] : &s->dim, 0);
    }
  }
  if (g.axis < 0) {
    return;
  }
  /* the scale: in from -1 to 1, the curve's name */
  daw_screen_area_text(s, c, row + g.axis, x0, "-1", 2, &s->dim, 0);
  daw_screen_area_text(s, c, row + g.axis, x0 + g.plot_w - 1, "1", 1, &s->dim,
                       0);
  const char *name = daw_ui_shaper_curve_name(d);
  const int nl = (int)strlen(name);
  if (g.plot_w >= nl + 6) {
    daw_screen_area_text(s, c, row + g.axis, x0 + (g.plot_w - nl) / 2, name, nl,
                         &s->dim, 0);
  }
}
