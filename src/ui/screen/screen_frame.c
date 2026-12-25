#define _POSIX_C_SOURCE 200809L
#include "import/files.h"
#include "io/cpu.h"
#include "io/livehint.h"
#include "screen.h"
#include "screen_internal.h"
#include <sys/stat.h>

static void transport(SCREEN *screen, CTUI_COMPOSITOR *comp, int cols) {
  const DAW_ENGINE_STATE *state = &screen->st;
  int64_t tick = daw_tempo_map_tick(&screen->p->tempo, state->frame);
  int64_t bar;
  int64_t beat;
  int64_t rest;
  daw_tempo_map_bbt(&screen->p->tempo, tick, &bar, &beat, &rest);

  DAW_TRANSPORT transport;
  daw_transport_at(&transport, &screen->p->tempo, screen->p->rate, state->frame,
                   0);

  char buf[224];
  int col = 1;

  daw_screen_put(screen, comp, 0, col, state->playing ? "▶" : "■",
                 state->playing ? &screen->accent : &screen->text);
  col += 2;
  daw_screen_put(screen, comp, 0, col, "●",
                 screen->rec ? &screen->warn : &screen->dim);
  col += 2;
  daw_screen_put(screen, comp, 0, col, "♩",
                 state->metronome ? &screen->accent : &screen->dim);
  col += 2;

  if (screen->auto_arm) {
    /* Automation Arm (d5c3): a click (or alt+F9) disarms */
    daw_screen_put(screen, comp, 0, col, "∿", &screen->warn);
    col += 2;
  }

  if (daw_screen_auto_any_off(screen)) {
    /* automation overridden: a click (or R) puts it back (Ableton's) */
    daw_screen_put(screen, comp, 0, col, "↺", &screen->warn);
    col += 2;
  }

  /* the tempo, the meter (each dragged, wheeled or typed), the position,
   * the song's key */
  snprintf(buf, sizeof buf, "%.2f BPM", transport.bpm);
  screen->bpm_col = col;
  screen->bpm_w = ctui_utf8_width(buf);
  daw_screen_put(screen, comp, 0, col, buf,
                 screen->td.on ? &screen->accent : &screen->text);
  col += screen->bpm_w + 1;
  snprintf(buf, sizeof buf, "%u/%u", transport.beats_per_bar,
           transport.beat_unit);
  screen->meter_col = col;
  screen->meter_w = ctui_utf8_width(buf);
  daw_screen_put(screen, comp, 0, col, buf, &screen->text);
  col += screen->meter_w + 2;
  snprintf(buf, sizeof buf, "%lld.%lld.%03lld", (long long)bar, (long long)beat,
           (long long)rest);
  daw_screen_put(screen, comp, 0, col, buf, &screen->text);
  col += ctui_utf8_width(buf) + 3;

  if (screen->p->key_scale > 0 && screen->p->key_scale < DAW_SCALES) {
    snprintf(buf, sizeof buf, "%s %s%s", daw_key_name(screen->p->key_root),
             daw_scales[screen->p->key_scale].name,
             screen->p->key_lock ? " ⚿" : "");
  }

  else {
    snprintf(buf, sizeof buf, "No key");
  }

  screen->key_col = col;
  screen->key_w = ctui_utf8_width(buf);
  daw_screen_put(screen, comp, 0, col, buf,
                 screen->p->key_lock    ? &screen->accent
                 : screen->p->key_scale ? &screen->text
                                        : &screen->dim);
  col += screen->key_w + 3;
  int bar_at = daw_screen_record_bar(screen, comp, col);

  col += bar_at ? bar_at + 1 : 0;
  if (screen->keys_on) {
    char oct[8];
    daw_keys_name(12 * (screen->keys.octave + 2), oct, sizeof oct);
    snprintf(buf, sizeof buf, "⌨ %s vel %d", oct, screen->keys.velocity);
    daw_screen_put(screen, comp, 0, col, buf, &screen->accent);
  }

  else {
    snprintf(buf, sizeof buf, "⌨ off");
    daw_screen_put(screen, comp, 0, col, buf, &screen->dim);
  }

  col += ctui_utf8_width(buf) + 3;
  if (screen->midi_names[0]) {
    int lit = daw_screen_now_ms() - screen->midi_seen_ms < 150;
    snprintf(buf, sizeof buf, "MIDI %s%s%s", screen->midi_names,
             screen->midi_last[0] ? "  " : "", screen->midi_last);
    daw_screen_put(screen, comp, 0, col, buf,
                   lit ? &screen->accent : &screen->text);
  }

  else {
    snprintf(buf, sizeof buf, "MIDI none");
    daw_screen_put(screen, comp, 0, col, buf, &screen->dim);
  }

  col += ctui_utf8_width(buf) + 3;
  snprintf(buf, sizeof buf, "load %3.0f%%  xruns %u", state->load * 100.0,
           state->xruns);
  daw_screen_put(screen, comp, 0, col, buf,
                 state->xruns ? &screen->warn : &screen->dim);
  col += ctui_utf8_width(buf) + 2;

  /* the project's name, a dot while it has unsaved changes (in a frame
   * of our own the header bar says it) */
  if (screen->framed) {
    return;
  }

  char name[300];
  snprintf(name, sizeof name, "%s%s", daw_history_dirty(screen->h) ? "• " : "",
           screen->title);
  int width = ctui_utf8_width(name);

  if (col + width + 1 < cols) {
    daw_screen_put(screen, comp, 0, cols - width - 1, name, &screen->dim);
  }
}

