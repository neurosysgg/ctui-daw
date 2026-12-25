#define _POSIX_C_SOURCE 200809L

/* Export (d5d, Ableton's Export Audio): ctrl+shift+E opens it over
 * everything -- the range, the file, its bits and rate, dither,
 * normalizing, stems, the tail and where -- and Export renders it on a
 * thread of its own (io/export.h's steps, its plan on the screen's pool),
 * a bar showing how far; Esc stops it (its files removed). The dialog is
 * modal and on_tick holds back what would write the model while it runs
 * (daw_screen_export_busy): the thread reads it. Its own streamer, pumped
 * by hand, so a render with streamed samples is whole. */

#include "screen_internal.h"

#include "import/files.h"

enum {
  ROW_RANGE,
  ROW_FILE,
  ROW_BITS,
  ROW_RATE,
  ROW_DITHER,
  ROW_NORM,
  ROW_STEMS,
  ROW_TAIL,
  ROW_PATH,
  ROW_GO,
  ROWS
};

static const char *const NAMES[ROWS] = {"Range",   "File",      "Bits",  "Rate",
                                        "Dither",  "Normalize", "Stems", "Tail",
                                        "Save as", ""};
static const char *const FILES[] = {"WAV", "FLAC"};
static const char *const BITS[] = {"16", "24", "32 float"};
static const int BITS_N[] = {16, 24, 32};
static const uint32_t RATES[] = {0, 44100, 48000, 88200, 96000};
static const char *const NORMS[] = {"Off",      "Peak 0 dB", "Peak -1 dB",
                                    "-14 LUFS", "-16 LUFS",  "-23 LUFS"};
static const char *const STEMS[] = {"Off", "Every track, group, return"};
static const uint32_t TAILS[] = {0, 1000, 2000, 4000};
#define N(a) (int)(sizeof(a) / sizeof *(a))

/* how many choices row has */
static int choices(const SCREEN *screen, int row) {
  switch (row) {
  case ROW_RANGE:
    return screen->p->loop[1] > screen->p->loop[0] ? 2 : 1;
  case ROW_FILE:
    return N(FILES);
  case ROW_BITS:
    return N(BITS);
  case ROW_RATE:
    return N(RATES);
  case ROW_DITHER:
  case ROW_STEMS:
    return 2;
  case ROW_NORM:
    return N(NORMS);
  case ROW_TAIL:
    return N(TAILS);
  default:
    return 0;
  }
}

/* the path's extension the file's */
static void fit_ext(SCREEN *screen) {
  char *dot = strrchr(screen->ex.path, '.');
  char *slash = strrchr(screen->ex.path, '/');

  if (dot && (!slash || dot > slash)) {
    *dot = '\0';
  }

  const size_t len = strlen(screen->ex.path);
  snprintf(screen->ex.path + len, sizeof screen->ex.path - len, "%s",
           screen->ex.pick[ROW_FILE] ? ".flac" : ".wav");
}

void daw_screen_export_open(SCREEN *screen) {
  if (screen->ex.x) {
    screen->ex.on = 1;
    return;
  }

  screen->ex.on = 1;
  screen->ex.row = ROW_GO;
  screen->ex.editing = 0;

  if (!screen->ex.path[0]) {
    /* its folder's Exports, else the projects folder's */
    if (screen->dir[0]) {
      snprintf(screen->ex.path, sizeof screen->ex.path,
               "%.3800s/Exports/%.200s", screen->dir,
               screen->title[0] ? screen->title : "song");
    }

    else {
      char root[4096];
      daw_screen_projects_root(root, sizeof root);
      snprintf(screen->ex.path, sizeof screen->ex.path,
               "%.3800s/Exports/%.200s", root,
               screen->title[0] ? screen->title : "song");
    }

    screen->ex.pick[ROW_BITS] = 1; /* 24 */
    screen->ex.pick[ROW_TAIL] = 1; /* 1 s */
    fit_ext(screen);
  }

  if (screen->ex.pick[ROW_RANGE] >= choices(screen, ROW_RANGE)) {
    screen->ex.pick[ROW_RANGE] = 0;
  }
}

/* the export's thread: steps until it's done, failed or asked to stop */
static void *render_thread(void *arg) {
  SCREEN *screen = arg;
  int rc = 1;

  while (rc > 0 && !atomic_load(&screen->ex.quit)) {
    rc = daw_export_step(screen->ex.x, 4096, screen->ex.err,
                         sizeof screen->ex.err);
    atomic_store(&screen->ex.done_ppm,
                 (unsigned)lround(daw_export_progress(screen->ex.x) * 1e6));
  }

  atomic_store(&screen->ex.state, rc > 0 ? 1 : rc);
  return NULL;
}

