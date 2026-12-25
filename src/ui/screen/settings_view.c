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
    int count;
    daw_settings_first(k, &count);
    most = count > most ? count : most;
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
static void load_row(DAW_SETTINGS *settings, int i) {
  const DAW_SETTING *setting = &daw_settings[i];
  const DAW_CONFIG *config = daw_config_user();
  daw_settings_reset(settings, i);
  const CTUI_JSON *value = daw_config_get(config, setting->key);

  if (!value) {
    return;
  }

  DAW_SET_VALUE *val = &settings->v[i];
  switch (setting->kind) {
  case DAW_SET_NUMBER:
    val->num = daw_settings_clamp(setting, ctui_json_num(value, setting->def));
    break;
  case DAW_SET_BOOL:
    val->num = ctui_json_bool(value, setting->def != 0);
    break;
  case DAW_SET_CHOICE:
  case DAW_SET_TEXT:
    if (value->type == CTUI_JSON_OBJECT) {
      /* a look of the user's own */
      snprintf(val->text, sizeof val->text, "%s (custom)",
               ctui_json_str(ctui_json_get(value, "base"), "?"));
    }

    else {
      snprintf(
          val->text, sizeof val->text, "%s",
          ctui_json_str(value, setting->def_text ? setting->def_text : ""));
    }

    break;
  }

  val->set = daw_config_has(config, setting->key);
}

/* the themes found, the Theme row's choices (the UI thread's) */
static DAW_THEME_ENTRY themes[DAW_THEMES];
static const char *theme_names[DAW_THEMES];

void daw_screen_settings_open(SCREEN *screen) {
  const int section = screen->set.section; /* where it was left */
  const int act = screen->set.act;
  const int act_top = screen->set.act_top;

  daw_settings_init(&screen->set);
  screen->set.act = act;
  screen->set.act_top = act_top;
  const int count = daw_theme_list(themes, DAW_THEMES);

  for (int i = 0; i < count; i++) {
    theme_names[i] = themes[i].name;
  }

  daw_settings_choices(&screen->set, daw_settings_find("theme"), theme_names,
                       count);
  for (int i = 0; i < daw_settings_n; i++) {
    load_row(&screen->set, i);
  }

  daw_settings_section(&screen->set, section);
  screen->set_on = 1;
  const DAW_CONFIG *config = daw_config_user();

  if (config->error[0]) {
    snprintf(screen->msg, sizeof screen->msg,
             "config.json doesn't parse (%.300s): changes are this "
             "session's only.",
             config->error);
  }
}

/* the session told of key's new value */
static void apply(SCREEN *screen, const char *key) {
  const DAW_CONFIG *config = daw_config_user();
  if (!strcmp(key, "autosave")) {
    screen->auto_ms =
        (long long)(daw_config_number(config, key, 60.0) * 1000.0);
  }

  else if (!strcmp(key, "record_offset_ms")) {
    screen->rec_offset_ms = daw_config_number(config, key, 0.0);
  }

  else if (!strcmp(key, "sysex_gap_ms")) {
    screen->sx.gap_ms = daw_config_number(config, key, 20.0);
  }

  else if (!strcmp(key, "desktop_scaling")) {
    daw_screen_desktop_scaling(screen, daw_config_bool(config, key, 1));
  }

  else if (!strcmp(key, "look")) {
    daw_screen_look_apply(screen);
  }

  else if (!strcmp(key, "theme")) {
    char why[600];
    const int ok = daw_screen_theme_load(why, sizeof why);

    daw_screen_look_apply(screen);
    if (!ok) {
      snprintf(screen->msg, sizeof screen->msg, "%s", why);
    }
  }
}

