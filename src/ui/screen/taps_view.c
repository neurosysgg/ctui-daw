/* A delay's repeats on its panel (ui/taps.h): its response to an impulse,
 * the left's repeats up from the middle and the right's down, in block
 * eighths; its times ▼ over the left's half and ▲ under the right's (one
 * over both while linked, none while synced), its feedback ◀ at the
 * plot's end. Their values over it (the divisions while synced) with its
 * ping pong, the times under it. The handles are the layout's slots
 * (DAW_UI_SLOT_HANDLE), the focused one selected. Under kitty the plot is
 * an image (ui/taps.h's paint: to the pixel), as the band display's. */

#include "screen_internal.h"

#include "engine/effects/effects.h"
#include "ui/taps.h"

/* the eighths of a cell a bar fills from a cell's foot, and from its head */
static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇"};
static const char *const UPPER[] = {" ", "▔", "▔", "▀", "▀", "▀", "▀", "█"};

/* d's slot (the one longest unseen reused) */
static int slot(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->taps_tick;
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->taps[i].id == d->id) {
      at = i;
      break;
    }
    old = s->taps[i].seen < s->taps[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    char name[32];
    snprintf(name, sizeof name, "taps-%d", at);
    daw_screen_img_drop(&s->taps[at].img, name);
    memset(&s->taps[at], 0, sizeof s->taps[at]);
    s->taps[at].id = d->id;
  }
  s->taps[at].seen = tick;
  return at;
}

void daw_screen_taps_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "taps-%d", i);
    daw_screen_img_drop(&s->taps[i].img, name);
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
                  const DAW_UI_TAPS *tp, const DAW_UI_TAPS_GEO *g,
                  const DAW_UI_TAPS_RESPONSE *r, int focus, int row, int col,
                  int off) {
  const int r0 = row + g->plot_row, x0 = col + g->plot_col;
  const int lh = g->lane_h, rh = g->plot_h - g->lane_h;
  const CTUI_CELL *bar = off ? &s->dim : &s->accent;
  int line_l = -1, line_r = -1;
  if (!tp->synced) {
    line_l = (int)lround(daw_ui_taps_x(d->params[tp->left], g->plot_w));
    line_r = tp->linked
                 ? line_l
                 : (int)lround(daw_ui_taps_x(d->params[tp->right], g->plot_w));
  }
  /* (heights against the loudest repeat's) */
  float top = 0.0f;
  for (int i = 0; r && i < r->n; i++) {
    top = r->left[i] > top ? r->left[i] : top;
    top = r->right[i] > top ? r->right[i] : top;
  }
  top = top > 0.0f ? top : 1.0f;
  for (int x = 0; x < g->plot_w; x++) {
    float pl = 0.0f, pr = 0.0f;
    if (r) {
      /* the cell's points' loudest (its middle at daw_ui_taps_x's) */
      const double t0 = (x - 0.5) / (g->plot_w - 1),
                   t1 = (x + 0.5) / (g->plot_w - 1);
      const int a = t0 < 0.0 ? 0 : (int)(t0 * r->n), b = (int)(t1 * r->n);
      for (int i = a; i < (b > a ? b : a + 1) && i < r->n; i++) {
        pl = r->left[i] > pl ? r->left[i] : pl;
        pr = r->right[i] > pr ? r->right[i] : pr;
      }
    }
    const int el = (int)lround(daw_ui_taps_height(pl / top) * lh * 8),
              er = (int)lround(daw_ui_taps_height(pr / top) * rh * 8);
    for (int y = 0; y < lh; y++) {
      const int left = el - 8 * (lh - 1 - y);
      if (left > 0) {
        daw_screen_area_text(s, c, r0 + y, x0 + x,
                             left >= 8 ? "█" : LOWER[left], 1, bar, 0);
      } else if (x == line_l) {
        daw_screen_area_text(s, c, r0 + y, x0 + x, "┊", 1, &s->dim, 0);
      }
    }
    for (int y = 0; y < rh; y++) {
      const int left = er - 8 * y;
      if (left > 0) {
        daw_screen_area_text(s, c, r0 + lh + y, x0 + x,
                             left >= 8 ? "█" : UPPER[left], 1, bar, 0);
      } else if (x == line_r) {
        daw_screen_area_text(s, c, r0 + lh + y, x0 + x, "┊", 1, &s->dim, 0);
      }
    }
  }
  /* the handles' marks */
  if (!tp->synced) {
    daw_screen_area_text(s, c, r0, x0 + line_l, "▼", 1,
                         focus == 0 ? &s->sel
                         : off      ? &s->dim
                                    : &s->accent,
                         0);
    if (!tp->linked) {
      daw_screen_area_text(s, c, r0 + g->plot_h - 1, x0 + line_r, "▲", 1,
                           focus == 1 ? &s->sel
                           : off      ? &s->dim
                                      : &s->accent,
                           0);
    }
  }
  double t = d->params[tp->feedback] / (tp->fb_max > 0.0f ? tp->fb_max : 1.0f);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  const int fy = (int)lround(t * (g->plot_h - 1));
  daw_screen_area_text(s, c, r0 + g->plot_h - 1 - fy, x0 + g->plot_w - 1, "◀",
                       1,
                       focus == 2 ? &s->sel
                       : off      ? &s->dim
                                  : &s->accent,
                       0);
}

