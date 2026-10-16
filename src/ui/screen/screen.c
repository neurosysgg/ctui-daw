#define _POSIX_C_SOURCE 200809L

#include "screen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "ctui.h"
#include "look/control.h"
#include "look/drawn.h"
#include "look/icon.h"
#include "look/look.h"
#include "look/lookconf.h"
#include "json/json.h"

#include "analyze.h"
#include "engine/control.h"
#include "engine/engine.h"
#include "engine/plan.h"
#include "engine/stream.h"
#include "import/folder.h"
#include "import/preset.h"
#include "import/sample_load.h"
#include "import/sfz.h"
#include "io/audio.h"
#include "io/driver.h"
#include "io/streamer.h"
#include "ui/browser.h"
#include "ui/help.h"
#include "ui/keys.h"
#include "ui/layout.h"
#include "ui/mapping.h"

/* the rows the screen gives each part */
#define TRACKS_W 26  /* the track list's columns, its separator after */
#define BROWSER_W 34 /* the browser's, when it's open, left of them */
#define PREVIEW_S 30 /* the most of a file a preview plays */
#define PIANO_H 2    /* the piano strip, over the status line */
#define METER_W 6
#define KNOB_COLS 4 /* a knob's cells: about square */
#define KNOB_ROWS 2
#define NOTE_MS 300 /* a note's length where no release comes */
#define DOUBLE_MS 400
#define DRAG_PX 200 /* a knob's whole travel, dragged */

typedef struct {
  uint8_t pitch;
  long long off_ms;
} PENDING;

typedef struct {
  DAW_PROJECT *p;
  DAW_ENGINE *e;
  DAW_DRIVER *d;
  const char *title;
  CTUI_APP app;
  CTUI_WIDGET w;
  int look_on;
  CTUI_LOOK look;
  CTUI_CELL text, dim, frame, sel, accent, warn;

  int track; /* the selected one's index */
  struct {
    uint32_t id;
    int chain;
  } shown[DAW_UI_PANELS];
  int n_shown;
  DAW_UI_LAYOUT lo;
  int area_row, area_col, area_w, area_h, scroll;
  int focus; /* a slot, -1 none */

  int drag, drag_slot, drag_y0, drag_px, drag_fine;
  double drag_norm0;
  long long click_ms;
  int click_slot;
  /* typing: a knob's value, its mapping's range, a preset's name */
  int typing;
  enum { TYPE_VALUE, TYPE_RANGE, TYPE_PRESET } typing_for;
  char text_in[96];
  /* MIDI learn ('l'): the focused knob takes the next controller */
  int learning;

  DAW_KEYS keys;
  int keys_on, releases, active;
  PENDING pending[DAW_KEYS_HELD];
  int n_pending;
  int held[128]; /* notes sounding per pitch, for the strip */
  /* MIDI in: the sources linked, the notes the keyboard holds, when the
   * last event came and what it was */
  char midi_names[128];
  long long midi_names_ms, midi_seen_ms;
  int midi_held[128];
  char midi_last[32];

  /* the keys' help ('?'): shown over everything while help is set */
  int help, help_scroll, help_n;
  DAW_HELP_LINE help_lines[DAW_HELP_MAX];
  DAW_HELP_BOX help_box;

  /* the browser (ctrl+B): open, the keys its, an empty pad picked for
   * the next sample (-1 none) */
  DAW_BROWSER br;
  int br_on, br_focus;
  int pad_note;
  long long preview_until; /* the driver kept going while a preview plays */
  DAW_STREAMS *streams;
  DAW_STREAMER *streamer;
  DAW_HOST host;

  /* the effect picker ('a'): open, its types, the one under the cursor;
   * a device whose first knob takes the focus at the next layout */
  int picking, pick_sel, pick_n;
  const DAW_DEVICE_TYPE *pick[DAW_UI_PICK_MAX];
  uint32_t focus_dev;

  DAW_ENGINE_STATE st;
  char msg[640];
} SCREEN;

/* the browser's columns, then the track list's: where the tracks start */
static int left(const SCREEN *s) { return s->br_on ? BROWSER_W + 1 : 0; }

static long long now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* --- styles: the look's accent where there is one -------------------- */

static CTUI_CELL rgb_fg(const unsigned char c[3], unsigned attr) {
  CTUI_CELL s = {0};
  s.color_mode = CTUI_COLOR_MODE_RGB_FG;
  s.fg_r = c[0];
  s.fg_g = c[1];
  s.fg_b = c[2];
  s.attr = (unsigned char)attr;
  return s;
}

static void styles(SCREEN *s) {
  s->text = (CTUI_CELL){0};
  s->dim = (CTUI_CELL){.attr = CTUI_ATTR_DIM};
  s->frame = (CTUI_CELL){.attr = CTUI_ATTR_DIM};
  s->warn = (CTUI_CELL){.fg = CTUI_COLOR_RED};
  if (s->look_on) {
    const unsigned char *a = s->look.color[CTUI_LOOK_ACCENT];
    const unsigned char *at = s->look.color[CTUI_LOOK_ACCENT_TEXT];
    s->accent = rgb_fg(a, CTUI_ATTR_BOLD);
    s->sel = (CTUI_CELL){0};
    s->sel.color_mode = CTUI_COLOR_MODE_RGB;
    s->sel.fg_r = at[0];
    s->sel.fg_g = at[1];
    s->sel.fg_b = at[2];
    s->sel.bg_r = a[0];
    s->sel.bg_g = a[1];
    s->sel.bg_b = a[2];
  } else {
    s->accent = (CTUI_CELL){.fg = CTUI_COLOR_MAGENTA, .attr = CTUI_ATTR_BOLD};
    s->sel = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = CTUI_COLOR_MAGENTA};
  }
}

/* the look: ctui-daw's config, else ctui-wm's (the desktop's), else
 * nt-dark */
/* a config file's JSON, NULL when it isn't there or doesn't parse */
static CTUI_JSON *read_json(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    return NULL;
  }
  char *buf = NULL;
  size_t len = 0, cap = 0;
  for (;;) {
    if (len + 4096 + 1 > cap) {
      cap = cap ? cap * 2 : 16384;
      char *nb = realloc(buf, cap);
      if (!nb) {
        break;
      }
      buf = nb;
    }
    size_t n = fread(buf + len, 1, 4096, f);
    len += n;
    if (n < 4096) {
      break;
    }
  }
  fclose(f);
  if (!buf) {
    return NULL;
  }
  buf[len] = '\0';
  char err[256];
  CTUI_JSON *v = ctui_json_parse(buf, err, sizeof err);
  free(buf);
  return v;
}

static int look_from(const char *path, CTUI_LOOK *out) {
  CTUI_JSON *v = read_json(path);
  char err[256];
  int ok =
      v && ctui_look_parse(ctui_json_get(v, "look"), out, err, sizeof err) == 1;
  ctui_json_free(v);
  return ok;
}

static int find_look(CTUI_LOOK *out) {
  const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
  char path[1024];
  const char *const apps[] = {"ctui-daw", "ctui-wm"};
  for (int i = 0; i < 2; i++) {
    if (xdg && xdg[0]) {
      snprintf(path, sizeof path, "%s/%s/config.json", xdg, apps[i]);
    } else if (home) {
      snprintf(path, sizeof path, "%s/.config/%s/config.json", home, apps[i]);
    } else {
      continue;
    }
    if (look_from(path, out)) {
      return 1;
    }
  }
  return ctui_look_builtin("nt-dark", out) == 0;
}

/* --- the model's side ------------------------------------------------- */

static DAW_TRACK *track(SCREEN *s) {
  return s->p->n_tracks ? s->p->tracks[s->track] : NULL;
}

static int shown_chain(void *user, const DAW_DEVICE *rack) {
  SCREEN *s = user;
  for (int i = 0; i < s->n_shown; i++) {
    if (s->shown[i].id == rack->id) {
      return s->shown[i].chain;
    }
  }
  return 0;
}

static void show_chain(SCREEN *s, const DAW_DEVICE *rack, int chain) {
  for (int i = 0; i < s->n_shown; i++) {
    if (s->shown[i].id == rack->id) {
      s->shown[i].chain = chain;
      return;
    }
  }
  if (s->n_shown < DAW_UI_PANELS) {
    s->shown[s->n_shown].id = rack->id;
    s->shown[s->n_shown].chain = chain;
    s->n_shown++;
  }
}

/* the song again (a structural change: bypass, mute, solo) */
static void reinstall(SCREEN *s) {
  char err[256];
  if (!daw_engine_install(s->e, s->p, err, sizeof err)) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
  }
}

static void set_param(SCREEN *s, int slot, float v) {
  const DAW_UI_SLOT *sl = &s->lo.slot[slot];
  const DAW_DEVICE *d = s->lo.panel[sl->panel].dev;
  switch (daw_ui_slot_move(s->p, &s->lo, slot, v)) {
  case 1: /* a rack's macro fans out on the realtime side */
    daw_engine_param(s->e, d->id, sl->param, d->params[sl->param]);
    break;
  case 2:
    reinstall(s); /* a mixer, a rack's selector: applied at build */
    break;
  case -1: {
    int n = 0;
    char name[32];
    daw_ui_mapping(s->p, d, sl->param, &n, name, sizeof name);
    snprintf(s->msg, sizeof s->msg, "Macro %d moves it (%d again frees it).", n,
             n);
    break;
  }
  default:
    break;
  }
}

/* slot's parameter; its device in *dev (NULL: a mixer's) */
static const DAW_PARAM_INFO *slot_info(const SCREEN *s, int slot,
                                       DAW_DEVICE **dev) {
  if (dev) {
    *dev = s->lo.panel[s->lo.slot[slot].panel].dev;
  }
  return daw_ui_slot_info(&s->lo, slot);
}

static float slot_value(const SCREEN *s, int slot) {
  return daw_ui_slot_value(&s->lo, slot);
}

static void note(SCREEN *s, int on, uint8_t pitch) {
  DAW_TRACK *t = track(s);
  if (!t) {
    return;
  }
  DAW_NOTE_EVENT ev = {(uint8_t)on, pitch, on ? s->keys.velocity / 127.0f : 0};
  daw_engine_note(s->e, t->id, ev);
  s->held[pitch] += on ? 1 : (s->held[pitch] > 0 ? -1 : 0);
}

static void all_notes_off(SCREEN *s) {
  uint8_t pitch;
  while (s->keys.n_held &&
         daw_keys_release(&s->keys, s->keys.held[0].key, &pitch)) {
    note(s, 0, pitch);
  }
  s->n_pending = 0;
}

/* the small quantum while anything may sound live */
static void activity(SCREEN *s) {
  int want = s->keys_on || s->st.playing || now_ms() < s->preview_until;
  if (want != s->active) {
    daw_driver_active(s->d, want);
    s->active = want;
  }
}

/* --- drawing ---------------------------------------------------------- */

static void put(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                const char *str, const CTUI_CELL *st) {
  ctui_widget_puts_cell(&s->w, c, row, col, str, (size_t)-1, st);
}

static void put_cut(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                    const char *str, int width, const CTUI_CELL *st) {
  ctui_widget_puts_cut_cell(&s->w, c, row, col, str, width, st);
}

