#define _POSIX_C_SOURCE 200809L

/* Project info: File > Project info... -- a box over everything with the
 * song's fields (model.h's DAW_INFO), a line each. Enter types one, Enter
 * again puts it in (an undo step), Esc leaves it as it was. Saved with the
 * song, tags in its exports (io/export.c). */

#include "screen_internal.h"

enum { ROW_GO = DAW_INFO_FIELDS, ROWS };

void daw_screen_info_open(SCREEN *s) {
  s->nf.on = 1;
  s->nf.row = 0;
  s->nf.editing = 0;
}

static void put_in(SCREEN *s) {
  const DAW_INFO f = (DAW_INFO)s->nf.row;
  s->nf.editing = 0;
  daw_screen_edit(s, "Project info");
  daw_ui_info_set(s->h, s->p, f, s->nf.text);
  daw_screen_done(s);
}

/* --- drawing ------------------------------------------------------------ */

/* v's end that fits in w cells (being typed: the caret's end shown) */
static const char *tail(const char *v, int w) {
  while (*v && ctui_utf8_width(v) > w) {
    v++;
    while ((*v & 0xc0) == 0x80) {
      v++;
    }
  }
  return v;
}

void daw_screen_info_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  const int w = cols - 8 < 76 ? cols - 8 : 76, h = ROWS + 4;
  const int x0 = (cols - w) / 2, y0 = (rows - h) / 2, y1 = y0 + h - 1;
  if (w < 30 || h > rows) {
    return;
  }
  for (int y = y0; y <= y1; y++) {
    daw_screen_fill(s, c, y, x0, w, " ", &s->text);
  }
  daw_screen_fill(s, c, y0, x0 + 1, w - 2, "─", &s->accent);
  daw_screen_fill(s, c, y1, x0 + 1, w - 2, "─", &s->accent);
  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(s, c, y, x0, "│", &s->accent);
    daw_screen_put(s, c, y, x0 + w - 1, "│", &s->accent);
  }
  daw_screen_put(s, c, y0, x0, "┌", &s->accent);
  daw_screen_put(s, c, y0, x0 + w - 1, "┐", &s->accent);
  daw_screen_put(s, c, y1, x0, "└", &s->accent);
  daw_screen_put(s, c, y1, x0 + w - 1, "┘", &s->accent);
  daw_screen_put(s, c, y0, x0 + 2, " PROJECT INFO ", &s->accent);
  const int vw = w - 15;
  for (int r = 0; r < ROWS; r++) {
    const int y = y0 + 1 + r + (r == ROW_GO);
    const int sel = r == s->nf.row;
    const CTUI_CELL *st = sel ? &s->sel : &s->text;
    if (r == ROW_GO) {
      daw_screen_put_mid(s, c, y, x0 + 1, "[ Done ]", w - 2, st);
      continue;
    }
    daw_screen_fill(s, c, y, x0 + 1, w - 2, " ", st);
    daw_screen_put_cut(s, c, y, x0 + 2, daw_ui_info_label((DAW_INFO)r), 10,
                       sel ? st : &s->dim);
    char v[DAW_UI_INFO_TEXT + 8];
    if (sel && s->nf.editing) {
      snprintf(v, sizeof v, "%s▏", s->nf.text);
      daw_screen_put_cut(s, c, y, x0 + 13, tail(v, vw), vw, st);
      continue;
    }
    snprintf(v, sizeof v, "%s", s->p->info[r] ? s->p->info[r] : "");
    for (char *n = v; *n; n++) {
      *n = *n == '\n' ? ' ' : *n; /* a comment's lines on one */
    }
    daw_screen_put_cut(s, c, y, x0 + 13, v, vw, st);
  }
  daw_screen_put_cut(s, c, y1 - 1, x0 + 2,
                     s->nf.editing ? "Type  Enter put it in  Esc leave it"
                                   : "↑ ↓ pick  Enter type  Del clear  "
                                     "Esc close",
                     w - 4, &s->dim);
}

/* --- keys ---------------------------------------------------------------- */

void daw_screen_info_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (s->nf.editing) {
    if (k->type == CTUI_KEY_ENTER) {
      put_in(s);
    } else if (k->type == CTUI_KEY_ESC) {
      s->nf.editing = 0;
    } else if (k->type == CTUI_KEY_CHAR && (k->ch == 0x7f || k->ch == 8)) {
      daw_ui_text_back(s->nf.text);
    } else if (k->type == CTUI_KEY_CHAR && k->ch == 0x15) {
      s->nf.text[0] = '\0'; /* ctrl+U */
    } else if (k->type == CTUI_KEY_CHAR) {
      daw_ui_text_type(s->nf.text, sizeof s->nf.text, k->ch);
    }
    return;
  }
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->nf.on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    s->nf.row = (s->nf.row + (k->type == CTUI_KEY_UP ? ROWS - 1 : 1)) % ROWS;
    return;
  case CTUI_KEY_DELETE:
    if (s->nf.row < ROW_GO) {
      s->nf.text[0] = '\0';
      put_in(s);
    }
    return;
  case CTUI_KEY_ENTER:
    if (s->nf.row == ROW_GO) {
      s->nf.on = 0;
      return;
    }
    {
      const char *v = s->p->info[s->nf.row];
      if (v && strlen(v) >= sizeof s->nf.text) {
        snprintf(s->msg, sizeof s->msg,
                 "Project info: too long to edit here (%zu bytes).", strlen(v));
        return;
      }
      snprintf(s->nf.text, sizeof s->nf.text, "%s", v ? v : "");
      s->nf.editing = 1;
    }
    return;
  default:
    return;
  }
}
