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

/* `device`'s readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->levels_tick;
  const long long now = daw_screen_now_ms();
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->levels[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->levels[i].seen < screen->levels[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    char name[32];

    snprintf(name, sizeof name, "levels-%d", at);
    daw_screen_img_drop(&screen->levels[at].img, name);
    memset(&screen->levels[at], 0, sizeof screen->levels[at]);
    screen->levels[at].id = device->id;
    screen->levels[at].last_ms = now;
  }

  screen->levels[at].seen = tick;
  double dt = (double)(now - screen->levels[at].last_ms) / 1000.0;

  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  screen->levels[at].last_ms = now;
  daw_ui_levels_update(&screen->levels[at].v,
                       device->bypass ? NULL
                                      : daw_screen_instance(screen, device),
                       screen->p->rate, dt);

  return at;
}

void daw_screen_levels_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "levels-%d", i);
    daw_screen_img_drop(&screen->levels[i].img, name);
  }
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

/* the bars in cells */
static void bars(SCREEN *screen, CTUI_COMPOSITOR *comp,
                 const DAW_UI_LEVELS_GEO *levels_geo,
                 const DAW_UI_LEVELS_SHOWN *levels_shown, int row, int col,
                 int off) {
  const int zero = (int)lround(daw_ui_levels_x(0.0f, levels_geo->w));
  for (int band = 0; band < 4; band++) {
    if (levels_geo->bar[band] < 0) {
      continue;
    }

    const int e = daw_ui_levels_fill(levels_shown->level[band], levels_geo->w);
    for (int x = 0; x < levels_geo->w; x++) {
      const int left = e - 8 * x;
      const float at =
          DAW_UI_LEVELS_LO_DB + (float)((x + 0.5) / levels_geo->w) *
                                    (DAW_UI_LEVELS_HI_DB - DAW_UI_LEVELS_LO_DB);
      const CTUI_CELL *style =
          off ? &screen->dim : &screen->zone[daw_ui_bands_zone(at)];

      if (left > 0) {
        daw_screen_area_text(screen, comp, row + levels_geo->bar[band],
                             col + levels_geo->col + x,
                             left >= 8 ? "█" : LEFT[left], 1, style, 0);
      }

      else {
        daw_screen_area_text(screen, comp, row + levels_geo->bar[band],
                             col + levels_geo->col + x, x == zero ? "│" : "·",
                             1, &screen->dim, 0);
      }
    }
  }
}

/* a handle's track: its label, a line with ┼ at mid (its value's), ◆ at
 * its value */
static void track(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_DEVICE *device, int panel, uint32_t param, int row,
                  int col, const DAW_UI_LEVELS_GEO *levels_geo,
                  const char *label, float mid, int off) {
  const int i = slot_of(screen, panel, param);
  if (i < 0) {
    return;
  }

  const DAW_UI_SLOT *slot = &screen->lo.slot[i];
  daw_screen_area_text(screen, comp, row, col, label, (int)strlen(label),
                       &screen->dim, 0);
  const int count = (int)lround(daw_ui_handle_x(slot, mid));

  for (int x = 0; x < levels_geo->w; x++) {
    daw_screen_area_text(screen, comp, row, col + levels_geo->col + x,
                         x == count ? "┼" : "─", 1, &screen->dim, 0);
  }

  const int at = (int)lround(daw_ui_handle_x(slot, device->params[param]));
  daw_screen_area_text(screen, comp, row, col + levels_geo->col + at, "◆", 1,
                       i == screen->focus ? &screen->sel
                       : off              ? &screen->dim
                                          : &screen->accent,
                       0);
}

