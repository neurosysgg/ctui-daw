/* A vocoder's filterbank on its panel (ui/filterbank.h): each band a bar
 * at its centre of the modulator's envelope there, live (green; dim under
 * the gate: silenced), a band's foot ▁ while it's quiet; its low and high
 * ▼ over the plot with a line down, its gate ┄ across with ◀ at its end;
 * the range and the gate in figures over it, the frequencies under it.
 * The handles are the layout's slots (DAW_UI_SLOT_HANDLE), the focused
 * one selected. Under kitty the plot is an image (ui/filterbank.h's
 * paint: to the pixel), as the band display's. */

#include "screen_internal.h"

#include "ui/filterbank.h"

/* the eighths of a cell a bar fills from a cell's foot */
static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇"};

/* d's readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->fbanks_tick, now = daw_screen_now_ms();
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->fbanks[i].id == d->id) {
      at = i;
      break;
    }
    old = s->fbanks[i].seen < s->fbanks[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    char name[32];
    snprintf(name, sizeof name, "fbank-%d", at);
    daw_screen_img_drop(&s->fbanks[at].img, name);
    memset(&s->fbanks[at], 0, sizeof s->fbanks[at]);
    s->fbanks[at].id = d->id;
    s->fbanks[at].last_ms = now;
  }
  s->fbanks[at].seen = tick;
  double dt = (double)(now - s->fbanks[at].last_ms) / 1000.0;
  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  s->fbanks[at].last_ms = now;
  daw_ui_fbank_update(&s->fbanks[at].v,
                      d->bypass ? NULL : daw_screen_instance(s, d), dt);
  return at;
}

void daw_screen_fbank_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "fbank-%d", i);
    daw_screen_img_drop(&s->fbanks[i].img, name);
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

/* the plot in cells */
static void cells(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d,
                  const DAW_UI_FBANK *fb, const DAW_UI_FBANK_GEO *g,
                  const DAW_UI_FBANK_SHOWN *v, int focus, int r0, int x0,
                  int off) {
  const int w = g->plot_w, h = g->plot_h;
  float db[256];
  int band[256];
  if (w > 256) {
    return;
  }
  daw_ui_fbank_columns(d, off ? NULL : v, w, db, band);
  const float gate = d->params[fb->gate];
  const int xl = (int)lround(daw_ui_fbank_x(d->params[fb->low], w)),
            xh = (int)lround(daw_ui_fbank_x(d->params[fb->high], w));
  const int gy = gate > DAW_UI_FBANK_LO_DB
                     ? h - 1 - (int)lround(daw_ui_fbank_y(gate, h))
                     : -1;
  for (int x = 0; x < w; x++) {
    /* a cell's eighths up from the plot's foot, as the handles' scale
     * puts a level at a row's middle */
    const int e =
        isfinite(db[x]) ? (int)lround((daw_ui_fbank_y(db[x], h) + 0.5) * 8) : 0;
    const CTUI_CELL *st = off || db[x] < gate ? &s->dim : &s->zone[0];
    for (int y = 0; y < h; y++) {
      const int left = e - 8 * (h - 1 - y);
      const char *glyph = left >= 8               ? "█"
                          : left > 0              ? LOWER[left]
                          : y == gy               ? "┄"
                          : (x == xl || x == xh)  ? "┊"
                          : y == h - 1 && band[x] ? "▁"
                                                  : NULL;
      if (glyph) {
        daw_screen_area_text(s, c, r0 + y, x0 + x, glyph, 1,
                             left > 0  ? st
                             : y == gy ? (focus == 2 ? &s->sel : &s->warn)
                             : (x == xl || x == xh) ? &s->accent
                                                    : &s->dim,
                             0);
      }
    }
  }
  daw_screen_area_text(s, c, r0, x0 + xl, "▼", 1,
                       focus == 0 ? &s->sel
                       : off      ? &s->dim
                                  : &s->accent,
                       0);
  daw_screen_area_text(s, c, r0, x0 + xh, "▼", 1,
                       focus == 1 ? &s->sel
                       : off      ? &s->dim
                                  : &s->accent,
                       0);
  daw_screen_area_text(s, c, r0 + (gy >= 0 ? gy : h - 1), x0 + w - 1, "◀", 1,
                       focus == 2 ? &s->sel
                       : gy < 0   ? &s->dim
                                  : &s->warn,
                       0);
}

