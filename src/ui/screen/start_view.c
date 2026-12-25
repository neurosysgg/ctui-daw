#define _POSIX_C_SOURCE 200809L

/* The start screen (notes/settings.md st4): what ctui-daw opens on when no
 * song is named and there's a project to offer, and File > Start screen
 * later -- the recent projects (ui/recent.h: opened or saved here, newest
 * first; one gone dimmed, Del forgets it) beside the actions (New, the
 * Projects view, the Settings) and the templates (ui/templates.h: a new
 * project from one, st5). Enter opens what's picked (asking first over
 * unsaved changes); Esc leaves it for the project under it. */

#include "screen_internal.h"

#include "os/os.h"
#include "version.h"

#define W_MAX 104    /* the box's widest */
#define H_MAX 26     /* ... tallest */
#define W_ACTIONS 32 /* the actions' column */
#define W_WHEN 17    /* a recent one's date */
#define DOUBLE_MS 400

enum { COL_RECENT, COL_ACTIONS };
enum { ACT_NEW, ACT_OPEN, ACT_SETTINGS, N_ACTS };

void daw_screen_start_open(SCREEN *screen) {
  char file[4096];
  memset(&screen->sv_recent, 0, sizeof screen->sv_recent);

  if (daw_recent_file(file, sizeof file)) {
    daw_recent_load(&screen->sv_recent, file);
  }

  daw_recent_check(&screen->sv_recent);
  screen->sv_n_tpl = screen->sv_tpl_shown =
      daw_templates_list(screen->sv_tpl, DAW_TEMPLATES);
  screen->sv_on = 1;
  screen->sv_ask = 0;
  screen->sv_cur[COL_RECENT] = screen->sv_scroll = 0;
  screen->sv_cur[COL_ACTIONS] = ACT_NEW;
  screen->sv_col = screen->sv_recent.n ? COL_RECENT : COL_ACTIONS;
  screen->sv_click_row = -1;
}

/* the box, centred */
static void box(int rows, int cols, int *x0, int *y0, int *w, int *h) {
  *w = cols - 8 < W_MAX ? cols - 8 : W_MAX;
  *h = rows - 3 < H_MAX ? rows - 3 : H_MAX;
  *x0 = (cols - *w) / 2;
  *y0 = (rows - 1 - *h) / 2;
}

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
  }

  daw_screen_put(screen, comp, y0, x0, "┌", &screen->accent);
  daw_screen_put(screen, comp, y0, x0 + w - 1, "┐", &screen->accent);
  daw_screen_put(screen, comp, y1, x0, "└", &screen->accent);
  daw_screen_put(screen, comp, y1, x0 + w - 1, "┘", &screen->accent);
}

/* the path below home as ~ */
static void shown_path(char *buf, size_t cap, const char *path) {
  const char *home = daw_os_home();
  const size_t len = home ? strlen(home) : 0;

  if (len && !strncmp(path, home, len) && (path[len] == '/' || !path[len])) {
    snprintf(buf, cap, "~%s", path + len);
  }

  else {
    snprintf(buf, cap, "%s", path);
  }
}

/* the cursor kept in the list, the scroll following it */
static void follow(SCREEN *screen) {
  const int count = screen->sv_recent.n;
  const int rows = screen->sv_rows > 0 ? screen->sv_rows : 1;
  int *cur = &screen->sv_cur[COL_RECENT];

  *cur = *cur >= count ? count - 1 : *cur;
  *cur = *cur < 0 ? 0 : *cur;

  if (*cur < screen->sv_scroll) {
    screen->sv_scroll = *cur;
  }

  if (*cur >= screen->sv_scroll + rows) {
    screen->sv_scroll = *cur - rows + 1;
  }

  if (screen->sv_scroll > count - rows) {
    screen->sv_scroll = count - rows > 0 ? count - rows : 0;
  }
}

static void recent_row(SCREEN *screen, CTUI_COMPOSITOR *comp, int y, int x,
                       int w, const DAW_RECENT_ENTRY *entry, int sel) {
  const CTUI_CELL *style = sel              ? &screen->sel
                           : entry->missing ? &screen->dim
                                            : &screen->text;
  const CTUI_CELL *dim = sel ? &screen->sel : &screen->dim;
  daw_screen_fill(screen, comp, y, x, w, " ", style);
  const int name_w = (w - W_WHEN - 2) / 2;
  char value[4200];

  snprintf(value, sizeof value, "%s %s",
           screen->dir[0] && !strcmp(entry->path, screen->dir) ? "•" : " ",
           entry->name);
  daw_screen_put_cut(screen, comp, y, x, value, name_w, style);
  shown_path(value, sizeof value, entry->path);
  daw_screen_put_cut(screen, comp, y, x + name_w + 1, value,
                     w - name_w - W_WHEN - 2, dim);

  if (entry->missing) {
    daw_screen_put_cut(screen, comp, y, x + w - W_WHEN, "(gone)", W_WHEN - 1,
                       sel ? &screen->sel : &screen->warn);
  }

  else if (entry->when) {
    const time_t when = (time_t)entry->when;
    struct tm date;
    localtime_r(&when, &date);
    strftime(value, sizeof value, "%Y-%m-%d %H:%M", &date);
    daw_screen_put_cut(screen, comp, y, x + w - W_WHEN, value, W_WHEN - 1, dim);
  }
}

