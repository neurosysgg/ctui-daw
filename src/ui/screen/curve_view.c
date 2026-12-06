/* An EQ's curve on its panel (ui/curve.h): the spectrum of what it puts
 * out behind (its tap, watched while it's drawn: engine/monitors'
 * DAW_MON_TAP, analysed as the Spectrum's), its response in braille over
 * 10 Hz .. 22 kHz on +-18 dB, the dB figures before it, the frequencies
 * under it, each band's node its number -- the focused one's selected,
 * the picked band's (its knobs the ones shown) in the accent, one off
 * dim -- and the picked band's figures at the end of the frequencies'
 * row. The nodes are the layout's handle slots (a pair a band: its
 * frequency across, its gain up). Under kitty the plot is an image
 * (ui/curve.h's paint: to the pixel), as the band display's. */

#include "screen_internal.h"

#include "engine/effects/eq8.h"
#include "engine/hash.h"

/* the eighths of a cell a column's top fills */
static const char *const BLOCKS[] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇"};

/* slot's layers let go */
static void layers_free(SCREEN *s, int slot) {
  free(s->curves[slot].under);
  free(s->curves[slot].over);
  free(s->curves[slot].top);
  free(s->curves[slot].was);
  s->curves[slot].under = s->curves[slot].over = NULL;
  s->curves[slot].top = s->curves[slot].was = NULL;
  s->curves[slot].cap = 0;
  s->curves[slot].layers_key = 0;
  s->curves[slot].composed = NULL;
}

/* d's image slot (the one longest unseen reused) */
static int curve_slot(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->curves_tick;
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->curves[i].id == d->id) {
      at = i;
      break;
    }
    old = s->curves[i].seen < s->curves[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    char name[32];
    snprintf(name, sizeof name, "curve-%d", at);
    daw_screen_img_drop(&s->curves[at].img, name);
    layers_free(s, at);
    daw_mon_view_free(s->curves[at].spectrum);
    s->curves[at].spectrum = daw_mon_view_new(&daw_mon_spectrum_type);
    s->curves[at].id = d->id;
    s->curves[at].last_ms = daw_screen_now_ms();
  }
  s->curves[at].seen = tick;
  return at;
}

void daw_screen_curve_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "curve-%d", i);
    daw_screen_img_drop(&s->curves[i].img, name);
    layers_free(s, i);
    daw_mon_view_free(s->curves[i].spectrum);
    s->curves[i].spectrum = NULL;
  }
}

/* slot's spectrum on: the instance's tap watched for half a second more
 * and read (none playing: silence, what's shown falling away); its bands,
 * NULL none */