/* str centred in width cells from col, cut */
static void put_mid(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                    const char *str, int width, const CTUI_CELL *st) {
  int n = ctui_utf8_width(str);
  int at = n < width ? (width - n) / 2 : 0;
  put_cut(s, c, row, col + at, str, width - at, st);
}

static void fill(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col, int n,
                 const char *glyph, const CTUI_CELL *st) {
  for (int i = 0; i < n; i++) {
    put(s, c, row, col + i, glyph, st);
  }
}

static int drawn_put(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                     const CTUI_LOOK_CONTROL *ctl, int cols, int rows) {
  if (!ctui_drawn_on()) {
    return 0;
  }
  unsigned id = ctui_drawn_id(ctl, ctui_drawn_look(), cols, rows);
  if (!id) {
    return 0;
  }
  ctui_drawn_put(&s->w, c, row, col, id, cols, rows, CTUI_COLOR_DEFAULT);
  return 1;
}

/* a level 0..1 with a held peak, METER_W cells */
static void meter(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                  DAW_METER m) {
  float pk = m.peak[0] > m.peak[1] ? m.peak[0] : m.peak[1];
  float rms = m.rms[0] > m.rms[1] ? m.rms[0] : m.rms[1];
  double db = udsp_analyze_dbfs(rms), dbp = udsp_analyze_dbfs(pk);
  double lv = db <= -60.0 ? 0.0 : (db >= 0.0 ? 1.0 : (db + 60.0) / 60.0);
  double lp = dbp <= -60.0 ? 0.0 : (dbp >= 0.0 ? 1.0 : (dbp + 60.0) / 60.0);
  CTUI_LOOK_CONTROL ctl = {.kind = CTUI_LOOK_CTL_METER,
                           .value = (int)(lv * 1000),
                           .max = 1000,
                           .span = (int)(lp * 1000),
                           .flags = pk >= 1.0f ? CTUI_LOOK_CTL_CHECKED : 0};
  if (drawn_put(s, c, row, col, &ctl, METER_W, 1)) {
    return;
  }
  char bar[64];
  daw_ui_bar(bar, sizeof bar, lv, METER_W);
  put(s, c, row, col, bar, pk >= 1.0f ? &s->warn : &s->accent);
}

static void transport(SCREEN *s, CTUI_COMPOSITOR *c, int cols) {
  const DAW_ENGINE_STATE *st = &s->st;
  int64_t tick = daw_tempo_map_tick(&s->p->tempo, st->frame);
  int64_t bar, beat, rest;
  daw_tempo_map_bbt(&s->p->tempo, tick, &bar, &beat, &rest);
  DAW_TRANSPORT tr;
  daw_transport_at(&tr, &s->p->tempo, s->p->rate, st->frame, 0);
  char buf[224];
  int col = 1;
  put(s, c, 0, col, st->playing ? "▶" : "■",
      st->playing ? &s->accent : &s->text);
  col += 2;
  put(s, c, 0, col, "●", st->metronome ? &s->accent : &s->dim);
  col += 2;
  snprintf(buf, sizeof buf, "%.2f BPM %u/4  %lld.%lld.%03lld", tr.bpm,
           tr.beats_per_bar, (long long)bar, (long long)beat, (long long)rest);
  put(s, c, 0, col, buf, &s->text);
  col += ctui_utf8_width(buf) + 3;
  if (s->keys_on) {
    char oct[8];
    daw_keys_name(12 * (s->keys.octave + 2), oct, sizeof oct);
    snprintf(buf, sizeof buf, "⌨ %s vel %d", oct, s->keys.velocity);
    put(s, c, 0, col, buf, &s->accent);
  } else {
    snprintf(buf, sizeof buf, "⌨ off");
    put(s, c, 0, col, buf, &s->dim);
  }
  col += ctui_utf8_width(buf) + 3;
  if (s->midi_names[0]) {
    int lit = now_ms() - s->midi_seen_ms < 150;
    snprintf(buf, sizeof buf, "MIDI %s%s%s", s->midi_names,
             s->midi_last[0] ? "  " : "", s->midi_last);
    put(s, c, 0, col, buf, lit ? &s->accent : &s->text);
  } else {
    snprintf(buf, sizeof buf, "MIDI none");
    put(s, c, 0, col, buf, &s->dim);
  }
  col += ctui_utf8_width(buf) + 3;
  snprintf(buf, sizeof buf, "load %3.0f%%  xruns %u", st->load * 100.0,
           st->xruns);
  put(s, c, 0, col, buf, st->xruns ? &s->warn : &s->dim);
  col += ctui_utf8_width(buf) + 2;
  int tw = ctui_utf8_width(s->title);
  if (col + tw + 1 < cols) {
    put(s, c, 0, cols - tw - 1, s->title, &s->dim);
  }
}

static int depth_of(const DAW_PROJECT *p, const DAW_TRACK *t) {
  int d = 0;
  for (int at = t->parent; at >= 0 && d < 16; at = p->tracks[at]->parent) {
    d++;
  }
  return d;
}

static void tracks(SCREEN *s, CTUI_COMPOSITOR *c, int top, int rows) {
  const int x = left(s);
  put(s, c, top, x + 1, "Tracks", &s->dim);
  for (size_t i = 0; i < s->p->n_tracks && (int)i + 1 < rows; i++) {
    const DAW_TRACK *t = s->p->tracks[i];
    int row = top + 1 + (int)i, sel = (int)i == s->track;
    const CTUI_CELL *st = sel ? &s->sel : &s->text;
    if (sel) {
      fill(s, c, row, x, TRACKS_W, " ", st);
    }
    int ind = depth_of(s->p, t) * 2;
    char name[96];
    snprintf(name, sizeof name, "%s%s", t->kind == DAW_TRACK_GROUP ? "▾ " : "",
             t->name);
    put_cut(s, c, row, x + 1 + ind, name, TRACKS_W - 13 - ind, st);
    meter(s, c, row, x + TRACKS_W - 11, daw_engine_meter(s->e, 1 + i));
    put(s, c, row, x + TRACKS_W - 4, "M",
        t->chain.mixer.mute ? &s->accent : (sel ? st : &s->dim));
    put(s, c, row, x + TRACKS_W - 2, "S",
        t->chain.mixer.solo ? &s->accent : (sel ? st : &s->dim));
  }
  int mrow = top + rows - 1;
  put(s, c, mrow, x + 1, "Master", &s->dim);
  meter(s, c, mrow, x + TRACKS_W - 11, daw_engine_meter(s->e, 0));
}

/* chain-area cell (r, c) on the screen, clipped: 0 outside */
static int area_cell(const SCREEN *s, int r, int col, int *sr, int *sc) {
  *sr = s->area_row + r;
  *sc = s->area_col + col - s->scroll;
  return r >= 0 && r < s->area_h && col - s->scroll >= 0 &&
         col - s->scroll < s->area_w;
}

static void area_put(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                     const char *str, const CTUI_CELL *st) {
  int sr, sc;
  if (area_cell(s, r, col, &sr, &sc)) {
    put(s, c, sr, sc, str, st);
  }
}

/* a string over width cells of the area, cut at its right edge */
static void area_text(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                      const char *str, int width, const CTUI_CELL *st,
                      int centre) {
  int sr, sc;
  if (!area_cell(s, r, col, &sr, &sc)) {
    return;
  }
  int room = s->area_col + s->area_w - sc;
  width = width < room ? width : room;
  if (centre) {
    put_mid(s, c, sr, sc, str, width, st);
  } else {
    put_cut(s, c, sr, sc, str, width, st);
  }
}

static void frame(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_PANEL *p) {
  const CTUI_CELL *f = &s->frame;
  int r0 = p->row, r1 = p->row + p->h - 1, c0 = p->col, c1 = p->col + p->w - 1;
  for (int x = c0 + 1; x < c1; x++) {
    area_put(s, c, r0, x, "─", f);
    area_put(s, c, r1, x, "─", f);
  }
  for (int y = r0 + 1; y < r1; y++) {
    area_put(s, c, y, c0, "│", f);
    area_put(s, c, y, c1, "│", f);
  }
  area_put(s, c, r0, c0, "┌", f);
  area_put(s, c, r0, c1, "┐", f);
  area_put(s, c, r1, c0, "└", f);
  area_put(s, c, r1, c1, "┘", f);
  if (!p->dev) {
    area_text(s, c, r0, c0 + 1, " Mixer ", p->w - 2,
              p->mixer->mute ? &s->dim : &s->text, 0);
    return;
  }
  area_put(s, c, r0, c0 + 1, p->dev->bypass ? "○" : "●",
           p->dev->bypass ? &s->dim : &s->accent);
  char name[96];
  const DAW_ROUTE *r = daw_ui_route(p->dev, NULL);
  const DAW_TRACK *from = r ? daw_ui_track_by_id(s->p, r->track) : NULL;
  if (from) {
    snprintf(name, sizeof name, " %s ← %s%s ", p->dev->type->name, from->name,
             r->tap == DAW_TAP_POST_MIXER ? " (mixer)" : "");
  } else {
    snprintf(name, sizeof name, " %s ", p->dev->type->name);
  }
  area_text(s, c, r0, c0 + 2, name, p->w - 3,
            p->dev->bypass ? &s->dim : &s->text, 0);
  /* the groups' names in the bottom border, under their columns */
  for (int g = 0; g < p->n_groups; g++) {
    uint32_t k = p->groups[g].group;
    if (k < p->dev->type->n_groups) {
      snprintf(name, sizeof name, " %s ", p->dev->type->groups[k]);
      area_text(s, c, r1, p->groups[g].col, name, p->groups[g].w - 1,
                p->dev->bypass ? &s->dim : &s->text, 0);
    }
  }
}

static void rack_list(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_PANEL *p) {
  for (size_t k = 0; k < p->dev->n_chains; k++) {
    const DAW_CHAIN *ch = p->dev->chains[k];
    int row = p->row + 1 + (int)k, col = p->col + 1, sel = (int)k == p->chain;
    const CTUI_CELL *st = sel ? &s->sel : &s->text;
    if (sel) {
      for (int x = 0; x < DAW_UI_LIST_W; x++) {
        area_put(s, c, row, col + x, " ", st);
      }
    }
    char name[96];
    snprintf(name, sizeof name, "%s%s", sel ? "▸" : " ",
             ch->name ? ch->name : "Chain");
    area_text(s, c, row, col, name, DAW_UI_LIST_W - 5, st, 0);
    area_put(s, c, row, col + DAW_UI_LIST_W - 4, "M",
             ch->mixer.mute ? &s->accent : (sel ? st : &s->dim));
    area_put(s, c, row, col + DAW_UI_LIST_W - 2, "S",
             ch->mixer.solo ? &s->accent : (sel ? st : &s->dim));
  }
}

/* a drum rack's pads: a pad's name and note, the one shown in the
 * selection's colour, those sounding lit, empty ones dim */
