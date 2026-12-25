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
static void layers_free(SCREEN *screen, int slot) {
  free(screen->curves[slot].under);
  free(screen->curves[slot].over);
  free(screen->curves[slot].top);
  free(screen->curves[slot].was);
  screen->curves[slot].under = screen->curves[slot].over = NULL;
  screen->curves[slot].top = screen->curves[slot].was = NULL;
  screen->curves[slot].cap = 0;
  screen->curves[slot].layers_key = 0;
  screen->curves[slot].composed = NULL;
}

/* `device`'s image slot (the one longest unseen reused) */
static int curve_slot(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->curves_tick;
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->curves[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->curves[i].seen < screen->curves[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    char name[32];

    snprintf(name, sizeof name, "curve-%d", at);
    daw_screen_img_drop(&screen->curves[at].img, name);
    layers_free(screen, at);
    daw_mon_view_free(screen->curves[at].spectrum);
    screen->curves[at].spectrum = daw_mon_view_new(&daw_mon_spectrum_type);
    screen->curves[at].id = device->id;
    screen->curves[at].last_ms = daw_screen_now_ms();
  }

  screen->curves[at].seen = tick;
  return at;
}

void daw_screen_curve_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "curve-%d", i);
    daw_screen_img_drop(&screen->curves[i].img, name);
    layers_free(screen, i);
    daw_mon_view_free(screen->curves[i].spectrum);
    screen->curves[i].spectrum = NULL;
  }
}

/* slot's spectrum on: the instance's tap watched for half a second more
 * and read (none playing: silence, what's shown falling away); its bands,
 * NULL none */
static const float *spectrum(SCREEN *screen, int slot, const DAW_DEVICE *device,
                             uint32_t rate) {
  DAW_MON_VIEW *view = screen->curves[slot].spectrum;
  if (!view) {
    return NULL;
  }

  const long long now = daw_screen_now_ms();
  if (now - screen->curves[slot].last_ms < daw_screen_frame_ms(screen) &&
      now >= screen->curves[slot].last_ms) {
    return daw_mon_view_bands(view);
  }

  double dt = (double)(now - screen->curves[slot].last_ms) / 1000.0;
  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  screen->curves[slot].last_ms = now;
  const void *state =
      device->bypass ? NULL : daw_screen_instance(screen, device);
  static float x[2 * DAW_MON_TAP_FRAMES];

  if (state) {
    DAW_MON_TAP *tap = daw_eq8_tap(state);
    daw_mon_tap_watch(tap, rate / 2);
    daw_mon_tap_read(tap, x, DAW_MON_TAP_FRAMES);
  }

  daw_mon_view_feed(view, state ? x : NULL, DAW_MON_TAP_FRAMES, rate, dt);
  return daw_mon_view_bands(view);
}

/* the panel's slot for param, -1 none */
static int slot_of(const SCREEN *screen, int panel, uint32_t param) {
  for (int i = 0; i < screen->lo.n_slots; i++) {
    const DAW_UI_SLOT *slot = &screen->lo.slot[i];
    if (slot->panel == panel && slot->kind == DAW_UI_SLOT_HANDLE &&
        slot->param == param) {
      return i;
    }
  }

  return -1;
}

/* slot's picture into px (pw x `px_h`): its layers painted again when what
 * they're drawn from (key) moved, then only the spectrum's rows that moved
 * copied from them; painted whole when there's no memory for them */
static void curve_paint(SCREEN *screen, int slot, uint64_t key,
                        const DAW_DEVICE *device, const DAW_UI_CURVE *curve,
                        uint32_t rate, const float *bands, int picked,
                        int focus, int off, int w, int h, int cell_w, int ch,
                        unsigned char *px) {
  const int pw = w * cell_w;
  const int px_h = h * ch;
  const size_t bytes = (size_t)pw * (size_t)px_h * 4;
  struct DAW_SCREEN_CURVE *screen_curve = &screen->curves[slot];

  if (bytes > screen_curve->cap) {
    layers_free(screen, slot);
    screen_curve->under = malloc(bytes);
    screen_curve->over = malloc(bytes);
    screen_curve->top = malloc((size_t)pw * sizeof *screen_curve->top);
    screen_curve->was = malloc((size_t)pw * sizeof *screen_curve->was);

    if (!screen_curve->under || !screen_curve->over || !screen_curve->top ||
        !screen_curve->was) {
      layers_free(screen, slot);
      daw_ui_curve_paint(device, curve, rate, bands, picked, focus, off,
                         &daw_ui_curve_colors, w, h, cell_w, ch, px);
      return;
    }

    screen_curve->cap = bytes;
  }

  if (screen_curve->layers_key != key || screen_curve->composed != px) {
    if (screen_curve->layers_key != key) {
      daw_ui_curve_layers(device, curve, rate, picked, focus, off,
                          &daw_ui_curve_colors, w, h, cell_w, ch,
                          screen_curve->under, screen_curve->over);
      screen_curve->layers_key = key;
    }

    memset(screen_curve->was, 0xff, (size_t)pw * sizeof *screen_curve->was);
    screen_curve->composed = px;
  }

  daw_ui_curve_tops(bands, w, h, cell_w, ch, screen_curve->top);
  daw_ui_curve_compose(screen_curve->under, screen_curve->over, pw, px_h,
                       screen_curve->top, screen_curve->was, px);
}

