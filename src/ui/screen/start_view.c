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

void daw_screen_start_open(SCREEN *s) {
  char file[4096];
  memset(&s->sv_recent, 0, sizeof s->sv_recent);
  if (daw_recent_file(file, sizeof file)) {
    daw_recent_load(&s->sv_recent, file);
  }
  daw_recent_check(&s->sv_recent);
  s->sv_n_tpl = s->sv_tpl_shown = daw_templates_list(s->sv_tpl, DAW_TEMPLATES);
  s->sv_on = 1;
  s->sv_ask = 0;
  s->sv_cur[COL_RECENT] = s->sv_scroll = 0;
  s->sv_cur[COL_ACTIONS] = ACT_NEW;
  s->sv_col = s->sv_recent.n ? COL_RECENT : COL_ACTIONS;
  s->sv_click_row = -1;
}

/* the box, centred */
static void box(int rows, int cols, int *x0, int *y0, int *w, int *h) {
  *w = cols - 8 < W_MAX ? cols - 8 : W_MAX;
  *h = rows - 3 < H_MAX ? rows - 3 : H_MAX;
  *x0 = (cols - *w) / 2;
  *y0 = (rows - 1 - *h) / 2;
}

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
  }
  daw_screen_put(s, c, y0, x0, "┌", &s->accent);
  daw_screen_put(s, c, y0, x0 + w - 1, "┐", &s->accent);
  daw_screen_put(s, c, y1, x0, "└", &s->accent);
  daw_screen_put(s, c, y1, x0 + w - 1, "┘", &s->accent);
}

/* the path below home as ~ */
static void shown_path(char *buf, size_t cap, const char *path) {
  const char *home = daw_os_home();
  const size_t hl = home ? strlen(home) : 0;
  if (hl && !strncmp(path, home, hl) && (path[hl] == '/' || !path[hl])) {
    snprintf(buf, cap, "~%s", path + hl);
  } else {
    snprintf(buf, cap, "%s", path);
  }
}

/* the cursor kept in the list, the scroll following it */
static void follow(SCREEN *s) {
  const int n = s->sv_recent.n, rows = s->sv_rows > 0 ? s->sv_rows : 1;
  int *cur = &s->sv_cur[COL_RECENT];
  *cur = *cur >= n ? n - 1 : *cur;
  *cur = *cur < 0 ? 0 : *cur;
  if (*cur < s->sv_scroll) {
    s->sv_scroll = *cur;
  }
  if (*cur >= s->sv_scroll + rows) {
    s->sv_scroll = *cur - rows + 1;
  }
  if (s->sv_scroll > n - rows) {
    s->sv_scroll = n - rows > 0 ? n - rows : 0;
  }
}

static void recent_row(SCREEN *s, CTUI_COMPOSITOR *c, int y, int x, int w,
                       const DAW_RECENT_ENTRY *e, int sel) {
  const CTUI_CELL *st = sel ? &s->sel : e->missing ? &s->dim : &s->text;
  const CTUI_CELL *dim = sel ? &s->sel : &s->dim;
  daw_screen_fill(s, c, y, x, w, " ", st);
  const int name_w = (w - W_WHEN - 2) / 2;
  char v[4200];
  snprintf(v, sizeof v, "%s %s",
           s->dir[0] && !strcmp(e->path, s->dir) ? "•" : " ", e->name);
  daw_screen_put_cut(s, c, y, x, v, name_w, st);
  shown_path(v, sizeof v, e->path);
  daw_screen_put_cut(s, c, y, x + name_w + 1, v, w - name_w - W_WHEN - 2, dim);
  if (e->missing) {
    daw_screen_put_cut(s, c, y, x + w - W_WHEN, "(gone)", W_WHEN - 1,
                       sel ? &s->sel : &s->warn);
  } else if (e->when) {
    const time_t t = (time_t)e->when;
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(v, sizeof v, "%Y-%m-%d %H:%M", &tm);
    daw_screen_put_cut(s, c, y, x + w - W_WHEN, v, W_WHEN - 1, dim);
  }
}

