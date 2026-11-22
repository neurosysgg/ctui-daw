/* A device's frequency response on its panel (ui/response.h): the curve
 * in braille, its filter's frequencies ▼ on the row over it with a ┊ line
 * down (dim while the filter's off), its shelves' nodes L and H on it (dim
 * while the EQ's off); the focused handle's value over it (else the
 * filter's kind), the frequencies under it. The handles are the layout's
 * slots (DAW_UI_SLOT_HANDLE), the focused one selected. Under kitty the
 * plot is an image (ui/response.h's paint: to the pixel), as the band
 * display's. */

#include "screen_internal.h"

#include "ui/response.h"

/* d's slot (the one longest unseen reused) */
static int slot(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->responses_tick;
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->responses[i].id == d->id) {
      at = i;
      break;
    }
    old = s->responses[i].seen < s->responses[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    char name[32];
    snprintf(name, sizeof name, "response-%d", at);
    daw_screen_img_drop(&s->responses[at].img, name);
    memset(&s->responses[at], 0, sizeof s->responses[at]);
    s->responses[at].id = d->id;
  }
  s->responses[at].seen = tick;
  return at;
}

void daw_screen_response_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "response-%d", i);
    daw_screen_img_drop(&s->responses[i].img, name);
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

/* the plot in cells */
static void cells(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d,
                  const DAW_UI_RESPONSE *rs, const DAW_UI_RESPONSE_GEO *g,
                  const DAW_UI_RESPONSE_KEPT *r, int focus, int row, int col,
                  int off) {
  const int w = g->plot_w, h = g->plot_h;
  const int r0 = row + g->plot_row, x0 = col + g->plot_col;
  uint32_t cell[128 * 32];
  if ((size_t)w * (size_t)h > sizeof cell / sizeof *cell) {
    return;
  }
  memset(cell, 0, sizeof cell);
  int last = -1;
  for (int j = 0; r && j < 2 * w; j++) {
    const double t = ((j + 0.5) / 2.0 - 0.5) / (w - 1);
    if (t < 0.0 || t > 1.0) {
      continue;
    }
    int i = (int)(t * r->n);
    i = i >= r->n ? r->n - 1 : i;
    const float db = isfinite(r->db[i]) ? r->db[i] : -DAW_UI_RESPONSE_DB;
    int k = (int)floor((h - 0.5 - daw_ui_response_y(db, h)) * 4.0);
    k = k < 0 ? 0 : (k > 4 * h - 1 ? 4 * h - 1 : k);
    int a = last < 0 ? k : (last < k ? last + 1 : k),
        b = last < 0 ? k : (last > k ? last - 1 : k);
    a = a > k ? k : a;
    b = b < k ? k : b;
    for (int y = a; y <= b; y++) {
      cell[(size_t)(y / 4) * (size_t)w + (size_t)(j / 2)] |= dot(j % 2, y % 4);
    }
    last = k;
  }
  int line[128];
  for (int x = 0; x < w; x++) {
    line[x] = 0;
  }
  const int nf = rs->bank ? DAW_UI_RESPONSE_FORMANTS : 1;
  for (int j = 0; j < nf; j++) {
    const int x = (int)lround(
        daw_ui_response_x(d->params[rs->bank ? rs->formant[j] : rs->comb], w));
    line[x] = 1;
  }
  const int zero = h - 1 - (int)lround(daw_ui_response_y(0.0f, h));
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const uint32_t bits = cell[(size_t)y * (size_t)w + (size_t)x];
      char u[5];
      if (bits) {
        utf8(0x2800 + bits, u);
        daw_screen_area_text(s, c, r0 + y, x0 + x, u, 1,
                             off ? &s->dim : &s->text, 0);
      } else if (line[x]) {
        daw_screen_area_text(s, c, r0 + y, x0 + x, "┊", 1, &s->dim, 0);
      } else if (y == zero) {
        daw_screen_area_text(s, c, r0 + y, x0 + x, "┄", 1, &s->dim, 0);
      }
    }
  }
  /* the shelves' nodes */
  static const char *const NODE[2] = {"L", "H"};
  for (int j = 0; j < 2; j++) {
    const int x = (int)lround(daw_ui_response_x(d->params[rs->freq[j]], w)),
              y = (int)lround(daw_ui_response_y(d->params[rs->gain[j]], h));
    const int fo = focus == 2 * j || focus == 2 * j + 1;
    daw_screen_area_text(s, c, r0 + h - 1 - y, x0 + x, NODE[j], 1,
                         fo                  ? &s->sel
                         : rs->eq_on && !off ? &s->accent
                                             : &s->dim,
                         0);
  }
}

