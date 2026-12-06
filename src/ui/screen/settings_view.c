#define _POSIX_C_SOURCE 200809L

/* The Settings view (notes/settings.md st1): File > Settings... (ctrl+,)
 * over everything -- config.json's keys under General / Audio / Look
 * (ui/settings.h), the commands' keys under Keys (keys_view.c), each change
 * written into the file at once (in place, the user's comments kept:
 * io/config.h) and applied to the session where it can be; the rest say they
 * wait for the next start. */

#include "screen_internal.h"

#include "io/config.h"
#include "ui/theme.h"

#define W_SECTIONS 14 /* the sections' column */
#define W_LABEL 20
#define W_MAX 96 /* the box's widest */
#define KEYS_ROWS 12

/* the box, centred: as wide as reads well, as tall as the longest
 * section with the lines under it (a row's help, the file, the keys) */
static void box(int rows, int cols, int *x0, int *y0, int *w, int *h) {
  int most = DAW_SET_SECTIONS;
  for (int k = 0; k < DAW_SET_SECTIONS; k++) {
    int n;
    daw_settings_first(k, &n);
    most = n > most ? n : most;
  }
  /* the Keys section's commands want more rows than any other's: as
   * many as the window has, up to KEYS_ROWS */
  const int keys = rows - 8 < KEYS_ROWS ? rows - 8 : KEYS_ROWS;
  most = keys > most ? keys : most;
  *w = cols - 8 < W_MAX ? cols - 8 : W_MAX;
  *h = most + 7;
  *x0 = (cols - *w) / 2;
  *y0 = (rows - 1 - *h) / 2;
}

/* row i's value from the config (its default when it isn't set) */
static void load_row(DAW_SETTINGS *st, int i) {
  const DAW_SETTING *d = &daw_settings[i];
  const DAW_CONFIG *cfg = daw_config_user();
  daw_settings_reset(st, i);
  const CTUI_JSON *v = daw_config_get(cfg, d->key);
  if (!v) {
    return;
  }
  DAW_SET_VALUE *sv = &st->v[i];
  switch (d->kind) {
  case DAW_SET_NUMBER:
    sv->num = daw_settings_clamp(d, ctui_json_num(v, d->def));
    break;
  case DAW_SET_BOOL:
    sv->num = ctui_json_bool(v, d->def != 0);
    break;
  case DAW_SET_CHOICE:
  case DAW_SET_TEXT:
    if (v->type == CTUI_JSON_OBJECT) { /* a look of the user's own */
      snprintf(sv->text, sizeof sv->text, "%s (custom)",
               ctui_json_str(ctui_json_get(v, "base"), "?"));
    } else {
      snprintf(sv->text, sizeof sv->text, "%s",
               ctui_json_str(v, d->def_text ? d->def_text : ""));
    }
    break;
  }
  sv->set = daw_config_has(cfg, d->key);
}

/* the themes found, the Theme row's choices (the UI thread's) */
static DAW_THEME_ENTRY themes[DAW_THEMES];
static const char *theme_names[DAW_THEMES];

void daw_screen_settings_open(SCREEN *s) {
  const int section = s->set.section; /* where it was left */
  const int act = s->set.act, act_top = s->set.act_top;
  daw_settings_init(&s->set);
  s->set.act = act;
  s->set.act_top = act_top;
  const int n = daw_theme_list(themes, DAW_THEMES);
  for (int i = 0; i < n; i++) {
    theme_names[i] = themes[i].name;
  }
  daw_settings_choices(&s->set, daw_settings_find("theme"), theme_names, n);
  for (int i = 0; i < daw_settings_n; i++) {
    load_row(&s->set, i);
  }
  daw_settings_section(&s->set, section);
  s->set_on = 1;
  const DAW_CONFIG *cfg = daw_config_user();
  if (cfg->error[0]) {
    snprintf(s->msg, sizeof s->msg,
             "config.json doesn't parse (%.300s): changes are this "
             "session's only.",
             cfg->error);
  }
}

