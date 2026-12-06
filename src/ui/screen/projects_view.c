#define _POSIX_C_SOURCE 200809L

/* The Projects view (session 90; decided: a simple project
 * browser, the "deep" view of samples and chains later): ctrl+O opens it
 * over everything, and ctui-daw opens on it when no song is named. The
 * projects folder's projects a row each (ui/projects.h): Enter opens one
 * (behind, the song playing on; a package is unpacked into the folder
 * beside it first), or goes into a group; p packs a project into the
 * .tar.gz beside its folder, behind too. */

#include "screen_internal.h"

#include "import/pack.h"
#include "os/os.h"

/* the box's edges: a cell off the screen's sides, the status line kept */
#define MARGIN_X 2
#define MARGIN_Y 1
/* the columns right of the name, their widths */
#define W_TEMPO 8
#define W_LENGTH 7
#define W_TRACKS 7
#define W_SIZE 9
#define W_SAVED 17
#define W_PACK 8
#define W_RIGHT (W_TEMPO + W_LENGTH + W_TRACKS + W_SIZE + W_SAVED + W_PACK)
/* a double click's time */
#define DOUBLE_MS 400

/* where a list row is drawn: its box and the rows it has for entries */
static void box(int rows, int cols, int *x0, int *y0, int *w, int *h,
                int *list) {
  *x0 = MARGIN_X;
  *y0 = MARGIN_Y;
  *w = cols - 2 * MARGIN_X;
  *h = rows - 1 - 2 * MARGIN_Y; /* the status line below it */
  *list = *h - 5;               /* the edges, the heading, the hint */
}

void daw_screen_projects_open(SCREEN *s) {
  char root[4096], path[4096], name[256] = "";
  daw_screen_projects_root(root, sizeof root);
  snprintf(path, sizeof path, "%s", root);
  /* the project open now: its group listed, the cursor on it */
  const size_t rl = strlen(root);
  if (s->dir[0] && !strncmp(s->dir, root, rl) && s->dir[rl] == '/') {
    const char *slash = strrchr(s->dir, '/');
    snprintf(name, sizeof name, "%s", slash + 1);
    snprintf(path, sizeof path, "%.*s", (int)(slash - s->dir), s->dir);
  }
  if (!daw_projects_open(&s->pj, root, path, name[0] ? name : NULL) &&
      !daw_projects_open(&s->pj, root, root, NULL)) {
    snprintf(s->msg, sizeof s->msg,
             "No projects folder at %.500s yet (ctrl+S saves one there).",
             root);
  }
  s->pj_on = 1;
  s->pj_ask = 0;
  s->sv_on = 0; /* the start screen's Open: Esc back to the project */
}

/* --- packing behind -------------------------------------------------- */

typedef struct {
  DAW_JOB job;
  char dir[4096], out[4200], name[256];
  DAW_PACK_STATS st;
  int ok;
  char err[640];
} PACK_JOB;

static void pack_run(DAW_JOB *j) {
  PACK_JOB *m = (PACK_JOB *)j;
  m->ok = daw_pack_write(m->dir, m->out, &m->st, m->err, sizeof m->err);
}

static void pack_apply(DAW_JOB *j, void *ui) {
  PACK_JOB *m = (PACK_JOB *)j;
  SCREEN *s = ui;
  if (m->ok) {
    snprintf(s->msg, sizeof s->msg, "Packed %.300s.tar.gz: %zu files, %.0f MB",
             m->name, m->st.files, (double)m->st.packed / 1e6);
  } else {
    daw_screen_fail(s, "Not packed: %.600s", m->err);
  }
  if (s->pj_on) {
    daw_projects_refresh(&s->pj);
  }
}

