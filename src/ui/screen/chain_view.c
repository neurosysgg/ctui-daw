#define _POSIX_C_SOURCE 200809L

/* The selected track's device chain: its panels and knobs drawn, a
 * knob turned, typed, stepped; the edits on its devices (add, remove,
 * bypass, sidechains, grouping), macros, MIDI learn and presets. */

#include "screen_internal.h"

#include "ui/palette.h"

/* the bridge of a plugin device's instance in the plan playing, NULL */
static DAW_BRIDGE *bridge(const SCREEN *screen, const DAW_DEVICE *device) {
  const DAW_PLAN *plan =
      device->type->plugin ? daw_engine_plan(screen->e) : NULL;
  void *state = plan ? (void *)daw_plan_state(plan, device->id) : NULL;
  return state ? daw_bridge_of(state) : NULL;
}

void daw_screen_param_text(const SCREEN *screen, const DAW_DEVICE *device,
                           uint32_t i, float value, char *buf, size_t cap) {
  DAW_BRIDGE *the_bridge = bridge(screen, device);
  if (daw_ui_macro_note(screen->p, device, i, value, buf, cap)) {
    return;
  }

  if (!the_bridge ||
      !daw_vst3_bridge_text(the_bridge, device->type, i, value, buf, cap)) {
    daw_param_text(&device->type->params[i], value, buf, cap);
  }
}

int daw_screen_param_parse(const SCREEN *screen, const DAW_DEVICE *device,
                           uint32_t i, const char *text, float *values) {
  DAW_BRIDGE *the_bridge = bridge(screen, device);
  return daw_ui_macro_note_parse(screen->p, device, i, text, values) ||
         (the_bridge &&
          daw_vst3_bridge_parse(the_bridge, device->type, i, text, values)) ||
         daw_param_parse(&device->type->params[i], text, values);
}

void daw_screen_device_param(SCREEN *screen, DAW_DEVICE *device, uint32_t param,
                             float value) {
  const DAW_PARAM_INFO *info = &device->type->params[param];
  value = daw_ui_macro_snap(screen->p, device, param, value);
  /* the same knob turned on in one gesture: one undo */
  const uint32_t kp = screen->key_param ? screen->key_param - 1 : param;
  const uint64_t key = ((uint64_t)device->id * 0x9e3779b97f4a7c15u) ^
                       ((uint64_t)kp << 48) ^ (screen->gesture << 1);
  char label[96];

  snprintf(label, sizeof label, "Change %s", daw_ui_label(info));
  daw_edit_begin(screen->h, label, key | 1);
  daw_edit_touch_params(screen->h, device);
  const int moved = daw_ui_param_move(screen->p, device, param, value);

  /* moved by hand (d5c): recorded into its lane, or the lane overridden */
  if (moved > 0) {
    daw_screen_auto_moved(screen, daw_screen_device_track(screen, device->id),
                          DAW_AUTO_DEVICE, device->id, param,
                          device->params[param]);
  }

  daw_screen_done(screen);
  switch (moved) {
  case 1: /* a rack's macro fans out on the realtime side, its selector
           * moves its chains' gains (d9a) */
    if (info->flags & DAW_PARAM_REBUILD) {
      /* a new instance (a convolver's response made again): once the
       * drag ends, not every step of it */
      if (screen->drag) {
        screen->rebuild = 1;
      }

      else {
        daw_screen_reinstall(screen);
      }

      break;
    }

    daw_engine_param(screen->e, device->id, param, device->params[param]);
    break;
  case -1: {
    int count = 0;
    char name[32];

    daw_ui_mapping(screen->p, device, param, &count, name, sizeof name);
    snprintf(screen->msg, sizeof screen->msg,
             "Macro %d moves it (%d again frees it).", count, count);
    break;
  }

  default:
    break;
  }
}

void daw_screen_set_param(SCREEN *screen, int slot, float value) {
  const DAW_UI_SLOT *ui_slot = &screen->lo.slot[slot];
  DAW_DEVICE *device = screen->lo.panel[ui_slot->panel].dev;

  if (!device) {
    /* the chain's mixer: a track's heard at once */
    daw_screen_mixer_set(screen, screen->lo.panel[ui_slot->panel].mixer,
                         (int)ui_slot->param, value);
    return;
  }

  daw_screen_device_param(screen, device, ui_slot->param, value);
}

/* slot's parameter; its device in *device (NULL: a mixer's) */
const DAW_PARAM_INFO *daw_screen_slot_info(const SCREEN *screen, int slot,
                                           DAW_DEVICE **device) {
  if (device) {
    *device = screen->lo.panel[screen->lo.slot[slot].panel].dev;
  }

  return daw_ui_slot_info(&screen->lo, slot);
}

float daw_screen_slot_value(const SCREEN *screen, int slot) {
  /* a knob with its lane on (d5c) shows the lane's value at the playhead */
  const float value = daw_ui_slot_value(&screen->lo, slot);
  const DAW_UI_SLOT *ui_slot = &screen->lo.slot[slot];
  const DAW_UI_PANEL *panel = &screen->lo.panel[ui_slot->panel];
  const DAW_TRACK *track =
      screen->track >= 0 && screen->track < (int)screen->p->n_tracks
          ? screen->p->tracks[screen->track]
          : NULL;

  if (panel->dev) {
    return daw_screen_auto_value(screen, track, DAW_AUTO_DEVICE, panel->dev->id,
                                 ui_slot->param, value);
  }

  return track && panel->mixer == &track->chain.mixer
             ? daw_screen_auto_value(screen, track, DAW_AUTO_MIXER, 0,
                                     ui_slot->param, value)
             : value;
}

/* chain-area cell (`row`, c) on the screen, clipped: 0 outside */
static int area_cell(const SCREEN *screen, int row, int col, int *sr,
                     int *screen_col) {
  *sr = screen->area_row + row;
  *screen_col = screen->area_col + col - screen->scroll;
  return row >= 0 && row < screen->area_h && col - screen->scroll >= 0 &&
         col - screen->scroll < screen->area_w;
}

static void area_put(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                     const char *str, const CTUI_CELL *style) {
  int sr;
  int screen_col;

  if (area_cell(screen, row, col, &sr, &screen_col)) {
    daw_screen_put(screen, comp, sr, screen_col, str, style);
  }
}

/* a device drawn off: bypassed, or its track frozen (d9e: greyed, its
 * knobs locked) */
static int dev_off(SCREEN *screen, const DAW_DEVICE *device) {
  const DAW_TRACK *track = daw_screen_track(screen);
  return device->bypass || (track && track->frozen);
}

/* a string over width cells of the area, cut at its right edge */
static void area_text(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                      const char *str, int width, const CTUI_CELL *style,
                      int centre) {
  int sr;
  int screen_col;

  if (!area_cell(screen, row, col, &sr, &screen_col)) {
    return;
  }

  int room = screen->area_col + screen->area_w - screen_col;
  width = width < room ? width : room;

  if (centre) {
    daw_screen_put_mid(screen, comp, sr, screen_col, str, width, style);
  }

  else {
    daw_screen_put_cut(screen, comp, sr, screen_col, str, width, style);
  }
}

int daw_screen_area_cell(const SCREEN *screen, int row, int col, int *sr,
                         int *screen_col) {
  return area_cell(screen, row, col, sr, screen_col);
}

int daw_screen_area_any(const SCREEN *screen, int row, int col, int cols,
                        int rows) {
  const int x = col - screen->scroll;
  return cols > 0 && rows > 0 && row < screen->area_h && row + rows > 0 &&
         x < screen->area_w && x + cols > 0;
}

int daw_screen_area_pic(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                        unsigned id, int cols, int rows) {
  const int x = col - screen->scroll;
  const int col0 = x < 0 ? -x : 0;
  const int row0 = row < 0 ? -row : 0;
  const int col1 = x + cols > screen->area_w ? screen->area_w - x : cols;
  const int row1 = row + rows > screen->area_h ? screen->area_h - row : rows;

  if (!id || col0 >= col1 || row0 >= row1) {
    return 0;
  }

  return ctui_drawn_put_part(&screen->w, comp, screen->area_row + row + row0,
                             screen->area_col + x + col0, id, rows, row0, col0,
                             col1 - col0, row1 - row0, CTUI_COLOR_DEFAULT);
}