/* the thread asked to stop (when it's still going) and joined */
static void join(SCREEN *screen) {
  if (screen->ex.threaded) {
    atomic_store(&screen->ex.quit, 1);
    pthread_join(screen->ex.thread, NULL);
    screen->ex.threaded = 0;
  }
}

static void stop(SCREEN *screen) {
  join(screen);
  daw_export_close(screen->ex.x); /* unfinished: its files removed */
  screen->ex.x = NULL;
  daw_streamer_free(screen->ex.streamer);
  daw_streams_free(screen->ex.streams);
  screen->ex.streamer = NULL;
  screen->ex.streams = NULL;
}

static void start(SCREEN *screen) {
  DAW_EXPORT_SET set;
  daw_export_defaults(&set, screen->ex.path);
  set.file = screen->ex.pick[ROW_FILE] ? DAW_EXPORT_FLAC : DAW_EXPORT_WAV;
  set.bits = BITS_N[screen->ex.pick[ROW_BITS]];
  set.rate = RATES[screen->ex.pick[ROW_RATE]];
  set.dither = !screen->ex.pick[ROW_DITHER];
  set.stems = screen->ex.pick[ROW_STEMS];
  set.tail_ms = TAILS[screen->ex.pick[ROW_TAIL]];
  static const float TARGET[] = {0, 0.0f, -1.0f, -14.0f, -16.0f, -23.0f};
  const int pick = screen->ex.pick[ROW_NORM];

  set.norm = pick == 0   ? DAW_NORM_OFF
             : pick <= 2 ? DAW_NORM_PEAK
                         : DAW_NORM_LUFS;
  set.target = TARGET[pick];

  if (screen->ex.pick[ROW_RANGE] && screen->p->loop[1] > screen->p->loop[0]) {
    set.from = screen->p->loop[0];
    set.to = screen->p->loop[1];
  }

  /* files there already: Enter again replaces them, nothing before that */
  char found[4400];
  const int taken = daw_export_taken(screen->p, &set, found, sizeof found);

  if (taken && (strcmp(screen->ex.over, screen->ex.path) ||
                screen->ex.over_n != taken)) {
    snprintf(screen->ex.over, sizeof screen->ex.over, "%s", screen->ex.path);
    screen->ex.over_n = taken;

    if (taken > 1) {
      snprintf(
          screen->msg, sizeof screen->msg,
          "%d of these files are there already: Enter again replaces them.",
          taken);
    }

    else {
      snprintf(screen->msg, sizeof screen->msg,
               "%.500s is there already: Enter again replaces it.", found);
    }

    return;
  }

  screen->ex.over[0] = '\0';
  /* its folder made */
  char dir[4096];
  snprintf(dir, sizeof dir, "%s", screen->ex.path);
  char *slash = strrchr(dir, '/');

  if (slash && slash != dir) {
    *slash = '\0';
    daw_file_mkdirs(dir);
  }

  /* what's read behind (samples, clips' renders) whole first: started
   * again by the tick once they are, the screen answering meanwhile */
  const size_t left = daw_screen_loads_left(screen);
  screen->ex.waiting = left > 0;

  if (left) {
    snprintf(screen->msg, sizeof screen->msg,
             "Export: waiting for %zu load%s (Esc stops it).", left,
             left > 1 ? "s" : "");
    return;
  }

  screen->ex.streams = daw_streams_new();
  screen->ex.streamer =
      screen->ex.streams ? daw_streamer_new(screen->ex.streams) : NULL;
  screen->ex.host =
      (DAW_HOST){.streams = screen->ex.streams,
                 .pump = screen->ex.streamer ? daw_streamer_pump_cb : NULL,
                 .pump_user = screen->ex.streamer,
                 .pool = screen->pool};
  daw_plugins_bridge(&screen->ex.host, 1); /* plugins offline: every block */
  /* their instances start from the states the live ones have now */
  daw_plugins_keep(screen->p, daw_engine_plan(screen->e), 1);
  char err[512];

  screen->ex.x =
      daw_export_open(screen->p, &set, &screen->ex.host, err, sizeof err);
  if (!screen->ex.x) {
    stop(screen);
    daw_screen_fail(screen, "Export: %.600s", err);
    return;
  }

  atomic_store(&screen->ex.quit, 0);
  atomic_store(&screen->ex.state, 1);
  atomic_store(&screen->ex.done_ppm, 0);
  screen->ex.err[0] = '\0';

  if (pthread_create(&screen->ex.thread, NULL, render_thread, screen)) {
    stop(screen);
    snprintf(screen->msg, sizeof screen->msg, "Export: no thread for it.");
    return;
  }

  screen->ex.threaded = 1;
}