static void pads(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_PANEL *p) {
  const DAW_DEVICE *rack = p->dev;
  for (int gy = 0; gy < p->pad_rows; gy++) {
    for (int gx = 0; gx < DAW_UI_PADS_X; gx++) {
      int note = daw_ui_pad_note(p, gx, gy);
      int k = daw_ui_pad_chain(rack, note);
      int row = p->row + 1 + gy * DAW_UI_PAD_H;
      int col = p->col + 1 + gx * DAW_UI_PAD_W;
      int lit = note <= 127 && (s->held[note] > 0 || s->midi_held[note]);
      const CTUI_CELL *st = k >= 0 && k == p->chain ? &s->sel
                            : lit                   ? &s->accent
                            : k >= 0                ? &s->text
                                                    : &s->dim;
      char name[64], nn[8];
      snprintf(name, sizeof name, "%s",
               k >= 0 && rack->chains[k]->name ? rack->chains[k]->name : "·");
      daw_keys_name(note, nn, sizeof nn);
      for (int x = 0; x < DAW_UI_PAD_W - 1; x++) {
        area_put(s, c, row, col + x, " ", st);
        area_put(s, c, row + 1, col + x, " ", st);
      }
      area_text(s, c, row, col, name, DAW_UI_PAD_W - 1, st, 0);
      area_text(s, c, row + 1, col, nn, DAW_UI_PAD_W - 1,
                st == &s->text ? &s->dim : st, 0);
    }
  }
}

static int bipolar(const DAW_PARAM_INFO *pi) {
  return pi->scale == DAW_SCALE_LINEAR && pi->min < 0.0f && pi->max > 0.0f;
}

/* a mixer's volume: its name, a fader down the slot, the dB under it */
static void fader(SCREEN *s, CTUI_COMPOSITOR *c, int i, int focus, int off) {
  const DAW_UI_SLOT *sl = &s->lo.slot[i];
  const DAW_PARAM_INFO *pi = daw_ui_slot_info(&s->lo, i);
  double norm = daw_param_to_norm(pi, slot_value(s, i));
  area_text(s, c, sl->row, sl->col, pi->name, DAW_UI_SLOT_W,
            focus ? &s->sel : (off ? &s->dim : &s->text), 1);
  int rows = sl->h - 2, fr, fc, fcol = sl->col + (DAW_UI_SLOT_W - 2) / 2;
  int fits = area_cell(s, sl->row + 1, fcol, &fr, &fc) &&
             fc + 2 <= s->area_col + s->area_w &&
             sl->row + 1 + rows <= s->area_h;
  CTUI_LOOK_CONTROL ctl = {.kind = CTUI_LOOK_CTL_SLIDER,
                           .value = (int)lround(norm * 1000),
                           .max = 1000,
                           .flags = off ? CTUI_LOOK_CTL_OFF : 0};
  if (!fits || !drawn_put(s, c, fr, fc, &ctl, 2, rows)) {
    static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄",
                                        "▅", "▆", "▇", "█"};
    int eighths = (int)lround(norm * rows * 8);
    for (int r = 0; r < rows; r++) {
      int e = eighths - (rows - 1 - r) * 8;
      const char *g = LOWER[e < 0 ? 0 : (e > 8 ? 8 : e)];
      area_put(s, c, sl->row + 1 + r, fcol, g, off ? &s->dim : &s->accent);
      area_put(s, c, sl->row + 1 + r, fcol + 1, g, off ? &s->dim : &s->accent);
    }
  }
  char val[112];
  if (focus && s->typing && s->typing_for == TYPE_VALUE) {
    snprintf(val, sizeof val, "%s▏", s->text_in);
  } else if (slot_value(s, i) <= pi->min) {
    snprintf(val, sizeof val, "-inf dB");
  } else {
    daw_param_text(pi, slot_value(s, i), val, sizeof val);
  }
  area_text(s, c, sl->row + sl->h - 1, sl->col, val, DAW_UI_SLOT_W,
            focus && s->typing ? &s->sel : (off ? &s->dim : &s->text), 1);
}

static void slot(SCREEN *s, CTUI_COMPOSITOR *c, int i) {
  const DAW_UI_SLOT *sl = &s->lo.slot[i];
  DAW_DEVICE *d;
  const DAW_PARAM_INFO *pi = slot_info(s, i, &d);
  int focus = i == s->focus;
  int off = d ? d->bypass : s->lo.panel[sl->panel].mixer->mute;
  if (!d && sl->param == DAW_UI_MIXER_VOLUME) {
    fader(s, c, i, focus, off);
    return;
  }
  /* what moves it: a macro's number, a learned controller's mark */
  int mn = 0;
  char learned[32] = "";
  DAW_UI_MAP_KIND mk =
      d ? daw_ui_mapping(s->p, d, sl->param, &mn, learned, sizeof learned)
        : DAW_UI_MAP_NONE;
  const int tag_w = mk == DAW_UI_MAP_NONE ? 0 : 2;
  area_text(s, c, sl->row, sl->col, daw_ui_label(pi), DAW_UI_SLOT_W - tag_w,
            focus ? &s->sel : (off ? &s->dim : &s->text), 1);
  if (mk != DAW_UI_MAP_NONE) {
    char tag[8];
    snprintf(tag, sizeof tag, mk == DAW_UI_MAP_MACRO ? "M%d" : " •", mn);
    area_text(s, c, sl->row, sl->col + DAW_UI_SLOT_W - 2, tag, 2, &s->accent,
              0);
  }
  double norm = daw_param_to_norm(pi, slot_value(s, i));
  int kr, kc, kcol = sl->col + (DAW_UI_SLOT_W - KNOB_COLS) / 2;
  int fits = area_cell(s, sl->row + 1, kcol, &kr, &kc) &&
             kc + KNOB_COLS <= s->area_col + s->area_w &&
             sl->row + 1 + KNOB_ROWS <= s->area_h;
  int drawn = 0;
  if (fits) {
    CTUI_LOOK_CONTROL ctl = {0};
    unsigned flags =
        (off ? CTUI_LOOK_CTL_OFF : 0) | (focus ? CTUI_LOOK_CTL_FOCUSED : 0);
    if (pi->scale == DAW_SCALE_TOGGLE) {
      ctl.kind = CTUI_LOOK_CTL_TOGGLE;
      ctl.flags = flags | (norm >= 0.5 ? CTUI_LOOK_CTL_CHECKED : 0);
      drawn = drawn_put(s, c, kr, kc, &ctl, KNOB_COLS, 1);
    } else {
      ctl.kind = CTUI_LOOK_CTL_KNOB;
      ctl.value = (int)lround(norm * 1000);
      ctl.max = 1000;
      ctl.span =
          bipolar(pi) ? (int)lround(daw_param_to_norm(pi, 0.0f) * 1000) : 0;
      ctl.flags = flags;
      drawn = drawn_put(s, c, kr, kc, &ctl, KNOB_COLS, KNOB_ROWS);
    }
  }
  if (!drawn) {
    char bar[64];
    if (pi->scale == DAW_SCALE_TOGGLE) {
      snprintf(bar, sizeof bar, "%s", norm >= 0.5 ? "[on]" : "[  ]");
    } else {
      daw_ui_bar(bar, sizeof bar, norm, DAW_UI_SLOT_W - 2);
    }
    area_text(s, c, sl->row + 1, sl->col + 1, bar, DAW_UI_SLOT_W - 2,
              off ? &s->dim : &s->accent, pi->scale == DAW_SCALE_TOGGLE);
  }
  char val[112];
  const int typing = focus && s->typing && s->typing_for == TYPE_VALUE;
  const CTUI_CELL *vs = typing ? &s->sel : (off ? &s->dim : &s->text);
  if (typing) {
    snprintf(val, sizeof val, "%s▏", s->text_in);
  } else if (s->learning && d) {
    /* learning: what each knob answers to */
    snprintf(val, sizeof val, "%s", learned[0] ? learned : "--");
    vs = focus ? &s->sel : learned[0] ? &s->accent : &s->dim;
  } else {
    daw_param_text(pi, slot_value(s, i), val, sizeof val);
  }
  area_text(s, c, sl->row + 3, sl->col, val, DAW_UI_SLOT_W, vs, 1);
}

static void chain_view(SCREEN *s, CTUI_COMPOSITOR *c) {
  DAW_TRACK *t = track(s);
  if (!t) {
    put(s, c, s->area_row, s->area_col, "No tracks.", &s->dim);
    return;
  }
  for (int i = 0; i < s->lo.n_panels; i++) {
    frame(s, c, &s->lo.panel[i]);
    if (s->lo.panel[i].pad_rows) {
      pads(s, c, &s->lo.panel[i]);
    } else if (s->lo.panel[i].dev &&
               s->lo.panel[i].dev->type->role == DAW_ROLE_RACK) {
      rack_list(s, c, &s->lo.panel[i]);
    }
  }
  for (int i = 0; i < s->lo.n_slots; i++) {
    slot(s, c, i);
  }

  if (s->scroll > 0) {
    put(s, c, s->area_row + s->area_h / 2, s->area_col, "◀", &s->accent);
  }
  if (s->lo.w - s->scroll > s->area_w) {
    put(s, c, s->area_row + s->area_h / 2, s->area_col + s->area_w - 1, "▶",
        &s->accent);
  }
}

/* the keys an octave and a half from the keyboard's C, the computer keys
 * on them, what's held lit */
static void piano(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col, int width) {
  static const char WHITE[] = "asdfghjkl;'";
  static const char BLACK[] = "we tyu op ";
  static const int WHITE_OFF[] = {0, 2, 4, 5, 7, 9, 11, 12, 14, 16, 17};
  static const int BLACK_OFF[] = {1, 3, -1, 6, 8, 10, -1, 13, 15, -1};
  int base = 12 * (s->keys.octave + 2);
  char lbl[8];
  daw_keys_name(base, lbl, sizeof lbl);
  put(s, c, row + 1, col, lbl, &s->dim);
  col += 5;
  for (int i = 0; i < 11 && col + i * 3 + 3 <= width; i++) {
    int p = base + WHITE_OFF[i];
    int lit = p <= 127 && (s->held[p] > 0 || s->midi_held[p]);
    char g[8];
    snprintf(g, sizeof g, " %c ", WHITE[i]);
    put(s, c, row + 1, col + i * 3, g,
        lit ? &s->sel : (s->keys_on ? &s->text : &s->dim));
    if (i < 10 && BLACK_OFF[i] >= 0 && col + i * 3 + 4 <= width) {
      int pb = base + BLACK_OFF[i];
      int litb = pb <= 127 && (s->held[pb] > 0 || s->midi_held[pb]);
      snprintf(g, sizeof g, "%c", BLACK[i]);
      put(s, c, row, col + i * 3 + 2, g,
          litb ? &s->sel : (s->keys_on ? &s->accent : &s->dim));
    }
  }
}