int daw_screen_area_drawn(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                          int col, const CTUI_LOOK_CONTROL *control, int cols,
                          int rows) {
  if (!ctui_drawn_on() || !daw_screen_area_any(screen, row, col, cols, rows)) {
    return 0;
  }

  return daw_screen_area_pic(
      screen, comp, row, col,
      ctui_drawn_id(control, ctui_drawn_look(), cols, rows), cols, rows);
}

void daw_screen_area_text(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                          int col, const char *str, int width,
                          const CTUI_CELL *style, int centre) {
  area_text(screen, comp, row, col, str, width, style, centre);
}

/* str upright from (`row0`, col) down to `row1` (a codepoint a row: names are
 * narrow), a "▸" first -- what unfolds it */
static void upright(SCREEN *screen, CTUI_COMPOSITOR *comp, int row0, int row1,
                    int col, const char *str, const CTUI_CELL *style) {
  area_put(screen, comp, row0, col, "▸", &screen->accent);
  for (int r = row0 + 1; r <= row1 && *str; r++) {
    uint32_t codepoint;
    char glyph[8];

    str += ctui_utf8_decode(str, &codepoint);
    glyph[ctui_utf8_encode(codepoint, glyph)] = '\0';
    area_put(screen, comp, r, col, glyph, style);
  }
}

/* `panel`'s outline as the look's group box (95's etched edge) under the text,
 * along its cells' outer sides -- its title and its groups' names inside
 * it -- the part in view, a side scrolled off left open: 0 when the look
 * isn't drawn here */
static int etched(SCREEN *screen, const DAW_UI_PANEL *panel) {
  const int col = panel->col;
  const int col1 = panel->col + panel->w - 1;
  const int scroll = col > screen->scroll ? col : screen->scroll;
  const int v1 = col1 < screen->scroll + screen->area_w - 1
                     ? col1
                     : screen->scroll + screen->area_w - 1;

  if (!daw_screen_look_drawn(screen)) {
    return 0;
  }

  for (int y = panel->row; y < panel->row + panel->h && scroll <= v1; y++) {
    if (y < 0 || y >= screen->area_h) {
      continue;
    }

    CTUI_LOOK_CONTROL control = ctui_look_box_row(
        CTUI_LOOK_BOX_GROOVE, v1 - scroll + 1, y - panel->row, panel->h, 0, 0);
    /* 2 px: both lines of the etch (1 px is its shadow alone on the lit
     * sides, lost on a dark background) */
    control.place |=
        CTUI_LOOK_BOX_FLUSH | CTUI_LOOK_BOX_FLUSH_X | CTUI_LOOK_BOX_THICK;
    control.sides &=
        (uint8_t)~((scroll > col ? 1 << 3 : 0) | (v1 < col1 ? 1 << 1 : 0));

    if (!daw_screen_under(screen, screen->area_row + y,
                          screen->area_col + scroll - screen->scroll, &control,
                          v1 - scroll + 1, CTUI_DRAWN_UNDER_Z - 8)) {
      return 0;
    }
  }

  return 1;
}

/* what `device` is dragged by, at (`row`, col): lit while it's selected, none
 * on a frozen track */
static void handle(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                   const DAW_DEVICE *device) {
  const DAW_TRACK *track = daw_screen_track(screen);
  if (!track || !track->frozen) {
    area_put(screen, comp, row, col, "⠿",
             device == daw_screen_selected(screen) ? &screen->accent
                                                   : &screen->dim);
  }
}

/* a rack's strip (layout.h's DAW_UI_STRIP_*: the bracket, its switch,
 * fold, list and knobs toggles, its name upright) and its closing bracket */
static void strip(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_UI_PANEL *panel) {
  const CTUI_CELL *style = &screen->frame;
  const int row = panel->row;
  const int row1 = panel->row + panel->h - 1;
  const int col = panel->col;
  const int col1 = panel->col + panel->w - 1;
  const int off = dev_off(screen, panel->dev);

  for (int y = row + 1; y < row1; y++) {
    area_put(screen, comp, y, col, "│", style);
    area_put(screen, comp, y, col1, "│", style);
  }

  area_put(screen, comp, row, col, "┌", style);
  area_put(screen, comp, row1, col, "└", style);
  area_put(screen, comp, row, col1, "┐", style);
  area_put(screen, comp, row1, col1, "┘", style);
  const int x = col + 1;

  area_put(screen, comp, row + DAW_UI_STRIP_POWER, x, off ? "○" : "●",
           off ? &screen->dim : &screen->accent);
  area_put(screen, comp, row + DAW_UI_STRIP_FOLD, x, "▾", &screen->text);
  area_put(screen, comp, row + DAW_UI_STRIP_LIST, x, "≡",
           panel->list ? &screen->accent : &screen->dim);
  area_put(screen, comp, row + DAW_UI_STRIP_KNOBS, x, "◎",
           panel->knobs ? &screen->accent : &screen->dim);
  char title[300];
  const char *str = daw_device_title(panel->dev, title, sizeof title);

  for (int r = row + DAW_UI_STRIP_NAME; r < row1 && *str; r++) {
    uint32_t codepoint;
    char glyph[8];

    str += ctui_utf8_decode(str, &codepoint);
    glyph[ctui_utf8_encode(codepoint, glyph)] = '\0';
    area_put(screen, comp, r, x, glyph, off ? &screen->dim : &screen->text);
  }

  handle(screen, comp, row1, x, panel->dev);
}

/* where the device dragged would land: a line down the gap there */
static void drop_mark(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  int col;
  int row;
  int h;

  if (!daw_screen_device_drop(screen, &col, &row, &h)) {
    return;
  }

  for (int r = row; r < row + h; r++) {
    area_put(screen, comp, r, col, "┃", &screen->accent);
  }
}

