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

void daw_screen_projects_open(SCREEN *screen) {
  char root[4096];
  char path[4096];
  char name[256] = "";

  daw_screen_projects_root(root, sizeof root);
  snprintf(path, sizeof path, "%s", root);
  /* the project open now: its group listed, the cursor on it */
  const size_t len = strlen(root);

  if (screen->dir[0] && !strncmp(screen->dir, root, len) &&
      screen->dir[len] == '/') {
    const char *slash = strrchr(screen->dir, '/');
    snprintf(name, sizeof name, "%s", slash + 1);
    snprintf(path, sizeof path, "%.*s", (int)(slash - screen->dir),
             screen->dir);
  }

  if (!daw_projects_open(&screen->pj, root, path, name[0] ? name : NULL) &&
      !daw_projects_open(&screen->pj, root, root, NULL)) {
    snprintf(screen->msg, sizeof screen->msg,
             "No projects folder at %.500s yet (ctrl+S saves one there).",
             root);
  }

  screen->pj_on = 1;
  screen->pj_ask = 0;
  screen->sv_on = 0; /* the start screen's Open: Esc back to the project */
}

/* --- packing behind -------------------------------------------------- */

typedef struct {
  DAW_JOB job;
  char dir[4096], out[4200], name[256];
  DAW_PACK_STATS st;
  int ok;
  char err[640];
} PACK_JOB;

static void pack_run(DAW_JOB *job) {
  PACK_JOB *this_job = (PACK_JOB *)job;
  this_job->ok = daw_pack_write(this_job->dir, this_job->out, &this_job->st,
                                this_job->err, sizeof this_job->err);
}

static void pack_apply(DAW_JOB *job, void *ui) {
  PACK_JOB *this_job = (PACK_JOB *)job;
  SCREEN *screen = ui;

  if (this_job->ok) {
    snprintf(screen->msg, sizeof screen->msg,
             "Packed %.300s.tar.gz: %zu files, %.0f MB", this_job->name,
             this_job->st.files, (double)this_job->st.packed / 1e6);
  }

  else {
    daw_screen_fail(screen, "Not packed: %.600s", this_job->err);
  }

  if (screen->pj_on) {
    daw_projects_refresh(&screen->pj);
  }
}

static void pack(SCREEN *screen, const DAW_PROJ_ENTRY *entry) {
  if (entry->kind != DAW_PROJ_FOLDER) {
    snprintf(screen->msg, sizeof screen->msg, "Only a project's folder packs.");
    return;
  }

  if (daw_loader_has(screen->loader, PACK_KEY)) {
    snprintf(screen->msg, sizeof screen->msg, "Already packing one.");
    return;
  }

  PACK_JOB *job = calloc(1, sizeof *job);
  if (!job) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  snprintf(job->dir, sizeof job->dir, "%s", entry->path);
  snprintf(job->out, sizeof job->out, "%s.tar.gz", entry->path);
  snprintf(job->name, sizeof job->name, "%s", entry->name);
  job->job.run = pack_run;
  job->job.apply = pack_apply;
  job->job.key = PACK_KEY;

  if (!screen->loader) {
    pack_run(&job->job);
    pack_apply(&job->job, screen);
    free(job);

    return;
  }

  daw_loader_post(screen->loader, &job->job);
  snprintf(screen->msg, sizeof screen->msg, "Packing %.500s.tar.gz",
           entry->name);
}

/* --- opening ------------------------------------------------------------ */

static void open_entry(SCREEN *screen) {
  const DAW_PROJ_ENTRY *entry = daw_projects_selected(&screen->pj);
  if (!entry) {
    return;
  }

  if (entry->kind == DAW_PROJ_GROUP) {
    daw_projects_enter(&screen->pj);
    screen->pj_ask = 0;
    return;
  }

  if (entry->kind == DAW_PROJ_FOLDER && screen->dir[0] &&
      !strcmp(entry->path, screen->dir)) {
    screen->pj_on = 0; /* the one open: back to it */
    return;
  }

  if (daw_history_dirty(screen->h) && !screen->pj_ask) {
    screen->pj_ask = 1;
    snprintf(screen->msg, sizeof screen->msg,
             "Unsaved changes: Enter again opens %.300s without them, Esc "
             "keeps them.",
             entry->name);
    return;
  }

  char path[4096];
  snprintf(path, sizeof path, "%s", entry->path);
  screen->pj_on = screen->pj_ask = 0;
  daw_screen_open_folder(screen, path);
}

