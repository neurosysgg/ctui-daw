/* An arpeggiator's pattern on its panel (ui/steps.h): what it plays of a
 * Cmaj7 held for two bars, as a piano roll in half blocks (two pitches a
 * row), the louder notes brighter; its style over it, the bars and beats
 * under it. No handles. Under kitty the roll is an image (ui/steps.h's
 * paint: to the pixel), as the band display's. */

#include "screen_internal.h"

#include "ui/steps.h"

/* `device`'s slot (the one longest unseen reused) */
static int slot(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->steps_tick;
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->steps[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->steps[i].seen < screen->steps[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    char name[32];

    snprintf(name, sizeof name, "steps-%d", at);
    daw_screen_img_drop(&screen->steps[at].img, name);
    memset(&screen->steps[at], 0, sizeof screen->steps[at]);
    screen->steps[at].id = device->id;
  }

  screen->steps[at].seen = tick;
  return at;
}

void daw_screen_steps_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "steps-%d", i);
    daw_screen_img_drop(&screen->steps[i].img, name);
  }
}

/* the roll in cells: a cell's two halves, each lit by a note in it */
static void cells(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_UI_STEPS *steps, const DAW_UI_STEPS_GEO *steps_geo,
                  int row, int col, int off) {
  const int w = steps_geo->plot_w;
  const int h = steps_geo->plot_h;
  unsigned char half[128 * 32]; /* bit 1 the lower half, 2 the upper */

  if ((size_t)w * (size_t)h > sizeof half) {
    return;
  }

  memset(half, 0, sizeof half);
  for (size_t i = 0; i < steps->n; i++) {
    const DAW_ARP_STEP *step = &steps->step[i];
    const int hf = daw_ui_steps_half(steps, step->pitch, h);
    const int y = h - 1 - hf / 2;
    int x0 = (int)floor(daw_ui_steps_x(step->beat, w));
    int x1 = (int)ceil(daw_ui_steps_x(step->beat + step->length, w)) - 1;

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
        daw_screen_area_text(screen, comp, row + steps_geo->plot_row + y,
                             col + steps_geo->plot_col + x, GLYPH[b], 1,
                             off ? &screen->dim : &screen->zone[0], 0);
      }

      else if (beat[x]) {
        daw_screen_area_text(screen, comp, row + steps_geo->plot_row + y,
                             col + steps_geo->plot_col + x,
                             beat[x] == 2 ? "┊" : "·", 1, &screen->dim, 0);
      }
    }
  }
}

void daw_screen_steps_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;

  if (!daw_ui_steps_is(device,
                       &device->type->pictures[ui_panel->views[idx].pic])) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_STEPS_GEO steps_geo;
  daw_ui_steps_geo(ui_panel->views[idx].w, ui_panel->views[idx].h, &steps_geo);

  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const int at = slot(screen, device);
  const DAW_UI_STEPS *steps =
      daw_ui_steps(&screen->steps[at].st, device, screen->p->rate);
  const int row0 = row + steps_geo.plot_row;
  const int x0 = col + steps_geo.plot_col;
  DAW_SCREEN_BAND_IMG *image = &screen->steps[at].img;
  int cell_w;
  int ch;
  int drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(screen, image, row0, x0, steps_geo.plot_w,
                            steps_geo.plot_h, &cell_w, &ch);

  if (px) {
    daw_ui_steps_paint(steps, off, &daw_ui_steps_colors, steps_geo.plot_w,
                       steps_geo.plot_h, cell_w, ch, px);
    char name[32];

    snprintf(name, sizeof name, "steps-%d", at);
    drawn = daw_screen_img_put(screen, comp, image, name, row0, x0,
                               steps_geo.plot_w, steps_geo.plot_h);
  }

  if (!drawn) {
    cells(screen, comp, steps, &steps_geo, row, col, off);
  }

  /* its style, the chord it's given */
  if (steps_geo.figures >= 0) {
    const DAW_PARAM_INFO *info = &device->type->params[0];
    const int style = (int)device->params[0];
    char file_name[48];
    snprintf(file_name, sizeof file_name, "%s",
             info->labels && style >= 0 && style <= (int)info->max
                 ? info->labels[style]
                 : "");
    const int len = (int)strlen(file_name);

    if (len <= steps_geo.plot_w) {
      daw_screen_area_text(screen, comp, row + steps_geo.figures, x0, file_name,
                           len, &screen->text, 0);
    }

    static const char HELD[] = "Cmaj7 held";
    const int hn = (int)sizeof HELD - 1;

    if (len + 1 + hn <= steps_geo.plot_w) {
      daw_screen_area_text(screen, comp, row + steps_geo.figures,
                           x0 + steps_geo.plot_w - hn, HELD, hn, &screen->dim,
                           0);
    }
  }

  if (steps_geo.axis < 0) {
    return;
  }

  daw_screen_area_text(screen, comp, row + steps_geo.axis, x0, "1", 1,
                       &screen->dim, 0);
  const int two = (int)lround(daw_ui_steps_x(4.0, steps_geo.plot_w));

  if (two + 1 < steps_geo.plot_w) {
    daw_screen_area_text(screen, comp, row + steps_geo.axis, x0 + two, "2", 1,
                         &screen->dim, 0);
  }
}
