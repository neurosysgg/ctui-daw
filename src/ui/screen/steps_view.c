/* An arpeggiator's pattern on its panel (ui/steps.h): what it plays of a
 * Cmaj7 held for two bars, as a piano roll in half blocks (two pitches a
 * row), the louder notes brighter; its style over it, the bars and beats
 * under it. No handles. Under kitty the roll is an image (ui/steps.h's
 * paint: to the pixel), as the band display's. */

#include "screen_internal.h"

#include "ui/steps.h"

/* d's slot (the one longest unseen reused) */
static int slot(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->steps_tick;
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->steps[i].id == d->id) {
      at = i;
      break;
    }
    old = s->steps[i].seen < s->steps[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    char name[32];
    snprintf(name, sizeof name, "steps-%d", at);
    daw_screen_img_drop(&s->steps[at].img, name);
    memset(&s->steps[at], 0, sizeof s->steps[at]);
    s->steps[at].id = d->id;
  }
  s->steps[at].seen = tick;
  return at;
}

void daw_screen_steps_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "steps-%d", i);
    daw_screen_img_drop(&s->steps[i].img, name);
  }
}

/* the roll in cells: a cell's two halves, each lit by a note in it */
static void cells(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_STEPS *st,
                  const DAW_UI_STEPS_GEO *g, int row, int col, int off) {
  const int w = g->plot_w, h = g->plot_h;
  unsigned char half[128 * 32]; /* bit 1 the lower half, 2 the upper */
  if ((size_t)w * (size_t)h > sizeof half) {
    return;
  }
  memset(half, 0, sizeof half);
  for (size_t i = 0; i < st->n; i++) {
    const DAW_ARP_STEP *n = &st->step[i];
    const int hf = daw_ui_steps_half(st, n->pitch, h);
    const int y = h - 1 - hf / 2;
    int x0 = (int)floor(daw_ui_steps_x(n->beat, w)),
        x1 = (int)ceil(daw_ui_steps_x(n->beat + n->length, w)) - 1;
    x1 = x1 < x0 ? x0 : x1;
    for (int x = x0; x <= x1 && x < w; x++) {
      half[(size_t)y * (size_t)w + (size_t)x] |=
          (unsigned char)(hf % 2 ? 2 : 1);
    }
  }
  /* the beats' columns (the bar's a line) */
  int beat[128];
  for (int x = 0; x < w; x++) {
    beat[x] = 0;
  }
  for (int b = 1; b < (int)DAW_UI_STEPS_BEATS; b++) {
    const int x = (int)lround(daw_ui_steps_x(b, w));
    if (x < w) {
      beat[x] = b % 4 ? 1 : 2;
    }
  }
  static const char *const GLYPH[] = {"", "▄", "▀", "█"};
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const int b = half[(size_t)y * (size_t)w + (size_t)x];
      if (b) {
        daw_screen_area_text(s, c, row + g->plot_row + y, col + g->plot_col + x,
                             GLYPH[b], 1, off ? &s->dim : &s->zone[0], 0);
      } else if (beat[x]) {
        daw_screen_area_text(s, c, row + g->plot_row + y, col + g->plot_col + x,
                             beat[x] == 2 ? "┊" : "·", 1, &s->dim, 0);
      }
    }
  }
}

void daw_screen_steps_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  if (!daw_ui_steps_is(d, &d->type->pictures[p->views[k].pic])) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_STEPS_GEO g;
  daw_ui_steps_geo(p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int at = slot(s, d);
  const DAW_UI_STEPS *st = daw_ui_steps(&s->steps[at].st, d, s->p->rate);
  const int r0 = row + g.plot_row, x0 = col + g.plot_col;
  DAW_SCREEN_BAND_IMG *im = &s->steps[at].img;
  int cw, ch, drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(s, im, r0, x0, g.plot_w, g.plot_h, &cw, &ch);
  if (px) {
    daw_ui_steps_paint(st, off, &daw_ui_steps_colors, g.plot_w, g.plot_h, cw,
                       ch, px);
    char name[32];
    snprintf(name, sizeof name, "steps-%d", at);
    drawn = daw_screen_img_put(s, c, im, name, r0, x0, g.plot_w, g.plot_h);
  }
  if (!drawn) {
    cells(s, c, st, &g, row, col, off);
  }
  /* its style, the chord it's given */
  if (g.figures >= 0) {
    const DAW_PARAM_INFO *pi = &d->type->params[0];
    const int style = (int)d->params[0];
    char f[48];
    snprintf(f, sizeof f, "%s",
             pi->labels && style >= 0 && style <= (int)pi->max
                 ? pi->labels[style]
                 : "");
    const int n = (int)strlen(f);
    if (n <= g.plot_w) {
      daw_screen_area_text(s, c, row + g.figures, x0, f, n, &s->text, 0);
    }
    static const char HELD[] = "Cmaj7 held";
    const int hn = (int)sizeof HELD - 1;
    if (n + 1 + hn <= g.plot_w) {
      daw_screen_area_text(s, c, row + g.figures, x0 + g.plot_w - hn, HELD, hn,
                           &s->dim, 0);
    }
  }
  if (g.axis < 0) {
    return;
  }
  daw_screen_area_text(s, c, row + g.axis, x0, "1", 1, &s->dim, 0);
  const int two = (int)lround(daw_ui_steps_x(4.0, g.plot_w));
  if (two + 1 < g.plot_w) {
    daw_screen_area_text(s, c, row + g.axis, x0 + two, "2", 1, &s->dim, 0);
  }
}
