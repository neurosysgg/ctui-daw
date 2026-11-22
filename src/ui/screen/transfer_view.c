/* A dynamics device's transfer curve on its panel (ui/transfer.h): the
 * level out against the level in on one dB scale, in braille -- the unity
 * line dim under it --, its thresholds as ▼ over the plot (one acting
 * under it ▲ at its foot, the gate's return ┊ where it closes) and a
 * ceiling ◀ at its end, the zones past them shaded; the level coming in a
 * ● on the curve in its meter zone, the gain it puts on in a meter beside
 * it (down from its head: cut in the squash's colour, a lift in the
 * accent); the handles' values and the gain in figures over it, the scale
 * under it. The handles are the layout's slots (DAW_UI_SLOT_HANDLE), the
 * focused one selected. Under kitty the plot and the meter are an image
 * (ui/transfer.h's paint: to the pixel), as the band display's. */

#include "screen_internal.h"

#include "ui/transfer.h"

/* d's readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->transfers_tick, now = daw_screen_now_ms();
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->transfers[i].id == d->id) {
      at = i;
      break;
    }
    old = s->transfers[i].seen < s->transfers[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    char name[32];
    snprintf(name, sizeof name, "transfer-%d", at);
    daw_screen_img_drop(&s->transfers[at].img, name);
    memset(&s->transfers[at], 0, sizeof s->transfers[at]);
    s->transfers[at].id = d->id;
    s->transfers[at].last_ms = now;
  }
  s->transfers[at].seen = tick;
  double dt = (double)(now - s->transfers[at].last_ms) / 1000.0;
  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  s->transfers[at].last_ms = now;
  daw_ui_transfer_update(&s->transfers[at].v, d->type,
                         d->bypass ? NULL : daw_screen_instance(s, d), dt);
  return at;
}

void daw_screen_transfer_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "transfer-%d", i);
    daw_screen_img_drop(&s->transfers[i].img, name);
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

/* handle k's mark: a threshold's over the plot (one acting under it at
 * its foot), a ceiling's at its end */
static const char *mark(const DAW_UI_TRANSFER *tr, int k) {
  return tr->kind[k] == DAW_UI_TRANSFER_CEILING ? "◀"
         : tr->kind[k] == DAW_UI_TRANSFER_BELOW ? "▲"
                                                : "▼";
}

/* the style a handle's way puts it in */
static const CTUI_CELL *way_style(const SCREEN *s, const DAW_UI_TRANSFER *tr,
                                  int k, int way, int off) {
  if (off) {
    return &s->dim;
  }
  if (tr->kind[k] == DAW_UI_TRANSFER_CEILING) {
    return &s->zone[2];
  }
  return way > 0 ? &s->accent : way < 0 ? &s->warn : &s->dim;
}