static void relayout(SCREEN *s, int rows, int cols) {
  s->area_row = 2;
  s->area_col = left(s) + TRACKS_W + 2;
  s->area_w = cols - s->area_col - 1;
  s->area_h = rows - s->area_row - PIANO_H - 2;
  s->area_w = s->area_w < 0 ? 0 : s->area_w;
  s->area_h = s->area_h < 0 ? 0 : s->area_h;
  int knob_rows = (s->area_h - 2) / DAW_UI_SLOT_H;
  knob_rows = knob_rows < 1 ? 1 : (knob_rows > 3 ? 3 : knob_rows);
  DAW_TRACK *t = track(s);
  if (t) {
    daw_ui_layout(&s->lo, &t->chain, knob_rows, shown_chain, s, 1);
  } else {
    s->lo.n_panels = s->lo.n_slots = 0;
    s->lo.w = s->lo.h = 0;
  }
  if (s->focus_dev) {
    for (int i = 0; i < s->lo.n_slots; i++) {
      const DAW_DEVICE *d = s->lo.panel[s->lo.slot[i].panel].dev;
      if (d && d->id == s->focus_dev) {
        s->focus = i;
        break;
      }
    }
    s->focus_dev = 0;
  }
  if (s->focus >= s->lo.n_slots) {
    s->focus = s->lo.n_slots - 1;
  }
  /* the focused knob in view */
  if (s->focus >= 0) {
    const DAW_UI_SLOT *sl = &s->lo.slot[s->focus];
    if (sl->col < s->scroll) {
      s->scroll = sl->col > 0 ? sl->col - 1 : 0;
    } else if (sl->col + DAW_UI_SLOT_W > s->scroll + s->area_w) {
      s->scroll = sl->col + DAW_UI_SLOT_W + 1 - s->area_w;
    }
  }
  int most = s->lo.w - s->area_w;
  s->scroll = s->scroll > most ? (most > 0 ? most : 0) : s->scroll;
}

/* the browser's rows of entries (row 3 to the one over the help row) */
static int browser_rows(int rows) { return rows - 4 > 1 ? rows - 4 : 1; }

/* the browser: where it is, its entries, the cursor (the selection's
 * colour while it has the keys) */
static void browser_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows) {
  DAW_BROWSER *b = &s->br;
  const char *where = b->path[0] ? b->path : "Places";
  int w = ctui_utf8_width(where);
  char shown[BROWSER_W * 4];
  if (w > BROWSER_W - 2) {
    /* the path's end: the folder you're in */
    const char *t = where + strlen(where);
    int n = 0;
    while (t > where && n < BROWSER_W - 4) {
      t--;
      n += ((unsigned char)*t & 0xc0) != 0x80;
    }
    snprintf(shown, sizeof shown, "…%s", t);
  } else {
    snprintf(shown, sizeof shown, "%s", where);
  }
  put_cut(s, c, 2, 1, shown, BROWSER_W - 2, &s->dim);
  int n = browser_rows(rows);
  daw_browser_move(b, 0, n);
  static const char *const MARK[] = {"⌂ ", "↑ ", "▸ ", "  ", "♪ ", "◆ "};
  for (int i = 0; i < n && b->scroll + i < (int)b->n; i++) {
    const DAW_BROWSER_ENTRY *e = &b->e[b->scroll + i];
    int cur = b->scroll + i == b->cursor;
    const CTUI_CELL *st =
        cur && s->br_focus             ? &s->sel
        : cur                          ? &s->accent
        : e->kind == DAW_BROWSER_AUDIO ? &s->text
        : e->kind == DAW_BROWSER_SFZ || e->kind == DAW_BROWSER_PRESET
            ? &s->accent
            : &s->text;
    if (cur && s->br_focus) {
      fill(s, c, 3 + i, 0, BROWSER_W, " ", st);
    }
    char line[512];
    snprintf(line, sizeof line, "%s%s", MARK[e->kind], e->name);
    put_cut(s, c, 3 + i, 1, line, BROWSER_W - 2, st);
  }
  for (int r = 2; r < rows - 1; r++) {
    put(s, c, r, BROWSER_W, "│", &s->frame);
  }
  put(s, c, 1, BROWSER_W, "┬", &s->frame);
}

#define HELP_HINT "[↑ ↓ PgUp PgDn] scroll   [? Esc] close"

/* the help's column of lines [from, to) at col, scrolled */
static void help_column(SCREEN *s, CTUI_COMPOSITOR *c, int top, int col,
                        int from, int to) {
  const DAW_HELP_BOX *b = &s->help_box;
  CTUI_CELL keys = s->text;
  keys.attr |= CTUI_ATTR_BOLD;
  int r = 0;
  for (int i = from; i < to; i++) {
    const DAW_HELP_LINE *l = &s->help_lines[i];
    r += l->header && i > from; /* a blank before a header */
    int row = top + r - s->help_scroll;
    r++;
    if (row < top || row >= top + b->rows) {
      continue;
    }
    if (l->header) {
      put_cut(s, c, row, col, l->what, b->col_w, &s->accent);
    } else {
      put_cut(s, c, row, col + 1, l->keys, b->keys_w, &keys);
      put_cut(s, c, row, col + b->keys_w + 2, l->what, b->col_w - b->keys_w - 2,
              &s->text);
    }
  }
}

/* the popup, centred: its frame, the title in its top edge, the keys in
 * one or two columns, the hint row */
static void help_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  DAW_HELP_BOX *b = &s->help_box;
  daw_help_place(s->help_lines, s->help_n, HELP_HINT, cols, rows, b);
  s->help_scroll = daw_help_scroll(b, s->help_scroll, 0);
  if (b->w < 8 || b->h < DAW_HELP_CHROME + 1) {
    return;
  }
  int y0 = (rows - b->h) / 2, x0 = (cols - b->w) / 2;
  int y1 = y0 + b->h - 1, x1 = x0 + b->w - 1;
  for (int y = y0; y <= y1; y++) {
    fill(s, c, y, x0, b->w, " ", &s->text);
  }
  fill(s, c, y0, x0 + 1, b->w - 2, "─", &s->accent);
  fill(s, c, y1, x0 + 1, b->w - 2, "─", &s->accent);
  for (int y = y0 + 1; y < y1; y++) {
    put(s, c, y, x0, "│", &s->accent);
    put(s, c, y, x1, "│", &s->accent);
  }
  put(s, c, y0, x0, "┌", &s->accent);
  put(s, c, y0, x1, "┐", &s->accent);
  put(s, c, y1, x0, "└", &s->accent);
  put(s, c, y1, x1, "┘", &s->accent);
  put_cut(s, c, y0, x0 + 2, " KEYS ", b->w - 4, &s->accent);
  int inside = b->w - 4, n = s->help_n;
  if (b->split == n) {
    help_column(s, c, y0 + 1, x0 + 2, 0, n);
  } else {
    help_column(s, c, y0 + 1, x0 + 2, 0, b->split);
    help_column(s, c, y0 + 1, x0 + 2 + b->col_w + DAW_HELP_GAP, b->split, n);
  }
  put_cut(s, c, y1 - 1, x0 + 2, HELP_HINT, inside, &s->dim);
  /* the rows past the edges */
  int most = b->total - b->rows;
  const char *more = most <= 0                ? ""
                     : s->help_scroll >= most ? "↑ more"
                     : s->help_scroll > 0     ? "↑↓ more"
                                              : "↓ more";
  int mw = daw_help_width(more);
  if (mw && daw_help_width(HELP_HINT) + 2 + mw <= inside) {
    put(s, c, y1 - 1, x1 - 1 - mw, more, &s->accent);
  }
}

/* the effect picker: a box of the types, the cursor's lit */
static void picker_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  int w = 28, h = s->pick_n + 4;
  w = w > cols ? cols : w;
  h = h > rows ? rows : h;
  int y0 = (rows - h) / 2, x0 = (cols - w) / 2, y1 = y0 + h - 1;
  for (int y = y0; y <= y1; y++) {
    fill(s, c, y, x0, w, " ", &s->text);
  }
  fill(s, c, y0, x0 + 1, w - 2, "─", &s->accent);
  fill(s, c, y1, x0 + 1, w - 2, "─", &s->accent);
  for (int y = y0 + 1; y < y1; y++) {
    put(s, c, y, x0, "│", &s->accent);
    put(s, c, y, x0 + w - 1, "│", &s->accent);
  }
  put(s, c, y0, x0, "┌", &s->accent);
  put(s, c, y0, x0 + w - 1, "┐", &s->accent);
  put(s, c, y1, x0, "└", &s->accent);
  put(s, c, y1, x0 + w - 1, "┘", &s->accent);
  put_cut(s, c, y0, x0 + 2, " ADD AN EFFECT ", w - 4, &s->accent);
  for (int i = 0; i < s->pick_n && y0 + 1 + i < y1 - 1; i++) {
    const CTUI_CELL *st = i == s->pick_sel ? &s->sel : &s->text;
    fill(s, c, y0 + 1 + i, x0 + 1, w - 2, " ", st);
    put_cut(s, c, y0 + 1 + i, x0 + 2, s->pick[i]->name, w - 4, st);
  }
  put_cut(s, c, y1 - 1, x0 + 2, "Enter add  Esc close", w - 4, &s->dim);
}

static void render(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  SCREEN *s = self->widget_data;
  int rows = self->h, cols = self->w;
  relayout(s, rows, cols);
  transport(s, c, cols);
  fill(s, c, 1, 0, cols, "─", &s->frame);
  for (int r = 2; r < rows - 1; r++) {
    put(s, c, r, left(s) + TRACKS_W, "│", &s->frame);
  }
  put(s, c, 1, left(s) + TRACKS_W, "┬", &s->frame);
  if (s->br_on) {
    browser_view(s, c, rows);
  }
  tracks(s, c, 2, rows - 3);
  DAW_TRACK *t = track(s);
  if (t) {
    char head[128];
    snprintf(head, sizeof head, "%s", t->name);
    put_cut(s, c, 1, s->area_col, head, s->area_w, &s->text);
  }
  chain_view(s, c);
  piano(s, c, rows - 1 - PIANO_H, s->area_col, cols);
  char prompt[192];
  const char *help =
      s->typing && s->typing_for != TYPE_VALUE ? prompt
      : s->typing                              ? "Enter set  Esc cancel"
      : s->learning ? "MIDI learn: move a controller or play a note for the "
                      "knob  Tab next  Del forget it  Esc done"
      : s->br_focus ? "Enter open / load  shift+Enter a folder  space preview  "
                      "← up  Esc back  ? help"
      : s->keys_on  ? "keys play  Z X octave  C V velocity  shift+M keys off  "
                      "ctrl+B browser  ? help"
                    : "shift+M keys on  space play  ctrl+B browser  ? help";
  if (s->typing && s->typing_for != TYPE_VALUE) {
    snprintf(prompt, sizeof prompt, "%s: %s▏  Enter %s  Esc cancel",
             s->typing_for == TYPE_RANGE ? "Range (min .. max)" : "Preset name",
             s->text_in, s->typing_for == TYPE_RANGE ? "set" : "save");
  }
  put_cut(s, c, rows - 1, 1, s->msg[0] ? s->msg : help, cols - 2,
          s->msg[0] ? &s->warn
          : (s->typing && s->typing_for != TYPE_VALUE) || s->learning
              ? &s->accent
              : &s->dim);
  if (s->picking) {
    picker_view(s, c, rows, cols);
  }
  if (s->help) {
    help_view(s, c, rows, cols);
  }
}