static void frame(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_UI_PANEL *panel) {
  const CTUI_CELL *style = &screen->frame;
  DAW_UI_PANEL own;
  const DAW_UI_PANEL *ui_panel = panel;
  /* a rack's own part framed as a device's is, its switch on its strip */
  const int rack = ui_panel->dev &&
                   ui_panel->dev->type->role == DAW_ROLE_RACK &&
                   !ui_panel->folded;

  if (rack) {
    strip(screen, comp, ui_panel);
    if (!ui_panel->own_w) {
      return;
    }

    own = *ui_panel;
    own.col = ui_panel->own_col;
    own.w = ui_panel->own_w;
    ui_panel = &own;
  }

  int row = ui_panel->row;
  int row1 = ui_panel->row + ui_panel->h - 1;
  int col = ui_panel->col;
  int col1 = ui_panel->col + ui_panel->w - 1;

  if (!etched(screen, ui_panel)) {
    for (int x = col + 1; x < col1; x++) {
      area_put(screen, comp, row, x, "─", style);
      area_put(screen, comp, row1, x, "─", style);
    }

    for (int y = row + 1; y < row1; y++) {
      area_put(screen, comp, y, col, "│", style);
      area_put(screen, comp, y, col1, "│", style);
    }

    area_put(screen, comp, row, col, "┌", style);
    area_put(screen, comp, row, col1, "┐", style);
    area_put(screen, comp, row1, col, "└", style);
    area_put(screen, comp, row1, col1, "┘", style);
  }

  /* a thin line between its groups, joining the edges (the look's etch
   * has no joins: the line alone); the title written over it after */
  const int drawn = daw_screen_look_drawn(screen);
  for (int g = 1; ui_panel->dev && !ui_panel->folded && g < ui_panel->n_groups;
       g++) {
    const int x = ui_panel->groups[g].col - DAW_UI_GROUP_GAP;
    for (int y = row + 1; y < row1; y++) {
      area_put(screen, comp, y, x, "│", style);
    }

    if (!drawn) {
      area_put(screen, comp, row, x, "┬", style);
      area_put(screen, comp, row1, x, "┴", style);
    }
  }

  if (!ui_panel->dev) {
    area_text(screen, comp, row, col + 1, " Mixer ", ui_panel->w - 2,
              ui_panel->mixer->mute ? &screen->dim : &screen->text, 0);
    return;
  }

  if (!rack) {
    area_put(screen, comp, row, col + 1,
             dev_off(screen, ui_panel->dev) ? "○" : "●",
             dev_off(screen, ui_panel->dev) ? &screen->dim : &screen->accent);
  }

  char name[400];
  char title[300];
  const char *dn = daw_device_title(ui_panel->dev, title, sizeof title);

  if (ui_panel->folded) {
    /* its name upright (d10a) */
    upright(screen, comp, row + 1, row1 - 1, col + 1, dn,
            dev_off(screen, ui_panel->dev) ? &screen->dim : &screen->text);
    handle(screen, comp, row1, col + 1, ui_panel->dev);
    return;
  }

  /* a rack's is on its strip: its own part's title starts after the corner */
  const int name_x = col + DAW_UI_HANDLE_X + (rack ? 0 : 1);
  if (!rack) {
    handle(screen, comp, row, col + DAW_UI_HANDLE_X, ui_panel->dev);
  }

  const DAW_ROUTE *route = daw_ui_route(ui_panel->dev, NULL);
  const DAW_TRACK *from =
      route ? daw_ui_track_by_id(screen->p, route->track) : NULL;

  snprintf(name, sizeof name, " %s ", dn);
  if (from) {
    char src[300];
    snprintf(src, sizeof src, "← %s%s", from->name,
             route->tap == DAW_TAP_POST_MIXER ? " (mixer)" : "");

    if (ctui_utf8_width(dn) + ctui_utf8_width(src) + 3 <= col1 - name_x) {
      snprintf(name, sizeof name, " %s %s ", dn, src);
    }

    else {
      /* too narrow: its source on the bottom edge */
      char edge[304];
      snprintf(edge, sizeof edge, " %s ", src);
      area_text(screen, comp, row1, col + 1, edge, ui_panel->w - 2,
                dev_off(screen, ui_panel->dev) ? &screen->dim : &screen->text,
                0);
    }
  }

  if (ui_panel->dev->type->sends_midi) {
    /* a MIDI Out's port on the bottom edge (m4a; `group` picks it) */
    char port[200];
    char edge[420];

    daw_ui_port_label(ui_panel->dev, screen->ui_ports, screen->n_ports, port,
                      sizeof port);
    snprintf(edge, sizeof edge, " → %s ", port);

    if (ui_panel->dev->type->takes_audio) {
      /* and an External Instrument's input (m4c; K picks it) */
      char input[192];
      daw_ui_input_label(&ui_panel->dev->audio_in, screen->ui_srcs,
                         screen->n_srcs, input, sizeof input);
      snprintf(edge, sizeof edge, " → %s ← %s ", port, input);
    }

    area_text(screen, comp, row1, col + 1, edge, ui_panel->w - 2,
              dev_off(screen, ui_panel->dev) || !ui_panel->dev->port
                  ? &screen->dim
                  : &screen->text,
              0);
  }

  area_text(screen, comp, row, name_x, name, col1 - name_x,
            dev_off(screen, ui_panel->dev) ? &screen->dim : &screen->text, 0);
  const int name_w = ctui_utf8_width(name);

  for (int g = 1; !drawn && g < ui_panel->n_groups; g++) {
    /* a join at its end */
    if (ui_panel->groups[g].col - DAW_UI_GROUP_GAP == name_x + name_w - 1) {
      area_put(screen, comp, row, name_x + name_w - 1, "┬", style);
    }
  }

  /* a plugin's latency, or that it crashed, at the top edge's end */
  if (ui_panel->dev->type->plugin) {
    char st[96];
    const DAW_PLUGIN_STATUS status =
        daw_screen_plugin_status(screen, ui_panel->dev, st, sizeof st);
    /* running: " 5.3 ms ⧉ ┐" -- its own editor's mark, lit while shown
     * (a click there, or e, toggles it) */
    const int run = status == DAW_PLUGIN_RUNNING && ui_panel->w > 10;
    const int w = ctui_utf8_width(st);
    const int end = run ? col1 - 3 : col1;

    if (w && w < ui_panel->w - 9) {
      area_text(screen, comp, row, end - w, st, w,
                run ? &screen->dim : &screen->warn, 0);
    }

    if (run) {
      area_put(screen, comp, row, col1 - 3, " ", &screen->frame);
      area_put(
          screen, comp, row, col1 - 2, "⧉",
          daw_plugins_editor_shown(ui_panel->dev, daw_engine_plan(screen->e))
              ? &screen->accent
              : &screen->dim);
      area_put(screen, comp, row, col1 - 1, " ", &screen->frame);
    }
  }

  else if (ui_panel->w > 10) {
    /* a built-in's latency (d9c: a lookahead), there too */
    const uint32_t lat =
        daw_plan_device_latency(daw_engine_plan(screen->e), ui_panel->dev->id);
    char st[32];
    daw_screen_ms_text(screen, lat, st, sizeof st);
    const int w = ctui_utf8_width(st);

    if (lat && name_x + name_w <= col1 - w) {
      /* beside the name */
      area_text(screen, comp, row, col1 - w, st, w, &screen->dim, 0);
    }

    else if (lat && !ui_panel->n_groups && w <= ui_panel->w - 2) {
      /* or under it */
      area_text(screen, comp, row1, col1 - w, st, w, &screen->dim, 0);
    }
  }

  /* a plugin with no knobs picked: where they come from */
  uint32_t knob;
  if (ui_panel->dev->type->plugin &&
      !daw_ui_plugin_knobs(ui_panel->dev, &knob, 1) && ui_panel->h > 3) {
    area_text(screen, comp, row + 2, col + 2, "c  parameters", ui_panel->w - 4,
              &screen->dim, 0);
  }

  /* the groups' names in the bottom border, under their columns; a
   * folded one's upright in its column */
  /* a rack's (d13b): none while its macros are all it has, a modulator's
   * by its name ("LFO 1"); an effect rack's Mix (v4b) as it's called */
  const int any_rack = ui_panel->dev->type->role == DAW_ROLE_RACK;
  for (int g = 0;
       g < ui_panel->n_groups && (!any_rack || ui_panel->n_groups > 1); g++) {
    uint32_t group = ui_panel->groups[g].group;
    char gname[32];
    const char *gain_text = group < ui_panel->dev->type->n_groups
                                ? ui_panel->dev->type->groups[group]
                                : "";

    if (any_rack && group >= 1 && group <= DAW_RACK_MODS) {
      gain_text = daw_ui_rack_mod_name(ui_panel->dev, (int)group - 1, gname,
                                       sizeof gname);
    }

    if (group < ui_panel->dev->type->n_groups && ui_panel->groups[g].folded) {
      upright(screen, comp, row + 1, row1 - 1, ui_panel->groups[g].col + 1,
              gain_text,
              dev_off(screen, ui_panel->dev) ? &screen->dim : &screen->text);
    }

    else if (group < ui_panel->dev->type->n_groups) {
      snprintf(name, sizeof name, " %s ", gain_text);
      area_text(screen, comp, row1, ui_panel->groups[g].col, name,
                ui_panel->groups[g].w - 1,
                dev_off(screen, ui_panel->dev) ? &screen->dim : &screen->text,
                0);
    }
  }
}

