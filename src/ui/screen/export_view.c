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
static int choices(const SCREEN *s, int row) {
  switch (row) {
  case ROW_RANGE:
    return s->p->loop[1] > s->p->loop[0] ? 2 : 1;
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
static void fit_ext(SCREEN *s) {
  char *dot = strrchr(s->ex.path, '.'), *slash = strrchr(s->ex.path, '/');
  if (dot && (!slash || dot > slash)) {
    *dot = '\0';
  }
  const size_t n = strlen(s->ex.path);
  snprintf(s->ex.path + n, sizeof s->ex.path - n, "%s",
           s->ex.pick[ROW_FILE] ? ".flac" : ".wav");
}

void daw_screen_export_open(SCREEN *s) {
  if (s->ex.x) {
    s->ex.on = 1;
    return;
  }
  s->ex.on = 1;
  s->ex.row = ROW_GO;
  s->ex.editing = 0;
  if (!s->ex.path[0]) {
    /* its folder's Exports, else the projects folder's */
    if (s->dir[0]) {
      snprintf(s->ex.path, sizeof s->ex.path, "%.3800s/Exports/%.200s", s->dir,
               s->title[0] ? s->title : "song");
    } else {
      char root[4096];
      daw_screen_projects_root(root, sizeof root);
      snprintf(s->ex.path, sizeof s->ex.path, "%.3800s/Exports/%.200s", root,
               s->title[0] ? s->title : "song");
    }
    s->ex.pick[ROW_BITS] = 1; /* 24 */
    s->ex.pick[ROW_TAIL] = 1; /* 1 s */
    fit_ext(s);
  }
  if (s->ex.pick[ROW_RANGE] >= choices(s, ROW_RANGE)) {
    s->ex.pick[ROW_RANGE] = 0;
  }
}

/* the export's thread: steps until it's done, failed or asked to stop */
static void *render_thread(void *arg) {
  SCREEN *s = arg;
  int r = 1;
  while (r > 0 && !atomic_load(&s->ex.quit)) {
    r = daw_export_step(s->ex.x, 4096, s->ex.err, sizeof s->ex.err);
    atomic_store(&s->ex.done_ppm,
                 (unsigned)lround(daw_export_progress(s->ex.x) * 1e6));
  }
  atomic_store(&s->ex.state, r > 0 ? 1 : r);
  return NULL;
}

/* the thread asked to stop (when it's still going) and joined */
static void join(SCREEN *s) {
  if (s->ex.threaded) {
    atomic_store(&s->ex.quit, 1);
    pthread_join(s->ex.thread, NULL);
    s->ex.threaded = 0;
  }
}

static void stop(SCREEN *s) {
  join(s);
  daw_export_close(s->ex.x); /* unfinished: its files removed */
  s->ex.x = NULL;
  daw_streamer_free(s->ex.streamer);
  daw_streams_free(s->ex.streams);
  s->ex.streamer = NULL;
  s->ex.streams = NULL;
}

static void start(SCREEN *s) {
  DAW_EXPORT_SET set;
  daw_export_defaults(&set, s->ex.path);
  set.file = s->ex.pick[ROW_FILE] ? DAW_EXPORT_FLAC : DAW_EXPORT_WAV;
  set.bits = BITS_N[s->ex.pick[ROW_BITS]];
  set.rate = RATES[s->ex.pick[ROW_RATE]];
  set.dither = !s->ex.pick[ROW_DITHER];
  set.stems = s->ex.pick[ROW_STEMS];
  set.tail_ms = TAILS[s->ex.pick[ROW_TAIL]];
  static const float TARGET[] = {0, 0.0f, -1.0f, -14.0f, -16.0f, -23.0f};
  const int nm = s->ex.pick[ROW_NORM];
  set.norm = nm == 0 ? DAW_NORM_OFF : nm <= 2 ? DAW_NORM_PEAK : DAW_NORM_LUFS;
  set.target = TARGET[nm];
  if (s->ex.pick[ROW_RANGE] && s->p->loop[1] > s->p->loop[0]) {
    set.from = s->p->loop[0];
    set.to = s->p->loop[1];
  }
  /* files there already: Enter again replaces them, nothing before that */
  char found[4400];
  const int taken = daw_export_taken(s->p, &set, found, sizeof found);
  if (taken && (strcmp(s->ex.over, s->ex.path) || s->ex.over_n != taken)) {
    snprintf(s->ex.over, sizeof s->ex.over, "%s", s->ex.path);
    s->ex.over_n = taken;
    if (taken > 1) {
      snprintf(
          s->msg, sizeof s->msg,
          "%d of these files are there already: Enter again replaces them.",
          taken);
    } else {
      snprintf(s->msg, sizeof s->msg,
               "%.500s is there already: Enter again replaces it.", found);
    }
    return;
  }
  s->ex.over[0] = '\0';
  /* its folder made */
  char dir[4096];
  snprintf(dir, sizeof dir, "%s", s->ex.path);
  char *slash = strrchr(dir, '/');
  if (slash && slash != dir) {
    *slash = '\0';
    daw_file_mkdirs(dir);
  }
  /* what's read behind (samples, clips' renders) whole first: started
   * again by the tick once they are, the screen answering meanwhile */
  const size_t left = daw_screen_loads_left(s);
  s->ex.waiting = left > 0;
  if (left) {
    snprintf(s->msg, sizeof s->msg,
             "Export: waiting for %zu file%s and render%s to load (Esc stops).",
             left, left > 1 ? "s" : "", left > 1 ? "s" : "");
    return;
  }
  s->ex.streams = daw_streams_new();
  s->ex.streamer = s->ex.streams ? daw_streamer_new(s->ex.streams) : NULL;
  s->ex.host = (DAW_HOST){.streams = s->ex.streams,
                          .pump = s->ex.streamer ? daw_streamer_pump_cb : NULL,
                          .pump_user = s->ex.streamer,
                          .pool = s->pool};
  daw_plugins_bridge(&s->ex.host, 1); /* plugins offline: every block */
  /* their instances start from the states the live ones have now */
  daw_plugins_keep(s->p, daw_engine_plan(s->e), 1);
  char err[512];
  s->ex.x = daw_export_open(s->p, &set, &s->ex.host, err, sizeof err);
  if (!s->ex.x) {
    stop(s);
    daw_screen_fail(s, "Export: %.600s", err);
    return;
  }
  atomic_store(&s->ex.quit, 0);
  atomic_store(&s->ex.state, 1);
  atomic_store(&s->ex.done_ppm, 0);
  s->ex.err[0] = '\0';
  if (pthread_create(&s->ex.thread, NULL, render_thread, s)) {
    stop(s);
    snprintf(s->msg, sizeof s->msg, "Export: no thread for it");
    return;
  }
  s->ex.threaded = 1;
}

int daw_screen_export_busy(const SCREEN *s) { return s->ex.x != NULL; }

void daw_screen_export_end(SCREEN *s) {
  if (s->ex.x) {
    stop(s);
  }
}

void daw_screen_export_tick(SCREEN *s) {
  if (s->ex.waiting && (!s->ex.on || !daw_screen_loads_left(s))) {
    s->ex.waiting = 0;
    if (s->ex.on) {
      start(s); /* they're loaded */
    }
    return;
  }
  if (!s->ex.x || atomic_load(&s->ex.state) > 0) {
    return;
  }
  join(s); /* it's ended: its files and err are the screen's now */
  if (atomic_load(&s->ex.state) < 0) {
    daw_screen_fail(s, "Export failed: %.600s", s->ex.err);
  } else {
    const size_t n = daw_export_count(s->ex.x);
    const char *f = daw_export_file(s->ex.x, 0);
    const char *base = strrchr(f, '/');
    char hw[256];
    if (daw_export_hardware(s->p, hw, sizeof hw)) {
      snprintf(s->msg, sizeof s->msg,
               "Exported %.200s -- without the hardware %.200s sends to "
               "(record it first).",
               base ? base + 1 : f, hw);
    } else if (n > 1) {
      snprintf(s->msg, sizeof s->msg,
               "Exported %.300s and %zu stems beside it.", base ? base + 1 : f,
               n - 1);
    } else {
      snprintf(s->msg, sizeof s->msg, "Exported %.300s.", base ? base + 1 : f);
    }
    s->ex.on = 0;
  }
  stop(s);
}

/* --- drawing ------------------------------------------------------------ */

static void value(const SCREEN *s, int row, char *buf, size_t cap) {
  const int k = s->ex.pick[row];
  switch (row) {
  case ROW_RANGE:
    if (k) {
      int64_t b0, b1, beat, rest;
      daw_tempo_map_bbt(&s->p->tempo, s->p->loop[0], &b0, &beat, &rest);
      daw_tempo_map_bbt(&s->p->tempo, s->p->loop[1], &b1, &beat, &rest);
      snprintf(buf, cap, "The loop (bars %lld to %lld)", (long long)b0,
               (long long)b1);
    } else {
      snprintf(buf, cap, "The song");
    }
    return;
  case ROW_FILE:
    snprintf(buf, cap, "%s", FILES[k]);
    return;
  case ROW_BITS:
    snprintf(buf, cap, "%s", BITS[k]);
    return;
  case ROW_RATE:
    if (RATES[k]) {
      snprintf(buf, cap, "%u Hz", RATES[k]);
    } else {
      snprintf(buf, cap, "The project's (%u Hz)", s->p->rate);
    }
    return;
  case ROW_DITHER:
    snprintf(buf, cap, "%s",
             BITS_N[s->ex.pick[ROW_BITS]] == 32 ? "(float)"
             : k                                ? "Off"
                                                : "TPDF");
    return;
  case ROW_NORM:
    snprintf(buf, cap, "%s", NORMS[k]);
    return;
  case ROW_STEMS:
    snprintf(buf, cap, "%s", STEMS[k]);
    return;
  case ROW_TAIL:
    if (s->ex.pick[ROW_RANGE]) {
      snprintf(buf, cap, "(the loop: none)");
    } else if (TAILS[k]) {
      snprintf(buf, cap, "%u s", TAILS[k] / 1000);
    } else {
      snprintf(buf, cap, "None");
    }
    return;
  case ROW_PATH:
    snprintf(buf, cap, "%s%s", s->ex.path, s->ex.editing ? "▏" : "");
    return;
  default:
    buf[0] = '\0';
  }
}

/* the box: centred, wide enough for the path */
static void box(const SCREEN *s, int rows, int cols, int *x0, int *y0, int *w,
                int *h) {
  *w = cols - 8 < 76 ? cols - 8 : 76;
  *h = ROWS + 4;
  *x0 = (cols - *w) / 2;
  *y0 = (rows - *h) / 2;
  (void)s;
}

void daw_screen_export_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  int x0, y0, w, h;
  box(s, rows, cols, &x0, &y0, &w, &h);
  if (w < 30 || h > rows) {
    return;
  }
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
  daw_screen_put(s, c, y0, x0 + 2, " EXPORT AUDIO ", &s->accent);
  for (int r = 0; r < ROWS; r++) {
    const int y = y0 + 1 + r + (r == ROW_GO);
    const int sel = r == s->ex.row && !s->ex.x;
    const CTUI_CELL *st = sel ? &s->sel : &s->text;
    if (r == ROW_GO) {
      const char *go = s->ex.x ? NULL : "[ Export ]";
      if (go) {
        daw_screen_put_mid(s, c, y, x0 + 1, go, w - 2, st);
      } else {
        /* how far: a bar across the box */
        const int bw = w - 12;
        char bar[512];
        const double done = atomic_load(&s->ex.done_ppm) / 1e6;
        daw_ui_bar(bar, sizeof bar, done, bw);
        daw_screen_put(s, c, y, x0 + 2, bar, &s->accent);
        char pct[16];
        snprintf(pct, sizeof pct, "%3d %%", (int)lround(done * 100.0));
        daw_screen_put(s, c, y, x0 + w - 8, pct, &s->text);
      }
      continue;
    }
    char v[4200];
    value(s, r, v, sizeof v);
    daw_screen_fill(s, c, y, x0 + 1, w - 2, " ", st);
    daw_screen_put_cut(s, c, y, x0 + 2, NAMES[r], 10, sel ? st : &s->dim);
    const int many = choices(s, r) > 1;
    char shown[4300];
    snprintf(shown, sizeof shown, many && sel ? "◀ %s ▶" : "%s", v);
    daw_screen_put_cut(s, c, y, x0 + 13, shown, w - 15, st);
  }
  daw_screen_put_cut(s, c, y1 - 1, x0 + 2,
                     s->ex.x         ? "Exporting…  Esc stop"
                     : s->ex.editing ? "Type the path  Enter done  Esc back"
                     : s->ex.over[0] ? "There already: Enter replaces  "
                                       "Esc close"
                                     : "↑ ↓ pick  ← → change  Enter export / "
                                       "edit the path  Esc close",
                     w - 4, &s->dim);
}

/* --- keys ---------------------------------------------------------------- */

void daw_screen_export_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (s->ex.waiting) {
    if (k->type == CTUI_KEY_ESC) {
      s->ex.waiting = 0;
      snprintf(s->msg, sizeof s->msg, "Export not started.");
    }
    return;
  }
  if (s->ex.x) {
    if (k->type == CTUI_KEY_ESC) {
      stop(s);
      snprintf(s->msg, sizeof s->msg, "Export stopped: its files removed.");
    }
    return;
  }
  if (s->ex.editing) {
    const size_t n = strlen(s->ex.path);
    if (k->type == CTUI_KEY_ENTER || k->type == CTUI_KEY_ESC) {
      s->ex.editing = 0;
    } else if (k->type == CTUI_KEY_CHAR && (k->ch == 0x7f || k->ch == 8)) {
      if (n) {
        s->ex.path[n - 1] = '\0';
      }
    } else if (k->type == CTUI_KEY_CHAR && k->ch >= 0x20 && k->ch < 0x7f &&
               n + 1 < sizeof s->ex.path) {
      s->ex.path[n] = (char)k->ch;
      s->ex.path[n + 1] = '\0';
    }
    return;
  }
  const int row = s->ex.row;
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->ex.on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    s->ex.row = (row + (k->type == CTUI_KEY_UP ? ROWS - 1 : 1)) % ROWS;
    return;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int n = choices(s, row);
    if (n > 1) {
      s->ex.pick[row] =
          (s->ex.pick[row] + (k->type == CTUI_KEY_LEFT ? n - 1 : 1)) % n;
      if (row == ROW_FILE) {
        fit_ext(s);
        if (s->ex.pick[ROW_FILE] && BITS_N[s->ex.pick[ROW_BITS]] == 32) {
          s->ex.pick[ROW_BITS] = 1; /* FLAC has no float: 24 */
        }
      }
      if (row == ROW_BITS && s->ex.pick[ROW_FILE] &&
          BITS_N[s->ex.pick[ROW_BITS]] == 32) {
        s->ex.pick[ROW_BITS] = k->type == CTUI_KEY_LEFT ? 1 : 0;
      }
    }
    return;
  }
  case CTUI_KEY_ENTER:
    if (row == ROW_PATH) {
      s->ex.editing = 1;
    } else {
      start(s);
    }
    return;
  default:
    return;
  }
}