/* --- drawing ---------------------------------------------------------- */

static void size_text(char *buf, size_t cap, uint64_t bytes) {
  if (bytes >= 1000000000ull) {
    snprintf(buf, cap, "%.1f GB", (double)bytes / 1e9);
  }

  else if (bytes >= 10000000ull) {
    snprintf(buf, cap, "%.0f MB", (double)bytes / 1e6);
  }

  else {
    snprintf(buf, cap, "%.1f MB", (double)bytes / 1e6);
  }
}

static void tempo_text(char *buf, size_t cap, uint32_t milli) {
  if (!milli) {
    buf[0] = '\0';
  }

  else if (milli % 1000 == 0) {
    snprintf(buf, cap, "%u", milli / 1000);
  }

  else {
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
  const size_t len = home ? strlen(home) : 0;

  if (len && !strncmp(path, home, len) && (path[len] == '/' || !path[len])) {
    snprintf(buf, cap, "~%s", path + len);
  }

  else {
    snprintf(buf, cap, "%s", path);
  }
}

static void row(SCREEN *screen, CTUI_COMPOSITOR *comp, int y, int x, int w,
                const DAW_PROJ_ENTRY *entry, int sel) {
  const CTUI_CELL *style = sel ? &screen->sel : &screen->text;
  const CTUI_CELL *dim = sel ? &screen->sel : &screen->dim;
  daw_screen_fill(screen, comp, y, x, w, " ", style);
  const int name_w = w - W_RIGHT - 2;
  char name[300];
  char value[64];
  int at = x + 1 + name_w;

  switch (entry->kind) {
  case DAW_PROJ_GROUP:
    snprintf(name, sizeof name, "▸ %s/", entry->name);
    daw_screen_put_cut(screen, comp, y, x + 1, name, name_w,
                       sel ? style : &screen->accent);
    snprintf(value, sizeof value, "%zu project%s", entry->inside,
             entry->inside == 1 ? "" : "s");
    daw_screen_put_cut(screen, comp, y, at, value,
                       W_TEMPO + W_LENGTH + W_TRACKS, dim);
    break;
  case DAW_PROJ_PACKAGE:
    snprintf(name, sizeof name, "  %s", entry->name);
    daw_screen_put_cut(screen, comp, y, x + 1, name, name_w, style);
    daw_screen_put_cut(screen, comp, y, at, "package only",
                       W_TEMPO + W_LENGTH + W_TRACKS + W_SIZE - 1, dim);
    break;
  default:
    snprintf(name, sizeof name, "%s %s",
             screen->dir[0] && !strcmp(entry->path, screen->dir) ? "•" : " ",
             entry->name);
    daw_screen_put_cut(screen, comp, y, x + 1, name, name_w, style);

    if (entry->has_info) {
      tempo_text(value, sizeof value, entry->info.bpm_milli);
      daw_screen_put_cut(screen, comp, y, at, value, W_TEMPO - 1, style);
      const long secs = lround(entry->info.seconds);

      snprintf(value, sizeof value, "%ld:%02ld", secs / 60, secs % 60);
      daw_screen_put_cut(screen, comp, y, at + W_TEMPO, value, W_LENGTH - 1,
                         style);
      snprintf(value, sizeof value, "%zu", entry->info.tracks);
      daw_screen_put_cut(screen, comp, y, at + W_TEMPO + W_LENGTH, value,
                         W_TRACKS - 1, style);
    }

    else {
      daw_screen_put_cut(screen, comp, y, at, "(unreadable)",
                         W_TEMPO + W_LENGTH, &screen->warn);
    }

    break;
  }

  if (entry->kind != DAW_PROJ_GROUP) {
    size_text(value, sizeof value, entry->bytes);
    daw_screen_put_cut(screen, comp, y, at + W_TEMPO + W_LENGTH + W_TRACKS,
                       value, W_SIZE - 1, style);
  }

  if (entry->mtime) {
    const time_t when = (time_t)entry->mtime;
    struct tm date;
    localtime_r(&when, &date);
    strftime(value, sizeof value, "%Y-%m-%d %H:%M", &date);
    daw_screen_put_cut(screen, comp, y,
                       at + W_TEMPO + W_LENGTH + W_TRACKS + W_SIZE, value,
                       W_SAVED - 1, dim);
  }

  if (entry->kind == DAW_PROJ_FOLDER) {
    daw_screen_put_cut(screen, comp, y, at + W_RIGHT - W_PACK,
                       !entry->packed ? "—"
                       : entry->stale ? "older"
                                      : "✓",
                       W_PACK - 1, entry->stale ? &screen->warn : dim);
  }
}

void daw_screen_projects_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                              int cols) {
  int x0;
  int y0;
  int w;
  int h;
  int list;
  box(rows, cols, &x0, &y0, &w, &h, &list);

  if (w < 40 || list < 1) {
    return;
  }

  screen->pj_rows = list;
  daw_projects_move(&screen->pj, 0, list); /* the scroll fitted to the rows */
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
  char title[4200];
  char where[4096];

  shown_path(where, sizeof where, screen->pj.path);
  snprintf(title, sizeof title, " PROJECTS  %s ", where);
  daw_screen_put_cut(screen, comp, y0, x0 + 2, title, w - 4, &screen->accent);
  /* the headings */
  const int x = x0 + 1;
  const int iw = w - 2;
  const int at = x + 1 + iw - W_RIGHT - 2;

  daw_screen_put_cut(screen, comp, y0 + 1, x + 3,
                     screen->pj.sort == DAW_PROJ_BY_NAME ? "Name ▾" : "Name",
                     iw - W_RIGHT - 4, &screen->dim);
  daw_screen_put(screen, comp, y0 + 1, at, "BPM", &screen->dim);
  daw_screen_put(screen, comp, y0 + 1, at + W_TEMPO, "Length", &screen->dim);
  daw_screen_put(screen, comp, y0 + 1, at + W_TEMPO + W_LENGTH, "Tracks",
                 &screen->dim);
  daw_screen_put(screen, comp, y0 + 1, at + W_TEMPO + W_LENGTH + W_TRACKS,
                 "Size", &screen->dim);
  daw_screen_put(
      screen, comp, y0 + 1, at + W_TEMPO + W_LENGTH + W_TRACKS + W_SIZE,
      screen->pj.sort == DAW_PROJ_BY_DATE ? "Saved ▾" : "Saved", &screen->dim);
  daw_screen_put(screen, comp, y0 + 1, at + W_RIGHT - W_PACK, "Packed",
                 &screen->dim);
  int top = screen->pj.scroll;
  const int drawn =
      daw_screen_list_glide(screen, comp, &screen->pj_glide, screen->pj.scroll,
                            y0 + 2, x, list, iw, (int)screen->pj.n, &top);

  for (int r = 0; r < drawn; r++) {
    const size_t i = (size_t)top + (size_t)r;
    if (i >= screen->pj.n) {
      break;
    }

    row(screen, comp, y0 + 2 + r, x, iw, &screen->pj.e[i],
        (int)i == screen->pj.cursor);
  }

  daw_screen_list_layer(screen, comp, &screen->pj_glide);
  if (!screen->pj.n) {
    daw_screen_put_cut(screen, comp, y0 + 3, x + 3,
                       "No projects here: ctrl+S saves a song into this "
                       "folder, ctui-daw import brings one in.",
                       iw - 4, &screen->dim);
  }

  /* the rows past the edges */
  if (screen->pj.scroll > 0) {
    daw_screen_put(screen, comp, y0 + 1, x0 + w - 3, "↑", &screen->accent);
  }

  if ((size_t)screen->pj.scroll + (size_t)list < screen->pj.n) {
    daw_screen_put(screen, comp, y1 - 2, x0 + w - 3, "↓", &screen->accent);
  }

  daw_screen_put_cut(screen, comp, y1 - 1, x0 + 2,
                     daw_loader_has(screen->loader, PACK_KEY)
                         ? "Packing…  ↑ ↓ pick  Enter open  Esc close"
                         : "↑ ↓ pick  Enter open  ← back  s sort  p pack  "
                           "r refresh  Esc close",
                     w - 4, &screen->dim);
}

