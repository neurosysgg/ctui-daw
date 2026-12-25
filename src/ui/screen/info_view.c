#define _POSIX_C_SOURCE 200809L

/* Project info: File > Project info... -- a box over everything with the
 * song's fields (model.h's DAW_INFO), a line each. Enter types one, Enter
 * again puts it in (an undo step), Esc leaves it as it was. Saved with the
 * song, tags in its exports (io/export.c). */

#include "screen_internal.h"

enum { ROW_GO = DAW_INFO_FIELDS, ROWS };

void daw_screen_info_open(SCREEN *screen) {
  screen->nf.on = 1;
  screen->nf.row = 0;
  screen->nf.editing = 0;
}

static void put_in(SCREEN *screen) {
  const DAW_INFO info = (DAW_INFO)screen->nf.row;
  screen->nf.editing = 0;
  daw_screen_edit(screen, "Project info");
  daw_ui_info_set(screen->h, screen->p, info, screen->nf.text);
  daw_screen_done(screen);
}

/* --- drawing ------------------------------------------------------------ */

/* `value`'s end that fits in w cells (being typed: the caret's end shown) */
static const char *tail(const char *value, int w) {
  while (*value && ctui_utf8_width(value) > w) {
    value++;
    while ((*value & 0xc0) == 0x80) {
      value++;
    }
  }

  return value;
}

void daw_screen_info_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                          int cols) {
  const int w = cols - 8 < 76 ? cols - 8 : 76;
  const int h = ROWS + 4;
  const int x0 = (cols - w) / 2;
  const int y0 = (rows - h) / 2;
  const int y1 = y0 + h - 1;

  if (w < 30 || h > rows) {
    return;
  }

  for (int y = y0; y <= y1; y++) {
    daw_screen_fill(screen, comp, y, x0, w, " ", &screen->text);
  }

  daw_screen_fill(screen, comp, y0, x0 + 1, w - 2, "─", &screen->accent);
  daw_screen_fill(screen, comp, y1, x0 + 1, w - 2, "─", &screen->accent);

  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(screen, comp, y, x0, "│", &screen->accent);
    daw_screen_put(screen, comp, y, x0 + w - 1, "│", &screen->accent);
  }

  daw_screen_put(screen, comp, y0, x0, "┌", &screen->accent);
  daw_screen_put(screen, comp, y0, x0 + w - 1, "┐", &screen->accent);
  daw_screen_put(screen, comp, y1, x0, "└", &screen->accent);
  daw_screen_put(screen, comp, y1, x0 + w - 1, "┘", &screen->accent);
  daw_screen_put(screen, comp, y0, x0 + 2, " PROJECT INFO ", &screen->accent);
  const int value_w = w - 15;

  for (int r = 0; r < ROWS; r++) {
    const int y = y0 + 1 + r + (r == ROW_GO);
    const int sel = r == screen->nf.row;
    const CTUI_CELL *style = sel ? &screen->sel : &screen->text;

    if (r == ROW_GO) {
      daw_screen_put_mid(screen, comp, y, x0 + 1, "[ Done ]", w - 2, style);
      continue;
    }

    daw_screen_fill(screen, comp, y, x0 + 1, w - 2, " ", style);
    daw_screen_put_cut(screen, comp, y, x0 + 2, daw_ui_info_label((DAW_INFO)r),
                       10, sel ? style : &screen->dim);
    char value[DAW_UI_INFO_TEXT + 8];

    if (sel && screen->nf.editing) {
      snprintf(value, sizeof value, "%s▏", screen->nf.text);
      daw_screen_put_cut(screen, comp, y, x0 + 13, tail(value, value_w),
                         value_w, style);
      continue;
    }

    snprintf(value, sizeof value, "%s",
             screen->p->info[r] ? screen->p->info[r] : "");
    for (char *name = value; *name; name++) {
      *name = *name == '\n' ? ' ' : *name; /* a comment's lines on one */
    }

    daw_screen_put_cut(screen, comp, y, x0 + 13, value, value_w, style);
  }

  daw_screen_put_cut(screen, comp, y1 - 1, x0 + 2,
                     screen->nf.editing ? "Type  Enter put it in  Esc leave it"
                                        : "↑ ↓ pick  Enter type  Del clear  "
                                          "Esc close",
                     w - 4, &screen->dim);
}

/* --- keys ---------------------------------------------------------------- */

void daw_screen_info_key(SCREEN *screen,
                         const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (screen->nf.editing) {
    if (keypress->type == CTUI_KEY_ENTER) {
      put_in(screen);
    }

    else if (keypress->type == CTUI_KEY_ESC) {
      screen->nf.editing = 0;
    }

    else if (keypress->type == CTUI_KEY_CHAR &&
             (keypress->ch == 0x7f || keypress->ch == 8)) {
      daw_ui_text_back(screen->nf.text);
    }

    else if (keypress->type == CTUI_KEY_CHAR && keypress->ch == 0x15) {
      screen->nf.text[0] = '\0'; /* ctrl+U */
    }

    else if (keypress->type == CTUI_KEY_CHAR) {
      daw_ui_text_type(screen->nf.text, sizeof screen->nf.text, keypress->ch);
    }

    return;
  }

  switch (keypress->type) {
  case CTUI_KEY_ESC:
    screen->nf.on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    screen->nf.row =
        (screen->nf.row + (keypress->type == CTUI_KEY_UP ? ROWS - 1 : 1)) %
        ROWS;
    return;
  case CTUI_KEY_DELETE:
    if (screen->nf.row < ROW_GO) {
      screen->nf.text[0] = '\0';
      put_in(screen);
    }

    return;
  case CTUI_KEY_ENTER:
    if (screen->nf.row == ROW_GO) {
      screen->nf.on = 0;
      return;
    }

    {
      const char *info = screen->p->info[screen->nf.row];
      if (info && strlen(info) >= sizeof screen->nf.text) {
        snprintf(screen->msg, sizeof screen->msg,
                 "Project info: too long to edit here (%zu bytes).",
                 strlen(info));
        return;
      }

      snprintf(screen->nf.text, sizeof screen->nf.text, "%s", info ? info : "");
      screen->nf.editing = 1;
    }

    return;
  default:
    return;
  }
}
