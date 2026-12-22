#define _POSIX_C_SOURCE 200809L
#include "import/files.h"
#include "io/cpu.h"
#include "io/livehint.h"
#include "screen.h"
#include "screen_internal.h"
#include <sys/stat.h>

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
  /* the project's name, a dot while it has unsaved changes (in a frame
   * of our own the header bar says it) */
  if (s->framed) {
    return;
  }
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
  if (ch < 0) { /* three rows of knobs when there's room, else two, one;
                 * a row under them for the scrollbar */
    ch = total >= 15 + 8 ? 15 : (total >= 11 + 6 ? 11 : total - 5);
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
  /* the last column the lanes' scrollbar's */
  s->tl_w = cols - s->tl_col - 1 < 0 ? 0 : cols - s->tl_col - 1;
  s->sep_row = 2 + arr;
  s->area_row = s->sep_row + 1;
  s->area_col = x + 1;
  s->area_w = cols - s->area_col - 1;
  s->area_h = ch;
  s->area_w = s->area_w < 0 ? 0 : s->area_w;
  daw_screen_arranger_layout(s);
  daw_screen_roll_check(s);
  int knob_rows = (s->area_h - 3) / DAW_UI_SLOT_H; /* the scrollbar's row */
  knob_rows = knob_rows < 1 ? 1 : (knob_rows > 3 ? 3 : knob_rows);
  DAW_TRACK *t = daw_screen_track(s);
  /* the focused knob's device and parameter: still it if the panel's
   * slots moved (a band display's bands fewer, its handles with them) */
  uint32_t was_dev = 0, was_param = 0;
  if (s->focus >= 0 && s->focus < s->lo.n_slots) {
    const DAW_UI_SLOT *sl = &s->lo.slot[s->focus];
    DAW_DEVICE *d = s->lo.panel[sl->panel].dev;
    was_dev = d && daw_ui_slot_knob(sl) ? d->id : 0;
    was_param = sl->param;
    /* a band's handle focused: its band's knobs the ones shown */
    const int band = d && sl->kind == DAW_UI_SLOT_HANDLE
                         ? daw_ui_bands_band_of(d, sl->param)
                         : -1;
    d = band >= 0 && daw_ui_bands_selected(d) >= 0 ? d : NULL;
    if (d) {
      d->band = band;
    }
  }
  if (t) {
    /* its sends (d5b): to the returns it reaches (a return's to those
     * after it, one into a group from inside it) */
    uint32_t sends = 0;
    for (int k = 0; k < daw_project_returns(s->p); k++) {
      sends |= (uint32_t)daw_send_reaches(s->p, s->track, k) << k;
    }
    daw_ui_layout(&s->lo, &t->chain, knob_rows, daw_screen_shown_chain, s, 1,
                  sends);
  } else {
    s->lo.n_panels = s->lo.n_slots = 0;
    s->lo.w = s->lo.h = 0;
    s->lo.plus_col = -1;
  }
  if (was_dev && !s->focus_dev) {
    for (int i = 0; i < s->lo.n_slots; i++) {
      const DAW_UI_SLOT *sl = &s->lo.slot[i];
      const DAW_DEVICE *d = s->lo.panel[sl->panel].dev;
      if (d && d->id == was_dev && sl->param == was_param &&
          daw_ui_slot_knob(sl)) {
        s->focus = i;
        break;
      }
    }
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
  /* the device selected without a knob: until a knob's focused or it's
   * gone from here; in view when it moved */
  const int sel =
      s->focus < 0 && s->dev_sel
          ? daw_ui_panel_of(&s->lo, daw_project_device(s->p, s->dev_sel))
          : -1;
  s->dev_sel = sel >= 0 ? s->dev_sel : 0;
  if (sel >= 0 && s->lo.panel[sel].col != s->dev_sel_col) {
    const DAW_UI_PANEL *p = &s->lo.panel[sel];
    s->dev_sel_col = p->col;
    if (p->col + p->w > s->scroll + s->area_w) {
      s->scroll = p->col + p->w + 1 - s->area_w;
    }
    if (p->col < s->scroll) {
      s->scroll = p->col > 0 ? p->col - 1 : 0;
    }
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
  /* the focused knob in view, when it moved */
  if (s->focus >= 0 && s->focus != s->focus_seen) {
    s->focus_seen = s->focus;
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

void daw_screen_render(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  SCREEN *s = self->widget_data;
  int rows = self->h, cols = self->w;
  const int x = daw_screen_left(s);
  daw_screen_moving(s);
  s->idle_ms = daw_screen_now_ms();
  s->live_drawn = 0; /* what's drawn below says again */
  relayout(s, rows, cols);
  ctui_drawn_under_begin(&s->under);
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
    /* the look's splitter (pressed while it's dragged), else a line */
    CTUI_LOOK_CONTROL bar = {.kind = CTUI_LOOK_CTL_SPLITTER,
                             .flags = s->sep_drag ? CTUI_LOOK_CTL_PRESSED : 0};
    if (!daw_screen_under(s, s->sep_row, x, &bar, cols - x,
                          CTUI_DRAWN_UNDER_Z)) {
      daw_screen_fill(s, c, s->sep_row, x, cols - x, "─", &s->frame);
      if (!s->mixer) {
        daw_screen_put(s, c, s->sep_row, x + TRACKS_W, "┴", &s->frame);
      }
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
      : s->br_focus && !strncmp(s->br.path, DAW_BROWSER_LIBRARY,
                                strlen(DAW_BROWSER_LIBRARY))
          ? "r scan  Enter bring it in  → where it's used  s save a preset  "
            "← up  Esc back  ? help"
      : s->br_focus && daw_browser_inside(s->br.path, NULL)
          ? "Enter import a track / load a device  → inside  ← up  Esc back  "
            "? help"
      : s->br_focus ? "Enter open / load  shift+Enter a folder, into the track "
                      " space preview  "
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
    static const char *const ASK[] = {[TYPE_RANGE] = "Range (min .. max)",
                                      [TYPE_PRESET] = "Preset name",
                                      [TYPE_SAVE] = "Save the project in",
                                      [TYPE_TEMPLATE] = "Template name",
                                      [TYPE_RENAME] = "Track name",
                                      [TYPE_CLIP_NAME] = "Clip name",
                                      [TYPE_LANE_CC] =
                                          "Lane (74, cc14 1, rpn 0, nrpn 9:82)",
                                      [TYPE_MIXER] = "Volume (dB)",
                                      [TYPE_TEMPO] = "Tempo and meter",
                                      [TYPE_TEMPO_AT] = "Tempo / meter",
                                      [TYPE_DEPTH] = "Depth (%)",
                                      [TYPE_TRACK_PRESET] = "Track preset name",
                                      [TYPE_LIBRARY_PRESET] = "Preset name"};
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
                s->typing_for == TYPE_TEMPO || s->typing_for == TYPE_TEMPO_AT ||
                s->typing_for == TYPE_DEPTH || s->typing_for == TYPE_LANE_CC
            ? "set"
        : s->typing_for == TYPE_RENAME || s->typing_for == TYPE_CLIP_NAME
            ? "rename"
            : "save");
  }
  daw_screen_put_cut(s, c, rows - 1, 1, s->msg[0] ? s->msg : help, cols - 2,
                     s->msg[0] ? &s->warn
                     : (s->typing && s->typing_for != TYPE_VALUE) || s->learning
                         ? &s->accent
                         : &s->dim);
  s->dialog = 1; /* the overlays, on their own background */
  if (s->picking) {
    daw_screen_picker_view(s, c, rows, cols);
  }
  if (s->in_picking) {
    daw_screen_inputs_view(s, c, rows, cols);
  }
  if (s->ex.on) {
    daw_screen_export_view(s, c, rows, cols);
  }
  if (s->mx.on) {
    daw_screen_midi_export_view(s, c, rows, cols);
  }
  if (s->nf.on) {
    daw_screen_info_view(s, c, rows, cols);
  }
  if (s->sx.on) {
    daw_screen_sysex_view(s, c, rows, cols);
  }
  daw_screen_freeze_view(s, c, rows, cols);
  if (s->plist_on) {
    daw_screen_params_view(s, c, rows, cols);
  }
  if (s->sv_on) {
    daw_screen_start_view(s, c, rows, cols);
  }
  if (s->pj_on) {
    daw_screen_projects_view(s, c, rows, cols);
  }
  if (s->set_on) {
    daw_screen_settings_view(s, c, rows, cols);
  }
  if (s->help) {
    help_view(s, c, rows, cols);
  }
  s->dialog = 0;
  daw_screen_mod_ghost(s, c);
  ctui_drawn_under_end(&s->under);
}

void daw_screen_layout_full(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  self->x = 0;
  self->y = DAW_SCREEN_BAR_H; /* the menu bar's row over it */
  self->w = c->cols;
  self->h = c->rows - DAW_SCREEN_BAR_H;
}