static void rack_list(SCREEN *screen, CTUI_COMPOSITOR *comp,
                      const DAW_UI_PANEL *panel) {
  /* an effect rack's split (d10d): the chains past its parts dim, the
   * split named at the list's foot */
  static const char *const SPLITS[] = {NULL,          "Bands",
                                       "Mid / Side",  "Left / Right",
                                       "Bands 12 dB", "Bands linear"};
  const size_t parts = daw_rack_parts(panel->dev);
  const int effect = !strcmp(panel->dev->type->id, DAW_EFFECT_RACK);
  const int foot = panel->row + panel->h - 2;

  if (effect && panel->dev->split > 0 &&
      panel->dev->split <= DAW_RACK_BANDS_LINEAR &&
      foot > panel->row + (int)panel->dev->n_chains) {
    char what[32];
    snprintf(what, sizeof what, " ◧ %s", SPLITS[panel->dev->split]);
    area_text(screen, comp, foot, panel->own_col + 1, what, DAW_UI_LIST_W,
              &screen->dim, 0);
  }

  for (size_t k = 0; k < panel->dev->n_chains; k++) {
    const DAW_CHAIN *chain = panel->dev->chains[k];
    int row = panel->row + 1 + (int)k;
    int col = panel->own_col + 1;
    int sel = (int)k == panel->chain;
    const CTUI_CELL *style =
        sel ? &screen->sel : (k >= parts ? &screen->dim : &screen->text);

    if (sel) {
      for (int x = 0; x < DAW_UI_LIST_W; x++) {
        area_put(screen, comp, row, col + x, " ", style);
      }
    }

    char name[96];
    snprintf(name, sizeof name, "%s%s", sel ? "▸" : " ",
             chain->name ? chain->name : "Chain");
    area_text(screen, comp, row, col, name, DAW_UI_LIST_W - 5, style, 0);
    area_put(screen, comp, row, col + DAW_UI_LIST_W - 4, "M",
             chain->mixer.mute ? &screen->accent
                               : (sel ? style : &screen->dim));
    area_put(screen, comp, row, col + DAW_UI_LIST_W - 2, "S",
             chain->mixer.solo ? &screen->accent
                               : (sel ? style : &screen->dim));
  }
}

/* a drum rack's pads: a pad's name and note, the one shown in the
 * selection's colour, those sounding lit, empty ones dim */
static void pads(SCREEN *screen, CTUI_COMPOSITOR *comp,
                 const DAW_UI_PANEL *panel) {
  const DAW_DEVICE *rack = panel->dev;
  for (int gy = 0; gy < panel->pad_rows; gy++) {
    for (int gx = 0; gx < DAW_UI_PADS_X; gx++) {
      int note = daw_ui_pad_note(panel, gx, gy);
      int idx = daw_ui_pad_chain(rack, note);
      int row = panel->row + 1 + gy * DAW_UI_PAD_H;
      int col = panel->own_col + 1 + gx * DAW_UI_PAD_W;
      int lit =
          note <= 127 && (screen->held[note] > 0 || screen->midi_held[note]);
      const CTUI_CELL *style = idx >= 0 && idx == panel->chain ? &screen->sel
                               : lit                           ? &screen->accent
                               : idx >= 0                      ? &screen->text
                                                               : &screen->dim;
      char name[64];
      char nn[8];

      snprintf(name, sizeof name, "%s",
               idx >= 0 && rack->chains[idx]->name ? rack->chains[idx]->name
                                                   : "·");
      daw_keys_name(note, nn, sizeof nn);

      for (int x = 0; x < DAW_UI_PAD_W - 1; x++) {
        area_put(screen, comp, row, col + x, " ", style);
        area_put(screen, comp, row + 1, col + x, " ", style);
      }

      area_text(screen, comp, row, col, name, DAW_UI_PAD_W - 1, style, 0);
      area_text(screen, comp, row + 1, col, nn, DAW_UI_PAD_W - 1,
                style == &screen->text ? &screen->dim : style, 0);
    }
  }

  /* its returns (d5b) a row each under the pads: A, B, ... */
  const int w = DAW_UI_PADS_X * DAW_UI_PAD_W - 1;
  for (size_t r = 0; r < rack->n_returns; r++) {
    const DAW_CHAIN *chain = rack->returns[r];
    const int row = panel->row + 1 + panel->pad_rows * DAW_UI_PAD_H + (int)r;
    const int sel = panel->chain == (int)(rack->n_chains + r);
    const CTUI_CELL *style = sel                 ? &screen->sel
                             : chain->mixer.mute ? &screen->dim
                                                 : &screen->text;

    for (int x = 0; x < w; x++) {
      area_put(screen, comp, row, panel->own_col + 1 + x, " ", style);
    }

    char name[96];
    snprintf(name, sizeof name, "%s%c %s", sel ? "▸" : " ", (char)('A' + r),
             chain->name ? chain->name : "Return");
    area_text(screen, comp, row, panel->own_col + 1, name, w - 5, style, 0);
    area_text(screen, comp, row, panel->own_col + w - 4,
              chain->pre ? "Pre" : "Pst", 3,
              chain->pre ? &screen->accent : (sel ? style : &screen->dim), 0);
  }
}

/* the drum rack the devices' keys are about: the one around the focused
 * knob, else the first shown */
static DAW_DEVICE *drum_rack(SCREEN *screen) {
  const DAW_UI_PANEL *in =
      screen->focus >= 0
          ? &screen->lo.panel[screen->lo.slot[screen->focus].panel]
          : NULL;
  DAW_DEVICE *first = NULL;
  DAW_DEVICE *around = NULL;

  for (int i = 0; i < screen->lo.n_panels; i++) {
    const DAW_UI_PANEL *panel = &screen->lo.panel[i];
    if (!panel->pad_rows) {
      continue;
    }

    first = first ? first : panel->dev;
    if (in && in->row >= panel->row && in->col >= panel->col &&
        in->col < panel->col + panel->w) {
      around = panel->dev; /* the innermost: later panels sit inside */
    }
  }

  return around ? around : first;
}

void daw_screen_rack_return_new(SCREEN *screen) {
  DAW_DEVICE *rack = drum_rack(screen);
  if (!rack) {
    snprintf(screen->msg, sizeof screen->msg,
             "ctrl+alt+T here makes a drum rack's return: none shown.");
    return;
  }

  daw_screen_edit(screen, "Create return chain");
  DAW_CHAIN *return_chain = daw_rack_add_return(rack, "Return");

  if (!return_chain ||
      !daw_edit_return_added(screen->h, rack, rack->n_returns - 1)) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "%d returns at most.", DAW_SENDS);
    return;
  }

  daw_screen_done(screen);
  daw_screen_show_chain(screen, rack,
                        (int)(rack->n_chains + rack->n_returns - 1));
  screen->focus = -1;
  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg,
           "%c Return: a adds an effect to it; the pads' sends %c feed it.",
           (char)('A' + rack->n_returns - 1),
           (char)('A' + rack->n_returns - 1));
}

void daw_screen_rack_return_delete(SCREEN *screen) {
  DAW_DEVICE *rack = drum_rack(screen);
  const int idx = rack ? daw_screen_shown_chain(screen, rack) : -1;
  const int ret = idx - (rack ? (int)rack->n_chains : 0);

  if (!rack || ret < 0 || ret >= (int)rack->n_returns) {
    snprintf(screen->msg, sizeof screen->msg,
             "Show a drum rack's return to delete it.");
    return;
  }

  daw_screen_edit(screen, "Delete return chain");
  /* the pads' sends after it move down one */
  for (size_t i = 0; i < rack->n_chains; i++) {
    float *send = rack->chains[i]->mixer.send;
    daw_edit_touch(screen->h, send, sizeof(float) * DAW_SENDS);
    memmove(&send[ret], &send[ret + 1],
            sizeof(float) * (size_t)(DAW_SENDS - 1 - ret));
    send[DAW_SENDS - 1] = 0.0f;
  }

  daw_edit_touch_mappings(screen->h);
  daw_edit_return_remove(screen->h, rack, (size_t)ret);
  daw_screen_done(screen);
  daw_screen_show_chain(screen, rack, 0);
  screen->focus = -1;
  daw_screen_reinstall(screen);
}

static int bipolar(const DAW_PARAM_INFO *info) {
  return info->scale == DAW_SCALE_LINEAR && info->min < 0.0f &&
         info->max > 0.0f;
}