/* the session told of key's new value */
static void apply(SCREEN *s, const char *key) {
  const DAW_CONFIG *cfg = daw_config_user();
  if (!strcmp(key, "autosave")) {
    s->auto_ms = (long long)(daw_config_number(cfg, key, 60.0) * 1000.0);
  } else if (!strcmp(key, "record_offset_ms")) {
    s->rec_offset_ms = daw_config_number(cfg, key, 0.0);
  } else if (!strcmp(key, "sysex_gap_ms")) {
    s->sx.gap_ms = daw_config_number(cfg, key, 20.0);
  } else if (!strcmp(key, "desktop_scaling")) {
    daw_screen_desktop_scaling(s, daw_config_bool(cfg, key, 1));
  } else if (!strcmp(key, "look")) {
    daw_screen_look_apply(s);
  } else if (!strcmp(key, "theme")) {
    char why[600];
    const int ok = daw_screen_theme_load(why, sizeof why);
    daw_screen_look_apply(s);
    if (!ok) {
      snprintf(s->msg, sizeof s->msg, "%s", why);
    }
  }
}

/* row i as it stands now into the file, then the session */
static void commit(SCREEN *s, int i) {
  const DAW_SETTING *d = &daw_settings[i];
  const DAW_SET_VALUE *v = &s->set.v[i];
  DAW_CONFIG *cfg = daw_config_user();
  char err[512] = "";
  int ok;
  if (!v->set) {
    ok = daw_config_set(cfg, d->key, NULL, err, sizeof err);
  } else if (d->kind == DAW_SET_NUMBER) {
    ok = daw_config_set_number(cfg, d->key, v->num, err, sizeof err);
  } else if (d->kind == DAW_SET_BOOL) {
    ok = daw_config_set_bool(cfg, d->key, v->num != 0, err, sizeof err);
  } else {
    ok = daw_config_set_str(cfg, d->key, v->text, err, sizeof err);
  }
  s->msg[0] = '\0';
  apply(s, d->key);
  char text[256];
  daw_settings_text(&s->set, i, text, sizeof text);
  if (!ok) {
    snprintf(s->msg, sizeof s->msg, "%s: %.200s (%.300s)", d->label, text, err);
  } else if (d->when == DAW_SET_RESTART) {
    snprintf(s->msg, sizeof s->msg, "%s: %.200s, from the next start.",
             d->label, text);
  } else if (strcmp(d->key, "desktop_scaling") || !s->window) {
    if (!s->msg[0]) { /* a broken look says why */
      snprintf(s->msg, sizeof s->msg, "%s: %.200s.", d->label, text);
    }
  } /* desktop scaling in a window says its own */
}

/* --- drawing ------------------------------------------------------------ */

static void frame(SCREEN *s, CTUI_COMPOSITOR *c, int x0, int y0, int w, int h) {
  const int y1 = y0 + h - 1;
  for (int y = y0; y <= y1; y++) {
    daw_screen_fill(s, c, y, x0, w, " ", &s->text);
  }
  daw_screen_fill(s, c, y0, x0 + 1, w - 2, "─", &s->accent);
  daw_screen_fill(s, c, y1, x0 + 1, w - 2, "─", &s->accent);
  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(s, c, y, x0, "│", &s->accent);
    daw_screen_put(s, c, y, x0 + w - 1, "│", &s->accent);
    daw_screen_put(s, c, y, x0 + W_SECTIONS, "│", &s->frame);
  }
  daw_screen_put(s, c, y0, x0, "┌", &s->accent);
  daw_screen_put(s, c, y0, x0 + w - 1, "┐", &s->accent);
  daw_screen_put(s, c, y1, x0, "└", &s->accent);
  daw_screen_put(s, c, y1, x0 + w - 1, "┘", &s->accent);
}

/* v's end that fits in w cells (the caret's end shown while typing) */
static const char *tail(const char *v, int w) {
  while (*v && ctui_utf8_width(v) > w) {
    v++;
    while ((*v & 0xc0) == 0x80) {
      v++;
    }
  }
  return v;
}

/* where the file is, or why it isn't written */
static void where(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_CONFIG *cfg, int x,
                  int y, int w) {
  char text[4200];
  if (cfg->error[0]) {
    snprintf(text, sizeof text, "%.3800s doesn't parse: %.300s", cfg->path,
             cfg->error);
  } else {
    snprintf(text, sizeof text, "Written to %s",
             cfg->path[0] ? cfg->path : "(no home: this session only)");
  }
  daw_screen_put_cut(s, c, y, x, text, w, cfg->error[0] ? &s->warn : &s->dim);
}