static const char *act_label(int at) {
  static const char *const names[N_ACTS] = {"New project", "Open a project...",
                                            "Settings..."};
  return names[at];
}

static const char *act_keys(const SCREEN *screen, int a) {
  return a == ACT_OPEN       ? daw_screen_act_keys(screen, DAW_ACT_PROJECTS)
         : a == ACT_SETTINGS ? daw_screen_act_keys(screen, DAW_ACT_SETTINGS)
                             : NULL;
}

void daw_screen_start_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                           int cols) {
  int x0;
  int y0;
  int w;
  int h;
  box(rows, cols, &x0, &y0, &w, &h);

  if (w < 60 || h < 10 || y0 < 0) {
    return;
  }

  const int y1 = y0 + h - 1;
  const int split = x0 + w - 1 - W_ACTIONS;

  screen->sv_x = x0;
  screen->sv_y = y0;
  screen->sv_w = w;
  screen->sv_h = h;
  screen->sv_split = split;
  screen->sv_rows = h - 6;
  follow(screen);
  frame(screen, comp, x0, y0, w, h);
  daw_screen_put(screen, comp, y0, x0 + 2, " ctui-daw " DAW_VERSION " ",
                 &screen->accent);

  for (int y = y0 + 2; y < y1 - 2; y++) {
    daw_screen_put(screen, comp, y, split, "│", &screen->dim);
  }

  /* the recent ones */
  const int rx = x0 + 2;
  const int right_w = split - rx - 1;
  daw_screen_put_cut(
      screen, comp, y0 + 2, rx + 2, "Recent projects", right_w - 2,
      screen->sv_col == COL_RECENT ? &screen->accent : &screen->dim);
  int top = screen->sv_scroll;
  const int drawn = daw_screen_list_glide(
      screen, comp, &screen->sv_glide, screen->sv_scroll, y0 + 3, rx,
      screen->sv_rows, right_w, screen->sv_recent.n, &top);

  for (int r = 0; r < drawn; r++) {
    const int i = top + r;
    if (i >= screen->sv_recent.n) {
      break;
    }

    recent_row(screen, comp, y0 + 3 + r, rx, right_w, &screen->sv_recent.e[i],
               screen->sv_col == COL_RECENT && i == screen->sv_cur[COL_RECENT]);
  }

  daw_screen_list_layer(screen, comp, &screen->sv_glide);
  if (!screen->sv_recent.n) {
    daw_screen_put_cut(screen, comp, y0 + 4, rx + 2,
                       "None yet: a project opened or saved here is listed.",
                       right_w - 2, &screen->dim);
  }

  if (screen->sv_scroll > 0) {
    daw_screen_put(screen, comp, y0 + 2, split - 2, "↑", &screen->accent);
  }

  if (screen->sv_scroll + screen->sv_rows < screen->sv_recent.n) {
    daw_screen_put(screen, comp, y1 - 3, split - 2, "↓", &screen->accent);
  }

  /* the actions, the templates */
  const int ax = split + 2;
  const int aw = x0 + w - 2 - ax;

  daw_screen_put_cut(screen, comp, y0 + 2, ax, "Start", aw,
                     screen->sv_col == COL_ACTIONS ? &screen->accent
                                                   : &screen->dim);
  for (int a = 0; a < N_ACTS; a++) {
    const int sel =
        screen->sv_col == COL_ACTIONS && a == screen->sv_cur[COL_ACTIONS];
    const CTUI_CELL *style = sel ? &screen->sel : &screen->text;
    const char *keys = act_keys(screen, a);
    const int len = keys ? (int)strlen(keys) : 0;

    daw_screen_fill(screen, comp, y0 + 3 + a, ax - 1, aw + 1, " ", style);
    daw_screen_put_cut(screen, comp, y0 + 3 + a, ax, act_label(a), aw - len - 1,
                       style);

    if (keys && len < aw - 4) {
      daw_screen_put(screen, comp, y0 + 3 + a, ax + aw - len, keys,
                     sel ? &screen->sel : &screen->dim);
    }
  }

  daw_screen_put_cut(screen, comp, y0 + 4 + N_ACTS, ax, "Templates", aw,
                     &screen->dim);
  const int fit = h - 7 - N_ACTS;

  screen->sv_tpl_shown = screen->sv_n_tpl < fit ? screen->sv_n_tpl
                         : fit > 0              ? fit
                                                : 0;
  if (screen->sv_cur[COL_ACTIONS] >= N_ACTS + screen->sv_tpl_shown) {
    screen->sv_cur[COL_ACTIONS] = N_ACTS + screen->sv_tpl_shown - 1;
  }

  for (int i = 0; i < screen->sv_tpl_shown; i++) {
    const int y = y0 + 5 + N_ACTS + i;
    const int sel = screen->sv_col == COL_ACTIONS &&
                    N_ACTS + i == screen->sv_cur[COL_ACTIONS];

    daw_screen_fill(screen, comp, y, ax - 1, aw + 1, " ",
                    sel ? &screen->sel : &screen->text);
    daw_screen_put_cut(screen, comp, y, ax + 2, screen->sv_tpl[i].name, aw - 2,
                       sel ? &screen->sel : &screen->text);
  }

  if (!screen->sv_n_tpl) {
    daw_screen_put_cut(screen, comp, y0 + 5 + N_ACTS, ax + 2, "none yet",
                       aw - 2, &screen->dim);
    daw_screen_put_cut(screen, comp, y0 + 6 + N_ACTS, ax + 2, "(File > Save as",
                       aw - 2, &screen->dim);
    daw_screen_put_cut(screen, comp, y0 + 7 + N_ACTS, ax + 2, " template...)",
                       aw - 2, &screen->dim);
  }

  daw_screen_put_cut(screen, comp, y1 - 1, x0 + 2,
                     screen->sv_col == COL_RECENT
                         ? "↑ ↓ pick  Tab the actions  Enter open  Del "
                           "forget  Esc close"
                     : screen->sv_recent.n
                         ? "↑ ↓ pick  Tab the recent  Enter  Esc close"
                         : "↑ ↓ pick  Enter  Esc close",
                     w - 4, &screen->dim);
}