/* row i as it stands now into the file, then the session */
static void commit(SCREEN *screen, int i) {
  const DAW_SETTING *setting = &daw_settings[i];
  const DAW_SET_VALUE *value = &screen->set.v[i];
  DAW_CONFIG *config = daw_config_user();
  char err[512] = "";
  int ok;

  if (!value->set) {
    ok = daw_config_set(config, setting->key, NULL, err, sizeof err);
  }

  else if (setting->kind == DAW_SET_NUMBER) {
    ok = daw_config_set_number(config, setting->key, value->num, err,
                               sizeof err);
  }

  else if (setting->kind == DAW_SET_BOOL) {
    ok = daw_config_set_bool(config, setting->key, value->num != 0, err,
                             sizeof err);
  }

  else {
    ok = daw_config_set_str(config, setting->key, value->text, err, sizeof err);
  }

  screen->msg[0] = '\0';
  apply(screen, setting->key);
  char text[256];

  daw_settings_text(&screen->set, i, text, sizeof text);
  if (!ok) {
    snprintf(screen->msg, sizeof screen->msg, "%s: %.200s (%.300s)",
             setting->label, text, err);
  }

  else if (setting->when == DAW_SET_RESTART) {
    snprintf(screen->msg, sizeof screen->msg,
             "%s: %.200s, from the next start.", setting->label, text);
  }

  else if (strcmp(setting->key, "desktop_scaling") || !screen->window) {
    if (!screen->msg[0]) {
      /* a broken look says why */
      snprintf(screen->msg, sizeof screen->msg, "%s: %.200s.", setting->label,
               text);
    }
  } /* desktop scaling in a window says its own */
}

/* --- drawing ------------------------------------------------------------ */

static void frame(SCREEN *screen, CTUI_COMPOSITOR *comp, int x0, int y0, int w,
                  int h) {
  const int y1 = y0 + h - 1;
  for (int y = y0; y <= y1; y++) {
    daw_screen_fill(screen, comp, y, x0, w, " ", &screen->text);
  }

  daw_screen_fill(screen, comp, y0, x0 + 1, w - 2, "─", &screen->accent);
  daw_screen_fill(screen, comp, y1, x0 + 1, w - 2, "─", &screen->accent);

  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(screen, comp, y, x0, "│", &screen->accent);
    daw_screen_put(screen, comp, y, x0 + w - 1, "│", &screen->accent);
    daw_screen_put(screen, comp, y, x0 + W_SECTIONS, "│", &screen->frame);
  }

  daw_screen_put(screen, comp, y0, x0, "┌", &screen->accent);
  daw_screen_put(screen, comp, y0, x0 + w - 1, "┐", &screen->accent);
  daw_screen_put(screen, comp, y1, x0, "└", &screen->accent);
  daw_screen_put(screen, comp, y1, x0 + w - 1, "┘", &screen->accent);
}

/* `value`'s end that fits in w cells (the caret's end shown while typing) */
static const char *tail(const char *value, int w) {
  while (*value && ctui_utf8_width(value) > w) {
    value++;
    while ((*value & 0xc0) == 0x80) {
      value++;
    }
  }

  return value;
}

/* where the file is, or why it isn't written */
static void where(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_CONFIG *config, int x, int y, int w) {
  char text[4200];
  if (config->error[0]) {
    snprintf(text, sizeof text, "%.3800s doesn't parse: %.300s", config->path,
             config->error);
  }

  else {
    snprintf(text, sizeof text, "Written to %s",
             config->path[0] ? config->path : "(no home: this session only)");
  }

  daw_screen_put_cut(screen, comp, y, x, text, w,
                     config->error[0] ? &screen->warn : &screen->dim);
}