/* --- keys and the mouse ------------------------------------------------- */

void daw_screen_projects_key(SCREEN *screen,
                             const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  const int page = screen->pj_rows > 1 ? screen->pj_rows - 1 : 1;
  if (keypress->type != CTUI_KEY_ENTER) {
    screen->pj_ask = 0;
  }

  switch (keypress->type) {
  case CTUI_KEY_ESC:
    screen->pj_on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    daw_projects_move(&screen->pj, keypress->type == CTUI_KEY_UP ? -1 : 1,
                      screen->pj_rows);
    return;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    daw_projects_move(&screen->pj,
                      keypress->type == CTUI_KEY_PGUP ? -page : page,
                      screen->pj_rows);
    return;
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    daw_projects_move(&screen->pj,
                      keypress->type == CTUI_KEY_HOME ? -(1 << 30) : 1 << 30,
                      screen->pj_rows);
    return;
  case CTUI_KEY_ENTER:
    open_entry(screen);
    return;
  case CTUI_KEY_LEFT:
    daw_projects_up(&screen->pj);
    return;
  case CTUI_KEY_RIGHT:
    daw_projects_enter(&screen->pj);
    return;
  case CTUI_KEY_CHAR:
    break;
  default:
    return;
  }

  const DAW_PROJ_ENTRY *entry = daw_projects_selected(&screen->pj);
  switch (keypress->ch) {
  case 0x7f: /* Backspace */
  case 8:
    daw_projects_up(&screen->pj);
    return;
  case 's':
    daw_projects_sort(&screen->pj, screen->pj.sort == DAW_PROJ_BY_DATE
                                       ? DAW_PROJ_BY_NAME
                                       : DAW_PROJ_BY_DATE);
    return;
  case 'r':
    daw_projects_refresh(&screen->pj);
    return;
  case 'p':
    if (entry) {
      pack(screen, entry);
    }

    return;
  case 0x0f: /* ctrl+O again */
    screen->pj_on = 0;
    return;
  case 0x11: /* ctrl+Q, q */
  case 'q':
    daw_screen_quit(screen);
    return;
  default:
    return;
  }
}

void daw_screen_projects_mouse(SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse, int row_at,
                               int col_at) {
  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    daw_projects_move(&screen->pj,
                      mouse->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3,
                      screen->pj_rows);
    return;
  }

  if (mouse->action != CTUI_MOUSE_PRESS || mouse->button != 0) {
    return;
  }

  const int row = row_at - MARGIN_Y - 2;
  if (row < 0 || row >= screen->pj_rows || col_at < MARGIN_X) {
    return;
  }

  const int i = screen->pj.scroll + row;
  if (i < 0 || (size_t)i >= screen->pj.n) {
    return;
  }

  const long long now = daw_screen_now_ms();
  const int twice =
      i == screen->pj_click_row && now - screen->pj_click_ms < DOUBLE_MS;

  daw_projects_move(&screen->pj, i - screen->pj.cursor, screen->pj_rows);
  screen->pj_click_ms = twice ? 0 : now;
  screen->pj_click_row = i;

  if (twice) {
    open_entry(screen);
  }
}