/* the plot and the meter in cells */
static void cells(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d,
                  const DAW_UI_TRANSFER *tr, const DAW_UI_TRANSFER_GEO *g,
                  const DAW_UI_TRANSFER_SHOWN *v, const int *focus,
                  const int *way, int row, int col, int off) {
  const int r0 = row + g->plot_row, x0 = col + g->plot_col;
  const int w = g->plot_w, h = g->plot_h;
  uint32_t curve[128 * 64], unity[128 * 64];
  if ((size_t)w * (size_t)h > sizeof curve / sizeof *curve) {
    return;
  }
  daw_ui_transfer_braille(d, tr, 0, w, h, curve);
  daw_ui_transfer_braille(d, tr, 1, w, h, unity);
  /* each handle's line: a threshold's down the plot, a ceiling's across */
  int line_x[128], line_y[64];
  for (int x = 0; x < w; x++) {
    line_x[x] = -1;
  }
  for (int y = 0; y < h; y++) {
    line_y[y] = -1;
  }
  for (int k = 0; k < tr->n; k++) {
    const int ceil_k = tr->kind[k] == DAW_UI_TRANSFER_CEILING;
    const int at = (int)lround(
        daw_ui_transfer_at(tr, d->params[tr->param[k]], ceil_k ? h : w));
    if (ceil_k) {
      line_y[h - 1 - at] = k;
    } else {
      line_x[at] = k;
    }
  }
  /* the gate's return */
  const int ret =
      tr->ret != DAW_UI_TRANSFER_NONE
          ? (int)lround(daw_ui_transfer_at(
                tr, d->params[tr->param[0]] - d->params[tr->ret], w))
          : -1;
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = (size_t)y * (size_t)w + (size_t)x;
      char b[5];
      if (curve[i]) {
        utf8(curve[i], b);
        daw_screen_area_text(s, c, r0 + y, x0 + x, b, 1,
                             off ? &s->dim : &s->text, 0);
      } else if (unity[i]) {
        utf8(unity[i], b);
        daw_screen_area_text(s, c, r0 + y, x0 + x, b, 1, &s->dim, 0);
      } else if (line_x[x] >= 0) {
        daw_screen_area_text(s, c, r0 + y, x0 + x, "┊", 1,
                             way_style(s, tr, line_x[x], way[line_x[x]], off),
                             0);
      } else if (line_y[y] >= 0) {
        daw_screen_area_text(s, c, r0 + y, x0 + x, "┄", 1,
                             way_style(s, tr, line_y[y], way[line_y[y]], off),
                             0);
      } else if (x == ret) {
        daw_screen_area_text(s, c, r0 + y, x0 + x, "┊", 1, &s->dim, 0);
      }
    }
  }
  /* the level on the curve */
  if (!off && isfinite(v->level) && v->level >= tr->lo_db) {
    const float out = daw_ui_transfer_db(d, v->level);
    const int x = (int)lround(daw_ui_transfer_at(tr, v->level, w));
    const int y =
        (int)lround(isfinite(out) ? daw_ui_transfer_at(tr, out, h) : 0.0);
    daw_screen_area_text(s, c, r0 + h - 1 - y, x0 + x, "●", 1,
                         &s->zone[daw_ui_bands_zone(v->level)], 0);
  }
  /* the handles' marks */
  for (int k = 0; k < tr->n; k++) {
    const CTUI_CELL *st =
        k == *focus ? &s->sel : way_style(s, tr, k, way[k], off);
    if (tr->kind[k] == DAW_UI_TRANSFER_CEILING) {
      const int y =
          (int)lround(daw_ui_transfer_at(tr, d->params[tr->param[k]], h));
      daw_screen_area_text(s, c, r0 + h - 1 - y, x0 + w - 1, mark(tr, k), 1, st,
                           0);
      continue;
    }
    const int x =
        (int)lround(daw_ui_transfer_at(tr, d->params[tr->param[k]], w));
    daw_screen_area_text(s, c,
                         tr->kind[k] == DAW_UI_TRANSFER_BELOW ? r0 + h - 1 : r0,
                         x0 + x, mark(tr, k), 1, st, 0);
  }
  /* the meter: down from its head */
  if (g->meter_col < 0) {
    return;
  }
  static const char *const UPPER[] = {" ", "▔", "▔", "▀", "▀", "▀", "▀", "█"};
  const int e = daw_ui_transfer_meter(v->gain, h);
  const CTUI_CELL *bar = off ? &s->dim : v->gain > 0.0f ? &s->accent : &s->warn;
  for (int y = 0; y < h; y++) {
    const int left = e - 8 * y;
    for (int x = 0; x < DAW_UI_TRANSFER_METER_W - 1; x++) {
      daw_screen_area_text(s, c, r0 + y, col + g->meter_col + x,
                           left >= 8  ? "█"
                           : left > 0 ? UPPER[left]
                                      : "│",
                           1, left > 0 ? bar : &s->dim, 0);
    }
  }
}