void daw_screen_response_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel,
                                 int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_RESPONSE rs;
  if (!daw_ui_response(d, &d->type->pictures[p->views[k].pic], &rs)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_RESPONSE_GEO g;
  daw_ui_response_geo(p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int at = slot(s, d);
  /* the focused handle, by its index in the picture's */
  const DAW_PICTURE *pic = &d->type->pictures[p->views[k].pic];
  int focus = -1;
  for (uint32_t j = 0; j < pic->n_handles; j++) {
    const int i = slot_of(s, panel, pic->handles[j]);
    focus = i >= 0 && i == s->focus ? (int)j : focus;
  }
  /* the plot: an image, or cells */
  const int r0 = row + g.plot_row, x0 = col + g.plot_col;
  DAW_SCREEN_BAND_IMG *im = &s->responses[at].img;
  int cw, ch, drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(s, im, r0, x0, g.plot_w, g.plot_h, &cw, &ch);
  if (px) {
    const DAW_UI_RESPONSE_KEPT *r =
        daw_ui_response_kept(&s->responses[at].r, d, s->p->rate, g.plot_w * cw);
    daw_ui_response_paint(d, &rs, r, focus, off, &daw_ui_response_colors,
                          g.plot_w, g.plot_h, cw, ch, px);
    char name[32];
    snprintf(name, sizeof name, "response-%d", at);
    drawn = daw_screen_img_put(s, c, im, name, r0, x0, g.plot_w, g.plot_h);
  }
  if (!drawn) {
    const DAW_UI_RESPONSE_KEPT *r =
        daw_ui_response_kept(&s->responses[at].r, d, s->p->rate, 2 * g.plot_w);
    cells(s, c, d, &rs, &g, r, focus, row, col, off);
  }
  /* the filter's frequencies on their row */
  const int nf = rs.bank ? DAW_UI_RESPONSE_FORMANTS : 1;
  for (int j = 0; j < nf; j++) {
    const int x = (int)lround(daw_ui_response_x(
        d->params[rs.bank ? rs.formant[j] : rs.comb], g.plot_w));
    const int fi = 4 + (rs.bank ? 1 + j : 0);
    daw_screen_area_text(s, c, row + g.strip, x0 + x, "▼", 1,
                         fi == focus            ? &s->sel
                         : rs.filter_on && !off ? &s->accent
                                                : &s->dim,
                         0);
  }
  /* the focused handle's value, else the filter's kind */
  if (g.figures >= 0) {
    char f[48];
    if (focus >= 0) {
      const uint32_t param = pic->handles[focus];
      const DAW_PARAM_INFO *pi = &d->type->params[param];
      const float v = d->params[param];
      if (pi->unit && !strcmp(pi->unit, "Hz")) {
        snprintf(f, sizeof f, v >= 1000.0f ? "%s %.2f kHz" : "%s %.0f Hz",
                 pi->name, (double)(v >= 1000.0f ? v / 1000.0f : v));
      } else {
        snprintf(f, sizeof f, "%s %+.1f dB", pi->name, (double)v);
      }
    } else {
      snprintf(f, sizeof f, "%s%s", rs.bank ? "formants" : "comb",
               rs.filter_on ? "" : " (off)");
    }
    int n = (int)strlen(f);
    n = n > g.plot_w ? g.plot_w : n;
    daw_screen_area_text(s, c, row + g.figures, x0, f, n,
                         focus >= 0 ? &s->sel : &s->dim, 0);
  }
  if (g.axis < 0) {
    return;
  }
  static const struct {
    float hz;
    const char *name;
  } F[] = {{100.0f, "100"}, {1000.0f, "1k"}, {10000.0f, "10k"}};
  for (int j = 0; j < 3; j++) {
    const int n = (int)strlen(F[j].name);
    const int x = (int)lround(daw_ui_response_x(F[j].hz, g.plot_w)) - n / 2;
    if (x >= 0 && x + n <= g.plot_w) {
      daw_screen_area_text(s, c, row + g.axis, x0 + x, F[j].name, n, &s->dim,
                           0);
    }
  }
}