static void pack(SCREEN *s, const DAW_PROJ_ENTRY *e) {
  if (e->kind != DAW_PROJ_FOLDER) {
    snprintf(s->msg, sizeof s->msg, "Only a project's folder packs.");
    return;
  }
  if (daw_loader_has(s->loader, PACK_KEY)) {
    snprintf(s->msg, sizeof s->msg, "Already packing one.");
    return;
  }
  PACK_JOB *m = calloc(1, sizeof *m);
  if (!m) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  snprintf(m->dir, sizeof m->dir, "%s", e->path);
  snprintf(m->out, sizeof m->out, "%s.tar.gz", e->path);
  snprintf(m->name, sizeof m->name, "%s", e->name);
  m->job.run = pack_run;
  m->job.apply = pack_apply;
  m->job.key = PACK_KEY;
  if (!s->loader) {
    pack_run(&m->job);
    pack_apply(&m->job, s);
    free(m);
    return;
  }
  daw_loader_post(s->loader, &m->job);
  snprintf(s->msg, sizeof s->msg, "Packing %.500s.tar.gz", e->name);
}

/* --- opening ------------------------------------------------------------ */

static void open_entry(SCREEN *s) {
  const DAW_PROJ_ENTRY *e = daw_projects_selected(&s->pj);
  if (!e) {
    return;
  }
  if (e->kind == DAW_PROJ_GROUP) {
    daw_projects_enter(&s->pj);
    s->pj_ask = 0;
    return;
  }
  if (e->kind == DAW_PROJ_FOLDER && s->dir[0] && !strcmp(e->path, s->dir)) {
    s->pj_on = 0; /* the one open: back to it */
    return;
  }
  if (daw_history_dirty(s->h) && !s->pj_ask) {
    s->pj_ask = 1;
    snprintf(s->msg, sizeof s->msg,
             "Unsaved changes: Enter again opens %.300s without them, Esc "
             "keeps them.",
             e->name);
    return;
  }
  char path[4096];
  snprintf(path, sizeof path, "%s", e->path);
  s->pj_on = s->pj_ask = 0;
  daw_screen_open_folder(s, path);
}

/* --- drawing ---------------------------------------------------------- */

static void size_text(char *buf, size_t cap, uint64_t bytes) {
  if (bytes >= 1000000000ull) {
    snprintf(buf, cap, "%.1f GB", (double)bytes / 1e9);
  } else if (bytes >= 10000000ull) {
    snprintf(buf, cap, "%.0f MB", (double)bytes / 1e6);
  } else {
    snprintf(buf, cap, "%.1f MB", (double)bytes / 1e6);
  }
}

