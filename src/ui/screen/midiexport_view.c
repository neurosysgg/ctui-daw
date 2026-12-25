#define _POSIX_C_SOURCE 200809L

/* Export MIDI (m6b): File > Export MIDI... for the song or the loop, a
 * MIDI clip's menu for that clip -- a box over everything with the range,
 * where, and Export, which writes it at once (import/smf/smf.h's
 * daw_smf_export: no thread, nothing rendered). A file there already is
 * replaced on a second Enter. What the file left out is said after. */

#include "screen_internal.h"

#include <sys/stat.h>

#include "import/files.h"
#include "import/smf/smf.h"

enum { ROW_RANGE, ROW_PATH, ROW_GO, ROWS };

static int choices(const SCREEN *screen) {
  return !screen->mx.clip && screen->p->loop[1] > screen->p->loop[0] ? 2 : 1;
}

/* name as a file's: no slashes, nothing leading with a dot */
static void file_name(char *out, size_t cap, const char *name) {
  snprintf(out, cap, "%s", name && name[0] ? name : "song");
  for (char *c = out; *c; c++) {
    *c = *c == '/' || *c == '\\' ? '-' : *c;
  }

  if (out[0] == '.') {
    out[0] = '_';
  }
}

static void open_for(SCREEN *screen, const DAW_CLIP *clip) {
  const int was_clip = screen->mx.clip != NULL;
  screen->mx.on = 1;
  screen->mx.row = ROW_GO;
  screen->mx.editing = 0;
  screen->mx.over[0] = '\0';
  screen->mx.clip = clip;

  if (screen->mx.pick >= choices(screen)) {
    screen->mx.pick = 0;
  }

  if (screen->mx.path[0] && !clip && !was_clip) {
    return; /* the song's last path kept */
  }

  char root[4096];
  if (screen->dir[0]) {
    snprintf(root, sizeof root, "%s", screen->dir);
  }

  else {
    daw_screen_projects_root(root, sizeof root);
  }

  char base[200];
  if (clip) {
    const DAW_TRACK *track = daw_screen_track(screen);
    char both[300];

    snprintf(both, sizeof both, "%.100s %.120s",
             screen->title[0] ? screen->title : "song",
             clip->name[0]          ? clip->name
             : track && track->name ? track->name
                                    : "clip");
    file_name(base, sizeof base, both);
  }

  else {
    file_name(base, sizeof base, screen->title);
  }

  snprintf(screen->mx.path, sizeof screen->mx.path,
           "%.3800s/Exports/%.190s.mid", root, base);
}

void daw_screen_midi_export_open(SCREEN *screen) { open_for(screen, NULL); }

void daw_screen_midi_export_clip(SCREEN *screen) {
  const DAW_TRACK *track = daw_screen_track(screen);
  const DAW_CLIP *clip = daw_screen_clip(screen);

  if (!track || !clip || track->kind != DAW_TRACK_MIDI || clip->sample) {
    snprintf(screen->msg, sizeof screen->msg, "Export MIDI: not a MIDI clip.");
    return;
  }

  open_for(screen, clip);
}

/* the lines of warn joined by "; " into out */
static void joined(char *out, size_t cap, const char *warn) {
  size_t off = 0;
  out[0] = '\0';

  for (const char *w = warn; *w && off + 3 < cap; w++) {
    if (*w == '\n') {
      if (w[1]) {
        off += (size_t)snprintf(out + off, cap - off, "; ");
      }
    }

    else {
      out[off++] = *w;
      out[off] = '\0';
    }
  }
}

static void go(SCREEN *screen) {
  struct stat file_info;
  if (!stat(screen->mx.path, &file_info) &&
      strcmp(screen->mx.over, screen->mx.path)) {
    snprintf(screen->mx.over, sizeof screen->mx.over, "%s", screen->mx.path);
    snprintf(screen->msg, sizeof screen->msg,
             "%.500s is there already: Enter again replaces it.",
             screen->mx.path);
    return;
  }

  screen->mx.over[0] = '\0';
  char dir[4096];
  snprintf(dir, sizeof dir, "%s", screen->mx.path);
  char *slash = strrchr(dir, '/');

  if (slash && slash != dir) {
    *slash = '\0';
    daw_file_mkdirs(dir);
  }

  DAW_SMF_OUT smf_out = {0, 0, screen->mx.clip};
  if (!screen->mx.clip && screen->mx.pick &&
      screen->p->loop[1] > screen->p->loop[0]) {
    smf_out.from = screen->p->loop[0];
    smf_out.to = screen->p->loop[1];
  }

  char err[512];
  char warn[1024];

  if (!daw_smf_export(screen->p, &smf_out, screen->mx.path, err, sizeof err,
                      warn, sizeof warn)) {
    daw_screen_fail(screen, "Export MIDI: %.600s", err);
    return;
  }

  const char *base = strrchr(screen->mx.path, '/');
  base = base ? base + 1 : screen->mx.path;

  if (warn[0]) {
    char left[400];
    joined(left, sizeof left, warn);
    snprintf(screen->msg, sizeof screen->msg, "Exported %.200s -- %s.", base,
             left);
  }

  else {
    snprintf(screen->msg, sizeof screen->msg, "Exported %.300s.", base);
  }

  screen->mx.on = 0;
}

