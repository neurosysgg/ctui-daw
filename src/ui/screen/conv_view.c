/* daw.convolver's picture on its panel (d12): the response's name, its
 * level as kept (ui/irview.h) in braille bars, its length and layout;
 * clicked, the browser at the Impulses folder (the response picked in
 * its own, if it's there; else Factory). */

#include "screen_internal.h"

#include "engine/instruments/granular.h"
#include "ui/irview.h"

void daw_screen_ir_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  const int row = p->views[k].row, col = p->views[k].col;
  enum { W = DAW_UI_SLOT_W - 1, DOTS = 2 * W, H = 8 };
  const CTUI_CELL *st = d->bypass ? &s->dim : &s->text,
                  *line = d->bypass ? &s->dim : &s->accent;
  char name[64], what[32];
  daw_ui_ir_name(d, name, sizeof name);
  daw_ui_ir_what(d, what, sizeof what);
  daw_screen_area_text(s, c, row, col, name, W, st, 0);
  float y[DOTS];
  unsigned char bits[W * 2];
  memset(bits, 0, sizeof bits);
  if (daw_ui_ir_levels(d, y, DOTS)) {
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
      char u[4];
      daw_screen_braille(u, bits[r * W + x]);
      daw_screen_area_text(s, c, row + 1 + r, col + x,
                           bits[r * W + x] ? u : " ", 1, line, 0);
    }
  }
  daw_screen_area_text(s, c, row + 3, col, what, W, &s->dim, 0);
}

void daw_screen_ir_browse(SCREEN *s, const DAW_DEVICE *d) {
  char dir[4096];
  if (!daw_impulses_dir(dir, sizeof dir)) {
    return;
  }
  const DAW_SAMPLE *smp = d->data;
  const size_t n = strlen(dir);
  char at[4096] = "";
  const char *pick = NULL;
  /* the response's own folder, it picked, when it's one of these */
  if (smp && smp->path && !strncmp(smp->path, dir, n) && smp->path[n] == '/') {
    snprintf(at, sizeof at, "%s", smp->path);
    char *slash = strrchr(at, '/');
    *slash = '\0';
    pick = slash + 1;
  }
  if (!pick || !daw_browser_open(&s->br, at, pick)) {
    daw_browser_open(&s->br, dir, "Factory");
  }
  s->br_on = s->br_focus = 1;
  snprintf(s->msg, sizeof s->msg,
           "Enter loads an impulse response onto the Convolver.");
}

/* daw.granular's picture: the file's name and length, its waveform with
 * the stretch the grains come from lit and their position marked, across
 * the view's cells; clicked, the browser */
void daw_screen_grain_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  const int row = p->views[k].row, col = p->views[k].col;
  const int w = p->views[k].w - 1, h = p->views[k].h - 1;
  enum { MAX_W = 96 };
  if (w < 2 || w > MAX_W || h < 2) {
    return;
  }
  const int rows = h - 1, dots = 2 * w, high = 4 * rows;
  const CTUI_CELL *st = d->bypass ? &s->dim : &s->text;
  char name[64];
  daw_ui_ir_name(d, name, sizeof name);
  daw_screen_area_text(s, c, row, col, name, w, st, 0);
  float y[MAX_W * 2];
  if (!daw_ui_grain_levels(d, y, dots)) {
    return;
  }
  const DAW_SAMPLE *smp = d->data;
  unsigned char *bits = calloc((size_t)w * (size_t)rows, 1);
  if (!bits) {
    return;
  }
  for (int x = 0; x < dots; x++) {
    /* mirrored about the middle: at least the centre line */
    const int half = (int)(y[x] * (float)high * 0.5f + 0.5f);
    const int a = high / 2 - (half ? half : 1), b = high / 2 + half;
    for (int q = a; q < b + (half ? 0 : 1) && q < high; q++) {
      daw_screen_dot(bits, w, x, q);
    }
  }
  double from, to;
  daw_ui_grain_span(d, &from, &to);
  const int at = (int)(d->params[GRN_POSITION] * 0.01 * (w - 1) + 0.5);
  for (int r = 0; r < rows; r++) {
    for (int x = 0; x < w; x++) {
      char u[4];
      const unsigned char b = bits[r * w + x];
      daw_screen_braille(u, b);
      const double m = (x + 0.5) / w;
      const int lit = !d->bypass && m >= from && m <= to;
      daw_screen_area_text(s, c, row + 1 + r, col + x, b ? u : " ", 1,
                           lit ? &s->accent : &s->dim, 0);
      if (x == at && r == rows - 1) {
        daw_screen_area_text(s, c, row + 1 + r, col + x, "▲", 1,
                             d->bypass ? &s->dim : &s->text, 0);
      }
    }
  }
  free(bits);
  char what[32];
  snprintf(what, sizeof what, "%.1fs %s",
           smp->rate ? (double)smp->frame_count / smp->rate : 0.0,
           smp->channels == 1 ? "mono" : "stereo");
  const int n = (int)strlen(what);
  if (n + 1 < w) {
    daw_screen_area_text(s, c, row, col + w - n, what, n, &s->dim, 0);
  }
}

void daw_screen_grain_browse(SCREEN *s, const DAW_DEVICE *d) {
  const DAW_SAMPLE *smp = d->data;
  char at[4096] = "";
  const char *pick = NULL;
  if (smp && smp->path && strrchr(smp->path, '/')) {
    snprintf(at, sizeof at, "%s", smp->path);
    char *slash = strrchr(at, '/');
    *slash = '\0';
    pick = slash + 1;
  }
  if (pick) {
    daw_browser_open(&s->br, at, pick);
  }
  s->br_on = s->br_focus = 1;
  snprintf(s->msg, sizeof s->msg, "Enter loads a sample onto the Granular.");
}