/* the keys an octave and a half from the keyboard's C, the computer keys
 * on them, what's held lit */
static void piano(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                  int width) {
  static const char WHITE[] = "asdfghjkl;'";
  static const char BLACK[] = "we tyu op ";
  static const int WHITE_OFF[] = {0, 2, 4, 5, 7, 9, 11, 12, 14, 16, 17};
  static const int BLACK_OFF[] = {1, 3, -1, 6, 8, 10, -1, 13, 15, -1};
  int base = 12 * (screen->keys.octave + 2);
  char lbl[8];

  daw_keys_name(base, lbl, sizeof lbl);
  daw_screen_put(screen, comp, row + 1, col, lbl, &screen->dim);
  col += 5;

  for (int i = 0; i < 11 && col + i * 3 + 3 <= width; i++) {
    int p = base + WHITE_OFF[i];
    int lit = p <= 127 && (screen->held[p] > 0 || screen->midi_held[p]);
    char glyph[8];

    snprintf(glyph, sizeof glyph, " %c ", WHITE[i]);
    daw_screen_put(screen, comp, row + 1, col + i * 3, glyph,
                   lit ? &screen->sel
                       : (screen->keys_on ? &screen->text : &screen->dim));

    if (i < 10 && BLACK_OFF[i] >= 0 && col + i * 3 + 4 <= width) {
      int pb = base + BLACK_OFF[i];
      int litb = pb <= 127 && (screen->held[pb] > 0 || screen->midi_held[pb]);

      snprintf(glyph, sizeof glyph, "%c", BLACK[i]);
      daw_screen_put(screen, comp, row, col + i * 3 + 2, glyph,
                     litb ? &screen->sel
                          : (screen->keys_on ? &screen->accent : &screen->dim));
    }
  }
}

/* the rows: the transport, a line, the Arrangement (its ruler, its
 * lanes, the master), a line naming the track whose devices are under
 * it, the devices, the piano strip, the status line */