void daw_screen_settings_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                              int cols) {
  int x0;
  int y0;
  int w;
  int h;
  box(rows, cols, &x0, &y0, &w, &h);

  if (w < 50 || y0 < 0) {
    return;
  }

  screen->set_x = x0;
  screen->set_y = y0;
  screen->set_w = w;
  screen->set_h = h;
  frame(screen, comp, x0, y0, w, h);
  const int y1 = y0 + h - 1;

  daw_screen_put(screen, comp, y0, x0 + 2, " SETTINGS ", &screen->accent);
  for (int k = 0; k < DAW_SET_SECTIONS; k++) {
    const int sel = k == screen->set.section;
    daw_screen_fill(screen, comp, y0 + 1 + k, x0 + 1, W_SECTIONS - 1, " ",
                    sel ? &screen->sel : &screen->text);
    daw_screen_put_cut(screen, comp, y0 + 1 + k, x0 + 2,
                       daw_set_section_names[k], W_SECTIONS - 3,
                       sel ? &screen->sel : &screen->text);
  }

  const int x = x0 + W_SECTIONS + 2;
  const int iw = x0 + w - 2 - x;
  const int vx = x + W_LABEL + 1;
  const int value_w = iw - W_LABEL - 13;
  const DAW_CONFIG *config = daw_config_user();

  if (screen->set.section == DAW_SET_KEYS) {
    char line[256];
    daw_screen_keys_rows(screen, comp, x, y0 + 1, iw, y1 - 5 - y0);
    daw_screen_keys_line(screen, line, sizeof line);
    daw_screen_put_cut(screen, comp, y1 - 4, x, line, iw, &screen->dim);
    where(screen, comp, config, x, y1 - 3, iw);
    daw_screen_put_cut(screen, comp, y1 - 1, x0 + 2,
                       daw_screen_keys_hint(screen), w - 4, &screen->dim);

    return;
  }

  int count;
  const int first = daw_settings_first(screen->set.section, &count);

  for (int r = 0; r < count && y0 + 1 + r < y1 - 4; r++) {
    const int i = first + r;
    const int y = y0 + 1 + r;
    const int sel = i == screen->set.cursor;
    const DAW_SETTING *setting = &daw_settings[i];
    const CTUI_CELL *style = sel ? &screen->sel : &screen->text;

    daw_screen_fill(screen, comp, y, x - 1, iw + 1, " ", style);
    daw_screen_put_cut(screen, comp, y, x, setting->label, W_LABEL, style);
    char value[1100];

    if (sel && screen->set.typing) {
      snprintf(value, sizeof value, "%s▏", screen->set.typed);
      daw_screen_put_cut(screen, comp, y, vx, tail(value, value_w), value_w,
                         style);
      continue;
    }

    daw_settings_text(&screen->set, i, value, sizeof value);
    if (setting->kind == DAW_SET_CHOICE || setting->kind == DAW_SET_BOOL ||
        setting->kind == DAW_SET_NUMBER) {
      char shown[1120];
      snprintf(shown, sizeof shown, "‹ %s ›", value);
      daw_screen_put_cut(screen, comp, y, vx, shown, value_w, style);
    }

    else {
      daw_screen_put_cut(screen, comp, y, vx, value, value_w, style);
    }

    if (setting->when == DAW_SET_RESTART) {
      daw_screen_put_cut(screen, comp, y, x + iw - 11, "next start", 11,
                         sel ? style : &screen->dim);
    }

    else if (!screen->set.v[i].set) {
      daw_screen_put_cut(screen, comp, y, x + iw - 11, "default", 11,
                         sel ? style : &screen->dim);
    }
  }

  /* the row's line on what it does, where the file is */
  const DAW_SETTING *setting = &daw_settings[screen->set.cursor];
  daw_screen_put_cut(screen, comp, y1 - 4, x, setting->help, iw, &screen->dim);
  where(screen, comp, config, x, y1 - 3, iw);
  daw_screen_put_cut(screen, comp, y1 - 1, x0 + 2,
                     screen->set.typing
                         ? "Type  Enter put it in  Esc leave it"
                         : "↑ ↓ pick  ← → change (shift: ×10)  Enter type / "
                           "change  Del default  Tab section  Esc close",
                     w - 4, &screen->dim);
}

/* --- keys and the mouse ------------------------------------------------- */

static void step(SCREEN *screen, int delta) {
  const int i = screen->set.cursor;
  if (daw_settings[i].kind == DAW_SET_TEXT) {
    return;
  }

  if (daw_settings_step(&screen->set, i, delta)) {
    commit(screen, i);
  }
}

static void begin_typing(SCREEN *screen) {
  const int i = screen->set.cursor;
  const DAW_SETTING *setting = &daw_settings[i];

  if (setting->kind == DAW_SET_BOOL || setting->kind == DAW_SET_CHOICE) {
    step(screen, 1);
    return;
  }

  if (setting->kind == DAW_SET_NUMBER) {
    snprintf(screen->set.typed, sizeof screen->set.typed, "%g",
             screen->set.v[i].num);
  }

  else {
    snprintf(screen->set.typed, sizeof screen->set.typed, "%s",
             screen->set.v[i].text);
  }

  screen->set.typing = 1;
}

