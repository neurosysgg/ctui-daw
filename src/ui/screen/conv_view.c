/* daw.convolver's picture on its panel (d12): the response's name, its
 * level as kept (ui/irview.h) in braille bars, its length and layout;
 * clicked, the browser at the Impulses folder (the response picked in
 * its own, if it's there; else Factory). */

#include "screen_internal.h"

#include "engine/instruments/granular.h"
#include "ui/irview.h"

void daw_screen_ir_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                           int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  enum { W = DAW_UI_SLOT_W - 1, DOTS = 2 * W, H = 8 };
  const CTUI_CELL *style = device->bypass ? &screen->dim : &screen->text;
  const CTUI_CELL *line = device->bypass ? &screen->dim : &screen->accent;
  char name[64];
  char what[32];

  daw_ui_ir_name(device, name, sizeof name);
  daw_ui_ir_what(device, what, sizeof what);
  daw_screen_area_text(screen, comp, row, col, name, W, style, 0);
  float y[DOTS];
  unsigned char bits[W * 2];

  memset(bits, 0, sizeof bits);
  if (daw_ui_ir_levels(device, y, DOTS)) {
    for (int x = 0; x < DOTS; x++) {
      /* a bar up from the bottom: none at -60 dB, all eight at 0 */
      const int h = (int)(y[x] * H + 0.5f);
      for (int q = H - h; q < H; q++) {
        daw_screen_dot(bits, W, x, q);
      }
    }
  }

  for (int r = 0; r < 2; r++) {
    for (int x = 0; x < W; x++) {
      char glyph[4];
      daw_screen_braille(glyph, bits[r * W + x]);
      daw_screen_area_text(screen, comp, row + 1 + r, col + x,
                           bits[r * W + x] ? glyph : " ", 1, line, 0);
    }
  }

  daw_screen_area_text(screen, comp, row + 3, col, what, W, &screen->dim, 0);
}

void daw_screen_ir_browse(SCREEN *screen, const DAW_DEVICE *device) {
  char dir[4096];
  if (!daw_impulses_dir(dir, sizeof dir)) {
    return;
  }

  const DAW_SAMPLE *sample = device->data;
  const size_t len = strlen(dir);
  char at[4096] = "";
  const char *pick = NULL;

  /* the response's own folder, it picked, when it's one of these */
  if (sample && sample->path && !strncmp(sample->path, dir, len) &&
      sample->path[len] == '/') {
    snprintf(at, sizeof at, "%s", sample->path);
    char *slash = strrchr(at, '/');

    *slash = '\0';
    pick = slash + 1;
  }

  if (!pick || !daw_browser_open(&screen->br, at, pick)) {
    daw_browser_open(&screen->br, dir, "Factory");
  }

  screen->br_on = screen->br_focus = 1;
  snprintf(screen->msg, sizeof screen->msg,
           "Enter loads an impulse response onto the Convolver.");
}

/* daw.granular's picture: the file's name and length, its waveform with
 * the stretch the grains come from lit and their position marked, across
 * the view's cells; clicked, the browser */
void daw_screen_grain_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  const int w = ui_panel->views[idx].w - 1;
  const int h = ui_panel->views[idx].h - 1;

  enum { MAX_W = 96 };
  if (w < 2 || w > MAX_W || h < 2) {
    return;
  }

  const int rows = h - 1;
  const int dots = 2 * w;
  const int high = 4 * rows;
  const CTUI_CELL *style = device->bypass ? &screen->dim : &screen->text;
  char name[64];

  daw_ui_ir_name(device, name, sizeof name);
  daw_screen_area_text(screen, comp, row, col, name, w, style, 0);
  float y[MAX_W * 2];

  if (!daw_ui_grain_levels(device, y, dots)) {
    return;
  }

  const DAW_SAMPLE *sample = device->data;
  unsigned char *bits = calloc((size_t)w * (size_t)rows, 1);

  if (!bits) {
    return;
  }

  for (int x = 0; x < dots; x++) {
    /* mirrored about the middle: at least the centre line */
    const int half = (int)(y[x] * (float)high * 0.5f + 0.5f);
    const int a = high / 2 - (half ? half : 1);
    const int b = high / 2 + half;

    for (int q = a; q < b + (half ? 0 : 1) && q < high; q++) {
      daw_screen_dot(bits, w, x, q);
    }
  }

  double from;
  double to;
  daw_ui_grain_span(device, &from, &to);

  const int at = (int)(device->params[GRN_POSITION] * 0.01 * (w - 1) + 0.5);
  for (int r = 0; r < rows; r++) {
    for (int x = 0; x < w; x++) {
      char glyph[4];
      const unsigned char b = bits[r * w + x];
      daw_screen_braille(glyph, b);
      const double m = (x + 0.5) / w;
      const int lit = !device->bypass && m >= from && m <= to;

      daw_screen_area_text(screen, comp, row + 1 + r, col + x, b ? glyph : " ",
                           1, lit ? &screen->accent : &screen->dim, 0);
      if (x == at && r == rows - 1) {
        daw_screen_area_text(screen, comp, row + 1 + r, col + x, "▲", 1,
                             device->bypass ? &screen->dim : &screen->text, 0);
      }
    }
  }

  free(bits);
  char what[32];
  snprintf(what, sizeof what, "%.1fs %s",
           sample->rate ? (double)sample->frame_count / sample->rate : 0.0,
           sample->channels == 1 ? "mono" : "stereo");
  const int len = (int)strlen(what);

  if (len + 1 < w) {
    daw_screen_area_text(screen, comp, row, col + w - len, what, len,
                         &screen->dim, 0);
  }
}

void daw_screen_grain_browse(SCREEN *screen, const DAW_DEVICE *device) {
  const DAW_SAMPLE *sample = device->data;
  char at[4096] = "";
  const char *pick = NULL;

  if (sample && sample->path && strrchr(sample->path, '/')) {
    snprintf(at, sizeof at, "%s", sample->path);
    char *slash = strrchr(at, '/');

    *slash = '\0';
    pick = slash + 1;
  }

  if (pick) {
    daw_browser_open(&screen->br, at, pick);
  }

  screen->br_on = screen->br_focus = 1;
  snprintf(screen->msg, sizeof screen->msg,
           "Enter loads a sample onto the Granular.");
}