/* a mixer's volume: its name, a fader down the slot, the dB under it */
static void fader(SCREEN *screen, CTUI_COMPOSITOR *comp, int i, int focus,
                  int off) {
  const DAW_UI_SLOT *slot = &screen->lo.slot[i];
  const DAW_PARAM_INFO *info = daw_ui_slot_info(&screen->lo, i);
  double norm = daw_param_to_norm(info, daw_screen_slot_value(screen, i));
  area_text(screen, comp, slot->row, slot->col, info->name, DAW_UI_SLOT_W,
            focus ? &screen->sel : (off ? &screen->dim : &screen->text), 1);
  int rows = slot->h - 2;
  int fcol = slot->col + (DAW_UI_SLOT_W - 2) / 2;
  CTUI_LOOK_CONTROL control = {.kind = CTUI_LOOK_CTL_SLIDER,
                               .value = (int)lround(norm * 1000),
                               .max = 1000,
                               .flags = off ? CTUI_LOOK_CTL_OFF : 0};

  if (!daw_screen_area_drawn(screen, comp, slot->row + 1, fcol, &control, 2,
                             rows)) {
    static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄",
                                        "▅", "▆", "▇", "█"};
    int eighths = (int)lround(norm * rows * 8);

    for (int r = 0; r < rows; r++) {
      int e = eighths - (rows - 1 - r) * 8;
      const char *group_name = LOWER[e < 0 ? 0 : (e > 8 ? 8 : e)];

      area_put(screen, comp, slot->row + 1 + r, fcol, group_name,
               off ? &screen->dim : &screen->accent);
      area_put(screen, comp, slot->row + 1 + r, fcol + 1, group_name,
               off ? &screen->dim : &screen->accent);
    }
  }

  char val[112];
  if (focus && screen->typing && screen->typing_for == TYPE_VALUE) {
    snprintf(val, sizeof val, "%.96s▏", screen->text_in);
  }

  else if (daw_screen_slot_value(screen, i) <= info->min) {
    snprintf(val, sizeof val, "-inf dB");
  }

  else {
    daw_param_text(info, daw_screen_slot_value(screen, i), val, sizeof val);
  }

  area_text(screen, comp, slot->row + slot->h - 1, slot->col, val,
            DAW_UI_SLOT_W,
            focus && screen->typing ? &screen->sel
                                    : (off ? &screen->dim : &screen->text),
            1);
}

static void slot(SCREEN *screen, CTUI_COMPOSITOR *comp, int i) {
  const DAW_UI_SLOT *slot = &screen->lo.slot[i];
  DAW_DEVICE *device;
  const DAW_PARAM_INFO *info = daw_screen_slot_info(screen, i, &device);
  int focus = i == screen->focus;
  int off = device ? dev_off(screen, device)
                   : screen->lo.panel[slot->panel].mixer->mute;

  if (slot->kind == DAW_UI_SLOT_HANDLE) {
    return; /* its picture's to draw */
  }

  if (slot->kind != DAW_UI_SLOT_KNOB) {
    daw_screen_mod_part(screen, comp, i);
    return;
  }

  if (!device && slot->param == DAW_UI_MIXER_VOLUME) {
    fader(screen, comp, i, focus, off);
    return;
  }

  /* what moves it: a macro's number, a learned controller's mark */
  int mn = 0;
  char learned[32] = "";
  DAW_UI_MAP_KIND kind = device ? daw_ui_mapping(screen->p, device, slot->param,
                                                 &mn, learned, sizeof learned)
                                : DAW_UI_MAP_NONE;
  const int tag_w = kind == DAW_UI_MAP_NONE ? 0 : 2;
  /* a mixer's send (d5b): by its return's letter */
  const int send = !device && slot->param >= DAW_UI_MIXER_SEND
                       ? (int)slot->param - DAW_UI_MIXER_SEND
                       : -1;
  char label[16];
  snprintf(label, sizeof label, "send %c", 'A' + (send < 0 ? 0 : send));
  /* its lane's dot (Ableton's: grey while overridden), else -- without
   * the look's ring -- a mark that the matrix moves it; while a source
   * is dragged, the knobs it can go onto lit */
  double norm = daw_param_to_norm(info, daw_screen_slot_value(screen, i));
  int mod_lo;
  int mod_hi;
  daw_screen_knob_sweep(screen, i, norm, &mod_lo, &mod_hi);

  const DAW_ENVELOPE *env = daw_screen_slot_env(screen, i);
  const int mark_w = env || (mod_lo != mod_hi && !ctui_drawn_on()) ? 1 : 0;
  const int target = daw_screen_mod_target(screen, i);

  if (env) {
    area_text(screen, comp, slot->row, slot->col, "●", 1,
              env->off ? &screen->dim : &screen->warn, 0);
  }

  else if (mark_w) {
    area_text(screen, comp, slot->row, slot->col, "~", 1, &screen->accent, 0);
  }

  area_text(
      screen, comp, slot->row, slot->col + mark_w,
      send >= 0 ? label
      : device  ? daw_ui_param_label(device, slot->param)
                : daw_ui_label(info),
      DAW_UI_SLOT_W - tag_w - mark_w,
      focus || (target && screen->mdrag.slot == i)
          ? &screen->sel
          : (target ? &screen->accent : (off ? &screen->dim : &screen->text)),
      1);
  if (kind != DAW_UI_MAP_NONE) {
    char tag[8];
    snprintf(tag, sizeof tag, kind == DAW_UI_MAP_MACRO ? "M%d" : " •", mn);
    area_text(screen, comp, slot->row, slot->col + DAW_UI_SLOT_W - 2, tag, 2,
              &screen->accent, 0);
  }

  const int kr = slot->row + 1;
  const int kc = slot->col + (DAW_UI_SLOT_W - KNOB_COLS) / 2;
  int drawn = 0;

  if (daw_screen_area_any(screen, kr, kc, KNOB_COLS,
                          info->scale == DAW_SCALE_TOGGLE ? 1 : KNOB_ROWS)) {
    CTUI_LOOK_CONTROL control = {0};
    unsigned flags =
        (off ? CTUI_LOOK_CTL_OFF : 0) | (focus ? CTUI_LOOK_CTL_FOCUSED : 0);

    if (info->scale == DAW_SCALE_TOGGLE) {
      control.kind = CTUI_LOOK_CTL_TOGGLE;
      control.flags = flags | (norm >= 0.5 ? CTUI_LOOK_CTL_CHECKED : 0);
      drawn =
          daw_screen_area_drawn(screen, comp, kr, kc, &control, KNOB_COLS, 1);
    }

    else {
      control.kind = CTUI_LOOK_CTL_KNOB;
      control.value = (int)lround(norm * 1000);
      control.max = 1000;
      control.span =
          bipolar(info) ? (int)lround(daw_param_to_norm(info, 0.0f) * 1000) : 0;
      control.flags = flags;
      control.mod_lo = mod_lo;
      control.mod_hi = mod_hi;

      if (daw_screen_knob_now(screen, i, &control.mod_at)) {
        control.flags |= CTUI_LOOK_CTL_MOD_AT;
      }

      drawn = daw_screen_area_drawn(screen, comp, kr, kc, &control, KNOB_COLS,
                                    KNOB_ROWS);
    }
  }

  if (!drawn) {
    char bar[64];
    if (info->scale == DAW_SCALE_TOGGLE) {
      snprintf(bar, sizeof bar, "%s", norm >= 0.5 ? "[on]" : "[  ]");
    }

    else {
      daw_ui_bar(bar, sizeof bar, norm, DAW_UI_SLOT_W - 2);
    }

    area_text(screen, comp, slot->row + 1, slot->col + 1, bar,
              DAW_UI_SLOT_W - 2, off ? &screen->dim : &screen->accent,
              info->scale == DAW_SCALE_TOGGLE);
  }

  char val[112];
  const int typing =
      focus && screen->typing && screen->typing_for == TYPE_VALUE;
  const CTUI_CELL *vs =
      typing ? &screen->sel : (off ? &screen->dim : &screen->text);

  if (typing) {
    snprintf(val, sizeof val, "%.96s▏", screen->text_in);
  }

  else if (screen->learning && device) {
    /* learning: what each knob answers to */
    snprintf(val, sizeof val, "%s", learned[0] ? learned : "--");
    vs = focus ? &screen->sel : learned[0] ? &screen->accent : &screen->dim;
  }

  else if (send >= 0 && daw_screen_slot_value(screen, i) <= info->min) {
    snprintf(val, sizeof val, "-inf dB");
  }

  else if (device) {
    daw_screen_param_text(screen, device, slot->param,
                          daw_screen_slot_value(screen, i), val, sizeof val);
  }

  else {
    daw_param_text(info, daw_screen_slot_value(screen, i), val, sizeof val);
  }

  area_text(screen, comp, slot->row + 3, slot->col, val, DAW_UI_SLOT_W, vs, 1);
}