/* a code point as UTF-8 */
static void utf8(uint32_t code, char out[5]) {
  if (code < 0x800) {
    out[0] = (char)(0xc0 | (code >> 6));
    out[1] = (char)(0x80 | (code & 0x3f));
    out[2] = 0;
  }

  else {
    out[0] = (char)(0xe0 | (code >> 12));
    out[1] = (char)(0x80 | ((code >> 6) & 0x3f));
    out[2] = (char)(0x80 | (code & 0x3f));
    out[3] = 0;
  }
}

void daw_screen_curve_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_CURVE curve;

  if (!daw_ui_curve(device, &device->type->pictures[ui_panel->views[idx].pic],
                    &curve)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_CURVE_GEO curve_geo;
  daw_ui_curve_geo(ui_panel->views[idx].w, ui_panel->views[idx].h, &curve_geo);

  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const uint32_t rate = screen->p->rate;
  const int row0 = row + curve_geo.plot_row;
  const int x0 = col + curve_geo.plot_col;
  const int w = curve_geo.plot_w;
  const int h = curve_geo.plot_h;
  /* the picked band, the focused one */
  const int picked = daw_ui_bands_selected(device);
  int focus = -1;

  for (int b = 0; b < curve.n; b++) {
    const int fi = slot_of(screen, panel, curve.freq[b]);
    const int gi = slot_of(screen, panel, curve.gain[b]);

    focus = (fi >= 0 && fi == screen->focus) || (gi >= 0 && gi == screen->focus)
                ? b
                : focus;
  }

  /* the dB figures: +12, 0, -12 where their rows are */
  for (int db = -12; db <= 12; db += 12) {
    const int y = (int)lround(daw_ui_curve_y((float)db, h));
    char figure[8];

    snprintf(figure, sizeof figure, db > 0 ? "+%d" : "%d", db);
    daw_screen_area_text(screen, comp, row0 + h - 1 - y, col, figure,
                         DAW_UI_CURVE_LABEL_W - 1, &screen->dim, 0);
  }

  /* the plot: an image, or the braille */
  const int slot = curve_slot(screen, device);
  const float *bands = spectrum(screen, slot, device, rate);
  DAW_SCREEN_BAND_IMG *image = &screen->curves[slot].img;
  int cell_w = 0;
  int ch = 0;
  unsigned char *px =
      daw_screen_img_pixels(screen, image, row0, x0, w, h, &cell_w, &ch);
  int drawn = 0;

  if (px) {
    const int64_t geo[9] = {picked, focus, off,  w,      h,
                            cell_w, ch,    rate, curve.n};
    uint64_t key = DAW_FNV_BASIS;

    for (int i = 0; i < 9; i++) {
      key = (key ^ (uint64_t)geo[i]) * 0x100000001b3ull;
    }

    key = daw_fnv(key, device->params,
                  device->type->n_params * sizeof *device->params);
    const uint64_t layers = key;

    if (bands) {
      key = daw_fnv(key, bands, DAW_MON_BANDS * sizeof *bands);
    }

    if (!daw_screen_img_same(image, key)) {
      curve_paint(screen, slot, layers, device, &curve, rate, bands, picked,
                  focus, off, w, h, cell_w, ch, px);
    }

    char name[32];
    snprintf(name, sizeof name, "curve-%d", slot);
    drawn = daw_screen_img_put(screen, comp, image, name, row0, x0, w, h);
  }

  if (!drawn) {
    uint32_t cells[256 * 64];
    if ((size_t)w * (size_t)h <= sizeof cells / sizeof *cells) {
      daw_ui_curve_braille(device, rate, w, h, cells);
      /* the spectrum: a column a cell, eighths of block, under the rest */
      int up[256];

      if (bands && w <= 256) {
        daw_ui_curve_spectrum(bands, w, h, up);
        for (int x = 0; x < w; x++) {
          for (int y = 0; y < h && up[x] > 0; y++) {
            const int last = up[x] - 8 * (h - 1 - y);
            if (last > 0) {
              daw_screen_area_text(screen, comp, row0 + y, x0 + x,
                                   last >= 8 ? "█" : BLOCKS[last], 1,
                                   &screen->spec, 0);
            }
          }
        }
      }

      /* the 0 dB row under the curve */
      const int zero = row0 + h - 1 - (int)lround(daw_ui_curve_y(0.0f, h));
      for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
          const uint32_t cell = cells[(size_t)y * (size_t)w + (size_t)x];
          char text[5];

          if (cell) {
            utf8(cell, text);
          }

          if (cell || row0 + y == zero) {
            daw_screen_area_text(
                screen, comp, row0 + y, x0 + x, cell ? text : "┈", 1,
                cell && !off ? &screen->accent : &screen->dim, 0);
          }
        }
      }
    }

    /* the nodes: their numbers where they sit */
    for (int b = 0; b < curve.n; b++) {
      const float hz = device->params[curve.freq[b]];
      const float db = daw_ui_curve_has_gain(device, &curve, b)
                           ? device->params[curve.gain[b]]
                           : daw_ui_curve_db(device, hz, rate);
      const int x = (int)lround(daw_ui_curve_x(hz, w));
      const int y = (int)lround(isfinite(db) ? daw_ui_curve_y(db, h) : 0.0);
      const int on = device->params[curve.on[b]] >= 0.5f && !off;
      char name[4];

      snprintf(name, sizeof name, "%d", b + 1);
      daw_screen_area_text(screen, comp, row0 + h - 1 - y, x0 + x, name, 1,
                           b == focus    ? &screen->sel
                           : b == picked ? &screen->accent
                           : on          ? &screen->text
                                         : &screen->dim,
                           0);
    }
  }

  /* the picked (or focused) band's figures over the plot, at its end */
  const int b = focus >= 0 ? focus : picked;
  if (b >= 0) {
    char sh[32];
    char fz[32];
    char gain_text[32];
    char figure[128];

    daw_screen_param_text(screen, device, curve.shape[b],
                          device->params[curve.shape[b]], sh, sizeof sh);
    daw_screen_param_text(screen, device, curve.freq[b],
                          device->params[curve.freq[b]], fz, sizeof fz);
    daw_screen_param_text(screen, device, curve.gain[b],
                          device->params[curve.gain[b]], gain_text,
                          sizeof gain_text);
    snprintf(figure, sizeof figure, " %d %s %s%s%s ", b + 1, sh, fz,
             daw_ui_curve_has_gain(device, &curve, b) ? " " : "",
             daw_ui_curve_has_gain(device, &curve, b) ? gain_text : "");
    const int len = (int)strlen(figure);

    if (curve_geo.figures >= 0 && len <= w) {
      daw_screen_area_text(
          screen, comp, row + curve_geo.figures, x0 + w - len, figure, len,
          device->params[curve.on[b]] >= 0.5f && !off ? &screen->accent
                                                      : &screen->dim,
          0);
    }
  }

  if (curve_geo.axis < 0) {
    return;
  }

  /* the frequencies */
  static const struct {
    float hz;
    const char *s;
  } TICKS[] = {{100.0f, "100"}, {1000.0f, "1k"}, {10000.0f, "10k"}};
  daw_screen_area_text(screen, comp, row + curve_geo.axis, col, "Hz",
                       DAW_UI_CURVE_LABEL_W, &screen->dim, 0);
  int free = 0;

  for (size_t i = 0; i < sizeof TICKS / sizeof *TICKS; i++) {
    const int len = (int)strlen(TICKS[i].s);
    int x = (int)lround(daw_ui_curve_x(TICKS[i].hz, w)) - len / 2;

    x = x < free ? free : x;
    daw_screen_area_text(screen, comp, row + curve_geo.axis, x0 + x, TICKS[i].s,
                         len, &screen->dim, 0);
    free = x + len + 1;
  }
}