void daw_screen_taps_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_TAPS tp;
  if (!daw_ui_taps(d, &d->type->pictures[p->views[k].pic], &tp)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_TAPS_GEO g;
  daw_ui_taps_geo(p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int at = slot(s, d);
  const double bpm =
      daw_tempo_bpm_milli(daw_tempo_map_point(&s->p->tempo, 0)->rate,
                          s->p->rate) /
      1000.0;
  const uint32_t param[3] = {tp.left, tp.right, tp.feedback};
  int focus = -1;
  for (int j = 0; j < 3; j++) {
    const int i = slot_of(s, panel, param[j]);
    focus = i >= 0 && i == s->focus ? j : focus;
  }
  /* the plot: an image, or cells */
  const int r0 = row + g.plot_row, x0 = col + g.plot_col;
  DAW_SCREEN_BAND_IMG *im = &s->taps[at].img;
  int cw, ch, drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(s, im, r0, x0, g.plot_w, g.plot_h, &cw, &ch);
  if (px) {
    const DAW_UI_TAPS_RESPONSE *r =
        daw_ui_taps_response(&s->taps[at].r, d, s->p->rate, bpm, g.plot_w * cw);
    daw_ui_taps_paint(d, &tp, r, focus, off, &daw_ui_taps_colors, g.plot_w,
                      g.plot_h, g.lane_h, cw, ch, px);
    char name[32];
    snprintf(name, sizeof name, "taps-%d", at);
    drawn = daw_screen_img_put(s, c, im, name, r0, x0, g.plot_w, g.plot_h);
  }
  if (!drawn) {
    const DAW_UI_TAPS_RESPONSE *r =
        daw_ui_taps_response(&s->taps[at].r, d, s->p->rate, bpm, 4 * g.plot_w);
    cells(s, c, d, &tp, &g, r, focus, row, col, off);
  }
  /* the times (the divisions while synced) and the feedback, the ping
   * pong at the end */
  if (g.figures >= 0) {
    char fl[24], fr[24], ff[24];
    if (tp.synced) {
      snprintf(fl, sizeof fl, "%s",
               daw_delay_divs[(int)d->params[DLY_DIV_L] % DAW_DELAY_DIVS]);
      snprintf(
          fr, sizeof fr, "%s",
          daw_delay_divs[(int)d->params[tp.linked ? DLY_DIV_L : DLY_DIV_R] %
                         DAW_DELAY_DIVS]);
    } else {
      snprintf(fl, sizeof fl, "▼%.0f", (double)d->params[tp.left]);
      snprintf(fr, sizeof fr, "▲%.0f",
               (double)d->params[tp.linked ? tp.left : tp.right]);
    }
    snprintf(ff, sizeof ff, "◀%.0f%%", (double)d->params[tp.feedback]);
    /* (columns, not bytes: a mark is one) */
    const char *figs[3] = {fl, fr, ff};
    const int which[3] = {0, tp.linked ? 0 : 1, 2};
    int at_x = 0;
    for (int j = 0; j < 3; j++) {
      const char *f = figs[j];
      int n = 0;
      for (const char *q = f; *q; q++) {
        n += ((unsigned char)*q & 0xc0) != 0x80;
      }
      if (j == 1 && tp.linked) {
        continue;
      }
      if (at_x + n > g.plot_w) {
        break;
      }
      daw_screen_area_text(s, c, row + g.figures, x0 + at_x, f, n,
                           which[j] == focus ? &s->sel : &s->dim, 0);
      at_x += n + 1;
    }
    static const char *const PP[] = {"", "ping pong", "crossed"};
    const int pp = (int)d->params[DLY_PINGPONG];
    const char *ps = pp > 0 && pp < 3 ? PP[pp] : "";
    const int pn = (int)strlen(ps);
    if (pn && at_x + pn <= g.plot_w) {
      daw_screen_area_text(s, c, row + g.figures, x0 + g.plot_w - pn, ps, pn,
                           &s->dim, 0);
    }
  }
  if (g.axis < 0) {
    return;
  }
  /* the times: 0, a second, two */
  daw_screen_area_text(s, c, row + g.axis, x0, "0", 1, &s->dim, 0);
  const int one = (int)lround(daw_ui_taps_x(1000.0f, g.plot_w));
  if (one > 2 && one + 3 < g.plot_w) {
    daw_screen_area_text(s, c, row + g.axis, x0 + one - 1, "1 s", 3, &s->dim,
                         0);
  }
  if (g.plot_w >= 10) {
    daw_screen_area_text(s, c, row + g.axis, x0 + g.plot_w - 3, "2 s", 3,
                         &s->dim, 0);
  }
}
