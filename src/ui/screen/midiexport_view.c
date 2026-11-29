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

static int choices(const SCREEN *s) {
  return !s->mx.clip && s->p->loop[1] > s->p->loop[0] ? 2 : 1;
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

static void open_for(SCREEN *s, const DAW_CLIP *clip) {
  const int was_clip = s->mx.clip != NULL;
  s->mx.on = 1;
  s->mx.row = ROW_GO;
  s->mx.editing = 0;
  s->mx.over[0] = '\0';
  s->mx.clip = clip;
  if (s->mx.pick >= choices(s)) {
    s->mx.pick = 0;
  }
  if (s->mx.path[0] && !clip && !was_clip) {
    return; /* the song's last path kept */
  }
  char root[4096];
  if (s->dir[0]) {
    snprintf(root, sizeof root, "%s", s->dir);
  } else {
    daw_screen_projects_root(root, sizeof root);
  }
  char base[200];
  if (clip) {
    const DAW_TRACK *t = daw_screen_track(s);
    char both[300];
    snprintf(both, sizeof both, "%.100s %.120s",
             s->title[0] ? s->title : "song",
             clip->name[0]  ? clip->name
             : t && t->name ? t->name
                            : "clip");
    file_name(base, sizeof base, both);
  } else {
    file_name(base, sizeof base, s->title);
  }
  snprintf(s->mx.path, sizeof s->mx.path, "%.3800s/Exports/%.190s.mid", root,
           base);
}

void daw_screen_midi_export_open(SCREEN *s) { open_for(s, NULL); }

void daw_screen_midi_export_clip(SCREEN *s) {
  const DAW_TRACK *t = daw_screen_track(s);
  const DAW_CLIP *c = daw_screen_clip(s);
  if (!t || !c || t->kind != DAW_TRACK_MIDI || c->sample) {
    snprintf(s->msg, sizeof s->msg, "Export MIDI: not a MIDI clip.");
    return;
  }
  open_for(s, c);
}

/* the lines of warn joined by "; " into out */
static void joined(char *out, size_t cap, const char *warn) {
  size_t o = 0;
  out[0] = '\0';
  for (const char *w = warn; *w && o + 3 < cap; w++) {
    if (*w == '\n') {
      if (w[1]) {
        o += (size_t)snprintf(out + o, cap - o, "; ");
      }
    } else {
      out[o++] = *w;
      out[o] = '\0';
    }
  }
}

static void go(SCREEN *s) {
  struct stat st;
  if (!stat(s->mx.path, &st) && strcmp(s->mx.over, s->mx.path)) {
    snprintf(s->mx.over, sizeof s->mx.over, "%s", s->mx.path);
    snprintf(s->msg, sizeof s->msg,
             "%.500s is there already: Enter again replaces it.", s->mx.path);
    return;
  }
  s->mx.over[0] = '\0';
  char dir[4096];
  snprintf(dir, sizeof dir, "%s", s->mx.path);
  char *slash = strrchr(dir, '/');
  if (slash && slash != dir) {
    *slash = '\0';
    daw_file_mkdirs(dir);
  }
  DAW_SMF_OUT o = {0, 0, s->mx.clip};
  if (!s->mx.clip && s->mx.pick && s->p->loop[1] > s->p->loop[0]) {
    o.from = s->p->loop[0];
    o.to = s->p->loop[1];
  }
  char err[512], warn[1024];
  if (!daw_smf_export(s->p, &o, s->mx.path, err, sizeof err, warn,
                      sizeof warn)) {
    daw_screen_fail(s, "Export MIDI: %.600s", err);
    return;
  }
  const char *base = strrchr(s->mx.path, '/');
  base = base ? base + 1 : s->mx.path;
  if (warn[0]) {
    char left[400];
    joined(left, sizeof left, warn);
    snprintf(s->msg, sizeof s->msg, "Exported %.200s -- %s.", base, left);
  } else {
    snprintf(s->msg, sizeof s->msg, "Exported %.300s.", base);
  }
  s->mx.on = 0;
}

/* --- drawing ------------------------------------------------------------ */

static void value(SCREEN *s, int row, char *buf, size_t cap) {
  if (row == ROW_RANGE) {
    if (s->mx.clip) {
      const DAW_CLIP *cl = s->mx.clip;
      const DAW_TRACK *t = daw_screen_track(s);
      int64_t b0, b1, beat, rest;
      daw_tempo_map_bbt(&s->p->tempo, cl->start, &b0, &beat, &rest);
      daw_tempo_map_bbt(&s->p->tempo, cl->start + cl->length, &b1, &beat,
                        &rest);
      snprintf(buf, cap, "The clip %.60s (bars %lld to %lld)",
               cl->name[0]    ? cl->name
               : t && t->name ? t->name
                              : "",
               (long long)b0, (long long)b1);
    } else if (s->mx.pick && choices(s) > 1) {
      int64_t b0, b1, beat, rest;
      daw_tempo_map_bbt(&s->p->tempo, s->p->loop[0], &b0, &beat, &rest);
      daw_tempo_map_bbt(&s->p->tempo, s->p->loop[1], &b1, &beat, &rest);
      snprintf(buf, cap, "The loop (bars %lld to %lld)", (long long)b0,
               (long long)b1);
    } else {
      snprintf(buf, cap, "The song");
    }
  } else if (row == ROW_PATH) {
    snprintf(buf, cap, "%s%s", s->mx.path, s->mx.editing ? "▏" : "");
  } else {
    buf[0] = '\0';
  }
}

void daw_screen_midi_export_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows,
                                 int cols) {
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
  daw_screen_put(s, c, y0, x0 + 2, " EXPORT MIDI ", &s->accent);
  static const char *const NAMES[ROWS] = {"Range", "Save as", ""};
  for (int r = 0; r < ROWS; r++) {
    const int y = y0 + 1 + r + (r == ROW_GO);
    const int sel = r == s->mx.row;
    const CTUI_CELL *st = sel ? &s->sel : &s->text;
    if (r == ROW_GO) {
      daw_screen_put_mid(s, c, y, x0 + 1, "[ Export ]", w - 2, st);
      continue;
    }
    char v[4200];
    value(s, r, v, sizeof v);
    daw_screen_fill(s, c, y, x0 + 1, w - 2, " ", st);
    daw_screen_put_cut(s, c, y, x0 + 2, NAMES[r], 10, sel ? st : &s->dim);
    char shown[4300];
    snprintf(shown, sizeof shown,
             r == ROW_RANGE && choices(s) > 1 && sel ? "◀ %s ▶" : "%s", v);
    daw_screen_put_cut(s, c, y, x0 + 13, shown, w - 15, st);
  }
  daw_screen_put_cut(s, c, y1 - 1, x0 + 2,
                     s->mx.editing   ? "Type the path  Enter done  Esc back"
                     : s->mx.over[0] ? "There already: Enter replaces  "
                                       "Esc close"
                                     : "↑ ↓ pick  ← → change  Enter export / "
                                       "edit the path  Esc close",
                     w - 4, &s->dim);
}

/* --- keys ---------------------------------------------------------------- */

void daw_screen_midi_export_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (s->mx.editing) {
    const size_t n = strlen(s->mx.path);
    if (k->type == CTUI_KEY_ENTER || k->type == CTUI_KEY_ESC) {
      s->mx.editing = 0;
    } else if (k->type == CTUI_KEY_CHAR && (k->ch == 0x7f || k->ch == 8)) {
      if (n) {
        s->mx.path[n - 1] = '\0';
      }
    } else if (k->type == CTUI_KEY_CHAR && k->ch >= 0x20 && k->ch < 0x7f &&
               n + 1 < sizeof s->mx.path) {
      s->mx.path[n] = (char)k->ch;
      s->mx.path[n + 1] = '\0';
    }
    return;
  }
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->mx.on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    s->mx.row = (s->mx.row + (k->type == CTUI_KEY_UP ? ROWS - 1 : 1)) % ROWS;
    return;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    if (s->mx.row == ROW_RANGE && choices(s) > 1) {
      s->mx.pick = !s->mx.pick;
    }
    return;
  case CTUI_KEY_ENTER:
    if (s->mx.row == ROW_PATH) {
      s->mx.editing = 1;
    } else {
      go(s);
    }
    return;
  default:
    return;
  }
}
