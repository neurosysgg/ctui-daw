#define _POSIX_C_SOURCE 200809L

/* ctui-daw's screen: the frame (the transport, the tracks, the piano
 * strip, the status line), the help, the keys and the mouse handed to
 * the parts, undo and the project file, running it all. */

#include "screen.h"

#include "screen_internal.h"

#include <poll.h>
#include <sys/stat.h>

#include "import/files.h"
#include "io/cpu.h"
#include "io/livehint.h"

static void save_project(SCREEN *s, const char *folder);

long long daw_screen_now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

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
  daw_screen_menu_style(s);
}

/* the look: ctui-daw's config, else ctui-wm's (the desktop's), else
 * nt-dark */
/* a config file's JSON, NULL when it isn't there or doesn't parse */
CTUI_JSON *daw_screen_read_json(const char *path) {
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
  CTUI_JSON *v = daw_screen_read_json(path);
  char err[256];
  int ok =
      v && ctui_look_parse(ctui_json_get(v, "look"), out, err, sizeof err) == 1;
  ctui_json_free(v);
  return ok;
}

/* a number from ctui-daw's config.json, fallback when it isn't there */
double daw_screen_config_number(const char *key, double fallback) {
  const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
  char path[1024];
  if (xdg && xdg[0]) {
    snprintf(path, sizeof path, "%s/ctui-daw/config.json", xdg);
  } else if (home) {
    snprintf(path, sizeof path, "%s/.config/ctui-daw/config.json", home);
  } else {
    return fallback;
  }
  CTUI_JSON *v = daw_screen_read_json(path);
  double n = ctui_json_num(ctui_json_get(v, key), fallback);
  ctui_json_free(v);
  return n;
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

DAW_TRACK *daw_screen_track(SCREEN *s) {
  return s->track >= 0 && s->track < (int)s->p->n_tracks
             ? s->p->tracks[s->track]
             : NULL;
}

int daw_screen_shown_chain(void *user, const DAW_DEVICE *rack) {
  SCREEN *s = user;
  for (int i = 0; i < s->n_shown; i++) {
    if (s->shown[i].id == rack->id) {
      return s->shown[i].chain;
    }
  }
  return 0;
}

void daw_screen_show_chain(SCREEN *s, const DAW_DEVICE *rack, int chain) {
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
void daw_screen_reinstall(SCREEN *s) {
  char err[256];
  daw_screen_patch(s); /* the tracks' input slots first */
  /* a plugin whose instance goes (removed, restarted) leaves its state
   * with its device: an undo brings it back as it was */
  daw_plugins_keep(s->p, daw_engine_plan(s->e), 0);
  if (!daw_engine_install(s->e, s->p, err, sizeof err)) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
  }
  /* a plugin just added: its own values and state into the model, from
   * the instance the plan made */
  daw_plugins_adopt(s->p, daw_engine_plan(s->e));
}

/* a command: begun, then done (its changes recorded) */
void daw_screen_edit(SCREEN *s, const char *label) {
  daw_edit_begin(s->h, label, 0);
}

void daw_screen_done(SCREEN *s) {
  if (daw_edit_end(s->h)) {
    s->quit_asked = 0;
  }
}

void daw_screen_loop_set(SCREEN *s, int on, int64_t a, int64_t b) {
  DAW_PROJECT *p = s->p;
  daw_screen_edit(s, on ? "Loop" : "Loop off");
  daw_edit_touch(s->h, p->loop, sizeof p->loop);
  daw_edit_touch(s->h, &p->looping, sizeof p->looping);
  p->loop[0] = a;
  p->loop[1] = b;
  p->looping = on;
  daw_screen_done(s);
  daw_engine_loop(s->e, on, a, b);
}

/* a note on the track the notes play (its off to the track its on went
 * to: the route changes only with every note off) */
static void note(SCREEN *s, int on, uint8_t pitch) {
  if (!s->play_id) {
    return;
  }
  DAW_NOTE_EVENT ev = {(uint8_t)on, pitch, on ? s->keys.velocity / 127.0f : 0};
  daw_engine_note(s->e, s->play_id, ev);
  daw_screen_step_note(s, on, pitch, ev.velocity);
  s->held[pitch] += on ? 1 : (s->held[pitch] > 0 ? -1 : 0);
}

void daw_screen_preview(SCREEN *s, uint8_t pitch) {
  if (s->n_pending >= DAW_KEYS_HELD) {
    return;
  }
  note(s, 1, pitch);
  s->pending[s->n_pending].pitch = pitch;
  s->pending[s->n_pending].off_ms = daw_screen_now_ms() + NOTE_MS;
  s->n_pending++;
  daw_driver_active(s->d, 1);
  s->active = 1;
}

static void all_notes_off(SCREEN *s) {
  uint8_t pitch;
  while (s->keys.n_held &&
         daw_keys_release(&s->keys, s->keys.held[0].key, &pitch)) {
    note(s, 0, pitch);
  }
  s->n_pending = 0;
}

/* the track the keyboard and MIDI in play, and MIDI is recorded on: an
 * armed MIDI track (Ableton's: arming routes the input), else the
 * selected one */
void daw_screen_route(SCREEN *s) {
  uint32_t id = s->sel_id;
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    if (s->p->tracks[i]->kind == DAW_TRACK_MIDI && s->p->tracks[i]->arm) {
      id = s->p->tracks[i]->id;
      break;
    }
  }
  if (id != s->play_id) {
    all_notes_off(s);
    s->play_id = id;
  }
  daw_engine_midi_track(s->e, id);
}

/* the small quantum while anything may sound live */
void daw_screen_activity(SCREEN *s) {
  int want = s->keys_on || s->st.playing || daw_screen_armed(s) ||
             daw_screen_now_ms() < s->preview_until;
  if (want != s->active) {
    daw_driver_active(s->d, want);
    s->active = want;
  }
}

void daw_screen_put(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                    const char *str, const CTUI_CELL *st) {
  ctui_widget_puts_cell(&s->w, c, row, col, str, (size_t)-1, st);
}

void daw_screen_put_cut(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                        const char *str, int width, const CTUI_CELL *st) {
  ctui_widget_puts_cut_cell(&s->w, c, row, col, str, width, st);
}

/* str centred in width cells from col, cut */
void daw_screen_put_mid(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                        const char *str, int width, const CTUI_CELL *st) {
  int n = ctui_utf8_width(str);
  int at = n < width ? (width - n) / 2 : 0;
  daw_screen_put_cut(s, c, row, col + at, str, width - at, st);
}

void daw_screen_fill(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col, int n,
                     const char *glyph, const CTUI_CELL *st) {
  for (int i = 0; i < n; i++) {
    daw_screen_put(s, c, row, col + i, glyph, st);
  }
}