static void layout_full(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  self->x = 0;
  self->y = 0;
  self->w = c->cols;
  self->h = c->rows;
}

/* --- input ------------------------------------------------------------ */

static void select_track(SCREEN *s, int i) {
  if (i < 0 || i >= (int)s->p->n_tracks || i == s->track) {
    return;
  }
  all_notes_off(s);
  s->track = i;
  daw_engine_midi_track(s->e, s->p->tracks[i]->id);
  s->focus = -1;
  s->scroll = 0;
  s->typing = 0;
}

static void move_focus(SCREEN *s, int dir) {
  int n = s->lo.n_slots;
  if (!n) {
    return;
  }
  s->typing = 0;
  s->focus = s->focus < 0 ? (dir > 0 ? 0 : n - 1) : (s->focus + dir + n) % n;
}

static void step_focus(SCREEN *s, int dir, int fine, int big) {
  if (s->focus < 0) {
    move_focus(s, 1);
    return;
  }
  DAW_DEVICE *d;
  const DAW_PARAM_INFO *pi = slot_info(s, s->focus, &d);
  float v = slot_value(s, s->focus);
  for (int i = 0; i < (big ? 10 : 1); i++) {
    v = daw_ui_step(pi, v, dir, fine);
  }
  set_param(s, s->focus, v);
}

static void begin_typing(SCREEN *s) {
  if (s->focus < 0) {
    return;
  }
  DAW_DEVICE *d;
  const DAW_PARAM_INFO *pi = slot_info(s, s->focus, &d);
  daw_param_text(pi, slot_value(s, s->focus), s->text_in, sizeof s->text_in);
  s->typing = 1;
  s->typing_for = TYPE_VALUE;
}

static void save_preset(SCREEN *s, const char *name);
static void range_set(SCREEN *s, const char *text);

static void typed(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  size_t n = strlen(s->text_in);
  if (k->type == CTUI_KEY_ESC) {
    s->typing = 0;
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_PRESET) {
    s->typing = 0;
    save_preset(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_RANGE) {
    range_set(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER) {
    float v;
    const DAW_PARAM_INFO *pi = slot_info(s, s->focus, NULL);
    if (daw_param_parse(pi, s->text_in, &v)) {
      set_param(s, s->focus, v);
      s->typing = 0;
    } else {
      snprintf(s->msg, sizeof s->msg, "not a %s: %s", pi->name, s->text_in);
    }
  } else if (k->type == CTUI_KEY_CHAR && (k->ch == 0x7f || k->ch == 8)) {
    if (n) {
      s->text_in[n - 1] = '\0';
    }
  } else if (k->type == CTUI_KEY_CHAR && k->ch >= 0x20 && k->ch < 0x7f &&
             n + 1 < sizeof s->text_in) {
    s->text_in[n] = (char)k->ch;
    s->text_in[n + 1] = '\0';
  }
}

static void bypass(SCREEN *s, DAW_DEVICE *d) {
  d->bypass = !d->bypass;
  reinstall(s);
}

static void toggle(int *flag, SCREEN *s) {
  *flag = !*flag;
  reinstall(s);
}

/* the focused knob's device, NULL for none or a mixer's */
static DAW_DEVICE *focused(SCREEN *s) {
  DAW_DEVICE *d = NULL;
  if (s->focus >= 0) {
    slot_info(s, s->focus, &d);
  }
  return d;
}

/* the picked type after the focused device, in its chain (a rack's
 * shown one too), else at the end of the track's */
static void add_effect(SCREEN *s, const DAW_DEVICE_TYPE *type) {
  DAW_TRACK *t = track(s);
  DAW_DEVICE *f = focused(s);
  DAW_CHAIN *c = t ? &t->chain : NULL;
  size_t at = c ? c->n_devices : 0;
  int owner;
  if (f) {
    c = daw_project_find(s->p, f, &at, &owner);
    at++;
  }
  DAW_DEVICE *d = c ? daw_chain_insert(c, at, type->id) : NULL;
  if (!d) {
    snprintf(s->msg, sizeof s->msg, "No track to put it on.");
    return;
  }
  s->focus_dev = d->id;
  reinstall(s);
}

static void remove_focused(SCREEN *s) {
  DAW_DEVICE *d = focused(s);
  size_t at;
  int owner;
  DAW_CHAIN *c = d ? daw_project_find(s->p, d, &at, &owner) : NULL;
  if (c) {
    daw_chain_remove(c, at);
    daw_project_prune(s->p); /* the mappings onto it */
    reinstall(s);
  }
}

/* the focused device's sidechain from the next track that builds (none,
 * then each track but its own, in order); with tap, the same source
 * post FX <-> post mixer */
static void route_next(SCREEN *s, int tap) {
  DAW_DEVICE *d = focused(s);
  uint32_t bus;
  DAW_ROUTE *r = d ? daw_ui_route(d, &bus) : NULL;
  if (!r) {
    snprintf(s->msg, sizeof s->msg, "%s",
             d ? "This device has no sidechain." : "Focus a device's knob.");
    return;
  }
  char err[256] = "";
  if (tap) {
    if (r->track) {
      r->tap = r->tap == DAW_TAP_POST_FX ? DAW_TAP_POST_MIXER : DAW_TAP_POST_FX;
      reinstall(s);
    }
    return;
  }
  size_t at;
  int owner;
  daw_project_find(s->p, d, &at, &owner);
  const DAW_ROUTE was = *r;
  /* a source that would loop doesn't build: on to the next */
  for (int tries = 0; tries <= (int)s->p->n_tracks; tries++) {
    r->track = daw_ui_route_next(s->p, r->track, owner);
    if (!r->track || daw_engine_install(s->e, s->p, err, sizeof err)) {
      if (!r->track) {
        reinstall(s);
      }
      return;
    }
  }
  *r = was;
  reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%s", err);
}

static void picker_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->picking = 0;
    return;
  case CTUI_KEY_UP:
    s->pick_sel = (s->pick_sel + s->pick_n - 1) % s->pick_n;
    return;
  case CTUI_KEY_DOWN:
    s->pick_sel = (s->pick_sel + 1) % s->pick_n;
    return;
  case CTUI_KEY_ENTER:
    s->picking = 0;
    add_effect(s, s->pick[s->pick_sel]);
    return;
  case CTUI_KEY_CHAR:
    if (k->ch == 'a') {
      s->picking = 0;
    }
    return;
  default:
    return;
  }
}

/* the place a key has on a US layout, lower case: what notes go by */
static uint32_t place(const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (k->type != CTUI_KEY_CHAR || k->mods) {
    return 0;
  }
  return k->base ? k->base : k->ch;
}

/* --- the browser's loads ------------------------------------------------ */

static const char *base_name(const char *path) {
  const char *b = strrchr(path, '/');
  return b ? b + 1 : path;
}

/* a new track at the end, selected once the song's in */
static DAW_TRACK *add_track(SCREEN *s, const char *name) {
  return daw_track_add(s->p, name, DAW_TRACK_MIDI, -1);
}

static void took(SCREEN *s, DAW_TRACK *t) {
  reinstall(s);
  select_track(s, daw_track_index(s->p, t));
}

/* --- macros, MIDI learn, presets ---------------------------------------- */

/* the focused device in a rack of its own (ctrl+G's): its macros then */
static void group_focused(SCREEN *s) {
  DAW_DEVICE *d = focused(s);
  size_t at;
  int owner;
  DAW_CHAIN *c = d ? daw_project_find(s->p, d, &at, &owner) : NULL;
  DAW_DEVICE *r = c ? daw_chain_group(c, at) : NULL;
  if (!r) {
    snprintf(s->msg, sizeof s->msg, "%s",
             d ? "Out of memory." : "Focus a device's knob.");
    return;
  }
  s->focus_dev = r->id;
  reinstall(s);
  snprintf(s->msg, sizeof s->msg,
           "%s in an %s: 1-8 on a knob puts it on a macro.", d->type->name,
           r->type->name);
}

/* the focused knob onto macro m of its rack, or off it */
static void macro_key(SCREEN *s, uint32_t m) {
  DAW_DEVICE *d = focused(s);
  if (!d) {
    snprintf(s->msg, sizeof s->msg, "Focus a device's knob.");
    return;
  }
  if (daw_ui_macro_key(s->p, d, s->lo.slot[s->focus].param, m, s->msg,
                       sizeof s->msg)) {
    reinstall(s);
  }
}

static void learn_toggle(SCREEN *s) {
  s->learning = !s->learning;
  s->typing = 0;
  if (s->learning && s->focus < 0) {
    move_focus(s, 1);
  }
}

/* a seen event while learning: the focused knob takes it, unless it has
 * it already (a CC turning sends many) */
static void learn_event(SCREEN *s, const DAW_MIDI_EVENT *ev) {
  DAW_DEVICE *d = focused(s);
  const int cc = ev->kind == DAW_MIDI_CC && ev->data1 < 120;
  if (!d || (!cc && ev->kind != DAW_MIDI_NOTE_ON)) {
    return;
  }
  const uint32_t param = s->lo.slot[s->focus].param;
  const DAW_LEARN *l = daw_learn_of(s->p, d->id, param);
  if (l && l->channel == ev->channel &&
      (l->kind == DAW_LEARN_NOTE) == (ev->kind == DAW_MIDI_NOTE_ON) &&
      (l->number == ev->data1 ||
       (l->kind == DAW_LEARN_CC14 && l->number + 32 == ev->data1))) {
    return;
  }
  int pair;
  l = daw_learn_set(s->p, d, param, ev, &pair);
  const char *name = daw_ui_label(&d->type->params[param]);
  if (!l) {
    snprintf(s->msg, sizeof s->msg, "%s",
             daw_macro_of(s->p, d->id, param, NULL)
                 ? "A macro moves it: learn the macro instead."
                 : "This knob can't be learned.");
    return;
  }
  char what[32];
  daw_learn_name(l, what, sizeof what);
  snprintf(s->msg, sizeof s->msg, "%s: %s%s", name, what,
           pair ? " (a 14-bit pair)" : "");
  reinstall(s);
}

static void learn_forget(SCREEN *s) {
  DAW_DEVICE *d = focused(s);
  if (d && daw_learn_remove(s->p, d->id, s->lo.slot[s->focus].param)) {
    reinstall(s);
  }
}

static void begin_range(SCREEN *s) {
  DAW_DEVICE *d = focused(s);
  if (!d || !daw_ui_range_text(s->p, d, s->lo.slot[s->focus].param, s->text_in,
                               sizeof s->text_in)) {
    snprintf(s->msg, sizeof s->msg,
             "Neither a macro nor a controller moves this knob.");
    return;
  }
  s->typing = 1;
  s->typing_for = TYPE_RANGE;
}

static void range_set(SCREEN *s, const char *text) {
  DAW_DEVICE *d = focused(s);
  if (!d || !daw_ui_range_set(s->p, d, s->lo.slot[s->focus].param, text)) {
    snprintf(s->msg, sizeof s->msg, "Not a range: %s (min .. max)", text);
    return;
  }
  s->typing = 0;
  reinstall(s); /* the plan's mappings */
}