/* the whole chain in miniature for its scrollbar (Ableton's overview):
 * a cell of the layout a colour -- each device's panel the track's
 * colour, darker outside its knobs (deeper in racks lighter, the focused
 * device's the accent, one switched off grey) */
static void chain_map(SCREEN *screen, uint32_t *len, int map_w, int map_h) {
  const unsigned char *DARK = daw_ui_pal_get(DAW_PAL_DARK);
  const unsigned char *WHITE = daw_ui_pal_get(DAW_PAL_WHITE);
  const unsigned char *GREY = daw_ui_pal_get(DAW_PAL_GREY);
  unsigned char MIXER[3];
  daw_ui_pal((const unsigned char[3]){0x80, 0x88, 0x98}, MIXER);
  unsigned char base[3];
  memcpy(base, daw_screen_track_rgb(screen, screen->track), 3);
  DAW_DEVICE *focus = daw_screen_selected(screen);

  for (int i = 0; i < screen->lo.n_panels; i++) {
    const DAW_UI_PANEL *panel = &screen->lo.panel[i];
    unsigned char col[3];
    unsigned char face[3];
    unsigned char knob[3];

    memcpy(col,
           !panel->dev                   ? MIXER
           : dev_off(screen, panel->dev) ? GREY
           : panel->dev == focus         ? screen->look.color[CTUI_LOOK_ACCENT]
                                         : base,
           3);
    daw_screen_mix(face, col, DARK,
                   62 - 12 * (panel->depth < 3 ? panel->depth : 3));
    daw_screen_mix(knob, col, WHITE, 20);
    const uint32_t flags = CTUI_LOOK_CTL_TINT | (uint32_t)face[0] << 16 |
                           (uint32_t)face[1] << 8 | face[2];
    const uint32_t idx = CTUI_LOOK_CTL_TINT | (uint32_t)knob[0] << 16 |
                         (uint32_t)knob[1] << 8 | knob[2];

    for (int y = panel->row; y < panel->row + panel->h && y < map_h; y++) {
      for (int x = panel->col; y >= 0 && x < panel->col + panel->w && x < map_w;
           x++) {
        if (x >= 0) {
          len[(size_t)y * (size_t)map_w + (size_t)x] = flags;
        }
      }
    }

    for (int j = 0; j < screen->lo.n_slots; j++) {
      const DAW_UI_SLOT *slot = &screen->lo.slot[j];
      if (slot->panel != i) {
        continue;
      }

      const int w = daw_ui_slot_w(slot) - 1;
      const int h = slot->h - 1;

      for (int y = slot->row + 1; y < slot->row + h && y < map_h; y++) {
        for (int x = slot->col; y >= 0 && x < slot->col + w && x < map_w; x++) {
          if (x >= 0) {
            len[(size_t)y * (size_t)map_w + (size_t)x] = idx;
          }
        }
      }
    }
  }
}

void daw_screen_chain_view(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track) {
    daw_screen_put(screen, comp, screen->area_row, screen->area_col,
                   "No tracks.", &screen->dim);
    return;
  }

  daw_screen_chain_glide_step(screen, comp);
  daw_screen_chain_glide_begin(screen); /* moving: the columns on its way, one
                                    * more (the layer's spill) */

  for (int i = 0; i < screen->lo.n_panels; i++) {
    frame(screen, comp, &screen->lo.panel[i]);
    if (screen->lo.panel[i].folded) {
      continue;
    }

    if (screen->lo.panel[i].pad_rows) {
      pads(screen, comp, &screen->lo.panel[i]);
    }

    else if (screen->lo.panel[i].dev &&
             screen->lo.panel[i].dev->type->role == DAW_ROLE_RACK &&
             screen->lo.panel[i].list) {
      rack_list(screen, comp, &screen->lo.panel[i]);
    }
  }

  daw_screen_mod_views(screen, comp);
  for (int i = 0; i < screen->lo.n_slots; i++) {
    /* those scrolled away skipped */
    const DAW_UI_SLOT *ui_slot = &screen->lo.slot[i];
    if (daw_screen_area_any(screen, ui_slot->row, ui_slot->col - 2,
                            daw_ui_slot_w(ui_slot) + 4,
                            ui_slot->h > 0 ? ui_slot->h : 1)) {
      slot(screen, comp, i);
    }
  }

  for (int i = 0; i < screen->lo.n_panels; i++) {
    const DAW_UI_PANEL *panel = &screen->lo.panel[i];
    if (panel->plus_col >= 0 && !panel->folded) {
      /* a rack's empty chain */
      area_text(screen, comp, panel->row + (panel->h > 2 ? panel->h / 2 : 1),
                panel->plus_col, "[+]", DAW_UI_PLUS_W, &screen->dim, 0);
    }
  }

  if (screen->lo.plus_col >= 0) {
    /* a device added there (a click: the picker; a right click: a menu) */
    const int row = screen->lo.h > 2 ? screen->lo.h / 2 : 1;
    area_text(screen, comp, row, screen->lo.plus_col, "[+]", DAW_UI_PLUS_W,
              &screen->dim, 0);
  }

  drop_mark(screen, comp);
  daw_screen_chain_glide_end(screen);
  daw_screen_chain_glide_layer(
      screen, comp,
      screen->area_h > 1 && screen->lo.w > screen->area_w ? screen->area_h - 1
                                                          : screen->area_h);

  /* more left or right: a scrollbar along the area's last row (a click
   * or a drag there scrolls), an arrow either side */
  if (screen->area_h > 1 && screen->lo.w > screen->area_w) {
    uint32_t *len = daw_screen_mini(screen, screen->lo.w, screen->lo.h);
    if (len) {
      chain_map(screen, len, screen->lo.w, screen->lo.h);
    }

    daw_screen_overview(screen, comp, screen->area_row + screen->area_h - 1,
                        screen->area_col, screen->area_w, 0, screen->scroll,
                        screen->lo.w, screen->area_w, len,
                        len ? screen->lo.w : 0, len ? screen->lo.h : 0, 0);
  }

  if (screen->scroll > 0) {
    daw_screen_put(screen, comp, screen->area_row + screen->area_h / 2,
                   screen->area_col - 1, "◀", &screen->accent);
  }

  if (screen->lo.w - screen->scroll > screen->area_w) {
    daw_screen_put(screen, comp, screen->area_row + screen->area_h / 2,
                   screen->area_col + screen->area_w, "▶", &screen->accent);
  }
}

/* the device picker's box (ui/picker.h's rows): its place on the screen
 * and the rows of entries it shows (the search above them, the keys'
 * line below), its first shown kept so the cursor is among them */
int daw_screen_pick_box(SCREEN *screen, int rows, int cols, int *x0, int *y0,
                        int *w, int *h) {
  *w = cols < 46 ? cols : 46;
  *h = (int)screen->pk.n_rows + 5;
  *h = *h < 9 ? 9 : *h;
  *h = *h > rows ? rows : *h;
  *x0 = (cols - *w) / 2;
  *y0 = (rows - *h) / 2;
  const int visible = *h - 5 > 1 ? *h - 5 : 1;

  daw_picker_scroll(&screen->pk, visible);
  return visible;
}