/* --- doing ------------------------------------------------------------ */

/* unsaved changes: the first Enter asks (what names what it'd do) */
static int ask(SCREEN *screen, const char *what) {
  if (!daw_history_dirty(screen->h) || screen->sv_ask) {
    return 0;
  }

  screen->sv_ask = 1;
  snprintf(screen->msg, sizeof screen->msg,
           "Unsaved changes: Enter again %.400s without them, Esc keeps "
           "them.",
           what);
  return 1;
}

static void open_recent(SCREEN *screen) {
  if (!screen->sv_recent.n) {
    return;
  }

  const DAW_RECENT_ENTRY *entry =
      &screen->sv_recent.e[screen->sv_cur[COL_RECENT]];
  if (entry->missing) {
    snprintf(screen->msg, sizeof screen->msg,
             "No project at %.500s now (Del forgets it).", entry->path);
    return;
  }

  if (screen->dir[0] && !strcmp(entry->path, screen->dir)) {
    screen->sv_on = 0; /* the one open: back to it */
    return;
  }

  char what[400];
  snprintf(what, sizeof what, "opens %.300s", entry->name);

  if (ask(screen, what)) {
    return;
  }

  char path[4096];
  snprintf(path, sizeof path, "%s", entry->path);
  screen->sv_on = screen->sv_ask = 0;
  daw_screen_open_folder(screen, path);
}

static void act(SCREEN *screen, int a) {
  switch (a) {
  case ACT_NEW:
    if (!ask(screen, "starts a new one")) {
      screen->sv_on = screen->sv_ask = 0;
      daw_screen_new_project(screen);
    }

    return;
  case ACT_OPEN:
    daw_screen_projects_open(screen); /* the start screen left for it */
    return;
  case ACT_SETTINGS:
    daw_screen_settings_open(screen); /* over it */
    return;
  default:
    break;
  }

  const int recent_at = a - N_ACTS;
  if (recent_at < 0 || recent_at >= screen->sv_n_tpl) {
    return;
  }

  char what[400];
  char path[4096];

  snprintf(what, sizeof what, "starts one from %.300s",
           screen->sv_tpl[recent_at].name);
  if (ask(screen, what)) {
    return;
  }

  snprintf(path, sizeof path, "%s", screen->sv_tpl[recent_at].path);
  screen->sv_on = screen->sv_ask = 0;
  daw_screen_open_template(screen, path);
}