static void begin_preset(SCREEN *s) {
  DAW_DEVICE *d = focused(s);
  if (!d) {
    snprintf(s->msg, sizeof s->msg,
             "Focus a device's knob (a rack's own: the whole rack).");
    return;
  }
  snprintf(s->text_in, sizeof s->text_in, "%s", d->type->name);
  s->typing = 1;
  s->typing_for = TYPE_PRESET;
}

static void save_preset(SCREEN *s, const char *name) {
  DAW_DEVICE *d = focused(s);
  char dir[2048], path[4096], err[512];
  if (!d) {
    return;
  }
  if (!daw_preset_dir(dir, sizeof dir)) {
    snprintf(s->msg, sizeof s->msg, "No home to save presets in.");
  } else if (!daw_preset_save(d, dir, name, path, sizeof path, err,
                              sizeof err)) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
  } else {
    daw_browser_add_place(&s->br, "Presets", dir);
    /* the browser's Presets place shows it from there */
    snprintf(s->msg, sizeof s->msg, "Saved as Presets/%.512s",
             path + strlen(dir) + 1);
  }
}

/* a preset from the browser: onto the focused device when it's the same
 * type (in its place), else an effect after it, an instrument on a track
 * of its own */
static void load_preset(SCREEN *s, const char *path) {
  char err[512], type[64];
  char *text = daw_preset_read(path, err, sizeof err);
  const DAW_DEVICE_TYPE *t = NULL;
  if (text && daw_preset_type(text, type, sizeof type)) {
    t = daw_device_type(type);
    snprintf(err, sizeof err, "%s: no such device here", type);
  } else if (text) {
    snprintf(err, sizeof err, "%s: not a preset", base_name(path));
  }
  if (!t) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
    free(text);
    return;
  }
  char name[256];
  snprintf(name, sizeof name, "%s", base_name(path));
  char *dot = strrchr(name, '.');
  if (dot && dot != name) {
    *dot = '\0';
  }
  DAW_DEVICE *f = focused(s), *d = NULL;
  DAW_TRACK *tr = track(s);
  size_t at = 0;
  int owner;
  const int effect =
      t->role == DAW_ROLE_EFFECT || !strcmp(t->id, DAW_EFFECT_RACK);
  if (f && f->type == t) {
    DAW_CHAIN *c = daw_project_find(s->p, f, &at, &owner);
    d = daw_preset_build(s->p, c, at, text, DAW_SAMPLE_HEAD, err, sizeof err);
    if (d) {
      daw_chain_remove(c, at + 1); /* the one it replaces */
      daw_project_prune(s->p);
    }
  } else if (effect && (f || tr)) {
    DAW_CHAIN *c = f ? daw_project_find(s->p, f, &at, &owner) : &tr->chain;
    at = f ? at + 1 : c->n_devices;
    d = daw_preset_build(s->p, c, at, text, DAW_SAMPLE_HEAD, err, sizeof err);
  } else if (!effect) {
    DAW_TRACK *nt = add_track(s, name);
    d = nt ? daw_preset_build(s->p, &nt->chain, 0, text, DAW_SAMPLE_HEAD, err,
                              sizeof err)
           : NULL;
    if (d) {
      free(text);
      s->focus_dev = d->id;
      took(s, nt);
      snprintf(s->msg, sizeof s->msg, "%s: %s", name, t->name);
      return;
    }
  } else {
    snprintf(err, sizeof err, "No track to put it on.");
  }
  free(text);
  if (!d) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
    return;
  }
  s->focus_dev = d->id;
  reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%s: %s", name, t->name);
}

/* the selected track's drum rack (its first device that is one), NULL */
static DAW_DEVICE *drum_rack(SCREEN *s) {
  DAW_TRACK *t = track(s);
  for (size_t i = 0; t && i < t->chain.n_devices; i++) {
    if (!strcmp(t->chain.devices[i]->type->id, DAW_DRUM_RACK)) {
      return t->chain.devices[i];
    }
  }
  return NULL;
}

/* a sample onto a pad of the selected track's drum rack: the empty one
 * picked, else the one shown; 0 if there's no rack */
static int load_pad(SCREEN *s, const char *path) {
  DAW_DEVICE *rack = drum_rack(s);
  if (!rack) {
    return 0;
  }
  char err[256];
  DAW_KEYMAP *k =
      daw_folder_single(s->p, path, DAW_SAMPLE_HEAD, 1, err, sizeof err);
  if (!k) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
    return 1;
  }
  int at = s->pad_note >= 0 ? daw_ui_pad_chain(rack, s->pad_note)
                            : shown_chain(s, rack);
  DAW_CHAIN *ch = NULL;
  if (s->pad_note >= 0 && at < 0) {
    ch = daw_rack_add_pad(rack, k->name, (uint8_t)s->pad_note);
    at = (int)rack->n_chains - 1;
  } else if (at >= 0 && at < (int)rack->n_chains) {
    ch = rack->chains[at];
  }
  if (!ch) {
    snprintf(s->msg, sizeof s->msg, "pick a pad first (click one)");
    return 1;
  }
  DAW_DEVICE *smp = NULL;
  for (size_t i = 0; i < ch->n_devices && !smp; i++) {
    smp = !strcmp(ch->devices[i]->type->id, "daw.sampler") ? ch->devices[i]
                                                           : NULL;
  }
  if (smp) {
    smp->data = k;
  } else {
    daw_sampler_add(ch, k);
  }
  free(ch->name);
  ch->name = strdup(k->name);
  show_chain(s, rack, at);
  s->pad_note = -1;
  reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%s on its pad", k->name);
  return 1;
}

/* the browser's Enter on a file, shift+Enter on a folder */
static void load_path(SCREEN *s, const char *path, int folder) {
  char err[512];
  size_t len = strlen(path);
  if (folder) {
    DAW_FOLDER f;
    if (!daw_folder_load(s->p, path, DAW_SAMPLE_HEAD, &f, err, sizeof err)) {
      snprintf(s->msg, sizeof s->msg, "%s", err);
      return;
    }
    DAW_TRACK *t = add_track(s, base_name(path));
    if (t && daw_folder_add_device(&t->chain, &f)) {
      took(s, t);
      if (f.kind == DAW_FOLDER_KIT) {
        snprintf(s->msg, sizeof s->msg, "%s: a kit of %zu pads", t->name,
                 f.n_pads);
      } else {
        snprintf(s->msg, sizeof s->msg, "%s: %zu samples across the keys",
                 t->name, f.map->n_regions);
      }
    }
    daw_folder_free(&f);
    return;
  }
  if (len > 5 && !strcasecmp(path + len - 5, ".json")) {
    load_preset(s, path);
    return;
  }
  if (len > 4 && !strcasecmp(path + len - 4, ".sfz")) {
    size_t missing = 0;
    DAW_KEYMAP *k =
        daw_sfz_load(s->p, path, DAW_SAMPLE_HEAD, &missing, err, sizeof err);
    DAW_TRACK *t = k ? add_track(s, k->name) : NULL;
    if (t && daw_sampler_add(&t->chain, k)) {
      took(s, t);
      snprintf(s->msg, sizeof s->msg, "%s: %zu regions%s", k->name,
               k->n_regions, missing ? ", some samples missing" : "");
    } else if (!k) {
      snprintf(s->msg, sizeof s->msg, "%s", err);
    }
    return;
  }
  if (load_pad(s, path)) {
    return;
  }
  DAW_KEYMAP *k =
      daw_folder_single(s->p, path, DAW_SAMPLE_HEAD, 0, err, sizeof err);
  DAW_TRACK *t = k ? add_track(s, k->name) : NULL;
  if (t && daw_sampler_add(&t->chain, k)) {
    took(s, t);
    char root[8];
    daw_keys_name(k->regions[0].root, root, sizeof root);
    snprintf(s->msg, sizeof s->msg, "%s: rooted on %s", k->name, root);
  } else if (!k) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
  }
}

/* the file under the browser's cursor played beside the song */
static void preview(SCREEN *s) {
  char path[4096];
  if (daw_browser_selected(&s->br, path, sizeof path) != DAW_BROWSER_AUDIO) {
    daw_engine_preview(s->e, NULL);
    return;
  }
  DAW_PREVIEW *pv = malloc(sizeof(*pv));
  float *fr;
  uint64_t n;
  DAW_AUDIO_INFO in;
  char err[256];
  if (!pv || !daw_audio_load(path, (uint64_t)PREVIEW_S * 48000, &fr, &n, NULL,
                             &in, err, sizeof err)) {
    free(pv);
    snprintf(s->msg, sizeof s->msg, "%s", pv ? err : "out of memory");
    return;
  }
  *pv = (DAW_PREVIEW){fr, (uint32_t)n, in.rate, in.channels};
  if (daw_engine_preview(s->e, pv)) {
    s->preview_until = now_ms() + (long long)n * 1000 / in.rate + 100;
    activity(s);
  }
}

/* the browser's keys while it has them; 0 for one it leaves to the rest
 * (the computer keyboard's notes play on) */
static int browser_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k, int rows) {
  DAW_BROWSER *b = &s->br;
  const int page = browser_rows(rows) - 1;
  char path[4096];
  switch (k->type) {
  case CTUI_KEY_UP:
    daw_browser_move(b, -1, browser_rows(rows));
    return 1;
  case CTUI_KEY_DOWN:
    daw_browser_move(b, 1, browser_rows(rows));
    return 1;
  case CTUI_KEY_PGUP:
    daw_browser_move(b, -page, browser_rows(rows));
    return 1;
  case CTUI_KEY_PGDN:
    daw_browser_move(b, page, browser_rows(rows));
    return 1;
  case CTUI_KEY_HOME:
    daw_browser_move(b, -(int)b->n, browser_rows(rows));
    return 1;
  case CTUI_KEY_END:
    daw_browser_move(b, (int)b->n, browser_rows(rows));
    return 1;
  case CTUI_KEY_LEFT:
    daw_browser_up(b);
    return 1;
  case CTUI_KEY_RIGHT: {
    int kind = daw_browser_selected(b, path, sizeof path);
    if (kind == DAW_BROWSER_DIR || kind == DAW_BROWSER_PLACE) {
      daw_browser_enter(b, path, sizeof path);
    }
    return 1;
  }
  case CTUI_KEY_ENTER: {
    int kind = daw_browser_selected(b, path, sizeof path);
    if ((k->mods & (CTUI_MOD_SHIFT | CTUI_MOD_CTRL)) &&
        (kind == DAW_BROWSER_DIR || kind == DAW_BROWSER_PLACE)) {
      load_path(s, path, 1);
    } else if (daw_browser_enter(b, path, sizeof path) == 0) {
      load_path(s, path, 0);
    }
    return 1;
  }
  case CTUI_KEY_ESC:
    s->br_focus = 0;
    return 1;
  case CTUI_KEY_CHAR:
    if (k->ch == 0x7f || k->ch == 8) {
      daw_browser_up(b);
      return 1;
    }
    if (k->ch == ' ') {
      preview(s);
      return 1;
    }
    return 0;
  default:
    return 0;
  }
}