void daw_screen_picker_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                            int cols) {
  int x0;
  int y0;
  int w;
  int h;
  const int visible = daw_screen_pick_box(screen, rows, cols, &x0, &y0, &w, &h);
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
  int inst = 0;

  for (size_t i = 0; i < screen->pk.n && !inst; i++) {
    inst = screen->pk.e[i].instrument;
  }

  daw_screen_put_cut(screen, comp, y0, x0 + 2,
                     inst ? " ADD A DEVICE " : " ADD AN EFFECT ", w - 4,
                     &screen->accent);
  /* the search */
  if (screen->pk.search[0]) {
    char line[96];
    snprintf(line, sizeof line, "/ %s▏", screen->pk.search);
    daw_screen_put_cut(screen, comp, y0 + 1, x0 + 2, line, w - 4,
                       &screen->text);
  }

  else {
    daw_screen_put_cut(screen, comp, y0 + 1, x0 + 2, "/ type to search", w - 4,
                       &screen->dim);
  }

  if (!screen->pk.n_rows) {
    daw_screen_put_cut(screen, comp, y0 + 2, x0 + 4, "Nothing matches.", w - 6,
                       &screen->dim);
  }

  for (int r = 0; r < visible && screen->pk.top + r < (int)screen->pk.n_rows;
       r++) {
    const int i = screen->pk.top + r;
    const int y = y0 + 2 + r;
    const DAW_PICK_ROW *row = &screen->pk.rows[i];
    const int on = i == screen->pk.sel;
    const CTUI_CELL *style = on ? &screen->sel : &screen->text;

    daw_screen_fill(screen, comp, y, x0 + 1, w - 2, " ", style);
    if (row->kind == DAW_PICK_ROW_HEAD) {
      char label[64];
      char name[16];
      const int open = screen->pk.search[0] || screen->pk.open & 1u << row->cat;

      snprintf(label, sizeof label, "%s %s", open ? "▾" : "▸",
               daw_pick_cat_name(row->cat));
      snprintf(name, sizeof name, "%d", row->entry);
      daw_screen_put_cut(screen, comp, y, x0 + 2, label, w - 9,
                         on ? style : &screen->accent);
      daw_screen_put_cut(screen, comp, y, x0 + w - 2 - (int)strlen(name), name,
                         4, on ? style : &screen->dim);
    }

    else if (row->kind == DAW_PICK_ROW_SEP) {
      daw_screen_put_cut(screen, comp, y, x0 + 4, "── plugins ──", w - 6,
                         &screen->dim);
    }

    else {
      const DAW_PICK_ENTRY *entry = &screen->pk.e[row->entry];
      int value_w = entry->vendor ? ctui_utf8_width(entry->vendor) : 0;

      value_w = value_w > (w - 8) / 2 ? (w - 8) / 2 : value_w;
      daw_screen_put_cut(screen, comp, y, x0 + 4, entry->type->name,
                         w - 6 - (value_w ? value_w + 1 : 0), style);

      if (value_w) {
        daw_screen_put_cut(screen, comp, y, x0 + w - 2 - value_w, entry->vendor,
                           value_w, on ? style : &screen->dim);
      }
    }
  }

  /* more above or below: an arrow on the border */
  if (screen->pk.top > 0) {
    daw_screen_put(screen, comp, y0, x0 + w - 3, "▲", &screen->accent);
  }

  if (screen->pk.top + visible < (int)screen->pk.n_rows) {
    daw_screen_put(screen, comp, y1, x0 + w - 3, "▼", &screen->accent);
  }

  daw_screen_put_cut(screen, comp, y1 - 1, x0 + 2,
                     "Enter add  ←→ fold  Esc close", w - 4, &screen->dim);
}

void daw_screen_move_focus(SCREEN *screen, int dir) {
  int n_slots = screen->lo.n_slots;
  if (!n_slots) {
    return;
  }

  screen->typing = 0;
  screen->gesture++;

  if (screen->focus < 0 && screen->dev_sel && dir > 0) {
    /* the selected one's first */
    const DAW_DEVICE *device = daw_screen_selected(screen);
    for (int i = 0; device && i < n_slots; i++) {
      if (screen->lo.panel[screen->lo.slot[i].panel].dev == device) {
        screen->focus = i;
        return;
      }
    }
  }

  screen->focus = screen->focus < 0 ? (dir > 0 ? 0 : n_slots - 1)
                                    : (screen->focus + dir + n_slots) % n_slots;
}

void daw_screen_step_focus(SCREEN *screen, int dir, int fine, int big) {
  if (screen->focus < 0) {
    daw_screen_move_focus(screen, 1);
    return;
  }

  DAW_DEVICE *device;
  const DAW_PARAM_INFO *info =
      daw_screen_slot_info(screen, screen->focus, &device);
  float value = daw_screen_slot_value(screen, screen->focus);

  for (int i = 0; i < (big ? 10 : 1); i++) {
    value = daw_ui_step(info, value, dir, fine);
  }

  daw_screen_set_param(screen, screen->focus, value);
}

void daw_screen_begin_typing(SCREEN *screen) {
  if (screen->focus < 0) {
    return;
  }

  DAW_DEVICE *device;
  const DAW_PARAM_INFO *info =
      daw_screen_slot_info(screen, screen->focus, &device);

  if (device) {
    daw_screen_param_text(screen, device, screen->lo.slot[screen->focus].param,
                          daw_screen_slot_value(screen, screen->focus),
                          screen->text_in, sizeof screen->text_in);
  }

  else {
    daw_param_text(info, daw_screen_slot_value(screen, screen->focus),
                   screen->text_in, sizeof screen->text_in);
  }

  screen->typing = 1;
  screen->typing_for = TYPE_VALUE;
}

void daw_screen_bypass(SCREEN *screen, DAW_DEVICE *device) {
  char label[96];
  snprintf(label, sizeof label, "%s %s",
           device->bypass ? "Turn on" : "Turn off", device->type->name);
  daw_screen_edit(screen, label);
  daw_edit_touch(screen->h, &device->bypass, sizeof device->bypass);
  device->bypass = !device->bypass;
  daw_screen_done(screen);
  daw_screen_reinstall(screen);
}

/* the focused knob's device, NULL for none or a mixer's */
DAW_DEVICE *daw_screen_focused(SCREEN *screen) {
  DAW_DEVICE *device = NULL;
  if (screen->focus >= 0) {
    daw_screen_slot_info(screen, screen->focus, &device);
  }

  return device;
}

DAW_DEVICE *daw_screen_selected(SCREEN *screen) {
  if (screen->focus >= 0) {
    return daw_screen_focused(screen);
  }

  return screen->dev_sel ? daw_project_device(screen->p, screen->dev_sel)
                         : NULL;
}

void daw_screen_select_device(SCREEN *screen, const DAW_DEVICE *device) {
  if (device && daw_screen_focused(screen) == device) {
    return;
  }

  screen->focus = -1;
  screen->dev_sel = device ? device->id : 0;
  const int p = daw_ui_panel_of(&screen->lo, device);

  screen->dev_sel_col =
      p >= 0 ? screen->lo.panel[p].col : -1; /* seen where it is */
}

int daw_screen_default_name(const DAW_TRACK *track) {
  int count = 0;
  int used = 0;

  if (sscanf(track->name, "%d Audio%n", &count, &used) == 1 && used > 0 &&
      !track->name[used]) {
    return 1;
  }

  used = 0;
  return sscanf(track->name, "%d MIDI%n", &count, &used) == 1 && used > 0 &&
         track->name[used] == '\0';
}

/* the picker's entries for the selected track: instruments when it's a
 * MIDI track without one, its MIDI effects, the effects, the racks that
 * fit -- ours and the plugins found (the Plugins place's list) */
static int pick_fill(SCREEN *screen, const DAW_TRACK *track) {
  DAW_PICKER *picker = &screen->pk;
  const DAW_DEVICE_TYPE *types[DAW_UI_PICK_MAX];
  const int inst = track && track->kind == DAW_TRACK_MIDI &&
                   !daw_ui_has_instrument(&track->chain);
  int ok = 1;
  int count;

  if (inst) {
    count = daw_ui_instruments(types, DAW_UI_PICK_MAX);
    for (int i = 0; i < count; i++) {
      ok &=
          daw_picker_add(picker, types[i], NULL, daw_pick_cat_of(types[i]), 1);
    }
  }

  if (track && track->kind == DAW_TRACK_MIDI) {
    /* then its MIDI effects (d11) */
    count = daw_ui_midi_effects(types, DAW_UI_PICK_MAX);
    for (int i = 0; i < count; i++) {
      ok &=
          daw_picker_add(picker, types[i], NULL, daw_pick_cat_of(types[i]), 0);
    }
  }

  count = daw_ui_effects(types, DAW_UI_PICK_MAX);
  for (int i = 0; i < count; i++) {
    ok &= daw_picker_add(picker, types[i], NULL, daw_pick_cat_of(types[i]), 0);
  }

  for (size_t i = 0; i < screen->n_plugin_info; i++) {
    const DAW_BROWSER_PLUGIN_INFO *info = &screen->plugin_info[i];
    char id[64];
    snprintf(id, sizeof id, "%s%s", DAW_VST3_TYPE_PREFIX, info->id);
    const DAW_DEVICE_TYPE *pt = daw_device_type(id);
    const int role_ok =
        pt &&
        (pt->role == DAW_ROLE_EFFECT ||
         (inst && pt->role == DAW_ROLE_INSTRUMENT) ||
         (track && track->kind == DAW_TRACK_MIDI && pt->role == DAW_ROLE_MIDI));

    if (role_ok) {
      ok &=
          daw_picker_add(picker, pt, info->vendor ? info->vendor : "",
                         pt->role == DAW_ROLE_MIDI
                             ? DAW_PICK_MIDI
                             : daw_pick_cat_of_sub(info->sub, info->instrument),
                         pt->role == DAW_ROLE_INSTRUMENT);
    }
  }

  return ok;
}