static void relayout(SCREEN *screen, int rows, int cols) {
  const int x = daw_screen_left(screen);
  const int total = rows - 4 - PIANO_H; /* the Arrangement's and devices' */
  int ch = screen->chain_h;

  if (ch < 0) {
    /* three rows of knobs when there's room, else two, one;
     * a row under them for the scrollbar */
    ch = total >= 15 + 8 ? 15 : (total >= 11 + 6 ? 11 : total - 5);
  }

  ch = ch > total - 3 ? total - 3 : ch;
  ch = ch < 0 ? 0 : ch;
  const int arr = total - ch < 0 ? 0 : total - ch;

  screen->ruler_row = 2;
  screen->lane_row = 3;
  screen->lane_rows = arr - 2 < 0 ? 0 : arr - 2;
  /* the tempo lane under the ruler, while a lane's rows are left */
  screen->tempo_row = -1;

  if (screen->p->tempo_lane && !screen->mixer &&
      screen->lane_rows >= DAW_UI_TEMPO_ROWS + 2) {
    screen->tempo_row = screen->lane_row;
    screen->lane_row += DAW_UI_TEMPO_ROWS;
    screen->lane_rows -= DAW_UI_TEMPO_ROWS;
  }

  screen->tl_col = x + TRACKS_W + 1;
  /* the last column the lanes' scrollbar's */
  screen->tl_w = cols - screen->tl_col - 1 < 0 ? 0 : cols - screen->tl_col - 1;
  screen->sep_row = 2 + arr;
  screen->area_row = screen->sep_row + 1;
  screen->area_col = x + 1;
  screen->area_w = cols - screen->area_col - 1;
  screen->area_h = ch;
  screen->area_w = screen->area_w < 0 ? 0 : screen->area_w;
  daw_screen_arranger_layout(screen);
  daw_screen_roll_check(screen);
  int knob_rows =
      (screen->area_h - 3) / DAW_UI_SLOT_H; /* the scrollbar's row */
  knob_rows = knob_rows < 1 ? 1 : (knob_rows > 3 ? 3 : knob_rows);
  DAW_TRACK *track = daw_screen_track(screen);
  /* the focused knob's device and parameter: still it if the panel's
   * slots moved (a band display's bands fewer, its handles with them) */
  uint32_t was_dev = 0;
  uint32_t was_param = 0;

  if (screen->focus >= 0 && screen->focus < screen->lo.n_slots) {
    const DAW_UI_SLOT *slot = &screen->lo.slot[screen->focus];
    DAW_DEVICE *device = screen->lo.panel[slot->panel].dev;

    was_dev = device && daw_ui_slot_knob(slot) ? device->id : 0;
    was_param = slot->param;
    /* a band's handle focused: its band's knobs the ones shown */
    const int band = device && slot->kind == DAW_UI_SLOT_HANDLE
                         ? daw_ui_bands_band_of(device, slot->param)
                         : -1;

    device = band >= 0 && daw_ui_bands_selected(device) >= 0 ? device : NULL;
    if (device) {
      device->band = band;
    }
  }

  if (track) {
    /* its sends (d5b): to the returns it reaches (a return's to those
     * after it, one into a group from inside it) */
    uint32_t sends = 0;
    for (int k = 0; k < daw_project_returns(screen->p); k++) {
      sends |= (uint32_t)daw_send_reaches(screen->p, screen->track, k) << k;
    }

    daw_ui_layout(&screen->lo, &track->chain, knob_rows, daw_screen_shown_chain,
                  screen, 1, sends);
  }

  else {
    screen->lo.n_panels = screen->lo.n_slots = 0;
    screen->lo.w = screen->lo.h = 0;
    screen->lo.plus_col = -1;
  }

  if (was_dev && !screen->focus_dev) {
    for (int i = 0; i < screen->lo.n_slots; i++) {
      const DAW_UI_SLOT *slot = &screen->lo.slot[i];
      const DAW_DEVICE *device = screen->lo.panel[slot->panel].dev;

      if (device && device->id == was_dev && slot->param == was_param &&
          daw_ui_slot_knob(slot)) {
        screen->focus = i;
        break;
      }
    }
  }

  if (screen->focus_dev) {
    for (int i = 0; i < screen->lo.n_slots; i++) {
      const DAW_DEVICE *device = screen->lo.panel[screen->lo.slot[i].panel].dev;
      if (device && device->id == screen->focus_dev) {
        screen->focus = i;
        break;
      }
    }

    screen->focus_dev = 0;
  }

  if (screen->focus >= screen->lo.n_slots) {
    screen->focus = screen->lo.n_slots - 1;
  }

  /* the device selected without a knob: until a knob's focused or it's
   * gone from here; in view when it moved */
  const int sel =
      screen->focus < 0 && screen->dev_sel
          ? daw_ui_panel_of(&screen->lo,
                            daw_project_device(screen->p, screen->dev_sel))
          : -1;
  screen->dev_sel = sel >= 0 ? screen->dev_sel : 0;

  if (sel >= 0 && screen->lo.panel[sel].col != screen->dev_sel_col) {
    const DAW_UI_PANEL *panel = &screen->lo.panel[sel];
    screen->dev_sel_col = panel->col;

    if (panel->col + panel->w > screen->scroll + screen->area_w) {
      screen->scroll = panel->col + panel->w + 1 - screen->area_w;
    }

    if (panel->col < screen->scroll) {
      screen->scroll = panel->col > 0 ? panel->col - 1 : 0;
    }
  }

  daw_screen_lfo_check(screen);
  daw_screen_fm_check(screen);

  /* automation shown (d5c): the focused knob's lane is its track's */
  if (screen->auto_mode && screen->pane == PANE_DEVICES && screen->focus >= 0 &&
      track) {
    const DAW_UI_SLOT *slot = &screen->lo.slot[screen->focus];
    const DAW_UI_PANEL *panel = &screen->lo.panel[slot->panel];
    DAW_ENVELOPE *env = panel->dev ? daw_env_get(track, DAW_AUTO_DEVICE,
                                                 panel->dev->id, slot->param)
                        : panel->mixer == &track->chain.mixer
                            ? daw_env_get(track, DAW_AUTO_MIXER, 0, slot->param)
                            : NULL;

    if (env && !env->shown) {
      daw_ui_env_show(track, env);
    }
  }

  /* the focused knob in view, when it moved */
  if (screen->focus >= 0 && screen->focus != screen->focus_seen) {
    screen->focus_seen = screen->focus;
    const DAW_UI_SLOT *slot = &screen->lo.slot[screen->focus];

    if (slot->col < screen->scroll) {
      screen->scroll = slot->col > 0 ? slot->col - 1 : 0;
    }

    else if (slot->col + DAW_UI_SLOT_W > screen->scroll + screen->area_w) {
      screen->scroll = slot->col + DAW_UI_SLOT_W + 1 - screen->area_w;
    }
  }

  int most = screen->lo.w - screen->area_w;
  screen->scroll =
      screen->scroll > most ? (most > 0 ? most : 0) : screen->scroll;
}