/* the help's keys while it's open: it scrolls, ? and Esc close it, the
 * rest does nothing */
static void help_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  const DAW_HELP_BOX *b = &s->help_box;
  int page = b->rows > 1 ? b->rows - 1 : 1;
  int delta = 0;
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->help = 0;
    return;
  case CTUI_KEY_UP:
    delta = -1;
    break;
  case CTUI_KEY_DOWN:
    delta = 1;
    break;
  case CTUI_KEY_PGUP:
    delta = -page;
    break;
  case CTUI_KEY_PGDN:
    delta = page;
    break;
  case CTUI_KEY_HOME:
    delta = -b->total;
    break;
  case CTUI_KEY_END:
    delta = b->total;
    break;
  case CTUI_KEY_CHAR:
    if (k->ch == '?') {
      s->help = 0;
      return;
    }
    delta = k->ch == ' ' ? page : 0;
    break;
  default:
    break;
  }
  s->help_scroll = daw_help_scroll(b, s->help_scroll, delta);
}

static int on_key(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  CTUI_KEYPRESS_EVENT_DATA *k = ev->event_data;
  s->msg[0] = '\0';
  if (s->help) {
    help_key(s, k);
    return 1;
  }
  if (s->picking) {
    picker_key(s, k);
    return 1;
  }
  if (k->type == CTUI_KEY_CHAR && k->ch == '?' && !s->typing) {
    s->help = 1;
    s->help_scroll = 0;
    return 1;
  }
  if (k->type == CTUI_KEY_CHAR && k->ch == 0x02 && !s->typing) { /* ctrl+B */
    if (!s->br_on) {
      s->br_on = s->br_focus = 1;
    } else if (s->br_focus) {
      s->br_on = s->br_focus = 0;
    } else {
      s->br_focus = 1;
    }
    return 1;
  }
  if (s->br_focus && !s->typing && browser_key(s, k, self->h)) {
    return 1;
  }
  if (s->typing) {
    typed(s, k);
    return 1;
  }
  uint32_t at = place(k);
  if (s->keys_on && at) {
    uint8_t pitch;
    if (daw_keys_press(&s->keys, at, &pitch)) {
      note(s, 1, pitch);
      if (!s->releases && s->n_pending < DAW_KEYS_HELD) {
        s->pending[s->n_pending].pitch = pitch;
        s->pending[s->n_pending].off_ms = now_ms() + NOTE_MS;
        s->n_pending++;
      }
      return 1;
    }
    if (k->repeat || daw_keys_offset(at) >= 0) {
      return 0; /* a held note's repeat */
    }
    if (daw_keys_command(&s->keys, at)) {
      return 1;
    }
  }
  DAW_TRACK *t = track(s);
  int fine = (k->mods & CTUI_MOD_SHIFT) != 0;
  switch (k->type) {
  case CTUI_KEY_TAB:
  case CTUI_KEY_RIGHT:
    move_focus(s, 1);
    return 1;
  case CTUI_KEY_BACKTAB:
  case CTUI_KEY_LEFT:
    move_focus(s, -1);
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    step_focus(s, k->type == CTUI_KEY_UP ? 1 : -1, fine, 0);
    return 1;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    step_focus(s, k->type == CTUI_KEY_PGUP ? 1 : -1, 0, 1);
    return 1;
  case CTUI_KEY_ENTER:
    begin_typing(s);
    return 1;
  case CTUI_KEY_DELETE:
    if (s->learning) {
      learn_forget(s);
    } else if (s->focus >= 0) {
      set_param(s, s->focus, slot_info(s, s->focus, NULL)->def);
    }
    return 1;
  case CTUI_KEY_ESC:
    if (s->learning) {
      s->learning = 0;
      return 1;
    }
    return 0;
  case CTUI_KEY_CHAR:
    break;
  default:
    return 0;
  }
  switch (k->ch) {
  case ' ':
    if (s->st.playing) {
      daw_engine_stop(s->e);
    } else {
      daw_engine_play(s->e);
      daw_driver_active(s->d, 1);
      s->active = 1;
    }
    return 1;
  case 'M':
    s->keys_on = !s->keys_on;
    if (!s->keys_on) {
      all_notes_off(s);
    }
    activity(s);
    return 1;
  case '[':
  case ']':
    select_track(s, s->track + (k->ch == '[' ? -1 : 1));
    return 1;
  case 0x11: /* ctrl+q */
    ctui_app_quit();
    return 0;
  default:
    break;
  }
  if (s->keys_on) {
    return 0; /* the letters are notes then */
  }
  switch (k->ch) {
  case 'q':
    ctui_app_quit();
    return 0;
  case 'o':
    daw_engine_metronome(s->e, !s->st.metronome);
    return 1;
  case 'b':
    if (s->focus >= 0) {
      DAW_DEVICE *d;
      slot_info(s, s->focus, &d);
      if (d) {
        bypass(s, d);
      }
    }
    return 1;
  case 'a':
    s->pick_n = daw_ui_effects(s->pick, DAW_UI_PICK_MAX);
    s->pick_sel = s->pick_sel < s->pick_n ? s->pick_sel : 0;
    s->picking = s->pick_n > 0;
    return 1;
  case 'x':
    remove_focused(s);
    return 1;
  case 'k':
  case 'K':
    route_next(s, k->ch == 'K');
    return 1;
  case 'g':
    group_focused(s);
    return 1;
  case 'l':
    learn_toggle(s);
    return 1;
  case 'r':
    begin_range(s);
    return 1;
  case 'w':
    begin_preset(s);
    return 1;
  case '1':
  case '2':
  case '3':
  case '4':
  case '5':
  case '6':
  case '7':
  case '8':
    macro_key(s, (uint32_t)(k->ch - '1'));
    return 1;
  case 'm':
    if (t) {
      toggle(&t->chain.mixer.mute, s);
    }
    return 1;
  case 's':
    if (t) {
      toggle(&t->chain.mixer.solo, s);
    }
    return 1;
  default:
    return 0;
  }
}

static int on_release(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  CTUI_KEYPRESS_EVENT_DATA *k = ev->event_data;
  s->releases = 1;
  s->n_pending = 0; /* the releases end them */
  uint8_t pitch;
  uint32_t at = k->type == CTUI_KEY_CHAR ? (k->base ? k->base : k->ch) : 0;
  if (at >= 'A' && at <= 'Z') {
    at += 'a' - 'A'; /* let go after shift was pressed */
  }
  if (at && daw_keys_release(&s->keys, at, &pitch)) {
    note(s, 0, pitch);
    return 1;
  }
  return 0;
}

static void drag_to(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  const DAW_PARAM_INFO *pi = slot_info(s, s->drag_slot, NULL);
  int dy;
  int cw, ch;
  if (s->drag_px && m->py >= 0) {
    dy = m->py - s->drag_y0;
  } else {
    ctui_cell_px(&cw, &ch);
    dy = (m->row - s->drag_y0) * (ch > 0 ? ch : 10);
  }
  set_param(s, s->drag_slot,
            daw_ui_drag(pi, s->drag_norm0, dy, DRAG_PX, s->drag_fine));
}

static int on_mouse(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  CTUI_MOUSE_EVENT_DATA *m = ev->event_data;
  if (s->drag) {
    if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
      drag_to(s, m);
      return 1;
    }
    if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
      s->drag = 0;
      ctui_pointer_shape("default");
      return 1;
    }
  }
  if (s->help) {
    /* the wheel scrolls it, a click closes it; nothing reaches under it */
    if (m->action == CTUI_MOUSE_SCROLL_UP ||
        m->action == CTUI_MOUSE_SCROLL_DOWN) {
      s->help_scroll =
          daw_help_scroll(&s->help_box, s->help_scroll,
                          m->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3);
    } else if (m->action == CTUI_MOUSE_PRESS) {
      s->help = 0;
    }
    return 1;
  }
  int r = m->row - self->y, col = m->col - self->x;
  /* the browser: the wheel moves its cursor, a click picks an entry, a
   * second on it opens or loads it */
  if (s->br_on && col < BROWSER_W) {
    int n = browser_rows(self->h);
    if (m->action == CTUI_MOUSE_SCROLL_UP ||
        m->action == CTUI_MOUSE_SCROLL_DOWN) {
      daw_browser_move(&s->br, m->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3, n);
      return 1;
    }
    if (m->action == CTUI_MOUSE_PRESS && m->button == 0 && r >= 3 &&
        r < 3 + n) {
      int at = s->br.scroll + r - 3;
      long long t = now_ms();
      s->br_focus = 1;
      if (at < (int)s->br.n) {
        int again = at == s->br.cursor && t - s->click_ms < DOUBLE_MS;
        daw_browser_move(&s->br, at - s->br.cursor, n);
        s->click_ms = again ? 0 : t;
        s->click_slot = -1;
        char path[4096];
        if (again && daw_browser_enter(&s->br, path, sizeof path) == 0) {
          load_path(s, path, 0);
        }
      }
      return 1;
    }
    return m->action == CTUI_MOUSE_PRESS;
  }
  col -= left(s); /* the track list from here on (the area keeps col + left) */
  const int acol = col + left(s);
  int ar = r - s->area_row, ac = acol - s->area_col + s->scroll;
  int in_area = ar >= 0 && ar < s->area_h && acol >= s->area_col &&
                acol < s->area_col + s->area_w;
  DAW_UI_HIT hit = in_area ? daw_ui_hit(&s->lo, ar, ac)
                           : (DAW_UI_HIT){DAW_UI_HIT_NONE, -1, -1};
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    int dir = m->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;
    if (hit.kind == DAW_UI_HIT_SLOT) {
      s->focus = hit.index;
      step_focus(s, dir, (m->mods & CTUI_MOD_SHIFT) != 0, 0);
      return 1;
    }
    if (in_area) {
      s->scroll -= dir * 4;
      s->scroll = s->scroll < 0 ? 0 : s->scroll;
      return 1;
    }
    return 0;
  }
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0) {
    return 0;
  }
  s->msg[0] = '\0';
  s->typing = 0;
  /* the transport bar's ▶ and ● */
  if (r == 0 && acol >= 1 && acol <= 2) {
    if (s->st.playing) {
      daw_engine_stop(s->e);
    } else {
      daw_engine_play(s->e);
      daw_driver_active(s->d, 1);
      s->active = 1;
    }
    return 1;
  }
  if (r == 0 && acol >= 3 && acol <= 4) {
    daw_engine_metronome(s->e, !s->st.metronome);
    return 1;
  }
  /* the tracks */
  if (col >= 0 && col < TRACKS_W && r >= 3 && r - 3 < (int)s->p->n_tracks) {
    int i = r - 3;
    DAW_TRACK *t = s->p->tracks[i];
    if (col == TRACKS_W - 4) {
      toggle(&t->chain.mixer.mute, s);
    } else if (col == TRACKS_W - 2) {
      toggle(&t->chain.mixer.solo, s);
    } else {
      select_track(s, i);
    }
    return 1;
  }
  switch (hit.kind) {
  case DAW_UI_HIT_SLOT: {
    long long t = now_ms();
    DAW_DEVICE *d;
    const DAW_PARAM_INFO *pi = slot_info(s, hit.index, &d);
    s->focus = hit.index;
    if (hit.index == s->click_slot && t - s->click_ms < DOUBLE_MS) {
      set_param(s, hit.index, pi->def); /* a double click: the default */
      s->click_ms = 0;
      return 1;
    }
    s->click_ms = t;
    s->click_slot = hit.index;
    if (pi->scale == DAW_SCALE_TOGGLE) {
      set_param(s, hit.index, slot_value(s, hit.index) >= 0.5f ? 0.0f : 1.0f);
      return 1;
    }
    s->drag = 1;
    s->drag_slot = hit.index;
    s->drag_px = m->py >= 0;
    s->drag_y0 = s->drag_px ? m->py : m->row;
    s->drag_fine = (m->mods & CTUI_MOD_SHIFT) != 0;
    s->drag_norm0 = daw_param_to_norm(pi, slot_value(s, hit.index));
    ctui_pointer_shape("ns-resize");
    return 1;
  }
  case DAW_UI_HIT_POWER:
    bypass(s, s->lo.panel[hit.panel].dev);
    return 1;
  case DAW_UI_HIT_CHAIN:
    show_chain(s, s->lo.panel[hit.panel].dev, hit.index);
    s->focus = -1;
    return 1;
  case DAW_UI_HIT_MUTE:
    toggle(&s->lo.panel[hit.panel].dev->chains[hit.index]->mixer.mute, s);
    return 1;
  case DAW_UI_HIT_SOLO:
    toggle(&s->lo.panel[hit.panel].dev->chains[hit.index]->mixer.solo, s);
    return 1;
  case DAW_UI_HIT_PAD: {
    /* a pad: shown and heard; an empty one picked for the next sample */
    DAW_DEVICE *rack = s->lo.panel[hit.panel].dev;
    int k = daw_ui_pad_chain(rack, hit.index);
    char nn[8];
    daw_keys_name(hit.index, nn, sizeof nn);
    if (k < 0) {
      s->pad_note = hit.index;
      snprintf(s->msg, sizeof s->msg,
               "pad %s: load a sample onto it from the browser (ctrl+B)", nn);
      return 1;
    }
    s->pad_note = -1;
    show_chain(s, rack, k);
    s->focus = -1;
    if (hit.index <= 127 && s->n_pending < DAW_KEYS_HELD) {
      note(s, 1, (uint8_t)hit.index);
      s->pending[s->n_pending].pitch = (uint8_t)hit.index;
      s->pending[s->n_pending].off_ms = now_ms() + NOTE_MS;
      s->n_pending++;
      daw_driver_active(s->d, 1);
      s->active = 1;
    }
    return 1;
  }
  default:
    return 0;
  }
}

