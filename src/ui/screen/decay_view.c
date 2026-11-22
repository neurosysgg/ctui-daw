/* A reverb's decay on its panel (ui/decay.h): its tail's energy by log
 * time, in braille -- the highs dim beside it --; its predelay ▼ over the
 * upper half and its decay ▲ under the lower, a dotted line each. Their
 * values over it, the decades under it. The handles are the layout's
 * slots (DAW_UI_SLOT_HANDLE), the focused one selected. Under kitty the
 * plot is an image (ui/decay.h's paint: to the pixel), as the band
 * display's. */

#include "screen_internal.h"

#include "ui/decay.h"

/* d's slot (the one longest unseen reused) */
static int slot(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->decays_tick;
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->decays[i].id == d->id) {
      at = i;
      break;
    }
    old = s->decays[i].seen < s->decays[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    char name[32];
    snprintf(name, sizeof name, "decay-%d", at);
    daw_screen_img_drop(&s->decays[at].img, name);
    memset(&s->decays[at], 0, sizeof s->decays[at]);
    s->decays[at].id = d->id;
  }
  s->decays[at].seen = tick;
  return at;
}

void daw_screen_decay_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "decay-%d", i);
    daw_screen_img_drop(&s->decays[i].img, name);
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

/* a braille cell's dot (dx 0..1 across, dy 0..3 down) */
static uint32_t dot(int dx, int dy) {
  static const uint32_t BITS[2][4] = {{0x01, 0x02, 0x04, 0x40},
                                      {0x08, 0x10, 0x20, 0x80}};
  return BITS[dx][dy];
}

/* a line of v (dB; -INFINITY none) at 2 w dot columns into w x h cells'
 * bits, unbroken */
static void line(const float *v, int w, int h, uint32_t *cells) {
  int last = -1;
  for (int j = 0; j < 2 * w; j++) {
    if (!isfinite(v[j]) || v[j] < DAW_UI_DECAY_LO_DB) {
      last = -1;
      continue;
    }
    int k = (int)floor((h - 0.5 - daw_ui_decay_y(v[j], h)) * 4.0);
    k = k < 0 ? 0 : (k > 4 * h - 1 ? 4 * h - 1 : k);
    int a = last < 0 ? k : (last < k ? last + 1 : k),
        b = last < 0 ? k : (last > k ? last - 1 : k);
    a = a > k ? k : a;
    b = b < k ? k : b;
    for (int r = a; r <= b; r++) {
      cells[(size_t)(r / 4) * (size_t)w + (size_t)(j / 2)] |= dot(j % 2, r % 4);
    }
    last = k;
  }
}

/* the plot in cells */
static void cells(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d,
                  const DAW_UI_DECAY *dc, const DAW_UI_DECAY_GEO *g,
                  const DAW_UI_DECAY_RESPONSE *r, int focus, int row, int col,
                  int off) {
  const int w = g->plot_w, h = g->plot_h;
  const int r0 = row + g->plot_row, x0 = col + g->plot_col;
  uint32_t tc[128 * 32], hc[128 * 32];
  float tv[256] = {0}, hv[256] = {0};
  if ((size_t)w * (size_t)h > sizeof tc / sizeof *tc || 2 * w > 256) {
    return;
  }
  for (int j = 0; j < 2 * w; j++) {
    tv[j] = hv[j] = -INFINITY;
    if (!r) {
      continue;
    }
    /* (the dot column's time: daw_ui_decay_x's, backwards) */
    const double t = ((j + 0.5) / 2.0 - 0.5) / (w - 1);
    if (t < 0.0 || t > 1.0) {
      continue;
    }
    int i = (int)(t * r->n);
    i = i >= r->n ? r->n - 1 : i;
    tv[j] = r->whole[i];
    hv[j] = r->highs[i];
  }
  memset(tc, 0, sizeof tc);
  memset(hc, 0, sizeof hc);
  line(tv, w, h, tc);
  line(hv, w, h, hc);
  const int xp = (int)lround(daw_ui_decay_x(d->params[dc->predelay], w)),
            xd = (int)lround(daw_ui_decay_x(d->params[dc->decay] * 1000.0f, w));
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = (size_t)y * (size_t)w + (size_t)x;
      char b[5];
      if (tc[i]) {
        utf8(0x2800 + tc[i], b);
        daw_screen_area_text(s, c, r0 + y, x0 + x, b, 1,
                             off ? &s->dim : &s->text, 0);
      } else if (hc[i]) {
        utf8(0x2800 + hc[i], b);
        daw_screen_area_text(s, c, r0 + y, x0 + x, b, 1, &s->dim, 0);
      } else if ((y < g->lane_h && x == xp) || (y >= g->lane_h && x == xd)) {
        daw_screen_area_text(s, c, r0 + y, x0 + x, "┊", 1, &s->dim, 0);
      }
    }
  }
  daw_screen_area_text(s, c, r0, x0 + xp, "▼", 1,
                       focus == 0 ? &s->sel
                       : off      ? &s->dim
                                  : &s->accent,
                       0);
  daw_screen_area_text(s, c, r0 + h - 1, x0 + xd, "▲", 1,
                       focus == 1 ? &s->sel
                       : off      ? &s->dim
                                  : &s->accent,
                       0);
}