static const char *act_label(int a) {
  static const char *const names[N_ACTS] = {"New project", "Open a project...",
                                            "Settings..."};
  return names[a];
}

static const char *act_keys(const SCREEN *s, int a) {
  return a == ACT_OPEN       ? daw_screen_act_keys(s, DAW_ACT_PROJECTS)
         : a == ACT_SETTINGS ? daw_screen_act_keys(s, DAW_ACT_SETTINGS)
                             : NULL;
}

void daw_screen_start_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  int x0, y0, w, h;
  box(rows, cols, &x0, &y0, &w, &h);
  if (w < 60 || h < 10 || y0 < 0) {
    return;
  }
  const int y1 = y0 + h - 1, split = x0 + w - 1 - W_ACTIONS;
  s->sv_x = x0;
  s->sv_y = y0;
  s->sv_w = w;
  s->sv_h = h;
  s->sv_split = split;
  s->sv_rows = h - 6;
  follow(s);
  frame(s, c, x0, y0, w, h);
  daw_screen_put(s, c, y0, x0 + 2, " ctui-daw " DAW_VERSION " ", &s->accent);
  for (int y = y0 + 2; y < y1 - 2; y++) {
    daw_screen_put(s, c, y, split, "│", &s->dim);
  }
  /* the recent ones */
  const int rx = x0 + 2, rw = split - rx - 1;
  daw_screen_put_cut(s, c, y0 + 2, rx + 2, "Recent projects", rw - 2,
                     s->sv_col == COL_RECENT ? &s->accent : &s->dim);
  int top = s->sv_scroll;
  const int drawn =
      daw_screen_list_glide(s, c, &s->sv_glide, s->sv_scroll, y0 + 3, rx,
                            s->sv_rows, rw, s->sv_recent.n, &top);
  for (int r = 0; r < drawn; r++) {
    const int i = top + r;
    if (i >= s->sv_recent.n) {
      break;
    }
    recent_row(s, c, y0 + 3 + r, rx, rw, &s->sv_recent.e[i],
               s->sv_col == COL_RECENT && i == s->sv_cur[COL_RECENT]);
  }
  daw_screen_list_layer(s, c, &s->sv_glide);
  if (!s->sv_recent.n) {
    daw_screen_put_cut(s, c, y0 + 4, rx + 2,
                       "None yet: a project opened or saved here is listed.",
                       rw - 2, &s->dim);
  }
  if (s->sv_scroll > 0) {
    daw_screen_put(s, c, y0 + 2, split - 2, "↑", &s->accent);
  }
  if (s->sv_scroll + s->sv_rows < s->sv_recent.n) {
    daw_screen_put(s, c, y1 - 3, split - 2, "↓", &s->accent);
  }
  /* the actions, the templates */
  const int ax = split + 2, aw = x0 + w - 2 - ax;
  daw_screen_put_cut(s, c, y0 + 2, ax, "Start", aw,
                     s->sv_col == COL_ACTIONS ? &s->accent : &s->dim);
  for (int a = 0; a < N_ACTS; a++) {
    const int sel = s->sv_col == COL_ACTIONS && a == s->sv_cur[COL_ACTIONS];
    const CTUI_CELL *st = sel ? &s->sel : &s->text;
    const char *keys = act_keys(s, a);
    const int kw = keys ? (int)strlen(keys) : 0;
    daw_screen_fill(s, c, y0 + 3 + a, ax - 1, aw + 1, " ", st);
    daw_screen_put_cut(s, c, y0 + 3 + a, ax, act_label(a), aw - kw - 1, st);
    if (keys && kw < aw - 4) {
      daw_screen_put(s, c, y0 + 3 + a, ax + aw - kw, keys,
                     sel ? &s->sel : &s->dim);
    }
  }
  daw_screen_put_cut(s, c, y0 + 4 + N_ACTS, ax, "Templates", aw, &s->dim);
  const int fit = h - 7 - N_ACTS;
  s->sv_tpl_shown = s->sv_n_tpl < fit ? s->sv_n_tpl : fit > 0 ? fit : 0;
  if (s->sv_cur[COL_ACTIONS] >= N_ACTS + s->sv_tpl_shown) {
    s->sv_cur[COL_ACTIONS] = N_ACTS + s->sv_tpl_shown - 1;
  }
  for (int i = 0; i < s->sv_tpl_shown; i++) {
    const int y = y0 + 5 + N_ACTS + i;
    const int sel =
        s->sv_col == COL_ACTIONS && N_ACTS + i == s->sv_cur[COL_ACTIONS];
    daw_screen_fill(s, c, y, ax - 1, aw + 1, " ", sel ? &s->sel : &s->text);
    daw_screen_put_cut(s, c, y, ax + 2, s->sv_tpl[i].name, aw - 2,
                       sel ? &s->sel : &s->text);
  }
  if (!s->sv_n_tpl) {
    daw_screen_put_cut(s, c, y0 + 5 + N_ACTS, ax + 2, "none yet", aw - 2,
                       &s->dim);
    daw_screen_put_cut(s, c, y0 + 6 + N_ACTS, ax + 2, "(File > Save as", aw - 2,
                       &s->dim);
    daw_screen_put_cut(s, c, y0 + 7 + N_ACTS, ax + 2, " template...)", aw - 2,
                       &s->dim);
  }
  daw_screen_put_cut(
      s, c, y1 - 1, x0 + 2,
      s->sv_col == COL_RECENT ? "↑ ↓ pick  Tab the actions  Enter open  Del "
                                "forget  Esc close"
      : s->sv_recent.n        ? "↑ ↓ pick  Tab the recent  Enter  Esc close"
                              : "↑ ↓ pick  Enter  Esc close",
      w - 4, &s->dim);
}

