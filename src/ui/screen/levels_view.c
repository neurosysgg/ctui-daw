/* A gain tool's levels on its panel (ui/levels.h): its peaks in and out,
 * left over right, as bars in their meter zones on one dB scale, the
 * scale under them; its gain and balance as ◆ on tracks of their own
 * (┼ their 0 dB and centre), their values in figures over it with the
 * louder peak out. The handles are the layout's slots
 * (DAW_UI_SLOT_HANDLE), the focused one selected. Under kitty the bars
 * are an image (ui/levels.h's paint: to the pixel), as the band
 * display's. */

#include "screen_internal.h"

#include "ui/levels.h"

/* the eighths of a cell a bar fills from a cell's left */
static const char *const LEFT[] = {" ", "▏", "▎", "▍", "▌", "▋", "▊", "▉"};

/* d's readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->levels_tick, now = daw_screen_now_ms();
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->levels[i].id == d->id) {
      at = i;
      break;
    }
    old = s->levels[i].seen < s->levels[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    char name[32];
    snprintf(name, sizeof name, "levels-%d", at);
    daw_screen_img_drop(&s->levels[at].img, name);
    memset(&s->levels[at], 0, sizeof s->levels[at]);
    s->levels[at].id = d->id;
    s->levels[at].last_ms = now;
  }
  s->levels[at].seen = tick;
  double dt = (double)(now - s->levels[at].last_ms) / 1000.0;
  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  s->levels[at].last_ms = now;
  daw_ui_levels_update(&s->levels[at].v,
                       d->bypass ? NULL : daw_screen_instance(s, d), s->p->rate,
                       dt);
  return at;
}

void daw_screen_levels_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "levels-%d", i);
    daw_screen_img_drop(&s->levels[i].img, name);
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

/* the bars in cells */
static void bars(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_LEVELS_GEO *g,
                 const DAW_UI_LEVELS_SHOWN *v, int row, int col, int off) {
  const int zero = (int)lround(daw_ui_levels_x(0.0f, g->w));
  for (int b = 0; b < 4; b++) {
    if (g->bar[b] < 0) {
      continue;
    }
    const int e = daw_ui_levels_fill(v->level[b], g->w);
    for (int x = 0; x < g->w; x++) {
      const int left = e - 8 * x;
      const float at =
          DAW_UI_LEVELS_LO_DB + (float)((x + 0.5) / g->w) *
                                    (DAW_UI_LEVELS_HI_DB - DAW_UI_LEVELS_LO_DB);
      const CTUI_CELL *st = off ? &s->dim : &s->zone[daw_ui_bands_zone(at)];
      if (left > 0) {
        daw_screen_area_text(s, c, row + g->bar[b], col + g->col + x,
                             left >= 8 ? "█" : LEFT[left], 1, st, 0);
      } else {
        daw_screen_area_text(s, c, row + g->bar[b], col + g->col + x,
                             x == zero ? "│" : "·", 1, &s->dim, 0);
      }
    }
  }
}

/* a handle's track: its label, a line with ┼ at mid (its value's), ◆ at
 * its value */
static void track(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d, int panel,
                  uint32_t param, int r, int col, const DAW_UI_LEVELS_GEO *g,
                  const char *label, float mid, int off) {
  const int i = slot_of(s, panel, param);
  if (i < 0) {
    return;
  }
  const DAW_UI_SLOT *sl = &s->lo.slot[i];
  daw_screen_area_text(s, c, r, col, label, (int)strlen(label), &s->dim, 0);
  const int m = (int)lround(daw_ui_handle_x(sl, mid));
  for (int x = 0; x < g->w; x++) {
    daw_screen_area_text(s, c, r, col + g->col + x, x == m ? "┼" : "─", 1,
                         &s->dim, 0);
  }
  const int at = (int)lround(daw_ui_handle_x(sl, d->params[param]));
  daw_screen_area_text(s, c, r, col + g->col + at, "◆", 1,
                       i == s->focus ? &s->sel
                       : off         ? &s->dim
                                     : &s->accent,
                       0);
}