static void tempo_text(char *buf, size_t cap, uint32_t milli) {
  if (!milli) {
    buf[0] = '\0';
  } else if (milli % 1000 == 0) {
    snprintf(buf, cap, "%u", milli / 1000);
  } else {
    snprintf(buf, cap, "%.2f", milli / 1000.0);
    char *end = buf + strlen(buf) - 1;
    while (*end == '0') {
      *end-- = '\0'; /* 174.50 as 174.5 */
    }
  }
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

static void row(SCREEN *s, CTUI_COMPOSITOR *c, int y, int x, int w,
                const DAW_PROJ_ENTRY *e, int sel) {
  const CTUI_CELL *st = sel ? &s->sel : &s->text;
  const CTUI_CELL *dim = sel ? &s->sel : &s->dim;
  daw_screen_fill(s, c, y, x, w, " ", st);
  const int name_w = w - W_RIGHT - 2;
  char name[300], v[64];
  int at = x + 1 + name_w;
  switch (e->kind) {
  case DAW_PROJ_GROUP:
    snprintf(name, sizeof name, "▸ %s/", e->name);
    daw_screen_put_cut(s, c, y, x + 1, name, name_w, sel ? st : &s->accent);
    snprintf(v, sizeof v, "%zu project%s", e->inside,
             e->inside == 1 ? "" : "s");
    daw_screen_put_cut(s, c, y, at, v, W_TEMPO + W_LENGTH + W_TRACKS, dim);
    break;
  case DAW_PROJ_PACKAGE:
    snprintf(name, sizeof name, "  %s", e->name);
    daw_screen_put_cut(s, c, y, x + 1, name, name_w, st);
    daw_screen_put_cut(s, c, y, at, "package only",
                       W_TEMPO + W_LENGTH + W_TRACKS + W_SIZE - 1, dim);
    break;
  default:
    snprintf(name, sizeof name, "%s %s",
             s->dir[0] && !strcmp(e->path, s->dir) ? "•" : " ", e->name);
    daw_screen_put_cut(s, c, y, x + 1, name, name_w, st);
    if (e->has_info) {
      tempo_text(v, sizeof v, e->info.bpm_milli);
      daw_screen_put_cut(s, c, y, at, v, W_TEMPO - 1, st);
      const long secs = lround(e->info.seconds);
      snprintf(v, sizeof v, "%ld:%02ld", secs / 60, secs % 60);
      daw_screen_put_cut(s, c, y, at + W_TEMPO, v, W_LENGTH - 1, st);
      snprintf(v, sizeof v, "%zu", e->info.tracks);
      daw_screen_put_cut(s, c, y, at + W_TEMPO + W_LENGTH, v, W_TRACKS - 1, st);
    } else {
      daw_screen_put_cut(s, c, y, at, "(unreadable)", W_TEMPO + W_LENGTH,
                         &s->warn);
    }
    break;
  }
  if (e->kind != DAW_PROJ_GROUP) {
    size_text(v, sizeof v, e->bytes);
    daw_screen_put_cut(s, c, y, at + W_TEMPO + W_LENGTH + W_TRACKS, v,
                       W_SIZE - 1, st);
  }
  if (e->mtime) {
    const time_t t = (time_t)e->mtime;
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(v, sizeof v, "%Y-%m-%d %H:%M", &tm);
    daw_screen_put_cut(s, c, y, at + W_TEMPO + W_LENGTH + W_TRACKS + W_SIZE, v,
                       W_SAVED - 1, dim);
  }
  if (e->kind == DAW_PROJ_FOLDER) {
    daw_screen_put_cut(s, c, y, at + W_RIGHT - W_PACK,
                       !e->packed ? "—"
                       : e->stale ? "older"
                                  : "✓",
                       W_PACK - 1, e->stale ? &s->warn : dim);
  }
}

void daw_screen_projects_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows,
                              int cols) {
  int x0, y0, w, h, list;
  box(rows, cols, &x0, &y0, &w, &h, &list);
  if (w < 40 || list < 1) {
    return;
  }
  s->pj_rows = list;
  daw_projects_move(&s->pj, 0, list); /* the scroll fitted to the rows */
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
  char title[4200], where[4096];
  shown_path(where, sizeof where, s->pj.path);
  snprintf(title, sizeof title, " PROJECTS  %s ", where);
  daw_screen_put_cut(s, c, y0, x0 + 2, title, w - 4, &s->accent);
  /* the headings */
  const int x = x0 + 1, iw = w - 2, at = x + 1 + iw - W_RIGHT - 2;
  daw_screen_put_cut(s, c, y0 + 1, x + 3,
                     s->pj.sort == DAW_PROJ_BY_NAME ? "Name ▾" : "Name",
                     iw - W_RIGHT - 4, &s->dim);
  daw_screen_put(s, c, y0 + 1, at, "BPM", &s->dim);
  daw_screen_put(s, c, y0 + 1, at + W_TEMPO, "Length", &s->dim);
  daw_screen_put(s, c, y0 + 1, at + W_TEMPO + W_LENGTH, "Tracks", &s->dim);
  daw_screen_put(s, c, y0 + 1, at + W_TEMPO + W_LENGTH + W_TRACKS, "Size",
                 &s->dim);
  daw_screen_put(s, c, y0 + 1, at + W_TEMPO + W_LENGTH + W_TRACKS + W_SIZE,
                 s->pj.sort == DAW_PROJ_BY_DATE ? "Saved ▾" : "Saved", &s->dim);
  daw_screen_put(s, c, y0 + 1, at + W_RIGHT - W_PACK, "Packed", &s->dim);
  int top = s->pj.scroll;
  const int drawn =
      daw_screen_list_glide(s, c, &s->pj_glide, s->pj.scroll, y0 + 2, x, list,
                            iw, (int)s->pj.n, &top);
  for (int r = 0; r < drawn; r++) {
    const size_t i = (size_t)top + (size_t)r;
    if (i >= s->pj.n) {
      break;
    }
    row(s, c, y0 + 2 + r, x, iw, &s->pj.e[i], (int)i == s->pj.cursor);
  }
  daw_screen_list_layer(s, c, &s->pj_glide);
  if (!s->pj.n) {
    daw_screen_put_cut(s, c, y0 + 3, x + 3,
                       "No projects here: ctrl+S saves a song into this "
                       "folder, ctui-daw import brings one in.",
                       iw - 4, &s->dim);
  }
  /* the rows past the edges */
  if (s->pj.scroll > 0) {
    daw_screen_put(s, c, y0 + 1, x0 + w - 3, "↑", &s->accent);
  }
  if ((size_t)s->pj.scroll + (size_t)list < s->pj.n) {
    daw_screen_put(s, c, y1 - 2, x0 + w - 3, "↓", &s->accent);
  }
  daw_screen_put_cut(s, c, y1 - 1, x0 + 2,
                     daw_loader_has(s->loader, PACK_KEY)
                         ? "Packing…  ↑ ↓ pick  Enter open  Esc close"
                         : "↑ ↓ pick  Enter open  ← back  s sort  p pack  "
                           "r refresh  Esc close",
                     w - 4, &s->dim);
}