void daw_screen_open_picker(SCREEN *screen) {
  DAW_TRACK *track = daw_screen_track(screen);
  const DAW_PICK_ENTRY *was = daw_picker_current(&screen->pk);
  const DAW_DEVICE_TYPE *last = was ? was->type : NULL;

  daw_picker_clear(&screen->pk);
  screen->picking = 0;
  screen->pick_after = 0;

  if (daw_screen_frozen(screen, track)) {
    return; /* its devices locked (d9e) */
  }

  if (!pick_fill(screen, track)) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
  }

  int inst = 0;
  for (size_t i = 0; i < screen->pk.n && !inst; i++) {
    inst = screen->pk.e[i].instrument;
  }

  if (inst) {
    /* an empty MIDI track: its instrument first */
    screen->pk.open |= 1u << DAW_PICK_INSTRUMENTS;
    last = NULL;
  }

  daw_picker_done(&screen->pk, last);
  if (inst) {
    daw_picker_move(&screen->pk, 1); /* past the heading, onto the first */
  }

  screen->picking = screen->pk.n > 0;
}

/* the picker's entry `idx` added: after the focused device, an instrument at
 * the head of the track's chain */
void daw_screen_pick_add(SCREEN *screen, size_t idx) {
  /* after the focused device, or into the rack whose [+] opened it */
  DAW_DEVICE *after = screen->pick_after
                          ? daw_project_device(screen->p, screen->pick_after)
                          : NULL;
  screen->pick_after = 0;

  if (idx < screen->pk.n) {
    const DAW_PICK_ENTRY *entry = &screen->pk.e[idx];
    daw_screen_add_device(screen, entry->type, entry->instrument,
                          after ? after : daw_screen_selected(screen));
  }
}

/* the picker's entries in a menu: a submenu per category (into top, a
 * menu's 64), ours in each (in screen->pick_menu), then the picker itself for
 * the plugins too; how many in top */
int daw_screen_pick_menu(SCREEN *screen, CTUI_POPMENU_ITEM *top) {
  const int was = screen->picking;
  daw_screen_open_picker(screen);
  screen->picking = was;
  int count = 0;
  int used = 0;
  int plugins = 0;

  for (size_t i = 0; i < screen->pk.n;) {
    const DAW_PICK_CAT category = screen->pk.e[i].cat;
    const int first = used;

    for (; i < screen->pk.n && screen->pk.e[i].cat == category; i++) {
      if (screen->pk.e[i].vendor) {
        plugins++;
      }

      else if (used < DAW_UI_PICK_MAX) {
        screen->pick_menu[used++] =
            (CTUI_POPMENU_ITEM){.label = screen->pk.e[i].type->name,
                                .act = DAW_SCREEN_ACT_DEV_ADD,
                                .arg = (int)i};
      }
    }

    if (used > first && count < 62) {
      top[count++] = (CTUI_POPMENU_ITEM){.label = daw_pick_cat_menu(category),
                                         .sub = screen->pick_menu + first,
                                         .sub_count = used - first};
    }
  }

  if (count) {
    top[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    top[count++] = (CTUI_POPMENU_ITEM){.label = plugins ? "A&ll, plugins too..."
                                                        : "Searc&h...",
                                       .keys = "a",
                                       .act = DAW_SCREEN_ACT_PICKER};
  }

  return count;
}

DAW_CHAIN *daw_screen_midi_place(SCREEN *screen, DAW_TRACK *track,
                                 DAW_DEVICE *device, size_t *at) {
  int owner;
  DAW_CHAIN *chain =
      device ? daw_project_find(screen->p, device, at, &owner) : NULL;

  if (chain && daw_type_midi(device->type)) {
    ++*at;
    return chain;
  }

  if (!chain || !daw_ui_takes_notes(screen->p, chain)) {
    chain = track && track->kind == DAW_TRACK_MIDI ? &track->chain : NULL;
  }

  *at = chain ? daw_ui_midi_end(chain) : 0;
  return chain;
}

/* rack's shown chain when it's empty (where `a` on the rack adds), NULL */
static DAW_CHAIN *shown_empty(SCREEN *screen, const DAW_DEVICE *rack) {
  if (!rack || rack->type->role != DAW_ROLE_RACK) {
    return NULL;
  }

  const int idx = daw_screen_shown_chain(screen, rack);
  DAW_CHAIN *chain = idx >= 0 && (size_t)idx < daw_rack_inner_n(rack)
                         ? daw_rack_inner(rack, (size_t)idx)
                         : NULL;
  return chain && !chain->n_devices ? chain : NULL;
}

void daw_screen_add_device(SCREEN *screen, const DAW_DEVICE_TYPE *type,
                           int instrument, DAW_DEVICE *after) {
  DAW_TRACK *track = daw_screen_track(screen);
  const int midi = daw_type_midi(type);
  DAW_DEVICE *device = instrument || midi ? NULL : after;
  DAW_CHAIN *chain = track ? &track->chain : NULL;
  /* an instrument after the MIDI effects at the head */
  size_t at = !chain       ? 0
              : instrument ? daw_ui_midi_end(chain)
                           : chain->n_devices;
  int owner;

  if (device) {
    chain = daw_project_find(screen->p, device, &at, &owner);
    at++;

    if (chain && daw_ui_midi_chain(screen->p, chain)) {
      /* MIDI effects only there */
      chain = track ? &track->chain : NULL;
      at = chain ? chain->n_devices : 0;
    }
  }

  DAW_CHAIN *empty = instrument ? NULL : shown_empty(screen, after);
  if (midi) {
    chain = daw_screen_midi_place(screen, track, after, &at);
    if (empty && daw_ui_takes_notes(screen->p, empty)) {
      chain = empty;
      at = 0;
    }

    if (!chain) {
      snprintf(screen->msg, sizeof screen->msg,
               "MIDI effects go on a MIDI track.");
      return;
    }
  }

  else if (empty && !daw_ui_midi_chain(screen->p, empty)) {
    chain = empty; /* the rack's shown chain, empty: into it */
    at = 0;
  }

  char label[96];
  snprintf(label, sizeof label, "Add %s", type->name);
  daw_screen_edit(screen, label);
  DAW_DEVICE *dev =
      chain ? daw_edit_insert(screen->h, chain, at, type->id) : NULL;

  if (dev && instrument && daw_screen_default_name(track)) {
    daw_edit_name(screen->h, &track->name, type->name);
  }

  daw_screen_done(screen);
  if (!dev) {
    snprintf(screen->msg, sizeof screen->msg, "No track to put it on.");
    return;
  }

  /* a plugin's: its state from the plugin itself, read back once the
   * plan has made it (the browser's load_plugin) */
  const int plugin =
      !strncmp(type->id, DAW_VST3_TYPE_PREFIX, strlen(DAW_VST3_TYPE_PREFIX));
  if (plugin && !(dev->data = daw_bridge_data_add(screen->p, NULL, 0))) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
  }

  screen->focus_dev = dev->id;
  daw_screen_reinstall(screen);

  if (plugin) {
    const DAW_PLUGIN_STATUS status =
        daw_plugins_status(dev, daw_engine_plan(screen->e), NULL);
    snprintf(screen->msg, sizeof screen->msg, "%s: %s", type->name,
             status == DAW_PLUGIN_LOADING   ? "loading"
             : status == DAW_PLUGIN_RUNNING ? "running"
             : daw_plugins_error(0)[0]      ? daw_plugins_error(0)
                                            : "it didn't load");
  }
}