#define HELP_HINT "[↑ ↓ PgUp PgDn] scroll   [? Esc] close"

/* the help's column of lines [from, to) at col, scrolled */
static void help_column(SCREEN *screen, CTUI_COMPOSITOR *comp, int top, int col,
                        int from, int to) {
  const DAW_HELP_BOX *box = &screen->help_box;
  CTUI_CELL keys = screen->text;
  keys.attr |= CTUI_ATTR_BOLD;
  int r = 0;

  for (int i = from; i < to; i++) {
    const DAW_HELP_LINE *line = &screen->help_lines[i];
    r += line->header && i > from; /* a blank before a header */
    int row = top + r - screen->help_scroll;

    r++;
    if (row < top || row >= top + box->rows) {
      continue;
    }

    if (line->header) {
      daw_screen_put_cut(screen, comp, row, col, line->what, box->col_w,
                         &screen->accent);
    }

    else {
      daw_screen_put_cut(screen, comp, row, col + 1, line->keys, box->keys_w,
                         &keys);
      daw_screen_put_cut(screen, comp, row, col + box->keys_w + 2, line->what,
                         box->col_w - box->keys_w - 2, &screen->text);
    }
  }
}

/* the popup, centred: its frame, the title in its top edge, the keys in
 * one or two columns, the hint row */