void daw_screen_levels_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                               int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_LEVELS levels;

  if (!daw_ui_levels(device, &device->type->pictures[ui_panel->views[idx].pic],
                     &levels)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_LEVELS_GEO levels_geo;
  daw_ui_levels_geo(ui_panel->views[idx].w, ui_panel->views[idx].h,
                    &levels_geo);

  const DAW_TRACK *the_track = daw_screen_track(screen);
  const int off = device->bypass || (the_track && the_track->frozen);
  const int slot = shown(screen, device);
  const DAW_UI_LEVELS_SHOWN *levels_shown = &screen->levels[slot].v;
  /* the bars: an image, or cells */
  const int top =
      levels_geo.bar[0] >= 0 ? levels_geo.bar[0] : levels_geo.bar[2];
  const int bh = levels_geo.bar[3] - top + 1;
  int rows[4];

  for (int bar = 0; bar < 4; bar++) {
    rows[bar] = levels_geo.bar[bar] >= 0 ? levels_geo.bar[bar] - top : -1;
  }

  DAW_SCREEN_BAND_IMG *image = &screen->levels[slot].img;
  int cell_w;
  int ch;
  int drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(screen, image, row + top, col + levels_geo.col,
                            levels_geo.w, bh, &cell_w, &ch);

  if (px) {
    daw_ui_levels_paint(off ? NULL : levels_shown, rows, off,
                        &daw_ui_levels_colors, levels_geo.w, bh, cell_w, ch,
                        px);
    char name[32];

    snprintf(name, sizeof name, "levels-%d", slot);
    drawn = daw_screen_img_put(screen, comp, image, name, row + top,
                               col + levels_geo.col, levels_geo.w, bh);
  }

  if (!drawn) {
    bars(screen, comp, &levels_geo, levels_shown, row, col, off);
  }

  if (levels_geo.bar[0] >= 0) {
    daw_screen_area_text(screen, comp, row + levels_geo.bar[0], col, "in", 2,
                         &screen->dim, 0);
  }

  daw_screen_area_text(screen, comp, row + levels_geo.bar[2], col, "out", 3,
                       &screen->dim, 0);
  /* the scale: those that fit */
  if (levels_geo.scale >= 0) {
    static const int SCALE[] = {-48, -24, -12, 0};
    int free_at = 0;

    for (int j = 0; j < 4; j++) {
      const int db = SCALE[j];
      char lab[8];
      snprintf(lab, sizeof lab, "%d", db);
      const int len = (int)strlen(lab);
      int x = (int)lround(daw_ui_levels_x((float)db, levels_geo.w)) - len / 2;

      x = x < 0 ? 0 : x;
      if (x < free_at || x + len > levels_geo.w) {
        continue;
      }

      daw_screen_area_text(screen, comp, row + levels_geo.scale,
                           col + levels_geo.col + x, lab, len, &screen->dim, 0);
      free_at = x + len + 1;
    }
  }

  if (levels_geo.gain >= 0) {
    track(screen, comp, device, panel, levels.gain, row + levels_geo.gain, col,
          &levels_geo, "gain", 0.0f, off);
  }

  if (levels_geo.balance >= 0) {
    track(screen, comp, device, panel, levels.balance, row + levels_geo.balance,
          col, &levels_geo, "bal", 0.0f, off);
  }

  /* the gain and the balance, the louder peak out at the end */
  if (levels_geo.figures >= 0) {
    const int gi = slot_of(screen, panel, levels.gain);
    const int bi = slot_of(screen, panel, levels.balance);
    char fg[24];
    char feedback_text[24];

    snprintf(fg, sizeof fg, "%+.1f dB", (double)device->params[levels.gain]);
    snprintf(feedback_text, sizeof feedback_text, "bal %+.2f",
             (double)device->params[levels.balance]);
    const int len = (int)strlen(fg);
    const int text_len = (int)strlen(feedback_text);
    int at = 0;
    const int w = levels_geo.col + levels_geo.w;

    if (len <= w) {
      daw_screen_area_text(
          screen, comp, row + levels_geo.figures, col, fg, len,
          gi >= 0 && gi == screen->focus ? &screen->sel : &screen->dim, 0);
      at = len;
    }

    if (at + 1 + text_len <= w && device->params[levels.balance] != 0.0f) {
      daw_screen_area_text(
          screen, comp, row + levels_geo.figures, col + at + 1, feedback_text,
          text_len,
          bi >= 0 && bi == screen->focus ? &screen->sel : &screen->dim, 0);
      at += 1 + text_len;
    }

    const float out = levels_shown->level[2] > levels_shown->level[3]
                          ? levels_shown->level[2]
                          : levels_shown->level[3];
    char fo[24];
    const int live = !off && isfinite(out);
    snprintf(fo, sizeof fo, live ? "%.1f" : "--", (double)out);
    const int no = (int)strlen(fo);

    if (at + 1 + no <= w) {
      daw_screen_area_text(
          screen, comp, row + levels_geo.figures, col + w - no, fo, no,
          live ? &screen->zone[daw_ui_bands_zone(out)] : &screen->dim, 0);
    }
  }
}