/* --- doing ------------------------------------------------------------ */

/* unsaved changes: the first Enter asks (what names what it'd do) */
static int ask(SCREEN *s, const char *what) {
  if (!daw_history_dirty(s->h) || s->sv_ask) {
    return 0;
  }
  s->sv_ask = 1;
  snprintf(s->msg, sizeof s->msg,
           "Unsaved changes: Enter again %.400s without them, Esc keeps "
           "them.",
           what);
  return 1;
}

static void open_recent(SCREEN *s) {
  if (!s->sv_recent.n) {
    return;
  }
  const DAW_RECENT_ENTRY *e = &s->sv_recent.e[s->sv_cur[COL_RECENT]];
  if (e->missing) {
    snprintf(s->msg, sizeof s->msg,
             "No project at %.500s now (Del forgets it).", e->path);
    return;
  }
  if (s->dir[0] && !strcmp(e->path, s->dir)) {
    s->sv_on = 0; /* the one open: back to it */
    return;
  }
  char what[400];
  snprintf(what, sizeof what, "opens %.300s", e->name);
  if (ask(s, what)) {
    return;
  }
  char path[4096];
  snprintf(path, sizeof path, "%s", e->path);
  s->sv_on = s->sv_ask = 0;
  daw_screen_open_folder(s, path);
}

static void act(SCREEN *s, int a) {
  switch (a) {
  case ACT_NEW:
    if (!ask(s, "starts a new one")) {
      s->sv_on = s->sv_ask = 0;
      daw_screen_new_project(s);
    }
    return;
  case ACT_OPEN:
    daw_screen_projects_open(s); /* the start screen left for it */
    return;
  case ACT_SETTINGS:
    daw_screen_settings_open(s); /* over it */
    return;
  default:
    break;
  }
  const int t = a - N_ACTS;
  if (t < 0 || t >= s->sv_n_tpl) {
    return;
  }
  char what[400], path[4096];
  snprintf(what, sizeof what, "starts one from %.300s", s->sv_tpl[t].name);
  if (ask(s, what)) {
    return;
  }
  snprintf(path, sizeof path, "%s", s->sv_tpl[t].path);
  s->sv_on = s->sv_ask = 0;
  daw_screen_open_template(s, path);
}