void daw_screen_transfer_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel,
                                 int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_TRANSFER tr;
  if (!daw_ui_transfer(d, &d->type->pictures[p->views[k].pic], &tr)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_TRANSFER_GEO g;
  daw_ui_transfer_geo(p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int slot = shown(s, d);
  const DAW_UI_TRANSFER_SHOWN *v = &s->transfers[slot].v;
  int focus = -1, way[DAW_UI_TRANSFER_MAX] = {0};
  for (int j = 0; j < tr.n; j++) {
    const int i = slot_of(s, panel, tr.param[j]);
    focus = i >= 0 && i == s->focus ? j : focus;
    way[j] = off ? 0 : daw_ui_transfer_way(d, &tr, j);
  }
  /* the plot and the meter: an image, or cells */
  const int r0 = row + g.plot_row, x0 = col + g.plot_col;
  const int iw = g.meter_col >= 0
                     ? g.meter_col + DAW_UI_TRANSFER_METER_W - 1 - g.plot_col
                     : g.plot_w;
  DAW_SCREEN_BAND_IMG *im = &s->transfers[slot].img;
  int cw, ch, drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(s, im, r0, x0, iw, g.plot_h, &cw, &ch);
  if (px) {
    daw_ui_transfer_paint(d, &tr, v, focus, off, &daw_ui_transfer_colors,
                          g.plot_w,
                          g.meter_col >= 0 ? g.meter_col - g.plot_col : -1, iw,
                          g.plot_h, cw, ch, px);
    char name[32];
    snprintf(name, sizeof name, "transfer-%d", slot);
    drawn = daw_screen_img_put(s, c, im, name, r0, x0, iw, g.plot_h);
  }
  if (!drawn) {
    cells(s, c, d, &tr, &g, v, &focus, way, row, col, off);
  }
  /* the handles' values, the gain at the end */
  if (g.figures >= 0) {
    /* (columns, not bytes: a mark is one) */
    int at = 0;
    for (int j = 0; j < tr.n; j++) {
      char fig[24];
      snprintf(fig, sizeof fig, "%s%.1f", mark(&tr, j),
               (double)d->params[tr.param[j]]);
      const int n = 1 + (int)strlen(fig + strlen(mark(&tr, j)));
      if (at + n > g.plot_w) {
        break;
      }
      daw_screen_area_text(s, c, row + g.figures, x0 + at, fig, n,
                           j == focus ? &s->sel : &s->dim, 0);
      at += n + 1;
    }
    char gn[24];
    const int live = !off && v->fresh;
    if (live && !isfinite(v->gain)) {
      snprintf(gn, sizeof gn, "-inf dB");
    } else if (live && fabsf(v->gain) >= 0.05f) {
      snprintf(gn, sizeof gn, "%+.1f dB", (double)v->gain);
    } else {
      snprintf(gn, sizeof gn, "%s", live ? "0.0 dB" : "-- dB");
    }
    const int gl = (int)strlen(gn);
    const int end = g.meter_col >= 0 ? g.meter_col + 2 : g.plot_w;
    if (at + gl <= end) {
      daw_screen_area_text(s, c, row + g.figures, col + end - gl, gn, gl,
                           !live || fabsf(v->gain) < 0.05f ? &s->dim
                           : v->gain < 0.0f                ? &s->warn
                                                           : &s->accent,
                           0);
    }
  }
  if (g.axis < 0) {
    return;
  }
  /* the scale: its foot and 0 dB, the meter's name */
  char lo[8];
  snprintf(lo, sizeof lo, "%d", (int)tr.lo_db);
  daw_screen_area_text(s, c, row + g.axis, x0, lo, (int)strlen(lo), &s->dim, 0);
  daw_screen_area_text(s, c, row + g.axis, x0 + g.plot_w - 1, "0", 1, &s->dim,
                       0);
  if (g.plot_w >= 10) {
    daw_screen_area_text(s, c, row + g.axis, x0 + g.plot_w / 2 - 1, "dB", 2,
                         &s->dim, 0);
  }
  if (g.meter_col >= 0) {
    daw_screen_area_text(s, c, row + g.axis, col + g.meter_col, "GR", 2,
                         &s->dim, 0);
  }
}