static int on_tick(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  (void)ev;
  daw_engine_collect(s->e);
  daw_engine_state(s->e, &s->st);
  long long t = now_ms();
  DAW_MIDI_EVENT seen[64];
  size_t n;
  int rebuild = 0;
  while ((n = daw_engine_midi_seen(s->e, seen, 64)) > 0) {
    for (size_t i = 0; i < n; i++) {
      const DAW_MIDI_EVENT *ev = &seen[i];
      /* what the realtime side's learned controllers did, in the model;
       * then, learning, the focused knob takes it */
      rebuild |= daw_ui_learned(s->p, ev);
      if (s->learning && !s->typing) {
        learn_event(s, ev);
      }
      s->midi_seen_ms = t;
      if (ev->kind == DAW_MIDI_NOTE_ON || ev->kind == DAW_MIDI_NOTE_OFF) {
        s->midi_held[ev->data1 & 0x7f] = ev->kind == DAW_MIDI_NOTE_ON;
        if (ev->kind == DAW_MIDI_NOTE_ON) {
          char name[8];
          daw_keys_name(ev->data1, name, sizeof name);
          snprintf(s->midi_last, sizeof s->midi_last, "%s %d", name,
                   (int)lroundf(ev->value * 127.0f));
        }
      } else if (ev->kind == DAW_MIDI_CC) {
        snprintf(s->midi_last, sizeof s->midi_last, "CC%u %d", ev->data1,
                 (int)lroundf(ev->value * 127.0f));
        if (ev->data1 == DAW_MIDI_CC_ALL_NOTES_OFF ||
            ev->data1 == DAW_MIDI_CC_ALL_SOUND_OFF) {
          memset(s->midi_held, 0, sizeof s->midi_held);
        }
      }
    }
  }
  if (rebuild) {
    reinstall(s); /* a selector moved */
  }
  if (t - s->midi_names_ms >= 1000) {
    daw_driver_midi_inputs(s->d, s->midi_names, sizeof s->midi_names);
    s->midi_names_ms = t;
  }
  for (int i = 0; i < s->n_pending;) {
    if (t >= s->pending[i].off_ms) {
      /* no release came: the note ends here, its key free again */
      uint8_t pitch = s->pending[i].pitch;
      for (int h = 0; h < s->keys.n_held; h++) {
        if (s->keys.held[h].pitch == pitch) {
          uint8_t p2;
          daw_keys_release(&s->keys, s->keys.held[h].key, &p2);
          break;
        }
      }
      note(s, 0, pitch);
      s->pending[i] = s->pending[--s->n_pending];
    } else {
      i++;
    }
  }
  activity(s);
  return 1;
}

/* --- running ---------------------------------------------------------- */

static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *c) {
  DAW_ENGINE *e = user;
  daw_engine_report(e, c->load, c->xruns);
  daw_engine_midi(e, c->midi, c->n_midi);
  daw_engine_process(e, out, frames);
}

/* after the engine (its instances let their slots go): the reader
 * stopped, the slots, the browser freed -- before the project (the
 * reader reads its samples' files) */
static void run_end(SCREEN *s) {
  daw_streamer_free(s->streamer);
  daw_streams_free(s->streams);
  daw_browser_free(&s->br);
}

/* the browser's places from the config ("browser": {"places": [{"name",
 * "path"}]}, ~ for home): ctui-daw's, else ctui-wm's */
static void browser_places(DAW_BROWSER *b) {
  const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
  char path[1024];
  const char *const apps[] = {"ctui-daw", "ctui-wm"};
  for (int i = 0; i < 2; i++) {
    if (xdg && xdg[0]) {
      snprintf(path, sizeof path, "%s/%s/config.json", xdg, apps[i]);
    } else if (home) {
      snprintf(path, sizeof path, "%s/.config/%s/config.json", home, apps[i]);
    } else {
      continue;
    }
    CTUI_JSON *v = read_json(path);
    const CTUI_JSON *pl = ctui_json_get(ctui_json_get(v, "browser"), "places");
    for (int k = 0; pl && pl->type == CTUI_JSON_ARRAY && k < pl->count; k++) {
      const char *name =
          ctui_json_str(ctui_json_get(&pl->items[k], "name"), "");
      const char *at = ctui_json_str(ctui_json_get(&pl->items[k], "path"), "");
      char full[1024];
      if (at[0] == '~' && home) {
        snprintf(full, sizeof full, "%s%s", home, at + 1);
      } else {
        snprintf(full, sizeof full, "%s", at);
      }
      daw_browser_add_place(b, name[0] ? name : base_name(full), full);
    }
    ctui_json_free(v);
    if (pl) {
      return;
    }
  }
}

int daw_screen_run(DAW_PROJECT *p, const char *title, const char *driver,
                   uint32_t quantum) {
  static SCREEN s;
  memset(&s, 0, sizeof s);
  s.p = p;
  s.title = title;
  s.focus = -1;
  s.click_slot = -1;
  daw_keys_init(&s.keys);
  s.keys_on = 1;
  s.help_n = daw_help_lines(s.help_lines, DAW_HELP_MAX);
  s.pad_note = -1;
  daw_browser_init(&s.br);
  browser_places(&s.br);
  char presets[2048];
  if (daw_preset_dir(presets, sizeof presets)) {
    daw_browser_add_place(&s.br, "Presets", presets); /* once there's one */
  }
  char err[256];
  s.e = daw_engine_new(p->rate);
  /* streaming: the slots, the reader's thread (samples past their heads) */
  s.streams = daw_streams_new();
  s.streamer = s.streams ? daw_streamer_new(s.streams) : NULL;
  if (s.streamer && daw_streamer_start(s.streamer)) {
    s.host.streams = s.streams;
    if (s.e) {
      daw_engine_set_host(s.e, &s.host);
    }
  }
  if (!s.e || !daw_engine_install(s.e, p, err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s\n", s.e ? err : "out of memory");
    daw_engine_free(s.e);
    run_end(&s);
    daw_project_free(p);
    return 1;
  }
  if (p->n_tracks) {
    daw_engine_midi_track(s.e, p->tracks[0]->id);
  }
  DAW_DRIVER_CONFIG cfg = {"ctui-daw", p->rate, quantum, on_cycle, s.e, 1};
  s.d = daw_driver_open(driver, &cfg, err, sizeof err);
  if (!s.d) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_engine_free(s.e);
    run_end(&s);
    daw_project_free(p);
    return 1;
  }
  CTUI_GFX_MODE gfx = CTUI_GFX_TRUECOLOR;
  if (ctui_init(E_WRN | E_ERR, &gfx) != 0) {
    daw_driver_close(s.d);
    daw_engine_free(s.e);
    run_end(&s);
    daw_project_free(p);
    return 1;
  }
  int rows, cols;
  ctui_get_termsize(&rows, &cols);
  CTUI_SCREEN *screen = ctui_screen_create(rows, cols);
  s.w = ctui_widget_make(0, 0, cols, rows, &s, render, layout_full);
  CTUI_WIDGET *widgets[] = {&s.w};
  if (!screen || ctui_app_init(&s.app, widgets, 1, rows, cols) != 0) {
    ctui_shutdown();
    daw_driver_close(s.d);
    daw_engine_free(s.e);
    run_end(&s);
    daw_project_free(p);
    return 1;
  }
  s.app.quit_on_esc = 0;
  s.look_on = find_look(&s.look);
  int kitty = (ctui_gfx_detect_caps() & CTUI_GFX_KITTY) != 0;
  ctui_icon_enable(s.look_on && kitty);
  ctui_drawn_set_look(s.look_on ? &s.look : NULL);
  styles(&s);
  ctui_event_register("input", CTUI_KEYPRESS_EVENT, &s.w, on_key);
  ctui_event_register("input", CTUI_KEYRELEASE_EVENT, &s.w, on_release);
  ctui_event_register("input", CTUI_MOUSE_EVENT, &s.w, on_mouse);
  ctui_timer_register(33, &s.w, on_tick);
  ctui_mouse_enable(CTUI_MOUSE_TRACK_DRAG);
  ctui_mouse_pixels_enable();
  ctui_kitty_keys_enable_events();
  activity(&s);
  ctui_app_run(&s.app, screen, 0);

  all_notes_off(&s);
  ctui_app_free(&s.app);
  ctui_screen_free(screen);
  ctui_shutdown();
  daw_driver_close(s.d);
  daw_engine_free(s.e);
  run_end(&s);
  daw_project_free(p);
  return 0;
}