int daw_screen_drawn_put(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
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
void daw_screen_meter(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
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
  if (daw_screen_drawn_put(s, c, row, col, &ctl, METER_W, 1)) {
    return;
  }
  char bar[64];
  daw_ui_bar(bar, sizeof bar, lv, METER_W);
  daw_screen_put(s, c, row, col, bar, pk >= 1.0f ? &s->warn : &s->accent);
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
  daw_screen_put(s, c, 0, col, st->playing ? "▶" : "■",
                 st->playing ? &s->accent : &s->text);
  col += 2;
  daw_screen_put(s, c, 0, col, "●", s->rec ? &s->warn : &s->dim);
  col += 2;
  daw_screen_put(s, c, 0, col, "♩", st->metronome ? &s->accent : &s->dim);
  col += 2;
  if (s->auto_arm) {
    /* Automation Arm (d5c3): a click (or alt+F9) disarms */
    daw_screen_put(s, c, 0, col, "∿", &s->warn);
    col += 2;
  }
  if (daw_screen_auto_any_off(s)) {
    /* automation overridden: a click (or R) puts it back (Ableton's) */
    daw_screen_put(s, c, 0, col, "↺", &s->warn);
    col += 2;
  }
  /* the tempo, the meter (each dragged, wheeled or typed), the position,
   * the song's key */
  snprintf(buf, sizeof buf, "%.2f BPM", tr.bpm);
  s->bpm_col = col;
  s->bpm_w = ctui_utf8_width(buf);
  daw_screen_put(s, c, 0, col, buf, s->td.on ? &s->accent : &s->text);
  col += s->bpm_w + 1;
  snprintf(buf, sizeof buf, "%u/%u", tr.beats_per_bar, tr.beat_unit);
  s->meter_col = col;
  s->meter_w = ctui_utf8_width(buf);
  daw_screen_put(s, c, 0, col, buf, &s->text);
  col += s->meter_w + 2;
  snprintf(buf, sizeof buf, "%lld.%lld.%03lld", (long long)bar, (long long)beat,
           (long long)rest);
  daw_screen_put(s, c, 0, col, buf, &s->text);
  col += ctui_utf8_width(buf) + 3;
  if (s->p->key_scale > 0 && s->p->key_scale < DAW_SCALES) {
    snprintf(buf, sizeof buf, "%s %s%s", daw_key_name(s->p->key_root),
             daw_scales[s->p->key_scale].name, s->p->key_lock ? " ⚿" : "");
  } else {
    snprintf(buf, sizeof buf, "No key");
  }
  s->key_col = col;
  s->key_w = ctui_utf8_width(buf);
  daw_screen_put(s, c, 0, col, buf,
                 s->p->key_lock    ? &s->accent
                 : s->p->key_scale ? &s->text
                                   : &s->dim);
  col += s->key_w + 3;
  int rw = daw_screen_record_bar(s, c, col);
  col += rw ? rw + 1 : 0;
  if (s->keys_on) {
    char oct[8];
    daw_keys_name(12 * (s->keys.octave + 2), oct, sizeof oct);
    snprintf(buf, sizeof buf, "⌨ %s vel %d", oct, s->keys.velocity);
    daw_screen_put(s, c, 0, col, buf, &s->accent);
  } else {
    snprintf(buf, sizeof buf, "⌨ off");
    daw_screen_put(s, c, 0, col, buf, &s->dim);
  }
  col += ctui_utf8_width(buf) + 3;
  if (s->midi_names[0]) {
    int lit = daw_screen_now_ms() - s->midi_seen_ms < 150;
    snprintf(buf, sizeof buf, "MIDI %s%s%s", s->midi_names,
             s->midi_last[0] ? "  " : "", s->midi_last);
    daw_screen_put(s, c, 0, col, buf, lit ? &s->accent : &s->text);
  } else {
    snprintf(buf, sizeof buf, "MIDI none");
    daw_screen_put(s, c, 0, col, buf, &s->dim);
  }
  col += ctui_utf8_width(buf) + 3;
  snprintf(buf, sizeof buf, "load %3.0f%%  xruns %u", st->load * 100.0,
           st->xruns);
  daw_screen_put(s, c, 0, col, buf, st->xruns ? &s->warn : &s->dim);
  col += ctui_utf8_width(buf) + 2;
  /* the project's name, a dot while it has unsaved changes */
  char name[300];
  snprintf(name, sizeof name, "%s%s", daw_history_dirty(s->h) ? "• " : "",
           s->title);
  int tw = ctui_utf8_width(name);
  if (col + tw + 1 < cols) {
    daw_screen_put(s, c, 0, cols - tw - 1, name, &s->dim);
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
  daw_screen_put(s, c, row + 1, col, lbl, &s->dim);
  col += 5;
  for (int i = 0; i < 11 && col + i * 3 + 3 <= width; i++) {
    int p = base + WHITE_OFF[i];
    int lit = p <= 127 && (s->held[p] > 0 || s->midi_held[p]);
    char g[8];
    snprintf(g, sizeof g, " %c ", WHITE[i]);
    daw_screen_put(s, c, row + 1, col + i * 3, g,
                   lit ? &s->sel : (s->keys_on ? &s->text : &s->dim));
    if (i < 10 && BLACK_OFF[i] >= 0 && col + i * 3 + 4 <= width) {
      int pb = base + BLACK_OFF[i];
      int litb = pb <= 127 && (s->held[pb] > 0 || s->midi_held[pb]);
      snprintf(g, sizeof g, "%c", BLACK[i]);
      daw_screen_put(s, c, row, col + i * 3 + 2, g,
                     litb ? &s->sel : (s->keys_on ? &s->accent : &s->dim));
    }
  }
}

/* the rows: the transport, a line, the Arrangement (its ruler, its
 * lanes, the master), a line naming the track whose devices are under
 * it, the devices, the piano strip, the status line */
static void relayout(SCREEN *s, int rows, int cols) {
  const int x = daw_screen_left(s);
  const int total = rows - 4 - PIANO_H; /* the Arrangement's and devices' */
  int ch = s->chain_h;
  if (ch < 0) { /* three rows of knobs when there's room, else two, one */
    ch = total >= 14 + 8 ? 14 : (total >= 10 + 6 ? 10 : total - 5);
  }
  ch = ch > total - 3 ? total - 3 : ch;
  ch = ch < 0 ? 0 : ch;
  const int arr = total - ch < 0 ? 0 : total - ch;
  s->ruler_row = 2;
  s->lane_row = 3;
  s->lane_rows = arr - 2 < 0 ? 0 : arr - 2;
  /* the tempo lane under the ruler, while a lane's rows are left */
  s->tempo_row = -1;
  if (s->p->tempo_lane && !s->mixer && s->lane_rows >= DAW_UI_TEMPO_ROWS + 2) {
    s->tempo_row = s->lane_row;
    s->lane_row += DAW_UI_TEMPO_ROWS;
    s->lane_rows -= DAW_UI_TEMPO_ROWS;
  }
  s->tl_col = x + TRACKS_W + 1;
  s->tl_w = cols - s->tl_col < 0 ? 0 : cols - s->tl_col;
  s->sep_row = 2 + arr;
  s->area_row = s->sep_row + 1;
  s->area_col = x + 1;
  s->area_w = cols - s->area_col - 1;
  s->area_h = ch;
  s->area_w = s->area_w < 0 ? 0 : s->area_w;
  daw_screen_arranger_layout(s);
  daw_screen_roll_check(s);
  int knob_rows = (s->area_h - 2) / DAW_UI_SLOT_H;
  knob_rows = knob_rows < 1 ? 1 : (knob_rows > 3 ? 3 : knob_rows);
  DAW_TRACK *t = daw_screen_track(s);
  if (t) {
    /* its sends (d5b): to every return, a return's to those after it */
    daw_ui_layout(&s->lo, &t->chain, knob_rows, daw_screen_shown_chain, s, 1,
                  daw_return_order(s->p, s->track) + 1,
                  daw_project_returns(s->p));
  } else {
    s->lo.n_panels = s->lo.n_slots = 0;
    s->lo.w = s->lo.h = 0;
    s->lo.plus_col = -1;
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
  daw_screen_lfo_check(s);
  daw_screen_fm_check(s);
  /* automation shown (d5c): the focused knob's lane is its track's */
  if (s->auto_mode && s->pane == PANE_DEVICES && s->focus >= 0 && t) {
    const DAW_UI_SLOT *sl = &s->lo.slot[s->focus];
    const DAW_UI_PANEL *p = &s->lo.panel[sl->panel];
    DAW_ENVELOPE *e =
        p->dev ? daw_env_get(t, DAW_AUTO_DEVICE, p->dev->id, sl->param)
        : p->mixer == &t->chain.mixer
            ? daw_env_get(t, DAW_AUTO_MIXER, 0, sl->param)
            : NULL;
    if (e && !e->shown) {
      daw_ui_env_show(t, e);
    }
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
      daw_screen_put_cut(s, c, row, col, l->what, b->col_w, &s->accent);
    } else {
      daw_screen_put_cut(s, c, row, col + 1, l->keys, b->keys_w, &keys);
      daw_screen_put_cut(s, c, row, col + b->keys_w + 2, l->what,
                         b->col_w - b->keys_w - 2, &s->text);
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
    daw_screen_fill(s, c, y, x0, b->w, " ", &s->text);
  }
  daw_screen_fill(s, c, y0, x0 + 1, b->w - 2, "─", &s->accent);
  daw_screen_fill(s, c, y1, x0 + 1, b->w - 2, "─", &s->accent);
  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(s, c, y, x0, "│", &s->accent);
    daw_screen_put(s, c, y, x1, "│", &s->accent);
  }
  daw_screen_put(s, c, y0, x0, "┌", &s->accent);
  daw_screen_put(s, c, y0, x1, "┐", &s->accent);
  daw_screen_put(s, c, y1, x0, "└", &s->accent);
  daw_screen_put(s, c, y1, x1, "┘", &s->accent);
  daw_screen_put_cut(s, c, y0, x0 + 2, " KEYS ", b->w - 4, &s->accent);
  int inside = b->w - 4, n = s->help_n;
  if (b->split == n) {
    help_column(s, c, y0 + 1, x0 + 2, 0, n);
  } else {
    help_column(s, c, y0 + 1, x0 + 2, 0, b->split);
    help_column(s, c, y0 + 1, x0 + 2 + b->col_w + DAW_HELP_GAP, b->split, n);
  }
  daw_screen_put_cut(s, c, y1 - 1, x0 + 2, HELP_HINT, inside, &s->dim);
  /* the rows past the edges */
  int most = b->total - b->rows;
  const char *more = most <= 0                ? ""
                     : s->help_scroll >= most ? "↑ more"
                     : s->help_scroll > 0     ? "↑↓ more"
                                              : "↓ more";
  int mw = daw_help_width(more);
  if (mw && daw_help_width(HELP_HINT) + 2 + mw <= inside) {
    daw_screen_put(s, c, y1 - 1, x1 - 1 - mw, more, &s->accent);
  }
}

static void render(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  SCREEN *s = self->widget_data;
  int rows = self->h, cols = self->w;
  const int x = daw_screen_left(s);
  relayout(s, rows, cols);
  transport(s, c, cols);
  daw_screen_fill(s, c, 1, 0, cols, "─", &s->frame);
  for (int r = 2; !s->mixer && r < s->sep_row && r < rows - 1; r++) {
    daw_screen_put(s, c, r, x + TRACKS_W, "│", &s->frame);
  }
  if (!s->mixer) {
    daw_screen_put(s, c, 1, x + TRACKS_W, "┬", &s->frame);
  }
  /* the line over the devices, naming their track (lit while they have
   * the keys); a drag moves it */
  if (s->sep_row < rows - 1) {
    daw_screen_fill(s, c, s->sep_row, x, cols - x, "─", &s->frame);
    if (!s->mixer) {
      daw_screen_put(s, c, s->sep_row, x + TRACKS_W, "┴", &s->frame);
    }
    DAW_TRACK *t = daw_screen_track(s);
    if (t) {
      char head[192], label[160];
      daw_mix_label(s->p, s->track, label, sizeof label);
      snprintf(head, sizeof head,
               s->detail == DETAIL_LFO                ? " %s: an LFO "
               : s->detail == DETAIL_FM               ? " %s: FM view "
               : s->detail != DETAIL_CLIP             ? " %s "
               : s->roll_clip && s->roll_clip->sample ? " %s: audio clip "
                                                      : " %s: notes ",
               label);
      daw_screen_put_cut(s, c, s->sep_row, x + 2, head, TRACKS_W - 3,
                         s->pane == PANE_DEVICES ? &s->accent : &s->text);
    }
  }
  if (s->br_on) {
    daw_screen_browser_view(s, c, rows);
  }
  if (s->mixer) {
    daw_screen_mixer_view(s, c);
  } else {
    daw_screen_arranger_view(s, c);
  }
  if (s->detail == DETAIL_CLIP) {
    daw_screen_roll_view(s, c);
  } else if (s->detail == DETAIL_LFO) {
    daw_screen_lfo_view(s, c);
  } else if (s->detail == DETAIL_FM) {
    daw_screen_fm_view(s, c);
  } else {
    daw_screen_chain_view(s, c);
  }
  piano(s, c, rows - 1 - PIANO_H, s->area_col, cols);
  char prompt[1280];
  const char *help =
      s->typing && s->typing_for != TYPE_VALUE ? prompt
      : s->typing                              ? "Enter set  Esc cancel"
      : s->learning ? "MIDI learn: move a controller or play a note for the "
                      "knob  Tab next  Del forget it  Esc done"
      : s->br_focus ? "Enter open / load  shift+Enter a folder  space preview  "
                      "← up  Esc back  ? help"
      : s->pane == PANE_ARRANGE && !s->mixer && s->auto_mode
          ? "Automation: Enter point  alt+↑ ↓ value  ctrl+alt+↑ ↓ bend  "
            "shift+← → move  Del out  E lane  H thin  A done  ? help"
      : s->pane == PANE_ARRANGE && s->mixer
          ? "← → strip  ↑ ↓ change it  alt+↑ ↓ volume / pan / sends  alt+← "
            "→ pan  Del reset  Enter type  Tab arrangement  ? help"
      : s->pane == PANE_ARRANGE
          ? "↑ ↓ track  ← → cursor  shift+← → move  Enter open  ctrl+D "
            "duplicate  ctrl+E split  ctrl+shift+M clip  ctrl+T audio track  "
            "? help"
      : s->detail == DETAIL_CLIP && s->roll_clip && s->roll_clip->sample
          ? "← → pick  ↑ ↓ change (shift: finer)  Del reset  shift+Tab "
            "devices  Esc back"
      : s->detail == DETAIL_LFO
          ? "← → cursor (alt: finer)  Enter a point in / out  ↑ ↓ its value  "
            "shift+← → move it  ctrl+↑ ↓ bend  1-6 a shape  Esc devices"
      : s->detail == DETAIL_FM && s->fm.part
          ? "← → partial  ↑ ↓ its level (alt: finer)  Del zero  Tab "
            "envelope  1-6 pick  PgUp PgDn algorithm  Esc devices"
      : s->detail == DETAIL_FM
          ? "← → corner  ↑ ↓ level  shift+← → time  ctrl+↑ ↓ bend  Tab "
            "partials  1-6 pick  PgUp PgDn algorithm  Esc devices"
      : s->detail == DETAIL_CLIP
          ? "↑ ↓ ← → cursor  Enter a note  shift+arrows move  alt+← → length  "
            "ctrl+↑ ↓ velocity  ctrl+U quantize  shift+Tab devices  Esc back"
      : s->keys_on ? "keys play  Z X octave  C V velocity  shift+M keys off  "
                     "Esc arrangement  ? help"
                   : "shift+M keys on  space play  ctrl+B browser  Esc "
                     "arrangement  ? help";
  if (s->typing && s->typing_for != TYPE_VALUE) {
    static const char *const ASK[] = {
        [TYPE_RANGE] = "Range (min .. max)", [TYPE_PRESET] = "Preset name",
        [TYPE_SAVE] = "Save the project in", [TYPE_RENAME] = "Track name",
        [TYPE_MIXER] = "Volume (dB)",        [TYPE_TEMPO] = "Tempo and meter",
        [TYPE_TEMPO_AT] = "Tempo / meter",   [TYPE_DEPTH] = "Depth (%)"};
    const char *ask = ASK[s->typing_for];
    if (s->typing_for == TYPE_MIXER) {
      ask = s->mix_ctl >= DAW_SCREEN_MIX_SEND ? "Send (dB)"
            : s->mix_ctl == DAW_UI_MIXER_PAN  ? "Pan (-1 .. 1)"
                                              : ask;
    }
    char at[64];
    if (s->typing_for == TYPE_TEMPO_AT) {
      int64_t bar, beat, rest;
      daw_tempo_map_bbt(&s->p->tempo, s->tempo_at, &bar, &beat, &rest);
      snprintf(at, sizeof at, "Tempo / meter from bar %lld", (long long)bar);
      ask = at;
    }
    snprintf(
        prompt, sizeof prompt, "%s: %s▏  Enter %s  Esc cancel", ask, s->text_in,
        s->typing_for == TYPE_RANGE || s->typing_for == TYPE_MIXER ||
                s->typing_for == TYPE_TEMPO ||
                s->typing_for == TYPE_TEMPO_AT || s->typing_for == TYPE_DEPTH
            ? "set"
        : s->typing_for == TYPE_RENAME ? "rename"
                                       : "save");
  }
  daw_screen_put_cut(s, c, rows - 1, 1, s->msg[0] ? s->msg : help, cols - 2,
                     s->msg[0] ? &s->warn
                     : (s->typing && s->typing_for != TYPE_VALUE) || s->learning
                         ? &s->accent
                         : &s->dim);
  if (s->picking) {
    daw_screen_picker_view(s, c, rows, cols);
  }
  if (s->in_picking) {
    daw_screen_inputs_view(s, c, rows, cols);
  }
  if (s->ex.on) {
    daw_screen_export_view(s, c, rows, cols);
  }
  daw_screen_freeze_view(s, c, rows, cols);
  if (s->plist_on) {
    daw_screen_params_view(s, c, rows, cols);
  }
  if (s->help) {
    help_view(s, c, rows, cols);
  }
  daw_screen_mod_ghost(s, c);
  daw_screen_menu_view(s, c, rows, cols);
}

static void layout_full(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  self->x = 0;
  self->y = 0;
  self->w = c->cols;
  self->h = c->rows;
}

void daw_screen_select_track(SCREEN *s, int i) {
  if (i < 0 || i >= (int)s->p->n_tracks ||
      (i == s->track && s->p->tracks[i]->id == s->sel_id)) {
    return;
  }
  all_notes_off(s);
  s->track = i;
  s->lane_take = -1;
  s->sel_id = s->p->tracks[i]->id;
  daw_screen_route(s);
  s->focus = -1;
  s->scroll = 0;
  s->typing = 0;
}

static void typed(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  size_t n = strlen(s->text_in);
  if (k->type == CTUI_KEY_ESC) {
    s->typing = 0;
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_PRESET) {
    s->typing = 0;
    daw_screen_save_preset(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_RANGE) {
    daw_screen_range_set(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_SAVE) {
    save_project(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_RENAME) {
    DAW_TRACK *t = daw_screen_track(s);
    s->typing = 0;
    if (t && s->text_in[0] && strcmp(s->text_in, t->name)) {
      daw_screen_edit(s, "Rename track");
      daw_edit_name(s->h, &t->name, s->text_in);
      daw_screen_done(s);
    }
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_DEPTH) {
    daw_screen_depth_typed(s);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_MIXER) {
    daw_screen_mixer_typed(s);
  } else if (k->type == CTUI_KEY_ENTER &&
             (s->typing_for == TYPE_TEMPO || s->typing_for == TYPE_TEMPO_AT)) {
    daw_screen_tempo_typed(s);
  } else if (k->type == CTUI_KEY_ENTER) {
    float v;
    DAW_DEVICE *d;
    const DAW_PARAM_INFO *pi = daw_screen_slot_info(s, s->focus, &d);
    if (d ? daw_screen_param_parse(s, d, s->lo.slot[s->focus].param, s->text_in,
                                   &v)
          : daw_param_parse(pi, s->text_in, &v)) {
      daw_screen_set_param(s, s->focus, v);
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

/* a mixer's mute or solo ("mute") flipped: "Mute", "Unmute" */
void daw_screen_mute(SCREEN *s, DAW_MIXER *m, int solo) {
  int *flag = solo ? &m->solo : &m->mute;
  const char *what = solo ? "solo" : "mute";
  char label[64];
  snprintf(label, sizeof label, "%s%s", *flag ? "Un" : "", what);
  if (!*flag) {
    label[0] = (char)(label[0] - 'a' + 'A');
  }
  daw_screen_edit(s, label);
  daw_edit_touch(s->h, flag, sizeof *flag);
  *flag = !*flag;
  daw_screen_done(s);
  daw_screen_mixer_live(s, m, DAW_SCREEN_LIVE_HEARD);
}

/* the place a key has on a US layout, lower case: what notes go by */
static uint32_t place(const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (k->type != CTUI_KEY_CHAR || k->mods) {
    return 0;
  }
  return k->base ? k->base : k->ch;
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

/* the model changed under the screen: the song again, the selection
 * kept where it still is */
void daw_screen_play(SCREEN *s, int from_cursor) {
  if (from_cursor) {
    daw_engine_locate(s->e, s->cursor); /* Ableton's: from the marker */
  }
  daw_engine_play_count(s->e, daw_screen_record_play(s));
  daw_driver_active(s->d, 1);
  s->active = 1;
}

static void restored(SCREEN *s) {
  s->drag = s->rebuild = 0;
  s->typing = 0;
  s->gesture++;
  all_notes_off(s);
  /* the track selected where it is now, if it's still there */
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    if (s->p->tracks[i]->id == s->sel_id) {
      s->track = (int)i;
    }
  }
  if (s->track >= (int)s->p->n_tracks) {
    s->track = s->p->n_tracks ? (int)s->p->n_tracks - 1 : 0;
  }
  s->anchor = -1;
  s->cd.on = s->nd.on = 0;
  daw_screen_range_clear(s);
  s->fill.on = 0;
  daw_roll_sel_clear(&s->rsel); /* the flags are by position */
  s->sel_id = s->p->n_tracks ? s->p->tracks[s->track]->id : 0;
  daw_screen_route(s);
  s->focus = -1;
  s->n_shown = 0;
  daw_screen_reinstall(s);
  daw_engine_loop(s->e, s->p->looping, s->p->loop[0], s->p->loop[1]);
}

static void undo(SCREEN *s, int redo) {
  const char *what = redo ? daw_history_redo(s->h) : daw_history_undo(s->h);
  if (!what) {
    snprintf(s->msg, sizeof s->msg, "Nothing to %s.", redo ? "redo" : "undo");
    return;
  }
  snprintf(s->msg, sizeof s->msg, "%s: %s", redo ? "Redid" : "Undid", what);
  s->quit_asked = 0;
  restored(s);
}

/* where a typed folder goes: ~ for home; a bare name under
 * ~/Music/ctui-daw */
static void folder_of(const char *typed, char *out, size_t cap) {
  const char *home = getenv("HOME");
  if (typed[0] == '~' && home) {
    snprintf(out, cap, "%s%s", home, typed + 1);
  } else if (!strchr(typed, '/') && home) {
    snprintf(out, cap, "%s/Music/ctui-daw/%s", home, typed);
  } else {
    snprintf(out, cap, "%s", typed);
  }
}

static void save_project(SCREEN *s, const char *folder) {
  char dir[4096], err[512];
  folder_of(folder, dir, sizeof dir);
  if (!dir[0]) {
    snprintf(s->msg, sizeof s->msg, "A project needs a folder.");
    return;
  }
  s->typing = 0;
  daw_screen_loads_wait(s); /* what's read behind, whole first */
  daw_plugins_keep(s->p, daw_engine_plan(s->e), 1); /* their states now */
  if (!daw_project_save(s->p, dir, err, sizeof err)) {
    snprintf(s->msg, sizeof s->msg, "Not saved: %s", err);
    return;
  }
  daw_history_saved(s->h);
  s->quit_asked = 0;
  if (strcmp(dir, s->dir)) {
    snprintf(s->dir, sizeof s->dir, "%s", dir);
    const char *slash = strrchr(dir, '/');
    snprintf(s->title, sizeof s->title, "%.255s", slash ? slash + 1 : dir);
  }
  snprintf(s->msg, sizeof s->msg, "Saved %.600s/project.json", dir);
}

/* the live pool's count worked out as the project plays, from the one
 * it ran on when it was left (p3: the folder's hint; none, one) */
static void live_start(SCREEN *s) {
  if (!s->live) {
    return;
  }
  const unsigned hint =
      s->dir[0] ? daw_live_hint(s->dir, s->quantum, daw_pool_threads(s->live))
                : 0;
  daw_engine_threads(s->e, hint ? hint : 1, 1);
}

/* the project left: the count it ran on, its hint for next time */
static void live_end(SCREEN *s) {
  DAW_ENGINE_STATE st;
  if (s->live && s->dir[0] && daw_engine_state(s->e, &st) && st.threads) {
    daw_live_hint_save(s->dir, s->quantum, st.threads);
  }
}

int daw_screen_open_project(SCREEN *s, DAW_PROJECT *p, const char *title,
                            const char *dir) {
  char err[256];
  DAW_HISTORY *h = daw_history_new(p, UNDO_STEPS);
  DAW_PROJECT **r =
      realloc(s->retired, (s->n_retired + 1) * sizeof *s->retired);
  if (!h || !r) {
    daw_history_free(h);
    daw_project_free(p);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return 0;
  }
  s->retired = r;
  live_end(s);
  all_notes_off(s);
  daw_engine_stop(s->e);
  daw_screen_record_stop(s); /* its take finds no tracks: dropped */
  if (!daw_engine_install(s->e, p, err, sizeof err)) {
    daw_history_free(h);
    daw_project_free(p);
    snprintf(s->msg, sizeof s->msg, "%s", err);
    return 0;
  }
  s->retired[s->n_retired++] = s->p;
  daw_history_free(s->h);
  s->h = h;
  s->p = p;
  daw_screen_reinstall(s); /* again: its inputs patched */
  daw_engine_loop(s->e, p->looping, p->loop[0], p->loop[1]); /* its own */
  snprintf(s->title, sizeof s->title, "%s", title);
  snprintf(s->dir, sizeof s->dir, "%s", dir ? dir : "");
  live_start(s);
  s->quit_asked = 0;
  /* nothing points into the old project any more */
  daw_clip_free(s->board);
  s->board = NULL;
  daw_screen_range_board_free(s);
  daw_screen_range_clear(s);
  s->fill.on = 0;
  s->detail = DETAIL_DEVICES;
  s->roll_clip = NULL;
  daw_roll_sel_free(&s->rsel);
  s->cd.on = s->nd.on = s->drag = s->rebuild = 0;
  s->typing = s->learning = s->picking = s->in_picking = 0;
  s->n_shown = 0;
  s->focus = -1;
  s->focus_dev = 0;
  s->scroll = 0;
  s->track = 0;
  s->lane_take = -1;
  s->anchor = -1;
  s->cursor = 0;
  s->pane = PANE_ARRANGE;
  daw_arr_view_init(&s->view);
  s->view.grid = p->grid_arrange; /* the views' grids, as saved */
  s->roll.time.grid = p->grid_roll;
  s->sel_id = p->n_tracks ? p->tracks[0]->id : 0;
  daw_screen_route(s);
  return 1;
}

/* a .dawproject imported behind (u1f): converted, saved into a folder
 * of its own and loaded on the loader's thread -- the song playing on
 * meanwhile -- then swapped in; Esc cancels it */
typedef struct {
  DAW_JOB job;
  char path[4096], work[4096], cache[4096];
  uint32_t rate;
  char name[256], dir[4096];
  DAW_PROJECT *p; /* the one loaded */
  size_t lines;   /* what didn't come across */
  int saved;
  char err[640];
} IMPORT_JOB;

/* the project an import loaded, swapped in */
static void open_imported(SCREEN *s) {
  DAW_PROJECT *p = s->opened;
  s->opened = NULL;
  if (!p) {
    return;
  }
  daw_plugins_resolve(p, NULL, 0); /* its VST3s, those installed */
  if (daw_screen_open_project(s, p, s->opened_name, s->opened_dir)) {
    if (s->opened_lines) {
      snprintf(s->msg, sizeof s->msg,
               "Imported into %.400s: %zu thing%s didn't come across "
               "(import.txt there)",
               s->opened_dir, s->opened_lines, s->opened_lines == 1 ? "" : "s");
    } else {
      snprintf(s->msg, sizeof s->msg, "Imported into %.500s", s->opened_dir);
    }
  }
}

static void import_run(DAW_JOB *j) {
  IMPORT_JOB *m = (IMPORT_JOB *)j;
  char err[512], *report = NULL;
  DAW_PROJECT *p =
      daw_dawproject_import(m->path, m->rate, m->work, m->cache,
                            DAW_SAMPLE_HEAD, &report, err, sizeof err);
  if (!p) {
    snprintf(m->err, sizeof m->err, "Not imported: %.600s", err);
    return;
  }
  if (atomic_load(&j->cancelled)) {
    daw_project_free(p);
    free(report);
    return;
  }
  /* a new folder named after the file, numbered past those there */
  const char *base = strrchr(m->path, '/');
  base = base ? base + 1 : m->path;
  snprintf(m->name, sizeof m->name, "%.*s",
           (int)(strlen(base) - strlen(".dawproject")), base);
  struct stat st;
  for (int n = 1;; n++) {
    char typed[300];
    if (n == 1) {
      snprintf(typed, sizeof typed, "%s", m->name);
    } else {
      snprintf(typed, sizeof typed, "%s-%d", m->name, n);
    }
    folder_of(typed, m->dir, sizeof m->dir);
    if (stat(m->dir, &st) != 0) {
      break;
    }
  }
  m->saved = daw_project_save(p, m->dir, err, sizeof err);
  daw_project_free(p);
  if (m->saved && report && report[0]) {
    char file[4200];
    snprintf(file, sizeof file, "%s/import.txt", m->dir);
    daw_file_put(file, report, err, sizeof err);
  }
  for (const char *c = report; c && *c; c++) {
    m->lines += *c == '\n';
  }
  free(report);
  if (!m->saved) {
    snprintf(m->err, sizeof m->err, "Not imported: %.600s", err);
    return;
  }
  if (atomic_load(&j->cancelled)) {
    return; /* the folder's there; not opened */
  }
  char warn[1024] = "";
  m->p = daw_project_load(m->dir, DAW_SAMPLE_HEAD, err, sizeof err, warn,
                          sizeof warn);
  if (!m->p) {
    snprintf(m->err, sizeof m->err, "Imported, not opened: %.500s", err);
  }
}

static void import_apply(DAW_JOB *j, void *ui) {
  IMPORT_JOB *m = (IMPORT_JOB *)j;
  SCREEN *s = ui;
  if (!m->p) {
    snprintf(s->msg, sizeof s->msg, "%s", m->err);
    return;
  }
  DAW_PROJECT *p = m->p;
  m->p = NULL;                 /* the screen's, or freed by it */
  daw_project_free(s->opened); /* an earlier one held: this one instead */
  s->opened = p;
  snprintf(s->opened_name, sizeof s->opened_name, "%s", m->name);
  snprintf(s->opened_dir, sizeof s->opened_dir, "%s", m->dir);
  s->opened_lines = m->lines;
  if (!s->in_wait) {
    open_imported(s);
  }
}

static void import_free(DAW_JOB *j) {
  daw_project_free(((IMPORT_JOB *)j)->p);
  free(j);
}

void daw_screen_import(SCREEN *s, const char *path) {
  if (daw_loader_has(s->loader, IMPORT_KEY)) {
    snprintf(s->msg, sizeof s->msg, "Already importing one (Esc stops it).");
    return;
  }
  IMPORT_JOB *m = calloc(1, sizeof(*m));
  if (!m) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  if (!daw_dawproject_work_dir(path, m->work, sizeof m->work) ||
      !daw_clip_cache_dir(m->cache, sizeof m->cache)) {
    free(m);
    snprintf(s->msg, sizeof s->msg, "No cache folder to import into.");
    return;
  }
  snprintf(m->path, sizeof m->path, "%s", path);
  m->rate = s->p->rate;
  m->job.run = import_run;
  m->job.apply = import_apply;
  m->job.free = import_free;
  m->job.key = IMPORT_KEY;
  if (!s->loader) { /* none: at once, as it was */
    import_run(&m->job);
    import_apply(&m->job, s);
    import_free(&m->job);
    return;
  }
  daw_loader_post(s->loader, &m->job);
  const char *base = strrchr(path, '/');
  snprintf(s->msg, sizeof s->msg, "Importing %.500s (Esc stops it)",
           base ? base + 1 : path);
}

/* ctrl+S: into its folder; the first time (or ctrl+shift+S) the folder
 * asked, a name under ~/Music/ctui-daw offered */
static void begin_save(SCREEN *s, int as) {
  if (s->dir[0] && !as) {
    save_project(s, s->dir);
    return;
  }
  const char *home = getenv("HOME");
  if (s->dir[0]) {
    snprintf(s->text_in, sizeof s->text_in, "%.1000s", s->dir);
  } else {
    char name[256];
    snprintf(name, sizeof name, "%s", s->title);
    char *dot = strrchr(name, '.');
    if (dot && dot != name) {
      *dot = '\0'; /* a .utrk's name */
    }
    snprintf(s->text_in, sizeof s->text_in, "%s%s",
             home ? "~/Music/ctui-daw/" : "", name);
  }
  s->typing = 1;
  s->typing_for = TYPE_SAVE;
}

/* q, ctrl+Q: with unsaved changes asked once */
static int quit(SCREEN *s) {
  if (daw_history_dirty(s->h) && !s->quit_asked) {
    s->quit_asked = 1;
    snprintf(s->msg, sizeof s->msg,
             "Unsaved changes: ctrl+S saves, q again quits without.");
    return 1;
  }
  ctui_app_quit();
  return 0;
}

static int on_key(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  CTUI_KEYPRESS_EVENT_DATA *k = ev->event_data;
  s->msg[0] = '\0';
  if (daw_screen_menu_key(s, k)) {
    return 1;
  }
  if (k->type == CTUI_KEY_ESC && daw_loader_has(s->loader, IMPORT_KEY)) {
    daw_loader_cancel(s->loader, IMPORT_KEY); /* u1f */
    snprintf(s->msg, sizeof s->msg, "Import stopped.");
    return 1;
  }
  if (s->help) {
    help_key(s, k);
    return 1;
  }
  if (s->plist_on) {
    daw_screen_params_key(s, k);
    return 1;
  }
  if (s->in_picking) {
    daw_screen_inputs_key(s, k);
    return 1;
  }
  if (s->ex.on) {
    daw_screen_export_key(s, k);
    return 1;
  }
  if (s->fz.f) {
    daw_screen_freeze_key(s, k);
    return 1;
  }
  if (k->type == CTUI_KEY_CHAR && k->ch == 0x05 && (k->mods & CTUI_MOD_SHIFT)) {
    daw_screen_export_open(s); /* ctrl+shift+E: Export Audio */
    return 1;
  }
  if (s->picking) {
    daw_screen_picker_key(s, k);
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
  if (k->type == CTUI_KEY_CHAR && !s->typing && !s->drag) {
    switch (k->ch) {
    case 0x1a: /* ctrl+Z, ctrl+shift+Z */
      undo(s, (k->mods & CTUI_MOD_SHIFT) != 0);
      return 1;
    case 0x19: /* ctrl+Y */
      undo(s, 1);
      return 1;
    case 0x13: /* ctrl+S, ctrl+shift+S */
      begin_save(s, (k->mods & CTUI_MOD_SHIFT) != 0);
      return 1;
    case 0x11: /* ctrl+Q */
      return quit(s);
    default:
      break;
    }
  }
  if (s->br_focus && !s->typing && daw_screen_browser_key(s, k, self->h)) {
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
        s->pending[s->n_pending].off_ms = daw_screen_now_ms() + NOTE_MS;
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
  DAW_TRACK *t = daw_screen_track(s);
  int fine = (k->mods & CTUI_MOD_SHIFT) != 0;
  if (k->type == CTUI_KEY_F6) {
    s->pane = s->pane == PANE_ARRANGE ? PANE_DEVICES : PANE_ARRANGE;
    if (s->pane == PANE_DEVICES && s->focus < 0 && s->detail != DETAIL_CLIP) {
      daw_screen_move_focus(s, 1);
    }
    return 1;
  }
  if (k->type == CTUI_KEY_F9) {
    /* Ableton's arrangement record; shift: the count-in, ctrl: punch,
     * alt: Automation Arm */
    if (k->mods & CTUI_MOD_ALT) {
      daw_screen_auto_arm(s);
    } else if (k->mods & CTUI_MOD_CTRL) {
      daw_screen_punch(s);
    } else if (k->mods & CTUI_MOD_SHIFT) {
      daw_screen_count_next(s);
    } else {
      daw_screen_record(s);
    }
    return 1;
  }
  if (k->type == CTUI_KEY_BACKTAB) {
    /* Ableton's shift+Tab: the clip's notes <-> the devices */
    if (s->detail == DETAIL_CLIP || s->detail == DETAIL_LFO ||
        s->detail == DETAIL_FM) {
      s->detail = DETAIL_DEVICES;
    } else if (daw_screen_clip(s) || s->roll_clip) {
      daw_screen_roll_open(s, daw_screen_clip(s) ? daw_screen_clip(s)
                                                 : s->roll_clip);
      daw_screen_roll_check(s);
    } else {
      snprintf(s->msg, sizeof s->msg, "No clip at the cursor.");
    }
    return 1;
  }
  if (s->pane == PANE_ARRANGE && s->mixer && daw_screen_mixer_key(s, k)) {
    return 1;
  }
  if (s->pane == PANE_ARRANGE && daw_screen_arranger_key(s, k)) {
    return 1;
  }
  /* a frozen track's devices and notes locked (d9e) */
  if (s->pane == PANE_DEVICES && daw_screen_frozen_key(s, k)) {
    return 1;
  }
  if (s->pane == PANE_DEVICES && s->detail == DETAIL_CLIP &&
      daw_screen_roll_key(s, k)) {
    return 1;
  }
  if (s->pane == PANE_DEVICES && s->detail == DETAIL_LFO &&
      daw_screen_lfo_key(s, k)) {
    return 1;
  }
  if (s->pane == PANE_DEVICES && s->detail == DETAIL_FM &&
      daw_screen_fm_key(s, k)) {
    return 1;
  }
  switch (k->type) {
  case CTUI_KEY_TAB:
  case CTUI_KEY_RIGHT:
    daw_screen_move_focus(s, 1);
    return 1;
  case CTUI_KEY_BACKTAB:
  case CTUI_KEY_LEFT:
    daw_screen_move_focus(s, -1);
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    daw_screen_step_focus(s, k->type == CTUI_KEY_UP ? 1 : -1, fine, 0);
    return 1;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    daw_screen_step_focus(s, k->type == CTUI_KEY_PGUP ? 1 : -1, 0, 1);
    return 1;
  case CTUI_KEY_ENTER:
    if (s->focus >= 0 && (s->lo.slot[s->focus].kind == DAW_UI_SLOT_MOD_SRC ||
                          s->lo.slot[s->focus].kind == DAW_UI_SLOT_MOD_DST)) {
      daw_screen_menu_key_open(s); /* a matrix row's list */
    } else {
      daw_screen_begin_typing(s);
    }
    return 1;
  case CTUI_KEY_F10:
    if (k->mods & CTUI_MOD_SHIFT) {
      daw_screen_menu_key_open(s); /* the focused knob's menu */
      return 1;
    }
    return 0;
  case CTUI_KEY_DELETE:
    if (s->learning) {
      daw_screen_learn_forget(s);
    } else if (k->mods & CTUI_MOD_CTRL) {
      daw_screen_rack_return_delete(s);
    } else if (s->focus >= 0) {
      daw_screen_set_param(s, s->focus,
                           daw_screen_slot_info(s, s->focus, NULL)->def);
    }
    return 1;
  case CTUI_KEY_ESC:
    if (s->learning) {
      s->learning = 0;
      return 1;
    }
    s->focus = -1; /* the knob let go */
    s->pane = PANE_ARRANGE; /* back to the Arrangement */
    return 1;
  case CTUI_KEY_CHAR:
    break;
  default:
    return 0;
  }
  if (k->ch == 0x14 && (k->mods & CTUI_MOD_ALT)) {
    daw_screen_rack_return_new(s); /* ctrl+alt+T: a drum rack's return */
    return 1;
  }
  switch (k->ch) {
  case ' ':
    if (s->st.playing) {
      daw_engine_stop(s->e);
      daw_screen_record_stop(s);
    } else {
      daw_screen_play(s, !fine); /* shift: on from where it stopped */
    }
    return 1;
  case 'T': /* the tempo and meter, typed */
    daw_screen_tempo_prompt(s, -1);
    return 1;
  case 'M':
    s->keys_on = !s->keys_on;
    if (!s->keys_on) {
      all_notes_off(s);
    }
    daw_screen_activity(s);
    return 1;
  case '[':
  case ']':
    s->anchor = -1;
    daw_screen_select_track(
        s, daw_arr_step_track(s->p, s->track, k->ch == '[' ? -1 : 1));
    s->reveal = 1;
    return 1;
  default:
    break;
  }
  if (s->keys_on) {
    return 0; /* the letters are notes then */
  }
  switch (k->ch) {
  case 'R':
    daw_screen_auto_reenable(s); /* Ableton's Re-Enable Automation */
    return 1;
  case 'q':
    return quit(s);
  case 'o':
    daw_engine_metronome(s->e, !s->st.metronome);
    return 1;
  case 'b':
  case 'a':
  case 'c':
  case 'x':
  case 'k':
  case 'K':
  case 'g':
  case 'l':
  case 'r':
  case 'w':
  case 'e':
  case '1':
  case '2':
  case '3':
  case '4':
  case '5':
  case '6':
  case '7':
  case '8':
    if (s->detail == DETAIL_CLIP) {
      snprintf(s->msg, sizeof s->msg, "shift+Tab shows the devices first.");
      return 1;
    }
    break;
  default:
    break;
  }
  switch (k->ch) {
  case 'b':
    if (s->focus >= 0) {
      DAW_DEVICE *d;
      daw_screen_slot_info(s, s->focus, &d);
      if (d) {
        daw_screen_bypass(s, d);
      }
    }
    return 1;
  case 'a':
    daw_screen_open_picker(s);
    return 1;
  case 'c': /* a plugin's parameters (Ableton's Configure) */
    daw_screen_params_open(s, daw_screen_params_target(s));
    return 1;
  case 'C': /* a plugin started again: crashed, hung */
    daw_screen_plugin_restart(s, daw_screen_params_target(s));
    return 1;
  case 'x':
    daw_screen_remove_focused(s);
    return 1;
  case 'k':
  case 'K':
    daw_screen_route_next(s, k->ch == 'K');
    return 1;
  case 'g':
    daw_screen_group_focused(s);
    return 1;
  case 'l':
    daw_screen_learn_toggle(s);
    return 1;
  case 'r':
    daw_screen_begin_range(s);
    return 1;
  case 'w':
    daw_screen_begin_preset(s);
    return 1;
  case 'e': /* a plugin's own editor, FM's view, else an LFO's */
    if (daw_screen_focused(s) && daw_screen_focused(s)->type->plugin) {
      daw_screen_plugin_editor(s, daw_screen_focused(s));
    } else if (daw_ui_fm_is(daw_screen_focused(s))) {
      daw_screen_fm_open_focused(s);
    } else {
      daw_screen_lfo_open_focused(s);
    }
    return 1;
  case '1':
  case '2':
  case '3':
  case '4':
  case '5':
  case '6':
  case '7':
  case '8':
    daw_screen_macro_key(s, (uint32_t)(k->ch - '1'));
    return 1;
  case 'm':
    if (t) {
      daw_screen_mute(s, &t->chain.mixer, 0);
    }
    return 1;
  case 's':
    if (t) {
      daw_screen_mute(s, &t->chain.mixer, 1);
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

/* a press or the wheel on a frozen track's devices or notes (d9e):
 * stopped, said why -- its own mixer's panel still answers */
static int frozen_area(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                       int col) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || !t->frozen ||
      (m->action != CTUI_MOUSE_PRESS && m->action != CTUI_MOUSE_SCROLL_UP &&
       m->action != CTUI_MOUSE_SCROLL_DOWN)) {
    return 0;
  }
  if (s->detail == DETAIL_DEVICES) {
    const DAW_UI_HIT hit =
        daw_ui_hit(&s->lo, r - s->area_row, col - s->area_col + s->scroll);
    if (hit.panel >= 0 && !s->lo.panel[hit.panel].dev &&
        s->lo.panel[hit.panel].mixer == &t->chain.mixer) {
      return 0;
    }
  }
  return daw_screen_frozen(s, t);
}

static int on_mouse(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  CTUI_MOUSE_EVENT_DATA *m = ev->event_data;
  if (daw_screen_menu_mouse(s, m)) {
    return 1;
  }
  if (s->td.on) {
    return daw_screen_tempo_drag(s, m);
  }
  if (s->mdrag.on) {
    return daw_screen_mod_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->lfo.drag) {
    return daw_screen_lfo_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->fm.drag) {
    return daw_screen_fm_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->md.on) {
    return daw_screen_mixer_drag(s, m);
  }
  if (s->drag) {
    if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
      daw_screen_drag_to(s, m);
      return 1;
    }
    if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
      s->drag = 0;
      s->drag_depth = 0;
      s->gesture++;
      ctui_pointer_shape("default");
      if (s->rebuild) {
        s->rebuild = 0;
        daw_screen_reinstall(s);
      }
      return 1;
    }
  }
  if (m->action == CTUI_MOUSE_PRESS && (s->ad.on || s->tl.on)) {
    s->ad.on = s->tl.on = 0; /* its release never came: the edit ends */
    daw_screen_done(s);
  }
  if (m->action == CTUI_MOUSE_PRESS &&
      (s->cd.on || s->sep_drag || s->nd.on || s->vd.on || s->rs.drag)) {
    /* its release never came */
    s->cd.on = s->sep_drag = s->nd.on = s->vd.on = 0;
    s->rs.on = s->rs.drag && s->rs.moved;
    s->rs.drag = 0;
  }
  if (s->nd.on) {
    return daw_screen_roll_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->vd.on) {
    return daw_screen_roll_vel_drag(s, m, m->row - self->y);
  }
  if (s->cv_mdrag) {
    return daw_screen_clip_mdrag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->cd.on) {
    return daw_screen_arranger_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->rs.drag) {
    return daw_screen_range_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->ad.on) {
    return daw_screen_auto_drag(s, m, m->row - self->y);
  }
  if (s->tl.on) {
    return daw_screen_tempo_lane_drag(s, m);
  }
  if (s->sep_drag) {
    if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
      /* the line follows the pointer: the devices below it */
      s->chain_h = self->h - 1 - PIANO_H - (m->row - self->y + 1);
      s->chain_h = s->chain_h < 0 ? 0 : s->chain_h;
    } else if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
      s->sep_drag = 0;
      ctui_pointer_shape("default");
    }
    return 1;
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
  if (s->plist_on &&
      daw_screen_params_mouse(s, m, m->row - self->y, m->col - self->x, self->h,
                              self->w)) {
    return 1;
  }
  if (s->in_picking) {
    daw_screen_inputs_mouse(s, m, m->row - self->y, m->col - self->x, self->h,
                            self->w);
    return 1;
  }
  if (s->ex.on || s->fz.f) {
    return 1; /* the export's or the freeze's keys only */
  }
  if (s->picking) {
    daw_screen_picker_mouse(s, m, self->h, self->w);
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS) {
    s->typing = 0; /* a click anywhere ends a prompt (it named a target) */
  }
  int r = m->row - self->y, col = m->col - self->x;
  /* the browser: the wheel moves its cursor, a click picks an entry, a
   * second on it opens or loads it */
  if (s->br_on && col < BROWSER_W && r >= 2) { /* under the transport */
    int n = daw_screen_browser_rows(self->h);
    if (m->action == CTUI_MOUSE_SCROLL_UP ||
        m->action == CTUI_MOUSE_SCROLL_DOWN) {
      daw_browser_move(&s->br, m->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3, n);
      return 1;
    }
    if (m->action == CTUI_MOUSE_PRESS && m->button == 0 && r >= 3 &&
        r < 3 + n) {
      int at = s->br.scroll + r - 3;
      long long t = daw_screen_now_ms();
      s->br_focus = 1;
      if (at < (int)s->br.n) {
        int again = at == s->br.cursor && t - s->click_ms < DOUBLE_MS;
        daw_browser_move(&s->br, at - s->br.cursor, n);
        s->click_ms = again ? 0 : t;
        s->click_slot = -1;
        char path[4096];
        if (again && daw_browser_enter(&s->br, path, sizeof path) == 0) {
          daw_screen_load_path(s, path, 0);
        }
      }
      return 1;
    }
    return m->action == CTUI_MOUSE_PRESS;
  }
  if (r >= s->ruler_row && r < s->sep_row && col >= daw_screen_left(s)) {
    s->msg[0] = '\0';
    return s->mixer ? daw_screen_mixer_mouse(s, m, r, col)
                    : daw_screen_arranger_mouse(s, m, r, col);
  }
  if (r == s->sep_row && m->action == CTUI_MOUSE_PRESS && m->button == 0) {
    s->sep_drag = 1;
    ctui_pointer_shape("ns-resize");
    return 1;
  }
  if (r >= s->area_row && r < s->area_row + s->area_h &&
      col >= s->area_col && col < s->area_col + s->area_w &&
      frozen_area(s, m, r, col)) {
    return 1; /* a frozen track's devices and notes locked (d9e) */
  }
  if (s->detail == DETAIL_LFO && r >= s->area_row &&
      r < s->area_row + s->area_h && col >= s->area_col &&
      col < s->area_col + s->area_w) {
    s->msg[0] = '\0';
    return daw_screen_lfo_mouse(s, m, r, col);
  }
  if (s->detail == DETAIL_FM && r >= s->area_row &&
      r < s->area_row + s->area_h && col >= s->area_col &&
      col < s->area_col + s->area_w) {
    s->msg[0] = '\0';
    return daw_screen_fm_mouse(s, m, r, col);
  }
  if (s->detail == DETAIL_CLIP && r >= s->area_row &&
      r < s->area_row + s->area_h && col >= s->area_col &&
      col < s->area_col + s->area_w) {
    s->msg[0] = '\0';
    return daw_screen_roll_mouse(s, m, r, col);
  }
  const int acol = col;
  if (r == 0 && daw_screen_transport_mouse(s, m, acol)) {
    s->msg[0] = '\0';
    return 1;
  }
  int ar = r - s->area_row, ac = acol - s->area_col + s->scroll;
  int in_area = ar >= 0 && ar < s->area_h && acol >= s->area_col &&
                acol < s->area_col + s->area_w;
  DAW_UI_HIT hit = in_area ? daw_ui_hit(&s->lo, ar, ac)
                           : (DAW_UI_HIT){DAW_UI_HIT_NONE, -1, -1};
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    int dir = m->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;
    if (hit.kind == DAW_UI_HIT_SLOT && hit.index == s->focus) {
      /* only the knob focused (a click): passing over the others the
       * wheel scrolls on */
      daw_screen_step_focus(s, dir, (m->mods & CTUI_MOD_SHIFT) != 0, 0);
      return 1;
    }
    if (in_area) {
      s->scroll -= dir * 4;
      s->scroll = s->scroll < 0 ? 0 : s->scroll;
      return 1;
    }
    return 0;
  }
  if (m->action == CTUI_MOUSE_PRESS && m->button == 2 &&
      (hit.kind == DAW_UI_HIT_MODULATOR || hit.kind == DAW_UI_HIT_MOD_ADD)) {
    s->msg[0] = '\0';
    s->pane = PANE_DEVICES; /* a rack's modulator's menu (d13b) */
    daw_screen_rack_mod_menu(s, hit.panel, hit.index,
                             hit.kind == DAW_UI_HIT_MOD_ADD, m->row, m->col);
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS && m->button == 2 &&
      hit.kind == DAW_UI_HIT_SLOT) {
    s->msg[0] = '\0';
    s->pane = PANE_DEVICES;
    daw_screen_menu_open(s, hit.index, m->row, m->col); /* a right click */
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS && m->button == 2 && in_area &&
      s->detail == DETAIL_DEVICES) {
    /* a panel's menu (a mixer's: the chain's), or the empty part's */
    s->msg[0] = '\0';
    s->pane = PANE_DEVICES;
    daw_screen_device_menu(
        s, hit.panel >= 0 ? s->lo.panel[hit.panel].dev : NULL, m->row, m->col);
    return 1;
  }
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0) {
    return 0;
  }
  s->msg[0] = '\0';
  s->typing = 0;
  /* the transport bar's ▶, ● and ♩ */
  if (r == 0 && acol >= 1 && acol <= 2) {
    if (s->st.playing) {
      daw_engine_stop(s->e);
      daw_screen_record_stop(s);
    } else {
      daw_screen_play(s, 1);
    }
    return 1;
  }
  if (r == 0 && acol >= 3 && acol <= 4) {
    daw_screen_record(s);
    return 1;
  }
  if (r == 0 && acol >= 5 && acol <= 6) {
    daw_engine_metronome(s->e, !s->st.metronome);
    return 1;
  }
  /* the bar's ∿ (Automation Arm) and ↺, each there only when lit */
  const int arm_col = 7, back_col = s->auto_arm ? 9 : 7;
  if (r == 0 && s->auto_arm && acol >= arm_col && acol <= arm_col + 1) {
    daw_screen_auto_arm(s);
    return 1;
  }
  if (r == 0 && acol >= back_col && acol <= back_col + 1 &&
      daw_screen_auto_any_off(s)) {
    daw_screen_auto_reenable(s);
    return 1;
  }
  if (in_area) {
    s->pane = PANE_DEVICES;
    const long long now = daw_screen_now_ms();
    if (hit.kind == DAW_UI_HIT_PLUS ||
        (hit.kind == DAW_UI_HIT_NONE && s->click_slot == -7 &&
         now - s->click_ms < DOUBLE_MS)) {
      s->click_ms = 0;
      daw_screen_add_menu(s, m->row, m->col); /* the +, a double click */
      return 1;
    }
    if (hit.kind == DAW_UI_HIT_NONE) {
      s->click_slot = -7;
      s->click_ms = now;
    }
    if (hit.kind == DAW_UI_HIT_NONE || hit.kind == DAW_UI_HIT_PANEL) {
      s->focus = -1; /* off the knobs: none focused */
    }
  }
  if (hit.kind == DAW_UI_HIT_TITLE || hit.kind == DAW_UI_HIT_GROUP) {
    DAW_DEVICE *d = s->lo.panel[hit.panel].dev;
    const DAW_UI_PANEL *pp = &s->lo.panel[hit.panel];
    if (hit.kind == DAW_UI_HIT_TITLE && d->type->plugin && !pp->folded) {
      char st[96];
      const DAW_PLUGIN_STATUS ps =
          daw_screen_plugin_status(s, d, st, sizeof st);
      if (ps == DAW_PLUGIN_FAILED || ps == DAW_PLUGIN_CRASHED) {
        daw_screen_plugin_restart(s, d); /* its top edge: "crashed" */
        return 1;
      }
      if (ps == DAW_PLUGIN_RUNNING && ac >= pp->col + pp->w - 4 &&
          ac <= pp->col + pp->w - 2) {
        daw_screen_plugin_editor(s, d); /* its ⧉ */
        return 1;
      }
    }
    /* a double click on the title, or on a group's name: folded (d10a) */
    const int code = hit.kind == DAW_UI_HIT_TITLE ? -8 : -9;
    const long long now = daw_screen_now_ms();
    if (s->click_slot == code && s->click_dev == d->id &&
        s->click_group == hit.index && now - s->click_ms < DOUBLE_MS) {
      s->click_ms = 0;
      daw_screen_fold(s, d, hit.kind == DAW_UI_HIT_TITLE ? -1 : hit.index);
      return 1;
    }
    s->click_slot = code;
    s->click_dev = d->id;
    s->click_group = hit.index;
    s->click_ms = now;
    return 1;
  }
  if (hit.kind == DAW_UI_HIT_PANEL && hit.panel >= 0 &&
      s->lo.panel[hit.panel].dev && s->lo.panel[hit.panel].dev->type->plugin) {
    /* a plugin's panel, off its knobs: its parameters */
    daw_screen_params_open(s, s->lo.panel[hit.panel].dev);
    return 1;
  }
  switch (hit.kind) {
  case DAW_UI_HIT_SLOT: {
    long long t = daw_screen_now_ms();
    DAW_DEVICE *d;
    const DAW_PARAM_INFO *pi = daw_screen_slot_info(s, hit.index, &d);
    s->focus = hit.index;
    const DAW_UI_SLOT *sl = &s->lo.slot[hit.index];
    if (sl->kind == DAW_UI_SLOT_MOD_SRC || sl->kind == DAW_UI_SLOT_MOD_DST) {
      /* a matrix row's source or target: picked from its list */
      int sr, sc;
      if (!daw_screen_area_cell(s, sl->row, sl->col, &sr, &sc)) {
        sr = m->row;
        sc = m->col;
      }
      daw_screen_menu_open(s, hit.index, sr + 1, sc);
      return 1;
    }
    if ((m->mods & CTUI_MOD_ALT) && daw_screen_depth_drag_start(s, m)) {
      return 1; /* a route's depth (d13b) */
    }
    if (hit.index == s->click_slot && t - s->click_ms < DOUBLE_MS) {
      daw_screen_set_param(s, hit.index,
                           pi->def); /* a double click: the default */
      s->click_ms = 0;
      return 1;
    }
    s->click_ms = t;
    s->click_slot = hit.index;
    if (pi->scale == DAW_SCALE_TOGGLE) {
      daw_screen_set_param(s, hit.index,
                           daw_screen_slot_value(s, hit.index) >= 0.5f ? 0.0f
                                                                       : 1.0f);
      return 1;
    }
    s->drag = 1;
    s->gesture++; /* a drag of its own: one undo */
    s->drag_slot = hit.index;
    s->drag_px = m->py >= 0;
    s->drag_y0 = s->drag_px ? m->py : m->row;
    s->drag_across = sl->kind == DAW_UI_SLOT_MOD_AMT;
    s->drag_x0 = s->drag_px ? m->px : m->col;
    s->drag_fine = (m->mods & CTUI_MOD_SHIFT) != 0;
    s->drag_norm0 = daw_param_to_norm(pi, daw_screen_slot_value(s, hit.index));
    ctui_pointer_shape(s->drag_across ? "ew-resize" : "ns-resize");
    return 1;
  }
  case DAW_UI_HIT_POWER:
    daw_screen_bypass(s, s->lo.panel[hit.panel].dev);
    return 1;
  case DAW_UI_HIT_SOURCE:
    daw_screen_mod_drag_start(s, hit.panel, hit.index, r, col);
    return 1;
  case DAW_UI_HIT_MODULATOR: /* a rack's (d13b): dragged, or its menu */
    daw_screen_mod_drag_start(s, hit.panel, -1 - hit.index, r, col);
    return 1;
  case DAW_UI_HIT_MOD_ADD:
    daw_screen_rack_mod_menu(s, hit.panel, hit.index, 1, r + 1, col);
    return 1;
  case DAW_UI_HIT_PICTURE:
    daw_screen_picture_open(s, hit.panel, hit.index);
    return 1;
  case DAW_UI_HIT_CHAIN:
    daw_screen_show_chain(s, s->lo.panel[hit.panel].dev, hit.index);
    s->focus = -1;
    return 1;
  case DAW_UI_HIT_MUTE:
    daw_screen_mute(s, &s->lo.panel[hit.panel].dev->chains[hit.index]->mixer,
                    0);
    return 1;
  case DAW_UI_HIT_SOLO:
    daw_screen_mute(s, &s->lo.panel[hit.panel].dev->chains[hit.index]->mixer,
                    1);
    return 1;
  case DAW_UI_HIT_RETURN_PRE: {
    DAW_CHAIN *ch = s->lo.panel[hit.panel].dev->returns[hit.index];
    daw_screen_edit(s, ch->pre ? "Sends post fader" : "Sends pre fader");
    daw_edit_touch(s->h, &ch->pre, sizeof ch->pre);
    ch->pre = !ch->pre;
    daw_screen_done(s);
    daw_screen_reinstall(s);
    return 1;
  }
  case DAW_UI_HIT_RETURN: {
    DAW_DEVICE *rack = s->lo.panel[hit.panel].dev;
    daw_screen_show_chain(s, rack, (int)rack->n_chains + hit.index);
    s->focus = -1;
    return 1;
  }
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
    daw_screen_show_chain(s, rack, k);
    s->focus = -1;
    if (hit.index <= 127) {
      daw_screen_preview(s, (uint8_t)hit.index);
    }
    return 1;
  }
  default:
    return 0;
  }
}

void daw_screen_loads_wait(SCREEN *s) {
  /* not for an import: it's another project (held if it comes) */
  s->in_wait = 1;
  while (daw_loader_pending(s->loader, NULL) >
         (size_t)daw_loader_has(s->loader, IMPORT_KEY)) {
    struct pollfd fd = {daw_loader_fd(s->loader), POLLIN, 0};
    if (poll(&fd, 1, 100) == 1) {
      daw_loader_collect(s->loader, s);
    }
  }
  s->in_wait = 0;
}

/* a job the loader finished: its result into the model (u1) */
static int on_loaded(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  (void)ev;
  daw_loader_collect(s->loader, s);
  return 1;
}

static int on_tick(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  (void)ev;
  open_imported(s); /* one held through a save's wait (u1f) */
  /* the scan behind finished: its types in -- not while a project's
   * loaded behind, which looks them up (u1f) */
  if (!daw_loader_has(s->loader, IMPORT_KEY) && daw_plugins_poll()) {
    daw_screen_plugins(s);
  }
  daw_screen_plugin_events(s);
  /* plugins loading behind (u1d): those up now adopted (their values
   * into the model) */
  const DAW_DEVICE *up;
  int loading, failed;
  const DAW_PLAN *plan = daw_engine_plan(s->e);
  if (daw_plugins_settle(s->p, plan, &up, &loading, &failed)) {
    daw_plugins_adopt(s->p, plan);
    char title[128];
    snprintf(s->msg, sizeof s->msg, "%s: %u parameters%s",
             daw_device_title(up, title, sizeof title), up->type->n_params,
             loading ? ", others still loading" : "");
  } else if (failed) {
    snprintf(s->msg, sizeof s->msg, "%s", daw_plugins_error(0));
  }
  daw_engine_collect(s->e);
  /* a device's latency moved while it played (d9c): the plan's delays
   * made again for it */
  if (daw_plan_latency_moved(daw_engine_plan(s->e))) {
    daw_screen_reinstall(s);
  }
  daw_engine_state(s->e, &s->st);
  long long t = daw_screen_now_ms();
  DAW_MIDI_EVENT seen[64];
  size_t n;
  while ((n = daw_engine_midi_seen(s->e, seen, 64)) > 0) {
    for (size_t i = 0; i < n; i++) {
      const DAW_MIDI_EVENT *ev = &seen[i];
      /* what the realtime side's learned controllers did, in the model;
       * then, learning, the focused knob takes it */
      daw_ui_learned(s->p, ev, daw_screen_auto_learned, s);
      if (s->learning && !s->typing) {
        daw_screen_learn_event(s, ev);
      }
      s->midi_seen_ms = t;
      if (ev->kind == DAW_MIDI_NOTE_ON || ev->kind == DAW_MIDI_NOTE_OFF) {
        s->midi_held[ev->data1 & 0x7f] = ev->kind == DAW_MIDI_NOTE_ON;
        if (!s->learning) {
          daw_screen_step_note(s, ev->kind == DAW_MIDI_NOTE_ON,
                               ev->data1 & 0x7f, ev->value);
        }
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
  daw_screen_auto_tick(s);
  daw_screen_export_tick(s);
  daw_screen_freeze_tick(s);
  if (t - s->midi_names_ms >= 1000) {
    daw_driver_midi_inputs(s->d, s->midi_names, sizeof s->midi_names);
    s->midi_names_ms = t;
    daw_screen_sources(s);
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
  daw_screen_takes(s);
  daw_screen_activity(s);
  return 1;
}

static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *c) {
  DAW_ENGINE *e = user;
  daw_engine_report(e, c->load, c->xruns);
  daw_engine_midi(e, c->midi, c->n_midi);
  daw_engine_input(e, c->in, DAW_DRIVER_INPUTS);
  daw_engine_process(e, out, frames);
}

_Static_assert(DAW_DRIVER_INPUTS == DAW_ENGINE_INPUTS &&
                   DAW_ENGINE_INPUTS == DAW_PLAN_INPUTS &&
                   DAW_PLAN_INPUTS == DAW_UI_INPUT_SLOTS,
               "one count of input slots from the driver to the screen");

/* after the engine (its instances let their slots go): the reader
 * stopped, the slots, the browser freed -- before the project (the
 * reader reads its samples' files) */
static void run_end(SCREEN *s) {
  daw_loader_free(s->loader); /* what's still loading dropped */
  daw_project_free(s->opened);
  daw_recorder_free(s->recorder); /* what's in flight kept on disk */
  daw_streamer_free(s->streamer);
  daw_streams_free(s->streams);
  daw_pool_free(s->pool); /* no render on it any more */
  daw_pool_free(s->live); /* the engine's gone */
  daw_browser_free(&s->br);
  free(s->plugin_info);
}

int daw_screen_run(DAW_PROJECT *p, const char *title, const char *dir,
                   const char *driver, uint32_t quantum) {
  static SCREEN s;
  memset(&s, 0, sizeof s);
  s.cv_marker = -1; /* no warp marker picked */
  s.p = p;
  snprintf(s.title, sizeof s.title, "%s", title);
  snprintf(s.dir, sizeof s.dir, "%s", dir ? dir : "");
  s.h = daw_history_new(p, UNDO_STEPS);
  if (!s.h) {
    fprintf(stderr, "ctui-daw: out of memory\n");
    daw_project_free(p);
    return 1;
  }
  s.focus = -1;
  s.click_slot = -1;
  s.anchor = -1;
  s.chain_h = -1;
  s.follow = 1;
  daw_arr_view_init(&s.view);
  s.view.grid = s.p->grid_arrange;
  s.roll.time.grid = s.p->grid_roll;
  daw_keys_init(&s.keys);
  s.keys_on = 1;
  s.help_n = daw_help_lines(s.help_lines, DAW_HELP_MAX);
  s.pad_note = -1;
  daw_browser_init(&s.br);
  daw_screen_browser_places(&s.br);
  char presets[2048];
  if (daw_preset_dir(presets, sizeof presets)) {
    daw_browser_add_place(&s.br, "Presets", presets); /* once there's one */
  }
  if (daw_preset_factory_dir(presets, sizeof presets)) {
    daw_browser_add_place(&s.br, "Factory", presets);
  }
  char err[256];
  /* impulse responses: the factory set written the first time (d12) */
  if (daw_impulses_dir(presets, sizeof presets)) {
    if (daw_impulses_make(presets, err, sizeof err) < 0) {
      snprintf(s.msg, sizeof s.msg, "Impulses: %s", err);
    }
    daw_browser_add_place(&s.br, "Impulses", presets);
  }
  s.e = daw_engine_new(p->rate);
  /* streaming: the slots, the reader's thread (samples past their heads) */
  s.streams = daw_streams_new();
  s.streamer = s.streams ? daw_streamer_new(s.streams) : NULL;
  s.recorder = daw_recorder_new();
  if (s.recorder && !daw_recorder_start(s.recorder)) {
    daw_recorder_free(s.recorder);
    s.recorder = NULL;
  }
  s.loader = daw_loader_new();
  s.rec_offset_ms = daw_screen_config_number("record_offset_ms", 0.0);
  const unsigned threads =
      daw_cpu_threads((int)daw_screen_config_number("threads", 0.0));
  s.pool = threads > 1 ? daw_pool_new(threads) : NULL;
  if (s.streamer && daw_streamer_start(s.streamer)) {
    s.host.streams = s.streams;
  }
  daw_plugins_bridge(&s.host, 0); /* plugins live: within a block's time */
  if (s.e) {
    daw_engine_set_host(s.e, &s.host);
  }
  /* what's new or changed since the cache: scanned behind */
  daw_plugins_rescan();
  daw_screen_plugins(&s);
  if (!s.e || !daw_engine_install(s.e, p, err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s\n", s.e ? err : "out of memory");
    daw_engine_free(s.e);
    run_end(&s);
    daw_history_free(s.h);
    daw_project_free(p);
    return 1;
  }
  daw_engine_loop(s.e, p->looping, p->loop[0], p->loop[1]); /* as saved */
  s.lane_take = -1;
  if (p->n_tracks) {
    s.sel_id = p->tracks[0]->id;
    daw_screen_route(&s);
  }
  s.quantum = quantum;
  DAW_DRIVER_CONFIG cfg = {"ctui-daw", p->rate, quantum, on_cycle, s.e, 1};
  s.d = daw_driver_open(driver, &cfg, err, sizeof err);
  if (!s.d) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_engine_free(s.e);
    run_end(&s);
    daw_history_free(s.h);
    daw_project_free(p);
    return 1;
  }
  /* the songs' ops on threads from the next install (p3) */
  s.live = daw_driver_pool(s.d, threads, NULL);
  daw_engine_set_pool(s.e, s.live);
  live_start(&s);
  daw_screen_sources(&s);
  daw_screen_reinstall(&s); /* the tracks' inputs patched, on the pool */
  CTUI_GFX_MODE gfx = CTUI_GFX_TRUECOLOR;
  if (ctui_init(E_WRN | E_ERR, &gfx) != 0) {
    daw_driver_close(s.d);
    daw_engine_free(s.e);
    run_end(&s);
    daw_history_free(s.h);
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
    daw_history_free(s.h);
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
  if (s.loader) {
    ctui_io_watch(daw_loader_fd(s.loader), CTUI_IO_READ, &s.w, on_loaded);
  }
  ctui_mouse_enable(CTUI_MOUSE_TRACK_DRAG);
  ctui_mouse_pixels_enable();
  ctui_kitty_keys_enable_events();
  daw_screen_activity(&s);
  ctui_app_run(&s.app, screen, 0);

  live_end(&s);
  all_notes_off(&s);
  daw_clip_free(s.board);
  daw_screen_range_board_free(&s);
  daw_roll_sel_free(&s.rsel);
  ctui_app_free(&s.app);
  ctui_screen_free(screen);
  ctui_shutdown();
  daw_driver_close(s.d);
  daw_engine_free(s.e);
  run_end(&s);
  daw_history_free(s.h);
  daw_project_free(s.p);
  for (size_t i = 0; i < s.n_retired; i++) {
    daw_project_free(s.retired[i]);
  }
  free(s.retired);
  return 0;
}
