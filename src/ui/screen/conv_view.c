/* daw.convolver's picture on its panel (d12): the response's name, its
 * level as kept (ui/irview.h) in braille bars, its length and layout;
 * clicked, the browser at the Impulses folder (the response picked in
 * its own, if it's there; else Factory). */

#include "screen_internal.h"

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