void daw_screen_settings_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows,
                              int cols) {
  int x0, y0, w, h;
  box(rows, cols, &x0, &y0, &w, &h);
  if (w < 50 || y0 < 0) {
    return;
  }
  s->set_x = x0;
  s->set_y = y0;
  s->set_w = w;
  s->set_h = h;
  frame(s, c, x0, y0, w, h);
  const int y1 = y0 + h - 1;
  daw_screen_put(s, c, y0, x0 + 2, " SETTINGS ", &s->accent);
  for (int k = 0; k < DAW_SET_SECTIONS; k++) {
    const int sel = k == s->set.section;
    daw_screen_fill(s, c, y0 + 1 + k, x0 + 1, W_SECTIONS - 1, " ",
                    sel ? &s->sel : &s->text);
    daw_screen_put_cut(s, c, y0 + 1 + k, x0 + 2, daw_set_section_names[k],
                       W_SECTIONS - 3, sel ? &s->sel : &s->text);
  }
  const int x = x0 + W_SECTIONS + 2, iw = x0 + w - 2 - x;
  const int vx = x + W_LABEL + 1, vw = iw - W_LABEL - 13;
  const DAW_CONFIG *cfg = daw_config_user();
  if (s->set.section == DAW_SET_KEYS) {
    char line[256];
    daw_screen_keys_rows(s, c, x, y0 + 1, iw, y1 - 5 - y0);
    daw_screen_keys_line(s, line, sizeof line);
    daw_screen_put_cut(s, c, y1 - 4, x, line, iw, &s->dim);
    where(s, c, cfg, x, y1 - 3, iw);
    daw_screen_put_cut(s, c, y1 - 1, x0 + 2, daw_screen_keys_hint(s), w - 4,
                       &s->dim);
    return;
  }
  int n;
  const int first = daw_settings_first(s->set.section, &n);
  for (int r = 0; r < n && y0 + 1 + r < y1 - 4; r++) {
    const int i = first + r, y = y0 + 1 + r, sel = i == s->set.cursor;
    const DAW_SETTING *d = &daw_settings[i];
    const CTUI_CELL *st = sel ? &s->sel : &s->text;
    daw_screen_fill(s, c, y, x - 1, iw + 1, " ", st);
    daw_screen_put_cut(s, c, y, x, d->label, W_LABEL, st);
    char v[1100];
    if (sel && s->set.typing) {
      snprintf(v, sizeof v, "%s▏", s->set.typed);
      daw_screen_put_cut(s, c, y, vx, tail(v, vw), vw, st);
      continue;
    }
    daw_settings_text(&s->set, i, v, sizeof v);
    if (d->kind == DAW_SET_CHOICE || d->kind == DAW_SET_BOOL ||
        d->kind == DAW_SET_NUMBER) {
      char shown[1120];
      snprintf(shown, sizeof shown, "‹ %s ›", v);
      daw_screen_put_cut(s, c, y, vx, shown, vw, st);
    } else {
      daw_screen_put_cut(s, c, y, vx, v, vw, st);
    }
    if (d->when == DAW_SET_RESTART) {
      daw_screen_put_cut(s, c, y, x + iw - 11, "next start", 11,
                         sel ? st : &s->dim);
    } else if (!s->set.v[i].set) {
      daw_screen_put_cut(s, c, y, x + iw - 11, "default", 11,
                         sel ? st : &s->dim);
    }
  }
  /* the row's line on what it does, where the file is */
  const DAW_SETTING *d = &daw_settings[s->set.cursor];
  daw_screen_put_cut(s, c, y1 - 4, x, d->help, iw, &s->dim);
  where(s, c, cfg, x, y1 - 3, iw);
  daw_screen_put_cut(s, c, y1 - 1, x0 + 2,
                     s->set.typing
                         ? "Type  Enter put it in  Esc leave it"
                         : "↑ ↓ pick  ← → change (shift: ×10)  Enter type / "
                           "change  Del default  Tab section  Esc close",
                     w - 4, &s->dim);
}

/* --- keys and the mouse ------------------------------------------------- */

static void step(SCREEN *s, int delta) {
  const int i = s->set.cursor;
  if (daw_settings[i].kind == DAW_SET_TEXT) {
    return;
  }
  if (daw_settings_step(&s->set, i, delta)) {
    commit(s, i);
  }
}