static void help_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                      int cols) {
  DAW_HELP_BOX *box = &screen->help_box;
  daw_help_place(screen->help_lines, screen->help_n, HELP_HINT, cols, rows,
                 box);
  screen->help_scroll = daw_help_scroll(box, screen->help_scroll, 0);

  if (box->w < 8 || box->h < DAW_HELP_CHROME + 1) {
    return;
  }

  int y0 = (rows - box->h) / 2;
  int x0 = (cols - box->w) / 2;
  int y1 = y0 + box->h - 1;
  int x1 = x0 + box->w - 1;

  for (int y = y0; y <= y1; y++) {
    daw_screen_fill(screen, comp, y, x0, box->w, " ", &screen->text);
  }

  daw_screen_fill(screen, comp, y0, x0 + 1, box->w - 2, "─", &screen->accent);
  daw_screen_fill(screen, comp, y1, x0 + 1, box->w - 2, "─", &screen->accent);

  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(screen, comp, y, x0, "│", &screen->accent);
    daw_screen_put(screen, comp, y, x1, "│", &screen->accent);
  }

  daw_screen_put(screen, comp, y0, x0, "┌", &screen->accent);
  daw_screen_put(screen, comp, y0, x1, "┐", &screen->accent);
  daw_screen_put(screen, comp, y1, x0, "└", &screen->accent);
  daw_screen_put(screen, comp, y1, x1, "┘", &screen->accent);
  daw_screen_put_cut(screen, comp, y0, x0 + 2, " KEYS ", box->w - 4,
                     &screen->accent);
  int inside = box->w - 4;
  int help_n = screen->help_n;

  if (box->split == help_n) {
    help_column(screen, comp, y0 + 1, x0 + 2, 0, help_n);
  }

  else {
    help_column(screen, comp, y0 + 1, x0 + 2, 0, box->split);
    help_column(screen, comp, y0 + 1, x0 + 2 + box->col_w + DAW_HELP_GAP,
                box->split, help_n);
  }

  daw_screen_put_cut(screen, comp, y1 - 1, x0 + 2, HELP_HINT, inside,
                     &screen->dim);
  /* the rows past the edges */
  int most = box->total - box->rows;
  const char *more = most <= 0                     ? ""
                     : screen->help_scroll >= most ? "↑ more"
                     : screen->help_scroll > 0     ? "↑↓ more"
                                                   : "↓ more";
  int map_w = daw_help_width(more);

  if (map_w && daw_help_width(HELP_HINT) + 2 + map_w <= inside) {
    daw_screen_put(screen, comp, y1 - 1, x1 - 1 - map_w, more, &screen->accent);
  }
}