static void enter(SCREEN *s) {
  if (s->sv_col == COL_RECENT) {
    open_recent(s);
  } else {
    act(s, s->sv_cur[COL_ACTIONS]);
  }
}

/* the recent one under the cursor forgotten, the file written */
static void forget(SCREEN *s) {
  if (s->sv_col != COL_RECENT || !s->sv_recent.n) {
    return;
  }
  char file[4096], err[512];
  const int i = s->sv_cur[COL_RECENT];
  char name[256];
  snprintf(name, sizeof name, "%s", s->sv_recent.e[i].name);
  daw_recent_drop(&s->sv_recent, i);
  if (!daw_recent_file(file, sizeof file) ||
      !daw_recent_save(&s->sv_recent, file, err, sizeof err)) {
    daw_screen_fail(s, "Recent projects not written: %s", err);
  } else {
    snprintf(s->msg, sizeof s->msg, "%.250s forgotten (the project's kept).",
             name);
  }
  if (!s->sv_recent.n) {
    s->sv_col = COL_ACTIONS;
  }
  follow(s);
}

static void move(SCREEN *s, int delta) {
  if (s->sv_col == COL_RECENT) {
    s->sv_cur[COL_RECENT] += delta;
    follow(s);
    return;
  }
  const int last = N_ACTS + s->sv_tpl_shown - 1;
  int a = s->sv_cur[COL_ACTIONS] + delta;
  a = a < 0 ? 0 : a > last ? last : a;
  s->sv_cur[COL_ACTIONS] = a;
}

static void other_column(SCREEN *s) {
  s->sv_col =
      s->sv_col == COL_RECENT || !s->sv_recent.n ? COL_ACTIONS : COL_RECENT;
}

void daw_screen_start_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  const int page = s->sv_rows > 1 ? s->sv_rows - 1 : 1;
  if (k->type != CTUI_KEY_ENTER) {
    s->sv_ask = 0;
  }
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->sv_on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    move(s, k->type == CTUI_KEY_UP ? -1 : 1);
    return;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    move(s, k->type == CTUI_KEY_PGUP ? -page : page);
    return;
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    move(s, k->type == CTUI_KEY_HOME ? -(1 << 20) : 1 << 20);
    return;
  case CTUI_KEY_TAB:
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    other_column(s);
    return;
  case CTUI_KEY_ENTER:
    enter(s);
    return;
  case CTUI_KEY_DELETE:
    forget(s);
    return;
  case CTUI_KEY_CHAR:
    break;
  default:
    return;
  }
  switch (k->ch) {
  case '\t':
    other_column(s);
    return;
  case 0x11: /* ctrl+Q, q */
  case 'q':
    daw_screen_quit(s);
    return;
  default:
    return;
  }
}

void daw_screen_start_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                            int row_at, int col_at) {
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    if (s->sv_recent.n) {
      s->sv_col = COL_RECENT;
      move(s, m->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3);
    }
    return;
  }
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0) {
    return;
  }
  const int r = row_at - s->sv_y - 3;
  if (r < 0 || r >= s->sv_rows || col_at <= s->sv_x ||
      col_at >= s->sv_x + s->sv_w - 1 || col_at == s->sv_split) {
    return;
  }
  if (col_at > s->sv_split) {             /* an action: a click does it */
    const int a = r < N_ACTS ? r : r - 2; /* past the templates' heading */
    if (r < N_ACTS || (r >= N_ACTS + 2 && a < N_ACTS + s->sv_tpl_shown)) {
      s->sv_col = COL_ACTIONS;
      s->sv_cur[COL_ACTIONS] = a;
      act(s, a);
    }
    return;
  }
  const int i = s->sv_scroll + r;
  if (i >= s->sv_recent.n) {
    return;
  }
  const long long now = daw_screen_now_ms();
  const int twice = i == s->sv_click_row && now - s->sv_click_ms < DOUBLE_MS;
  s->sv_col = COL_RECENT;
  s->sv_cur[COL_RECENT] = i;
  s->sv_click_ms = twice ? 0 : now;
  s->sv_click_row = i;
  if (twice) {
    open_recent(s);
  }
}