void daw_screen_fbank_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_FBANK fb;
  if (!daw_ui_fbank(d, &d->type->pictures[p->views[k].pic], &fb)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_FBANK_GEO g;
  daw_ui_fbank_geo(p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int slot = shown(s, d);
  const DAW_UI_FBANK_SHOWN *v = &s->fbanks[slot].v;
  const uint32_t params[3] = {fb.low, fb.high, fb.gate};
  int focus = -1;
  for (int j = 0; j < 3; j++) {
    const int i = slot_of(s, panel, params[j]);
    focus = i >= 0 && i == s->focus ? j : focus;
  }
  const int r0 = row + g.plot_row, x0 = col + g.plot_col;
  DAW_SCREEN_BAND_IMG *im = &s->fbanks[slot].img;
  int cw, ch, drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(s, im, r0, x0, g.plot_w, g.plot_h, &cw, &ch);
  if (px) {
    daw_ui_fbank_paint(d, &fb, v, focus, off, &daw_ui_fbank_colors, g.plot_w,
                       g.plot_h, cw, ch, px);
    char name[32];
    snprintf(name, sizeof name, "fbank-%d", slot);
    drawn = daw_screen_img_put(s, c, im, name, r0, x0, g.plot_w, g.plot_h);
  }
  if (!drawn) {
    cells(s, c, d, &fb, &g, v, focus, r0, x0, off);
  }
  /* the range, the gate */
  if (g.figures >= 0) {
    char lo[24], hi[24], gt[24], fig[64];
    daw_screen_param_text(s, d, fb.low, d->params[fb.low], lo, sizeof lo);
    daw_screen_param_text(s, d, fb.high, d->params[fb.high], hi, sizeof hi);
    snprintf(fig, sizeof fig, "%s - %s", lo, hi);
    daw_screen_area_text(s, c, row + g.figures, x0, fig, g.plot_w,
                         focus == 0 || focus == 1 ? &s->sel : &s->dim, 0);
    if (d->params[fb.gate] > DAW_UI_FBANK_LO_DB) {
      snprintf(gt, sizeof gt, "gate %.0f", (double)d->params[fb.gate]);
    } else {
      snprintf(gt, sizeof gt, "gate off");
    }
    const int n = (int)strlen(gt);
    if ((int)strlen(fig) + 1 + n <= g.plot_w) {
      daw_screen_area_text(s, c, row + g.figures, x0 + g.plot_w - n, gt, n,
                           focus == 2 ? &s->sel : &s->dim, 0);
    }
  }
  if (g.axis < 0) {
    return;
  }
  static const struct {
    float hz;
    const char *s;
  } TICKS[] = {{100.0f, "100"}, {1000.0f, "1k"}, {10000.0f, "10k"}};
  daw_screen_area_text(s, c, row + g.axis, x0, "Hz", 2, &s->dim, 0);
  int free = 3;
  for (size_t i = 0; i < sizeof TICKS / sizeof *TICKS; i++) {
    const int n = (int)strlen(TICKS[i].s);
    int x = (int)lround(daw_ui_fbank_x(TICKS[i].hz, g.plot_w)) - n / 2;
    x = x < free ? free : x;
    if (x + n <= g.plot_w) {
      daw_screen_area_text(s, c, row + g.axis, x0 + x, TICKS[i].s, n, &s->dim,
                           0);
    }
    free = x + n + 1;
  }
}