void daw_screen_render(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp) {
  SCREEN *screen = self->widget_data;
  int rows = self->h;
  int cols = self->w;
  const int x = daw_screen_left(screen);

  daw_screen_moving(screen);
  screen->idle_ms = daw_screen_now_ms();
  screen->live_drawn = 0; /* what's drawn below says again */
  relayout(screen, rows, cols);
  ctui_drawn_under_begin(&screen->under);
  transport(screen, comp, cols);
  daw_screen_fill(screen, comp, 1, 0, cols, "─", &screen->frame);

  for (int r = 2; !screen->mixer && r < screen->sep_row && r < rows - 1; r++) {
    daw_screen_put(screen, comp, r, x + TRACKS_W, "│", &screen->frame);
  }

  if (!screen->mixer) {
    daw_screen_put(screen, comp, 1, x + TRACKS_W, "┬", &screen->frame);
  }

  /* the line over the devices, naming their track (lit while they have
   * the keys); a drag moves it */
  if (screen->sep_row < rows - 1) {
    /* the look's splitter (pressed while it's dragged), else a line */
    CTUI_LOOK_CONTROL bar = {.kind = CTUI_LOOK_CTL_SPLITTER,
                             .flags =
                                 screen->sep_drag ? CTUI_LOOK_CTL_PRESSED : 0};
    if (!daw_screen_under(screen, screen->sep_row, x, &bar, cols - x,
                          CTUI_DRAWN_UNDER_Z)) {
      daw_screen_fill(screen, comp, screen->sep_row, x, cols - x, "─",
                      &screen->frame);
      if (!screen->mixer) {
        daw_screen_put(screen, comp, screen->sep_row, x + TRACKS_W, "┴",
                       &screen->frame);
      }
    }

    DAW_TRACK *track = daw_screen_track(screen);
    if (track) {
      char head[192];
      char label[160];

      daw_mix_label(screen->p, screen->track, label, sizeof label);
      snprintf(head, sizeof head,
               screen->detail == DETAIL_LFO    ? " %s: an LFO "
               : screen->detail == DETAIL_FM   ? " %s: FM view "
               : screen->detail != DETAIL_CLIP ? " %s "
               : screen->roll_clip && screen->roll_clip->sample
                   ? " %s: audio clip "
                   : " %s: notes ",
               label);
      daw_screen_put_cut(
          screen, comp, screen->sep_row, x + 2, head, TRACKS_W - 3,
          screen->pane == PANE_DEVICES ? &screen->accent : &screen->text);
    }
  }

  if (screen->br_on) {
    daw_screen_browser_view(screen, comp, rows);
  }

  if (screen->mixer) {
    daw_screen_mixer_view(screen, comp);
  }

  else {
    daw_screen_arranger_view(screen, comp);
  }

  if (screen->detail == DETAIL_CLIP) {
    daw_screen_roll_view(screen, comp);
  }

  else if (screen->detail == DETAIL_LFO) {
    daw_screen_lfo_view(screen, comp);
  }

  else if (screen->detail == DETAIL_FM) {
    daw_screen_fm_view(screen, comp);
  }

  else {
    daw_screen_chain_view(screen, comp);
  }

  piano(screen, comp, rows - 1 - PIANO_H, screen->area_col, cols);
  char prompt[1280];
  const char *help =
      screen->typing && screen->typing_for != TYPE_VALUE ? prompt
      : screen->typing ? "Enter set  Esc cancel"
      : screen->learning
          ? "MIDI learn: move a controller or play a note for the "
            "knob  Tab next  Del forget it  Esc done"
      : screen->br_focus && !strncmp(screen->br.path, DAW_BROWSER_LIBRARY,
                                     strlen(DAW_BROWSER_LIBRARY))
          ? "r scan  Enter bring it in  → where it's used  s save a preset  "
            "← up  Esc back  ? help"
      : screen->br_focus && daw_browser_inside(screen->br.path, NULL)
          ? "Enter import a track / load a device  → inside  ← up  Esc back  "
            "? help"
      : screen->br_focus
          ? "Enter open / load  shift+Enter a folder, into the track "
            " space preview  "
            "← up  Esc back  ? help"
      : screen->pane == PANE_ARRANGE && !screen->mixer && screen->auto_mode
          ? "Automation: Enter point  alt+↑ ↓ value  ctrl+alt+↑ ↓ bend  "
            "shift+← → move  Del out  E lane  H thin  A done  ? help"
      : screen->pane == PANE_ARRANGE && screen->mixer
          ? "← → strip  ↑ ↓ change it  alt+↑ ↓ volume / pan / sends  alt+← "
            "→ pan  Del reset  Enter type  Tab arrangement  ? help"
      : screen->pane == PANE_ARRANGE
          ? "↑ ↓ track  ← → cursor  shift+← → move  Enter open  ctrl+D "
            "duplicate  ctrl+E split  ctrl+shift+M clip  ctrl+T audio track  "
            "? help"
      : screen->detail == DETAIL_CLIP && screen->roll_clip &&
              screen->roll_clip->sample
          ? "← → pick  ↑ ↓ change (shift: finer)  Del reset  shift+Tab "
            "devices  Esc back"
      : screen->detail == DETAIL_LFO
          ? "← → cursor (alt: finer)  Enter a point in / out  ↑ ↓ its value  "
            "shift+← → move it  ctrl+↑ ↓ bend  1-6 a shape  Esc devices"
      : screen->detail == DETAIL_FM && screen->fm.part
          ? "← → partial  ↑ ↓ its level (alt: finer)  Del zero  Tab "
            "envelope  1-6 pick  PgUp PgDn algorithm  Esc devices"
      : screen->detail == DETAIL_FM
          ? "← → corner  ↑ ↓ level  shift+← → time  ctrl+↑ ↓ bend  Tab "
            "partials  1-6 pick  PgUp PgDn algorithm  Esc devices"
      : screen->detail == DETAIL_CLIP
          ? "↑ ↓ ← → cursor  Enter a note  shift+arrows move  alt+← → length  "
            "ctrl+↑ ↓ velocity  ctrl+U quantize  shift+Tab devices  Esc back"
      : screen->keys_on
          ? "keys play  Z X octave  C V velocity  shift+M keys off  "
            "Esc arrangement  ? help"
          : "shift+M keys on  space play  ctrl+B browser  Esc "
            "arrangement  ? help";

  if (screen->typing && screen->typing_for != TYPE_VALUE) {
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
    const char *ask = ASK[screen->typing_for];

    if (screen->typing_for == TYPE_MIXER) {
      ask = screen->mix_ctl >= DAW_SCREEN_MIX_SEND ? "Send (dB)"
            : screen->mix_ctl == DAW_UI_MIXER_PAN  ? "Pan (-1 .. 1)"
                                                   : ask;
    }

    char at[64];
    if (screen->typing_for == TYPE_TEMPO_AT) {
      int64_t bar;
      int64_t beat;
      int64_t rest;
      daw_tempo_map_bbt(&screen->p->tempo, screen->tempo_at, &bar, &beat,
                        &rest);
      snprintf(at, sizeof at, "Tempo / meter from bar %lld", (long long)bar);
      ask = at;
    }

    snprintf(prompt, sizeof prompt, "%s: %s▏  Enter %s  Esc cancel", ask,
             screen->text_in,
             screen->typing_for == TYPE_RANGE ||
                     screen->typing_for == TYPE_MIXER ||
                     screen->typing_for == TYPE_TEMPO ||
                     screen->typing_for == TYPE_TEMPO_AT ||
                     screen->typing_for == TYPE_DEPTH ||
                     screen->typing_for == TYPE_LANE_CC
                 ? "set"
             : screen->typing_for == TYPE_RENAME ||
                     screen->typing_for == TYPE_CLIP_NAME
                 ? "rename"
                 : "save");
  }

  daw_screen_put_cut(
      screen, comp, rows - 1, 1, screen->msg[0] ? screen->msg : help, cols - 2,
      screen->msg[0] ? &screen->warn
      : (screen->typing && screen->typing_for != TYPE_VALUE) || screen->learning
          ? &screen->accent
          : &screen->dim);
  screen->dialog = 1; /* the overlays, on their own background */

  if (screen->picking) {
    daw_screen_picker_view(screen, comp, rows, cols);
  }

  if (screen->in_picking) {
    daw_screen_inputs_view(screen, comp, rows, cols);
  }

  if (screen->ex.on) {
    daw_screen_export_view(screen, comp, rows, cols);
  }

  if (screen->mx.on) {
    daw_screen_midi_export_view(screen, comp, rows, cols);
  }

  if (screen->nf.on) {
    daw_screen_info_view(screen, comp, rows, cols);
  }

  if (screen->sx.on) {
    daw_screen_sysex_view(screen, comp, rows, cols);
  }

  daw_screen_freeze_view(screen, comp, rows, cols);
  if (screen->plist_on) {
    daw_screen_params_view(screen, comp, rows, cols);
  }

  if (screen->sv_on) {
    daw_screen_start_view(screen, comp, rows, cols);
  }

  if (screen->pj_on) {
    daw_screen_projects_view(screen, comp, rows, cols);
  }

  if (screen->set_on) {
    daw_screen_settings_view(screen, comp, rows, cols);
  }

  if (screen->help) {
    help_view(screen, comp, rows, cols);
  }

  screen->dialog = 0;
  daw_screen_mod_ghost(screen, comp);
  ctui_drawn_under_end(&screen->under);
}

void daw_screen_layout_full(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp) {
  self->x = 0;
  self->y = DAW_SCREEN_BAR_H; /* the menu bar's row over it */
  self->w = comp->cols;
  self->h = comp->rows - DAW_SCREEN_BAR_H;
}