static void enter(SCREEN *screen) {
  if (screen->sv_col == COL_RECENT) {
    open_recent(screen);
  }

  else {
    act(screen, screen->sv_cur[COL_ACTIONS]);
  }
}

/* the recent one under the cursor forgotten, the file written */
static void forget(SCREEN *screen) {
  if (screen->sv_col != COL_RECENT || !screen->sv_recent.n) {
    return;
  }

  char file[4096];
  char err[512];
  const int i = screen->sv_cur[COL_RECENT];
  char name[256];

  snprintf(name, sizeof name, "%s", screen->sv_recent.e[i].name);
  daw_recent_drop(&screen->sv_recent, i);

  if (!daw_recent_file(file, sizeof file) ||
      !daw_recent_save(&screen->sv_recent, file, err, sizeof err)) {
    daw_screen_fail(screen, "Recent projects not written: %s", err);
  }

  else {
    snprintf(screen->msg, sizeof screen->msg,
             "%.250s forgotten (the project's kept).", name);
  }

  if (!screen->sv_recent.n) {
    screen->sv_col = COL_ACTIONS;
  }

  follow(screen);
}

static void move(SCREEN *screen, int delta) {
  if (screen->sv_col == COL_RECENT) {
    screen->sv_cur[COL_RECENT] += delta;
    follow(screen);
    return;
  }

  const int last = N_ACTS + screen->sv_tpl_shown - 1;
  int a = screen->sv_cur[COL_ACTIONS] + delta;

  a = a < 0 ? 0 : a > last ? last : a;
  screen->sv_cur[COL_ACTIONS] = a;
}

static void other_column(SCREEN *screen) {
  screen->sv_col = screen->sv_col == COL_RECENT || !screen->sv_recent.n
                       ? COL_ACTIONS
                       : COL_RECENT;
}

void daw_screen_start_key(SCREEN *screen,
                          const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  const int page = screen->sv_rows > 1 ? screen->sv_rows - 1 : 1;
  if (keypress->type != CTUI_KEY_ENTER) {
    screen->sv_ask = 0;
  }

  switch (keypress->type) {
  case CTUI_KEY_ESC:
    screen->sv_on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    move(screen, keypress->type == CTUI_KEY_UP ? -1 : 1);
    return;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    move(screen, keypress->type == CTUI_KEY_PGUP ? -page : page);
    return;
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    move(screen, keypress->type == CTUI_KEY_HOME ? -(1 << 20) : 1 << 20);
    return;
  case CTUI_KEY_TAB:
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    other_column(screen);
    return;
  case CTUI_KEY_ENTER:
    enter(screen);
    return;
  case CTUI_KEY_DELETE:
    forget(screen);
    return;
  case CTUI_KEY_CHAR:
    break;
  default:
    return;
  }

  switch (keypress->ch) {
  case '\t':
    other_column(screen);
    return;
  case 0x11: /* ctrl+Q, q */
  case 'q':
    daw_screen_quit(screen);
    return;
  default:
    return;
  }
}

void daw_screen_start_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                            int row_at, int col_at) {
  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    if (screen->sv_recent.n) {
      screen->sv_col = COL_RECENT;
      move(screen, mouse->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3);
    }

    return;
  }

  if (mouse->action != CTUI_MOUSE_PRESS || mouse->button != 0) {
    return;
  }

  const int row = row_at - screen->sv_y - 3;
  if (row < 0 || row >= screen->sv_rows || col_at <= screen->sv_x ||
      col_at >= screen->sv_x + screen->sv_w - 1 || col_at == screen->sv_split) {
    return;
  }

  if (col_at > screen->sv_split) {
    /* an action: a click does it */
    const int a =
        row < N_ACTS ? row : row - 2; /* past the templates' heading */
    if (row < N_ACTS ||
        (row >= N_ACTS + 2 && a < N_ACTS + screen->sv_tpl_shown)) {
      screen->sv_col = COL_ACTIONS;
      screen->sv_cur[COL_ACTIONS] = a;
      act(screen, a);
    }

    return;
  }

  const int i = screen->sv_scroll + row;
  if (i >= screen->sv_recent.n) {
    return;
  }

  const long long now = daw_screen_now_ms();
  const int twice =
      i == screen->sv_click_row && now - screen->sv_click_ms < DOUBLE_MS;

  screen->sv_col = COL_RECENT;
  screen->sv_cur[COL_RECENT] = i;
  screen->sv_click_ms = twice ? 0 : now;
  screen->sv_click_row = i;

  if (twice) {
    open_recent(screen);
  }
}