void daw_screen_levels_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel,
                               int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_LEVELS lv;
  if (!daw_ui_levels(d, &d->type->pictures[p->views[k].pic], &lv)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_LEVELS_GEO g;
  daw_ui_levels_geo(p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int slot = shown(s, d);
  const DAW_UI_LEVELS_SHOWN *v = &s->levels[slot].v;
  /* the bars: an image, or cells */
  const int top = g.bar[0] >= 0 ? g.bar[0] : g.bar[2];
  const int bh = g.bar[3] - top + 1;
  int rows[4];
  for (int b = 0; b < 4; b++) {
    rows[b] = g.bar[b] >= 0 ? g.bar[b] - top : -1;
  }
  DAW_SCREEN_BAND_IMG *im = &s->levels[slot].img;
  int cw, ch, drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(s, im, row + top, col + g.col, g.w, bh, &cw, &ch);
  if (px) {
    daw_ui_levels_paint(off ? NULL : v, rows, off, &daw_ui_levels_colors, g.w,
                        bh, cw, ch, px);
    char name[32];
    snprintf(name, sizeof name, "levels-%d", slot);
    drawn = daw_screen_img_put(s, c, im, name, row + top, col + g.col, g.w, bh);
  }
  if (!drawn) {
    bars(s, c, &g, v, row, col, off);
  }
  if (g.bar[0] >= 0) {
    daw_screen_area_text(s, c, row + g.bar[0], col, "in", 2, &s->dim, 0);
  }
  daw_screen_area_text(s, c, row + g.bar[2], col, "out", 3, &s->dim, 0);
  /* the scale: those that fit */
  if (g.scale >= 0) {
    static const int SCALE[] = {-48, -24, -12, 0};
    int free_at = 0;
    for (int j = 0; j < 4; j++) {
      const int db = SCALE[j];
      char lab[8];
      snprintf(lab, sizeof lab, "%d", db);
      const int n = (int)strlen(lab);
      int x = (int)lround(daw_ui_levels_x((float)db, g.w)) - n / 2;
      x = x < 0 ? 0 : x;
      if (x < free_at || x + n > g.w) {
        continue;
      }
      daw_screen_area_text(s, c, row + g.scale, col + g.col + x, lab, n,
                           &s->dim, 0);
      free_at = x + n + 1;
    }
  }
  if (g.gain >= 0) {
    track(s, c, d, panel, lv.gain, row + g.gain, col, &g, "gain", 0.0f, off);
  }
  if (g.balance >= 0) {
    track(s, c, d, panel, lv.balance, row + g.balance, col, &g, "bal", 0.0f,
          off);
  }
  /* the gain and the balance, the louder peak out at the end */
  if (g.figures >= 0) {
    const int gi = slot_of(s, panel, lv.gain),
              bi = slot_of(s, panel, lv.balance);
    char fg[24], fb[24];
    snprintf(fg, sizeof fg, "%+.1f dB", (double)d->params[lv.gain]);
    snprintf(fb, sizeof fb, "bal %+.2f", (double)d->params[lv.balance]);
    const int ng = (int)strlen(fg), nb = (int)strlen(fb);
    int at = 0;
    const int w = g.col + g.w;
    if (ng <= w) {
      daw_screen_area_text(s, c, row + g.figures, col, fg, ng,
                           gi >= 0 && gi == s->focus ? &s->sel : &s->dim, 0);
      at = ng;
    }
    if (at + 1 + nb <= w && d->params[lv.balance] != 0.0f) {
      daw_screen_area_text(s, c, row + g.figures, col + at + 1, fb, nb,
                           bi >= 0 && bi == s->focus ? &s->sel : &s->dim, 0);
      at += 1 + nb;
    }
    const float out = v->level[2] > v->level[3] ? v->level[2] : v->level[3];
    char fo[24];
    const int live = !off && isfinite(out);
    snprintf(fo, sizeof fo, live ? "%.1f" : "--", (double)out);
    const int no = (int)strlen(fo);
    if (at + 1 + no <= w) {
      daw_screen_area_text(s, c, row + g.figures, col + w - no, fo, no,
                           live ? &s->zone[daw_ui_bands_zone(out)] : &s->dim,
                           0);
    }
  }
}