/* --- drawing ------------------------------------------------------------ */

static void value(SCREEN *screen, int row, char *buf, size_t cap) {
  if (row == ROW_RANGE) {
    if (screen->mx.clip) {
      const DAW_CLIP *clip = screen->mx.clip;
      const DAW_TRACK *track = daw_screen_track(screen);
      int64_t b0;
      int64_t b1;
      int64_t beat;
      int64_t rest;
      daw_tempo_map_bbt(&screen->p->tempo, clip->start, &b0, &beat, &rest);
      daw_tempo_map_bbt(&screen->p->tempo, clip->start + clip->length, &b1,
                        &beat, &rest);
      snprintf(buf, cap, "The clip %.60s (bars %lld to %lld)",
               clip->name[0]          ? clip->name
               : track && track->name ? track->name
                                      : "",
               (long long)b0, (long long)b1);
    }

    else if (screen->mx.pick && choices(screen) > 1) {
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
  }

  else if (row == ROW_PATH) {
    snprintf(buf, cap, "%s%s", screen->mx.path, screen->mx.editing ? "▏" : "");
  }

  else {
    buf[0] = '\0';
  }
}

void daw_screen_midi_export_view(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                 int rows, int cols) {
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
  daw_screen_put(screen, comp, y0, x0 + 2, " EXPORT MIDI ", &screen->accent);
  static const char *const NAMES[ROWS] = {"Range", "Save as", ""};

  for (int r = 0; r < ROWS; r++) {
    const int y = y0 + 1 + r + (r == ROW_GO);
    const int sel = r == screen->mx.row;
    const CTUI_CELL *style = sel ? &screen->sel : &screen->text;

    if (r == ROW_GO) {
      daw_screen_put_mid(screen, comp, y, x0 + 1, "[ Export ]", w - 2, style);
      continue;
    }

    char text[4200];
    value(screen, r, text, sizeof text);
    daw_screen_fill(screen, comp, y, x0 + 1, w - 2, " ", style);
    daw_screen_put_cut(screen, comp, y, x0 + 2, NAMES[r], 10,
                       sel ? style : &screen->dim);
    char shown[4300];

    snprintf(shown, sizeof shown,
             r == ROW_RANGE && choices(screen) > 1 && sel ? "◀ %s ▶" : "%s",
             text);
    daw_screen_put_cut(screen, comp, y, x0 + 13, shown, w - 15, style);
  }

  daw_screen_put_cut(screen, comp, y1 - 1, x0 + 2,
                     screen->mx.editing ? "Type the path  Enter done  Esc back"
                     : screen->mx.over[0]
                         ? "There already: Enter replaces  "
                           "Esc close"
                         : "↑ ↓ pick  ← → change  Enter export / "
                           "edit the path  Esc close",
                     w - 4, &screen->dim);
}

/* --- keys ---------------------------------------------------------------- */

void daw_screen_midi_export_key(SCREEN *screen,
                                const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (screen->mx.editing) {
    const size_t len = strlen(screen->mx.path);
    if (keypress->type == CTUI_KEY_ENTER || keypress->type == CTUI_KEY_ESC) {
      screen->mx.editing = 0;
    }

    else if (keypress->type == CTUI_KEY_CHAR &&
             (keypress->ch == 0x7f || keypress->ch == 8)) {
      if (len) {
        screen->mx.path[len - 1] = '\0';
      }
    }

    else if (keypress->type == CTUI_KEY_CHAR && keypress->ch >= 0x20 &&
             keypress->ch < 0x7f && len + 1 < sizeof screen->mx.path) {
      screen->mx.path[len] = (char)keypress->ch;
      screen->mx.path[len + 1] = '\0';
    }

    return;
  }

  switch (keypress->type) {
  case CTUI_KEY_ESC:
    screen->mx.on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    screen->mx.row =
        (screen->mx.row + (keypress->type == CTUI_KEY_UP ? ROWS - 1 : 1)) %
        ROWS;
    return;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    if (screen->mx.row == ROW_RANGE && choices(screen) > 1) {
      screen->mx.pick = !screen->mx.pick;
    }

    return;
  case CTUI_KEY_ENTER:
    if (screen->mx.row == ROW_PATH) {
      screen->mx.editing = 1;
    }

    else {
      go(screen);
    }

    return;
  default:
    return;
  }
}