static const float *spectrum(SCREEN *s, int slot, const DAW_DEVICE *d,
                             uint32_t rate) {
  DAW_MON_VIEW *v = s->curves[slot].spectrum;
  if (!v) {
    return NULL;
  }
  const long long now = daw_screen_now_ms();
  if (now - s->curves[slot].last_ms < daw_screen_frame_ms(s) &&
      now >= s->curves[slot].last_ms) {
    return daw_mon_view_bands(v);
  }
  double dt = (double)(now - s->curves[slot].last_ms) / 1000.0;
  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  s->curves[slot].last_ms = now;
  const void *st = d->bypass ? NULL : daw_screen_instance(s, d);
  static float x[2 * DAW_MON_TAP_FRAMES];
  if (st) {
    DAW_MON_TAP *tap = daw_eq8_tap(st);
    daw_mon_tap_watch(tap, rate / 2);
    daw_mon_tap_read(tap, x, DAW_MON_TAP_FRAMES);
  }
  daw_mon_view_feed(v, st ? x : NULL, DAW_MON_TAP_FRAMES, rate, dt);
  return daw_mon_view_bands(v);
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

/* slot's picture into px (pw x ph): its layers painted again when what
 * they're drawn from (key) moved, then only the spectrum's rows that moved
 * copied from them; painted whole when there's no memory for them */
static void curve_paint(SCREEN *s, int slot, uint64_t key, const DAW_DEVICE *d,
                        const DAW_UI_CURVE *cv, uint32_t rate,
                        const float *bands, int picked, int focus, int off,
                        int w, int h, int cw, int ch, unsigned char *px) {
  const int pw = w * cw, ph = h * ch;
  const size_t bytes = (size_t)pw * (size_t)ph * 4;
  struct DAW_SCREEN_CURVE *k = &s->curves[slot];
  if (bytes > k->cap) {
    layers_free(s, slot);
    k->under = malloc(bytes);
    k->over = malloc(bytes);
    k->top = malloc((size_t)pw * sizeof *k->top);
    k->was = malloc((size_t)pw * sizeof *k->was);
    if (!k->under || !k->over || !k->top || !k->was) {
      layers_free(s, slot);
      daw_ui_curve_paint(d, cv, rate, bands, picked, focus, off,
                         &daw_ui_curve_colors, w, h, cw, ch, px);
      return;
    }
    k->cap = bytes;
  }
  if (k->layers_key != key || k->composed != px) {
    if (k->layers_key != key) {
      daw_ui_curve_layers(d, cv, rate, picked, focus, off, &daw_ui_curve_colors,
                          w, h, cw, ch, k->under, k->over);
      k->layers_key = key;
    }
    memset(k->was, 0xff, (size_t)pw * sizeof *k->was);
    k->composed = px;
  }
  daw_ui_curve_tops(bands, w, h, cw, ch, k->top);
  daw_ui_curve_compose(k->under, k->over, pw, ph, k->top, k->was, px);
}

/* a code point as UTF-8 */
static void utf8(uint32_t u, char out[5]) {
  if (u < 0x800) {
    out[0] = (char)(0xc0 | (u >> 6));
    out[1] = (char)(0x80 | (u & 0x3f));
    out[2] = 0;
  } else {
    out[0] = (char)(0xe0 | (u >> 12));
    out[1] = (char)(0x80 | ((u >> 6) & 0x3f));
    out[2] = (char)(0x80 | (u & 0x3f));
    out[3] = 0;
  }
}

void daw_screen_curve_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_CURVE cv;
  if (!daw_ui_curve(d, &d->type->pictures[p->views[k].pic], &cv)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_CURVE_GEO g;
  daw_ui_curve_geo(p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const uint32_t rate = s->p->rate;
  const int r0 = row + g.plot_row, x0 = col + g.plot_col;
  const int w = g.plot_w, h = g.plot_h;
  /* the picked band, the focused one */
  const int picked = daw_ui_bands_selected(d);
  int focus = -1;
  for (int b = 0; b < cv.n; b++) {
    const int fi = slot_of(s, panel, cv.freq[b]),
              gi = slot_of(s, panel, cv.gain[b]);
    focus =
        (fi >= 0 && fi == s->focus) || (gi >= 0 && gi == s->focus) ? b : focus;
  }
  /* the dB figures: +12, 0, -12 where their rows are */
  for (int db = -12; db <= 12; db += 12) {
    const int y = (int)lround(daw_ui_curve_y((float)db, h));
    char fig[8];
    snprintf(fig, sizeof fig, db > 0 ? "+%d" : "%d", db);
    daw_screen_area_text(s, c, r0 + h - 1 - y, col, fig,
                         DAW_UI_CURVE_LABEL_W - 1, &s->dim, 0);
  }
  /* the plot: an image, or the braille */
  const int slot = curve_slot(s, d);
  const float *bands = spectrum(s, slot, d, rate);
  DAW_SCREEN_BAND_IMG *im = &s->curves[slot].img;
  int cw = 0, ch = 0;
  unsigned char *px = daw_screen_img_pixels(s, im, r0, x0, w, h, &cw, &ch);
  int drawn = 0;
  if (px) {
    const int64_t geo[9] = {picked, focus, off, w, h, cw, ch, rate, cv.n};
    uint64_t key = DAW_FNV_BASIS;
    for (int i = 0; i < 9; i++) {
      key = (key ^ (uint64_t)geo[i]) * 0x100000001b3ull;
    }
    key = daw_fnv(key, d->params, d->type->n_params * sizeof *d->params);
    const uint64_t layers = key;
    if (bands) {
      key = daw_fnv(key, bands, DAW_MON_BANDS * sizeof *bands);
    }
    if (!daw_screen_img_same(im, key)) {
      curve_paint(s, slot, layers, d, &cv, rate, bands, picked, focus, off, w,
                  h, cw, ch, px);
    }
    char name[32];
    snprintf(name, sizeof name, "curve-%d", slot);
    drawn = daw_screen_img_put(s, c, im, name, r0, x0, w, h);
  }
  if (!drawn) {
    uint32_t cells[256 * 64];
    if ((size_t)w * (size_t)h <= sizeof cells / sizeof *cells) {
      daw_ui_curve_braille(d, rate, w, h, cells);
      /* the spectrum: a column a cell, eighths of block, under the rest */
      int up[256];
      if (bands && w <= 256) {
        daw_ui_curve_spectrum(bands, w, h, up);
        for (int x = 0; x < w; x++) {
          for (int y = 0; y < h && up[x] > 0; y++) {
            const int e = up[x] - 8 * (h - 1 - y);
            if (e > 0) {
              daw_screen_area_text(s, c, r0 + y, x0 + x,
                                   e >= 8 ? "█" : BLOCKS[e], 1, &s->spec, 0);
            }
          }
        }
      }
      /* the 0 dB row under the curve */
      const int zero = r0 + h - 1 - (int)lround(daw_ui_curve_y(0.0f, h));
      for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
          const uint32_t u = cells[(size_t)y * (size_t)w + (size_t)x];
          char b[5];
          if (u) {
            utf8(u, b);
          }
          if (u || r0 + y == zero) {
            daw_screen_area_text(s, c, r0 + y, x0 + x, u ? b : "┈", 1,
                                 u && !off ? &s->accent : &s->dim, 0);
          }
        }
      }
    }
    /* the nodes: their numbers where they sit */
    for (int b = 0; b < cv.n; b++) {
      const float hz = d->params[cv.freq[b]];
      const float db = daw_ui_curve_has_gain(d, &cv, b)
                           ? d->params[cv.gain[b]]
                           : daw_ui_curve_db(d, hz, rate);
      const int x = (int)lround(daw_ui_curve_x(hz, w));
      const int y = (int)lround(isfinite(db) ? daw_ui_curve_y(db, h) : 0.0);
      const int on = d->params[cv.on[b]] >= 0.5f && !off;
      char n[4];
      snprintf(n, sizeof n, "%d", b + 1);
      daw_screen_area_text(s, c, r0 + h - 1 - y, x0 + x, n, 1,
                           b == focus    ? &s->sel
                           : b == picked ? &s->accent
                           : on          ? &s->text
                                         : &s->dim,
                           0);
    }
  }
  /* the picked (or focused) band's figures over the plot, at its end */
  const int b = focus >= 0 ? focus : picked;
  if (b >= 0) {
    char sh[32], fz[32], gn[32], fig[128];
    daw_screen_param_text(s, d, cv.shape[b], d->params[cv.shape[b]], sh,
                          sizeof sh);
    daw_screen_param_text(s, d, cv.freq[b], d->params[cv.freq[b]], fz,
                          sizeof fz);
    daw_screen_param_text(s, d, cv.gain[b], d->params[cv.gain[b]], gn,
                          sizeof gn);
    snprintf(fig, sizeof fig, " %d %s %s%s%s ", b + 1, sh, fz,
             daw_ui_curve_has_gain(d, &cv, b) ? " " : "",
             daw_ui_curve_has_gain(d, &cv, b) ? gn : "");
    const int n = (int)strlen(fig);
    if (g.figures >= 0 && n <= w) {
      daw_screen_area_text(
          s, c, row + g.figures, x0 + w - n, fig, n,
          d->params[cv.on[b]] >= 0.5f && !off ? &s->accent : &s->dim, 0);
    }
  }
  if (g.axis < 0) {
    return;
  }
  /* the frequencies */
  static const struct {
    float hz;
    const char *s;
  } TICKS[] = {{100.0f, "100"}, {1000.0f, "1k"}, {10000.0f, "10k"}};
  daw_screen_area_text(s, c, row + g.axis, col, "Hz", DAW_UI_CURVE_LABEL_W,
                       &s->dim, 0);
  int free = 0;
  for (size_t i = 0; i < sizeof TICKS / sizeof *TICKS; i++) {
    const int n = (int)strlen(TICKS[i].s);
    int x = (int)lround(daw_ui_curve_x(TICKS[i].hz, w)) - n / 2;
    x = x < free ? free : x;
    daw_screen_area_text(s, c, row + g.axis, x0 + x, TICKS[i].s, n, &s->dim, 0);
    free = x + n + 1;
  }
}