int daw_screen_export_busy(const SCREEN *screen) {
  return screen->ex.x != NULL;
}

void daw_screen_export_end(SCREEN *screen) {
  if (screen->ex.x) {
    stop(screen);
  }
}

void daw_screen_export_tick(SCREEN *screen) {
  if (screen->ex.waiting &&
      (!screen->ex.on || !daw_screen_loads_left(screen))) {
    screen->ex.waiting = 0;
    if (screen->ex.on) {
      start(screen); /* they're loaded */
    }

    return;
  }

  if (!screen->ex.x || atomic_load(&screen->ex.state) > 0) {
    return;
  }

  join(screen); /* it's ended: its files and err are the screen's now */
  if (atomic_load(&screen->ex.state) < 0) {
    daw_screen_fail(screen, "Export failed: %.600s", screen->ex.err);
  }

  else {
    const size_t count = daw_export_count(screen->ex.x);
    const char *file_name = daw_export_file(screen->ex.x, 0);
    const char *base = strrchr(file_name, '/');
    char hw_name[256];

    if (daw_export_hardware(screen->p, hw_name, sizeof hw_name)) {
      snprintf(screen->msg, sizeof screen->msg,
               "Exported %.200s -- without the hardware %.200s sends to "
               "(record it first).",
               base ? base + 1 : file_name, hw_name);
    }

    else if (count > 1) {
      snprintf(screen->msg, sizeof screen->msg,
               "Exported %.300s and %zu stems beside it.",
               base ? base + 1 : file_name, count - 1);
    }

    else {
      snprintf(screen->msg, sizeof screen->msg, "Exported %.300s.",
               base ? base + 1 : file_name);
    }

    screen->ex.on = 0;
  }

  stop(screen);
}

/* --- drawing ------------------------------------------------------------ */

static void value(const SCREEN *screen, int row, char *buf, size_t cap) {
  const int pick = screen->ex.pick[row];
  switch (row) {
  case ROW_RANGE:
    if (pick) {
      int64_t b0;
      int64_t b1;
      int64_t beat;
      int64_t rest;
      daw_tempo_map_bbt(&screen->p->tempo, screen->p->loop[0], &b0, &beat,
                        &rest);
      daw_tempo_map_bbt(&screen->p->tempo, screen->p->loop[1], &b1, &beat,
                        &rest);
      snprintf(buf, cap, "The loop (bars %lld to %lld)", (long long)b0,
               (long long)b1);
    }

    else {
      snprintf(buf, cap, "The song");
    }

    return;
  case ROW_FILE:
    snprintf(buf, cap, "%s", FILES[pick]);
    return;
  case ROW_BITS:
    snprintf(buf, cap, "%s", BITS[pick]);
    return;
  case ROW_RATE:
    if (RATES[pick]) {
      snprintf(buf, cap, "%u Hz", RATES[pick]);
    }

    else {
      snprintf(buf, cap, "The project's (%u Hz)", screen->p->rate);
    }

    return;
  case ROW_DITHER:
    snprintf(buf, cap, "%s",
             BITS_N[screen->ex.pick[ROW_BITS]] == 32 ? "(float)"
             : pick                                  ? "Off"
                                                     : "TPDF");
    return;
  case ROW_NORM:
    snprintf(buf, cap, "%s", NORMS[pick]);
    return;
  case ROW_STEMS:
    snprintf(buf, cap, "%s", STEMS[pick]);
    return;
  case ROW_TAIL:
    if (screen->ex.pick[ROW_RANGE]) {
      snprintf(buf, cap, "(the loop: none)");
    }

    else if (TAILS[pick]) {
      snprintf(buf, cap, "%u s", TAILS[pick] / 1000);
    }

    else {
      snprintf(buf, cap, "None");
    }

    return;
  case ROW_PATH:
    snprintf(buf, cap, "%s%s", screen->ex.path, screen->ex.editing ? "▏" : "");
    return;
  default:
    buf[0] = '\0';
  }
}

/* the box: centred, wide enough for the path */
static void box(const SCREEN *screen, int rows, int cols, int *x0, int *y0,
                int *w, int *h) {
  *w = cols - 8 < 76 ? cols - 8 : 76;
  *h = ROWS + 4;
  *x0 = (cols - *w) / 2;
  *y0 = (rows - *h) / 2;
  (void)screen;
}