void daw_screen_decay_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_DECAY dc;
  if (!daw_ui_decay(d, &d->type->pictures[p->views[k].pic], &dc)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_DECAY_GEO g;
  daw_ui_decay_geo(p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int at = slot(s, d);
  const int pi = slot_of(s, panel, dc.predelay),
            di = slot_of(s, panel, dc.decay);
  const int focus = pi >= 0 && pi == s->focus   ? 0
                    : di >= 0 && di == s->focus ? 1
                                                : -1;
  /* the plot: an image, or cells */
  const int r0 = row + g.plot_row, x0 = col + g.plot_col;
  DAW_SCREEN_BAND_IMG *im = &s->decays[at].img;
  int cw, ch, drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(s, im, r0, x0, g.plot_w, g.plot_h, &cw, &ch);
  if (px) {
    const DAW_UI_DECAY_RESPONSE *r =
        daw_ui_decay_response(&s->decays[at].r, d, s->p->rate, g.plot_w * cw);
    daw_ui_decay_paint(d, &dc, r, focus, off, &daw_ui_decay_colors, g.plot_w,
                       g.plot_h, g.lane_h, cw, ch, px);
    char name[32];
    snprintf(name, sizeof name, "decay-%d", at);
    drawn = daw_screen_img_put(s, c, im, name, r0, x0, g.plot_w, g.plot_h);
  }
  if (!drawn) {
    const DAW_UI_DECAY_RESPONSE *r =
        daw_ui_decay_response(&s->decays[at].r, d, s->p->rate, 4 * g.plot_w);
    cells(s, c, d, &dc, &g, r, focus, row, col, off);
  }
  /* the predelay and the decay */
  if (g.figures >= 0) {
    char fp[24], fd[24];
    snprintf(fp, sizeof fp, "▼%.0f ms", (double)d->params[dc.predelay]);
    const float dv = d->params[dc.decay];
    snprintf(fd, sizeof fd, dv < 10.0f ? "▲%.2f s" : "▲%.1f s", (double)dv);
    /* (columns, not bytes: a mark is one) */
    const int np = (int)strlen(fp) - 2, nd = (int)strlen(fd) - 2;
    if (np + 1 + nd <= g.plot_w) {
      daw_screen_area_text(s, c, row + g.figures, x0, fp, np,
                           focus == 0 ? &s->sel : &s->dim, 0);
      daw_screen_area_text(s, c, row + g.figures, x0 + np + 1, fd, nd,
                           focus == 1 ? &s->sel : &s->dim, 0);
    }
  }
  if (g.axis < 0) {
    return;
  }
  /* the decades that fit */
  static const struct {
    float ms;
    const char *name;
  } DEC[] = {{1.0f, "1ms"},
             {10.0f, "10ms"},
             {100.0f, ".1s"},
             {1000.0f, "1s"},
             {10000.0f, "10s"}};
  int free_at = 0;
  for (int j = 0; j < 5; j++) {
    const int n = (int)strlen(DEC[j].name);
    int x = (int)lround(daw_ui_decay_x(DEC[j].ms, g.plot_w)) - (j ? n / 2 : 0);
    x = x < 0 ? 0 : x;
    if (x < free_at || x + n > g.plot_w) {
      continue;
    }
    daw_screen_area_text(s, c, row + g.axis, x0 + x, DEC[j].name, n, &s->dim,
                         0);
    free_at = x + n + 1;
  }
}