static void typing_key(SCREEN *screen,
                       const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (keypress->type == CTUI_KEY_ENTER) {
    char err[256];
    const int i = screen->set.cursor;

    if (daw_settings_parse(&screen->set, i, screen->set.typed, err,
                           sizeof err)) {
      screen->set.typing = 0;
      commit(screen, i);
    }

    else {
      snprintf(screen->msg, sizeof screen->msg, "%s", err);
    }
  }

  else if (keypress->type == CTUI_KEY_ESC) {
    screen->set.typing = 0;
  }

  else if (keypress->type == CTUI_KEY_CHAR &&
           (keypress->ch == 0x7f || keypress->ch == 8)) {
    daw_ui_text_back(screen->set.typed);
  }

  else if (keypress->type == CTUI_KEY_CHAR && keypress->ch == 0x15) {
    screen->set.typed[0] = '\0'; /* ctrl+U */
  }

  else if (keypress->type == CTUI_KEY_CHAR) {
    daw_ui_text_type(screen->set.typed, sizeof screen->set.typed, keypress->ch);
  }
}

void daw_screen_settings_key(SCREEN *screen,
                             const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (screen->set.section == DAW_SET_KEYS) {
    daw_screen_keys_key(screen, keypress);
    return;
  }

  if (screen->set.typing) {
    typing_key(screen, keypress);
    return;
  }

  const int big = (keypress->mods & CTUI_MOD_SHIFT) ? 10 : 1;
  switch (keypress->type) {
  case CTUI_KEY_ESC:
    screen->set_on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    daw_settings_move(&screen->set, keypress->type == CTUI_KEY_UP ? -1 : 1);
    return;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    daw_settings_section(&screen->set,
                         keypress->type == CTUI_KEY_PGUP ? -1 : 1);
    return;
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    daw_settings_move(&screen->set,
                      keypress->type == CTUI_KEY_HOME ? -100 : 100);
    return;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    step(screen, (keypress->type == CTUI_KEY_LEFT ? -1 : 1) * big);
    return;
  case CTUI_KEY_ENTER:
    begin_typing(screen);
    return;
  case CTUI_KEY_DELETE:
    daw_settings_reset(&screen->set, screen->set.cursor);
    commit(screen, screen->set.cursor);
    return;
  case CTUI_KEY_TAB:
    daw_settings_section(&screen->set,
                         (keypress->mods & CTUI_MOD_SHIFT) ? -1 : 1);
    return;
  case CTUI_KEY_CHAR:
    break;
  default:
    return;
  }

  if (keypress->ch == ' ') {
    step(screen, 1);
  }

  else if (keypress->ch == ',' && (keypress->mods & CTUI_MOD_CTRL)) {
    screen->set_on = 0; /* ctrl+, again */
  }

  else if (keypress->ch == 0x11) {
    daw_screen_quit(screen); /* ctrl+Q */
  }
}

void daw_screen_settings_mouse(SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse, int row_at,
                               int col_at) {
  if (screen->set.typing) {
    return;
  }

  const int row = row_at - screen->set_y - 1;
  const int x = col_at - screen->set_x;

  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int up = mouse->action == CTUI_MOUSE_SCROLL_UP;
    if (x > W_SECTIONS && screen->set.section == DAW_SET_KEYS) {
      daw_screen_keys_click(screen, 0, up ? -1 : 1);
    }

    else if (x > W_SECTIONS) {
      step(screen, up ? 1 : -1); /* the wheel on the rows: the value */
    }

    else {
      daw_settings_section(&screen->set, up ? -1 : 1);
    }

    return;
  }

  if (mouse->action != CTUI_MOUSE_PRESS || mouse->button != 0) {
    return;
  }

  if (x < 0 || x >= screen->set_w || row < -1 || row >= screen->set_h - 1) {
    screen->set_on = 0; /* a click outside the box closes it */
    return;
  }

  if (row < 0) {
    return;
  }

  if (x < W_SECTIONS) {
    if (row < DAW_SET_SECTIONS) {
      daw_settings_section(&screen->set, row - screen->set.section);
    }

    return;
  }

  if (screen->set.section == DAW_SET_KEYS) {
    if (row < screen->set_h - 6) {
      daw_screen_keys_click(screen, row, 0);
    }

    return;
  }

  int count;
  const int first = daw_settings_first(screen->set.section, &count);

  if (row < count) {
    if (first + row == screen->set.cursor) {
      begin_typing(screen); /* a click on the picked row: change it */
    }

    else {
      screen->set.cursor = first + row;
    }
  }
}
