/* A transient shaper's picture on its panel (ui/onset.h): what it does to
 * a hit, in braille -- the hit dim, the shaped over it (lit where it's
 * raised, in the warning's colour where it's cut) --, its attack, pump and
 * sustain as ◆ at their heights in their stretches (named under it);
 * under that, live, the gain it's putting on over the last moments, a
 * line about the middle. Their values over it, the gain now at the end.
 * The handles are the layout's slots (DAW_UI_SLOT_HANDLE), the focused one
 * selected. Under kitty the shape and the history are images (ui/onset.h's
 * paints: to the pixel), as the band display's. */

#include "screen_internal.h"

#include "ui/onset.h"

/* d's readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->onsets_tick, now = daw_screen_now_ms();
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->onsets[i].id == d->id) {
      at = i;
      break;
    }
    old = s->onsets[i].seen < s->onsets[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    for (int j = 0; j < 2; j++) {
      char name[32];
      snprintf(name, sizeof name, "onset-%d-%d", at, j);
      daw_screen_img_drop(&s->onsets[at].img[j], name);
    }
    memset(&s->onsets[at], 0, sizeof s->onsets[at]);
    s->onsets[at].id = d->id;
    s->onsets[at].last_ms = now;
  }
  s->onsets[at].seen = tick;
  double dt = (double)(now - s->onsets[at].last_ms) / 1000.0;
  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  s->onsets[at].last_ms = now;
  daw_ui_onset_update(&s->onsets[at].v,
                      d->bypass ? NULL : daw_screen_instance(s, d), s->p->rate,
                      dt);
  return at;
}

void daw_screen_onset_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    for (int j = 0; j < 2; j++) {
      char name[32];
      snprintf(name, sizeof name, "onset-%d-%d", i, j);
      daw_screen_img_drop(&s->onsets[i].img[j], name);
    }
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

/* a line through 2 w dot columns at dot rows y (from the top, 4 h of
 * them; < 0 none there), unbroken, into w x h cells' bits */
static void line(const int *y, int w, int h, uint32_t *cells) {
  int last = -1;
  for (int j = 0; j < 2 * w; j++) {
    if (y[j] < 0) {
      last = -1;
      continue;
    }
    int k = y[j] > 4 * h - 1 ? 4 * h - 1 : y[j];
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

/* the shape in cells */
static void shape_cells(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d,
                        const DAW_UI_ONSET_GEO *g, int row, int col, int off) {
  const int w = g->w, h = g->shape_h;
  uint32_t hc[128 * 32], sc[128 * 32];
  float hit[256], shaped[256];
  int hy[256] = {0}, sy[256] = {0};
  if ((size_t)w * (size_t)h > sizeof hc / sizeof *hc || 2 * w > 256 ||
      !daw_ui_onset_response(d, s->p->rate, 2 * w, hit, shaped)) {
    return;
  }
  for (int j = 0; j < 2 * w; j++) {
    hy[j] = (int)floor((h - 0.5 - daw_ui_onset_y(hit[j], h)) * 4.0);
    sy[j] = isfinite(shaped[j])
                ? (int)floor((h - 0.5 - daw_ui_onset_y(shaped[j], h)) * 4.0)
                : 4 * h - 1;
    hy[j] = hy[j] < 0 ? 0 : hy[j];
    sy[j] = sy[j] < 0 ? 0 : sy[j];
  }
  memset(hc, 0, sizeof hc);
  memset(sc, 0, sizeof sc);
  line(hy, w, h, hc);
  line(sy, w, h, sc);
  const int r0 = row + g->shape_row, x0 = col + g->col;
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = (size_t)y * (size_t)w + (size_t)x;
      char b[5];
      if (sc[i]) {
        const float dd =
            (shaped[2 * x] - hit[2 * x]) + (shaped[2 * x + 1] - hit[2 * x + 1]);
        utf8(0x2800 + sc[i], b);
        daw_screen_area_text(s, c, r0 + y, x0 + x, b, 1,
                             off          ? &s->dim
                             : dd > 0.1f  ? &s->accent
                             : dd < -0.1f ? &s->warn
                                          : &s->text,
                             0);
      } else if (hc[i]) {
        utf8(0x2800 + hc[i], b);
        daw_screen_area_text(s, c, r0 + y, x0 + x, b, 1, &s->dim, 0);
      }
    }
  }
}

/* the history in cells: the gain a line about the middle */
static void hist_cells(SCREEN *s, CTUI_COMPOSITOR *c,
                       const DAW_UI_ONSET_SHOWN *v, const DAW_UI_ONSET_GEO *g,
                       int row, int col, int off) {
  const int w = g->w, h = g->hist_h;
  uint32_t cells[128 * 16];
  int y[256] = {0};
  if ((size_t)w * (size_t)h > sizeof cells / sizeof *cells || 2 * w > 256) {
    return;
  }
  const double mid = (4 * h - 1) / 2.0;
  for (int j = 0; j < 2 * w; j++) {
    const int e = (int)((long)DAW_TS_TRACE * j / (2 * w));
    double t = v->live && !off ? v->gain[e] / DAW_UI_ONSET_GAIN_DB : 0.0;
    t = t < -1.0 ? -1.0 : (t > 1.0 ? 1.0 : t);
    y[j] = (int)lround(mid - t * mid);
  }
  memset(cells, 0, sizeof cells);
  line(y, w, h, cells);
  const float now = daw_ui_onset_gain_now(v);
  for (int r = 0; r < h; r++) {
    for (int x = 0; x < w; x++) {
      const uint32_t b = cells[(size_t)r * (size_t)w + (size_t)x];
      if (!b) {
        continue;
      }
      char u[5];
      utf8(0x2800 + b, u);
      daw_screen_area_text(s, c, row + g->hist_row + r, col + g->col + x, u, 1,
                           off || !v->live ? &s->dim
                           : now > 0.05f   ? &s->accent
                           : now < -0.05f  ? &s->warn
                                           : &s->dim,
                           0);
    }
  }
}