static void begin_typing(SCREEN *s) {
  const int i = s->set.cursor;
  const DAW_SETTING *d = &daw_settings[i];
  if (d->kind == DAW_SET_BOOL || d->kind == DAW_SET_CHOICE) {
    step(s, 1);
    return;
  }
  if (d->kind == DAW_SET_NUMBER) {
    snprintf(s->set.typed, sizeof s->set.typed, "%g", s->set.v[i].num);
  } else {
    snprintf(s->set.typed, sizeof s->set.typed, "%s", s->set.v[i].text);
  }
  s->set.typing = 1;
}

static void typing_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (k->type == CTUI_KEY_ENTER) {
    char err[256];
    const int i = s->set.cursor;
    if (daw_settings_parse(&s->set, i, s->set.typed, err, sizeof err)) {
      s->set.typing = 0;
      commit(s, i);
    } else {
      snprintf(s->msg, sizeof s->msg, "%s", err);
    }
  } else if (k->type == CTUI_KEY_ESC) {
    s->set.typing = 0;
  } else if (k->type == CTUI_KEY_CHAR && (k->ch == 0x7f || k->ch == 8)) {
    daw_ui_text_back(s->set.typed);
  } else if (k->type == CTUI_KEY_CHAR && k->ch == 0x15) {
    s->set.typed[0] = '\0'; /* ctrl+U */
  } else if (k->type == CTUI_KEY_CHAR) {
    daw_ui_text_type(s->set.typed, sizeof s->set.typed, k->ch);
  }
}

void daw_screen_settings_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (s->set.section == DAW_SET_KEYS) {
    daw_screen_keys_key(s, k);
    return;
  }
  if (s->set.typing) {
    typing_key(s, k);
    return;
  }
  const int big = (k->mods & CTUI_MOD_SHIFT) ? 10 : 1;
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->set_on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    daw_settings_move(&s->set, k->type == CTUI_KEY_UP ? -1 : 1);
    return;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    daw_settings_section(&s->set, k->type == CTUI_KEY_PGUP ? -1 : 1);
    return;
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    daw_settings_move(&s->set, k->type == CTUI_KEY_HOME ? -100 : 100);
    return;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    step(s, (k->type == CTUI_KEY_LEFT ? -1 : 1) * big);
    return;
  case CTUI_KEY_ENTER:
    begin_typing(s);
    return;
  case CTUI_KEY_DELETE:
    daw_settings_reset(&s->set, s->set.cursor);
    commit(s, s->set.cursor);
    return;
  case CTUI_KEY_TAB:
    daw_settings_section(&s->set, (k->mods & CTUI_MOD_SHIFT) ? -1 : 1);
    return;
  case CTUI_KEY_CHAR:
    break;
  default:
    return;
  }
  if (k->ch == ' ') {
    step(s, 1);
  } else if (k->ch == ',' && (k->mods & CTUI_MOD_CTRL)) {
    s->set_on = 0; /* ctrl+, again */
  } else if (k->ch == 0x11) {
    daw_screen_quit(s); /* ctrl+Q */
  }
}

void daw_screen_settings_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                               int row_at, int col_at) {
  if (s->set.typing) {
    return;
  }
  const int r = row_at - s->set_y - 1, x = col_at - s->set_x;
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int up = m->action == CTUI_MOUSE_SCROLL_UP;
    if (x > W_SECTIONS && s->set.section == DAW_SET_KEYS) {
      daw_screen_keys_click(s, 0, up ? -1 : 1);
    } else if (x > W_SECTIONS) {
      step(s, up ? 1 : -1); /* the wheel on the rows: the value */
    } else {
      daw_settings_section(&s->set, up ? -1 : 1);
    }
    return;
  }
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0) {
    return;
  }
  if (x < 0 || x >= s->set_w || r < -1 || r >= s->set_h - 1) {
    s->set_on = 0; /* a click outside the box closes it */
    return;
  }
  if (r < 0) {
    return;
  }
  if (x < W_SECTIONS) {
    if (r < DAW_SET_SECTIONS) {
      daw_settings_section(&s->set, r - s->set.section);
    }
    return;
  }
  if (s->set.section == DAW_SET_KEYS) {
    if (r < s->set_h - 6) {
      daw_screen_keys_click(s, r, 0);
    }
    return;
  }
  int n;
  const int first = daw_settings_first(s->set.section, &n);
  if (r < n) {
    if (first + r == s->set.cursor) {
      begin_typing(s); /* a click on the picked row: change it */
    } else {
      s->set.cursor = first + r;
    }
  }
}