void daw_screen_export_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                            int cols) {
  int x0;
  int y0;
  int w;
  int h;
  box(screen, rows, cols, &x0, &y0, &w, &h);

  if (w < 30 || h > rows) {
    return;
  }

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
  daw_screen_put(screen, comp, y0, x0 + 2, " EXPORT AUDIO ", &screen->accent);

  for (int r = 0; r < ROWS; r++) {
    const int y = y0 + 1 + r + (r == ROW_GO);
    const int sel = r == screen->ex.row && !screen->ex.x;
    const CTUI_CELL *style = sel ? &screen->sel : &screen->text;

    if (r == ROW_GO) {
      const char *go = screen->ex.x ? NULL : "[ Export ]";
      if (go) {
        daw_screen_put_mid(screen, comp, y, x0 + 1, go, w - 2, style);
      }

      else {
        /* how far: a bar across the box */
        const int bw = w - 12;
        char bar[512];
        const double done = atomic_load(&screen->ex.done_ppm) / 1e6;

        daw_ui_bar(bar, sizeof bar, done, bw);
        daw_screen_put(screen, comp, y, x0 + 2, bar, &screen->accent);
        char pct[16];

        snprintf(pct, sizeof pct, "%3d %%", (int)lround(done * 100.0));
        daw_screen_put(screen, comp, y, x0 + w - 8, pct, &screen->text);
      }

      continue;
    }

    char text[4200];
    value(screen, r, text, sizeof text);
    daw_screen_fill(screen, comp, y, x0 + 1, w - 2, " ", style);
    daw_screen_put_cut(screen, comp, y, x0 + 2, NAMES[r], 10,
                       sel ? style : &screen->dim);
    const int many = choices(screen, r) > 1;
    char shown[4300];

    snprintf(shown, sizeof shown, many && sel ? "◀ %s ▶" : "%s", text);
    daw_screen_put_cut(screen, comp, y, x0 + 13, shown, w - 15, style);
  }

  daw_screen_put_cut(
      screen, comp, y1 - 1, x0 + 2,
      screen->ex.x         ? "Exporting…  Esc stop"
      : screen->ex.editing ? "Type the path  Enter done  Esc back"
      : screen->ex.over[0] ? "There already: Enter replaces  "
                             "Esc close"
                           : "↑ ↓ pick  ← → change  Enter export / "
                             "edit the path  Esc close",
      w - 4, &screen->dim);
}

/* --- keys ---------------------------------------------------------------- */

void daw_screen_export_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (screen->ex.waiting) {
    if (keypress->type == CTUI_KEY_ESC) {
      screen->ex.waiting = 0;
      snprintf(screen->msg, sizeof screen->msg, "Export not started.");
    }

    return;
  }

  if (screen->ex.x) {
    if (keypress->type == CTUI_KEY_ESC) {
      stop(screen);
      snprintf(screen->msg, sizeof screen->msg,
               "Export stopped: its files removed.");
    }

    return;
  }

  if (screen->ex.editing) {
    const size_t len = strlen(screen->ex.path);
    if (keypress->type == CTUI_KEY_ENTER || keypress->type == CTUI_KEY_ESC) {
      screen->ex.editing = 0;
    }

    else if (keypress->type == CTUI_KEY_CHAR &&
             (keypress->ch == 0x7f || keypress->ch == 8)) {
      if (len) {
        screen->ex.path[len - 1] = '\0';
      }
    }

    else if (keypress->type == CTUI_KEY_CHAR && keypress->ch >= 0x20 &&
             keypress->ch < 0x7f && len + 1 < sizeof screen->ex.path) {
      screen->ex.path[len] = (char)keypress->ch;
      screen->ex.path[len + 1] = '\0';
    }

    return;
  }

  const int row = screen->ex.row;
  switch (keypress->type) {
  case CTUI_KEY_ESC:
    screen->ex.on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    screen->ex.row =
        (row + (keypress->type == CTUI_KEY_UP ? ROWS - 1 : 1)) % ROWS;
    return;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int count = choices(screen, row);
    if (count > 1) {
      screen->ex.pick[row] =
          (screen->ex.pick[row] +
           (keypress->type == CTUI_KEY_LEFT ? count - 1 : 1)) %
          count;
      if (row == ROW_FILE) {
        fit_ext(screen);
        if (screen->ex.pick[ROW_FILE] &&
            BITS_N[screen->ex.pick[ROW_BITS]] == 32) {
          screen->ex.pick[ROW_BITS] = 1; /* FLAC has no float: 24 */
        }
      }

      if (row == ROW_BITS && screen->ex.pick[ROW_FILE] &&
          BITS_N[screen->ex.pick[ROW_BITS]] == 32) {
        screen->ex.pick[ROW_BITS] = keypress->type == CTUI_KEY_LEFT ? 1 : 0;
      }
    }

    return;
  }

  case CTUI_KEY_ENTER:
    if (row == ROW_PATH) {
      screen->ex.editing = 1;
    }

    else {
      start(screen);
    }

    return;
  default:
    return;
  }
}