void daw_screen_onset_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_ONSET on;
  if (!daw_ui_onset(d, &d->type->pictures[p->views[k].pic], &on)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_ONSET_GEO g;
  daw_ui_onset_geo(p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int slot = shown(s, d);
  const DAW_UI_ONSET_SHOWN *v = &s->onsets[slot].v;
  const uint32_t param[3] = {on.attack, on.pump, on.sustain};
  int focus = -1;
  for (int j = 0; j < 3; j++) {
    const int i = slot_of(s, panel, param[j]);
    focus = i >= 0 && i == s->focus ? j : focus;
  }
  const int x0 = col + g.col;
  /* the shape: an image, or cells */
  int cw, ch, drawn = 0;
  char name[32];
  DAW_SCREEN_BAND_IMG *im = &s->onsets[slot].img[0];
  unsigned char *px = daw_screen_img_pixels(s, im, row + g.shape_row, x0, g.w,
                                            g.shape_h, &cw, &ch);
  if (px) {
    daw_ui_onset_paint_shape(d, &on, s->p->rate, focus, off,
                             &daw_ui_onset_colors, g.pump_col, g.sustain_col,
                             g.w, g.shape_h, cw, ch, px);
    snprintf(name, sizeof name, "onset-%d-0", slot);
    drawn = daw_screen_img_put(s, c, im, name, row + g.shape_row, x0, g.w,
                               g.shape_h);
  }
  if (!drawn) {
    shape_cells(s, c, d, &g, row, col, off);
    /* the handles: ◆ at their heights in their stretches' middles */
    const int from[3] = {0, g.pump_col, g.sustain_col},
              to[3] = {g.pump_col, g.sustain_col, g.w};
    for (int j = 0; j < 3; j++) {
      const int i = slot_of(s, panel, param[j]);
      if (i < 0) {
        continue;
      }
      const DAW_UI_SLOT *sl = &s->lo.slot[i];
      const int y = (int)lround(daw_ui_handle_x(sl, d->params[param[j]]));
      daw_screen_area_text(s, c, row + g.shape_row + g.shape_h - 1 - y,
                           x0 + (from[j] + to[j]) / 2, "◆", 1,
                           j == focus ? &s->sel
                           : off      ? &s->dim
                                      : &s->accent,
                           0);
    }
  }
  /* the history: an image, or cells */
  if (g.hist_row >= 0) {
    drawn = 0;
    im = &s->onsets[slot].img[1];
    px = daw_screen_img_pixels(s, im, row + g.hist_row, x0, g.w, g.hist_h, &cw,
                               &ch);
    if (px) {
      daw_ui_onset_paint_history(v->live ? v : NULL, off, &daw_ui_onset_colors,
                                 g.w, g.hist_h, cw, ch, px);
      snprintf(name, sizeof name, "onset-%d-1", slot);
      drawn = daw_screen_img_put(s, c, im, name, row + g.hist_row, x0, g.w,
                                 g.hist_h);
    }
    if (!drawn) {
      hist_cells(s, c, v, &g, row, col, off);
    }
  }
  /* the stretches' names and the span */
  if (g.axis >= 0) {
    static const char *const NAME[3] = {"atk", "pump", "sustain"};
    const int from[3] = {0, g.pump_col, g.sustain_col},
              to[3] = {g.pump_col, g.sustain_col, g.w};
    for (int j = 0; j < 3; j++) {
      const int n = (int)strlen(NAME[j]);
      if (n <= to[j] - from[j]) {
        daw_screen_area_text(s, c, row + g.axis, x0 + from[j], NAME[j], n,
                             j == focus ? &s->sel : &s->dim, 0);
      }
    }
    char span[16];
    snprintf(span, sizeof span, "%.1f s",
             (double)DAW_UI_ONSET_SPAN_MS / 1000.0);
    const int n = (int)strlen(span);
    if (g.w - (g.sustain_col + 8) >= n) {
      daw_screen_area_text(s, c, row + g.axis, x0 + g.w - n, span, n, &s->dim,
                           0);
    }
  }
  /* the three values, the gain now at the end */
  if (g.figures >= 0) {
    static const char *const TAG[3] = {"atk", "pump", "sus"};
    int at = 0;
    for (int j = 0; j < 3; j++) {
      char fig[24];
      snprintf(fig, sizeof fig, j == 1 ? "%s %.0f" : "%s %+.0f", TAG[j],
               (double)d->params[param[j]]);
      const int n = (int)strlen(fig);
      if (at + n > g.w) {
        break;
      }
      daw_screen_area_text(s, c, row + g.figures, x0 + at, fig, n,
                           j == focus ? &s->sel : &s->dim, 0);
      at += n + 1;
    }
    const float now = daw_ui_onset_gain_now(v);
    char gn[24];
    const int live = !off && v->live;
    if (live && fabsf(now) >= 0.05f) {
      snprintf(gn, sizeof gn, "%+.1f dB", (double)now);
    } else {
      snprintf(gn, sizeof gn, "%s", live ? "0.0 dB" : "-- dB");
    }
    const int gl = (int)strlen(gn);
    if (at + gl <= g.w) {
      daw_screen_area_text(s, c, row + g.figures, x0 + g.w - gl, gn, gl,
                           !live || fabsf(now) < 0.05f ? &s->dim
                           : now > 0.0f                ? &s->accent
                                                       : &s->warn,
                           0);
    }
  }
}