/* --- keys and the mouse ------------------------------------------------- */

void daw_screen_projects_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  const int page = s->pj_rows > 1 ? s->pj_rows - 1 : 1;
  if (k->type != CTUI_KEY_ENTER) {
    s->pj_ask = 0;
  }
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->pj_on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    daw_projects_move(&s->pj, k->type == CTUI_KEY_UP ? -1 : 1, s->pj_rows);
    return;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    daw_projects_move(&s->pj, k->type == CTUI_KEY_PGUP ? -page : page,
                      s->pj_rows);
    return;
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    daw_projects_move(&s->pj, k->type == CTUI_KEY_HOME ? -(1 << 30) : 1 << 30,
                      s->pj_rows);
    return;
  case CTUI_KEY_ENTER:
    open_entry(s);
    return;
  case CTUI_KEY_LEFT:
    daw_projects_up(&s->pj);
    return;
  case CTUI_KEY_RIGHT:
    daw_projects_enter(&s->pj);
    return;
  case CTUI_KEY_CHAR:
    break;
  default:
    return;
  }
  const DAW_PROJ_ENTRY *e = daw_projects_selected(&s->pj);
  switch (k->ch) {
  case 0x7f: /* Backspace */
  case 8:
    daw_projects_up(&s->pj);
    return;
  case 's':
    daw_projects_sort(&s->pj, s->pj.sort == DAW_PROJ_BY_DATE
                                  ? DAW_PROJ_BY_NAME
                                  : DAW_PROJ_BY_DATE);
    return;
  case 'r':
    daw_projects_refresh(&s->pj);
    return;
  case 'p':
    if (e) {
      pack(s, e);
    }
    return;
  case 0x0f: /* ctrl+O again */
    s->pj_on = 0;
    return;
  case 0x11: /* ctrl+Q, q */
  case 'q':
    daw_screen_quit(s);
    return;
  default:
    return;
  }
}

void daw_screen_projects_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                               int row_at, int col_at) {
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    daw_projects_move(&s->pj, m->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3,
                      s->pj_rows);
    return;
  }
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0) {
    return;
  }
  const int r = row_at - MARGIN_Y - 2;
  if (r < 0 || r >= s->pj_rows || col_at < MARGIN_X) {
    return;
  }
  const int i = s->pj.scroll + r;
  if (i < 0 || (size_t)i >= s->pj.n) {
    return;
  }
  const long long now = daw_screen_now_ms();
  const int twice = i == s->pj_click_row && now - s->pj_click_ms < DOUBLE_MS;
  daw_projects_move(&s->pj, i - s->pj.cursor, s->pj_rows);
  s->pj_click_ms = twice ? 0 : now;
  s->pj_click_row = i;
  if (twice) {
    open_entry(s);
  }
}
