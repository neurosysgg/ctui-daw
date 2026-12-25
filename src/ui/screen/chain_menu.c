#define _POSIX_C_SOURCE 200809L
#include "screen_internal.h"

/* --- the devices' menus ----------------------------------------------------
 */

/* the picker's entries as a submenu into sub (the menu's device: after
 * it): a submenu per category; how many */
static int add_items(SCREEN *screen, CTUI_POPMENU_ITEM *sub) {
  return daw_screen_pick_menu(screen, sub);
}

/* `device`'s groups as a submenu (checked: folded), each once, in their order
 * on the panel's layout -- those with knobs; how many */
static int section_items(const DAW_DEVICE *device, CTUI_POPMENU_ITEM *sub) {
  int number = 0;
  uint32_t seen = 0;

  for (uint32_t i = 0;
       device->type->groups && i < device->type->n_params && number < 32; i++) {
    const DAW_PARAM_INFO *info = &device->type->params[i];
    const uint32_t group = info->group;

    if (group >= device->type->n_groups || group >= 32 ||
        (seen & (1u << group)) ||
        (info->flags & (DAW_PARAM_HIDDEN | DAW_PARAM_EDITOR))) {
      continue;
    }

    seen |= 1u << group;
    sub[number++] = (CTUI_POPMENU_ITEM){
        .label = device->type->groups[group],
        .act = DAW_SCREEN_ACT_DEV,
        .arg = DAW_SCREEN_DEV_SECTION + (int)group,
        .flags =
            device->folded_groups & (1u << group) ? CTUI_POPMENU_CHECKED : 0};
  }

  return number > 1 ? number : 0;
}

void daw_screen_fold(SCREEN *screen, DAW_DEVICE *device, int group) {
  if (group < 0) {
    device->folded = !device->folded; /* the view's: no undo step (Ableton's) */
  }

  else if (group < 32) {
    device->folded_groups ^= 1u << group;
  }

  /* the focus on its first knob left, none folded away */
  screen->focus = -1;
  daw_screen_select_device(screen, device); /* selected still, folded */
  screen->focus_dev = device->folded ? 0 : device->id;
}

void daw_screen_rack_view(SCREEN *screen, DAW_DEVICE *rack, int knobs) {
  /* the view's, as a fold is: no undo step */
  if (knobs) {
    rack->show_knobs = daw_ui_rack_knobs(rack) ? -1 : 1;
  }

  else {
    rack->show_list = daw_ui_rack_list(rack) ? -1 : 1;
  }

  screen->focus = -1;
  daw_screen_select_device(screen, rack);
  screen->focus_dev = knobs && rack->show_knobs > 0 ? rack->id : 0;
}

/* a new chain's name: its part of the rack's split, else Chain `number` */
static void part_name(const DAW_DEVICE *rack, size_t idx, char *buf,
                      size_t number) {
  static const char *const PARTS[][2] = {
      [DAW_RACK_MID_SIDE] = {"Mid", "Side"},
      [DAW_RACK_LEFT_RIGHT] = {"Left", "Right"}};
  const int effect = !strcmp(rack->type->id, DAW_EFFECT_RACK);

  if (effect && daw_rack_banded(rack->split) && idx < DAW_RACK_BANDS_MAX) {
    snprintf(buf, number, "Band %zu", idx + 1);
  }

  else if (effect &&
           (rack->split == DAW_RACK_MID_SIDE ||
            rack->split == DAW_RACK_LEFT_RIGHT) &&
           idx < 2) {
    snprintf(buf, number, "%s", PARTS[rack->split][idx]);
  }

  else {
    snprintf(buf, number, "Chain %zu", idx + 1);
  }
}

static int add_chain(SCREEN *screen, DAW_DEVICE *rack) {
  char name[32];
  part_name(rack, rack->n_chains, name, sizeof name);
  return daw_rack_add_chain(rack, name) &&
         daw_edit_chain_added(screen->h, rack, rack->n_chains - 1);
}

void daw_screen_chain_add(SCREEN *screen, DAW_DEVICE *rack) {
  daw_screen_edit(screen, "Add a chain");
  const int ok = add_chain(screen, rack);

  daw_screen_done(screen);
  if (!ok) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  daw_screen_show_chain(screen, rack, (int)rack->n_chains - 1);
  daw_screen_reinstall(screen);
}

void daw_screen_chain_remove(SCREEN *screen, DAW_DEVICE *rack) {
  const int idx = daw_screen_shown_chain(screen, rack);
  if (idx < 0 || idx >= (int)rack->n_chains || rack->n_chains < 2) {
    snprintf(screen->msg, sizeof screen->msg,
             "A rack keeps one chain at least.");
    return;
  }

  daw_screen_edit(screen, "Delete a chain");
  daw_edit_chain_remove(screen->h, rack, (size_t)idx);
  daw_screen_done(screen);
  daw_screen_show_chain(screen, rack, idx > 0 ? idx - 1 : 0);
  daw_screen_reinstall(screen);
}

void daw_screen_split(SCREEN *screen, DAW_DEVICE *rack, int mode) {
  static const char *const LABELS[] = {"No split",
                                       "Split into bands",
                                       "Split mid / side",
                                       "Split left / right",
                                       "Split into bands at 12 dB",
                                       "Split into bands at linear phase"};
  static const size_t WANT[] = {0, 3, 2, 2, 3, 3};

  if (mode < 0 || mode > DAW_RACK_BANDS_LINEAR || mode == rack->split) {
    return;
  }

  daw_screen_edit(screen, LABELS[mode]);
  daw_edit_touch(screen->h, &rack->split, sizeof rack->split);
  rack->split = mode;

  while (rack->n_chains < WANT[mode] && add_chain(screen, rack)) {
  }

  daw_screen_done(screen);
  daw_screen_reinstall(screen);
}

/* an effect rack's splits as a submenu (checked: its own); how many */
static int split_items(const DAW_DEVICE *device, CTUI_POPMENU_ITEM *sub) {
  static const char *const NAMES[] = {
      "&Whole (no split)", "&Bands",          "&Mid / Side",
      "&Left / Right",     "Bands at &12 dB", "Bands at li&near phase"};
  for (int k = 0; k <= DAW_RACK_BANDS_LINEAR; k++) {
    sub[k] = (CTUI_POPMENU_ITEM){
        .label = NAMES[k],
        .act = DAW_SCREEN_ACT_DEV,
        .arg = DAW_SCREEN_DEV_SPLIT + k,
        .flags = device->split == k ? CTUI_POPMENU_CHECKED : 0};
  }

  return DAW_RACK_BANDS_LINEAR + 1;
}

/* where an effect rack's modulators hear notes from (d13b): its track,
 * or a MIDI track's -- a submenu in menu_sub[5]; how many */
static int notes_items(SCREEN *screen, const DAW_DEVICE *device) {
  CTUI_POPMENU_ITEM *sub = screen->menu_sub[5];
  uint32_t ids[32];
  const int number = daw_ui_notes_sources(screen->p, device, ids, 32);
  const DAW_TRACK *on = device->notes_from
                            ? daw_ui_track_by_id(screen->p, device->notes_from)
                            : NULL;
  int count = 0;

  sub[count++] = (CTUI_POPMENU_ITEM){.label = "&Its own track",
                                     .act = DAW_SCREEN_ACT_DEV,
                                     .arg = DAW_SCREEN_DEV_NOTES,
                                     .flags = CTUI_POPMENU_RADIO |
                                              (on ? 0 : CTUI_POPMENU_CHECKED)};
  for (int i = 0; i < number && count < 33; i++) {
    const DAW_TRACK *track = daw_ui_track_by_id(screen->p, ids[i]);
    sub[count++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(screen, "%s", track->name),
        .act = DAW_SCREEN_ACT_DEV,
        .arg = DAW_SCREEN_DEV_NOTES + 1 + daw_track_index(screen->p, track),
        .flags = CTUI_POPMENU_RADIO | (track == on ? CTUI_POPMENU_CHECKED : 0)};
  }

  return count;
}

/* where a device's sidechain comes from: none, each track but its own
 * and the returns (daw_ui_route_next's; a source that would loop is
 * refused when picked), then post FX or post mixer -- a submenu in
 * menu_sub[6]; how many */
static int sidechain_items(SCREEN *screen, DAW_DEVICE *device) {
  CTUI_POPMENU_ITEM *sub = screen->menu_sub[6];
  DAW_ROUTE *route = daw_ui_route(device, NULL);
  size_t at;
  int owner = -1;
  daw_project_find(screen->p, device, &at, &owner);
  int count = 0;

  sub[count++] = (CTUI_POPMENU_ITEM){
      .label = "&None",
      .act = DAW_SCREEN_ACT_DEV,
      .arg = DAW_SCREEN_DEV_SIDECHAIN,
      .flags = CTUI_POPMENU_RADIO | (route->track ? 0 : CTUI_POPMENU_CHECKED)};
  for (size_t i = 0; i < screen->p->n_tracks && count < 61; i++) {
    const DAW_TRACK *track = screen->p->tracks[i];
    if ((int)i == owner || track->kind == DAW_TRACK_RETURN) {
      continue;
    }

    sub[count++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(screen, "%s", track->name),
        .act = DAW_SCREEN_ACT_DEV,
        .arg = DAW_SCREEN_DEV_SIDECHAIN + 1 + (int)i,
        .flags = CTUI_POPMENU_RADIO |
                 (track->id == route->track ? CTUI_POPMENU_CHECKED : 0)};
  }

  if (route->track) {
    sub[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    sub[count++] = (CTUI_POPMENU_ITEM){
        .label = "After its &mixer",
        .keys = "K",
        .act = DAW_SCREEN_ACT_DEV,
        .arg = DAW_SCREEN_DEV_SC_TAP,
        .flags = route->tap == DAW_TAP_POST_MIXER ? CTUI_POPMENU_CHECKED : 0};
  }

  return count;
}

void daw_screen_device_menu(SCREEN *screen, DAW_DEVICE *device, int row,
                            int col) {
  screen->n_menu_text = 0;
  screen->mfor.dev = device;
  screen->mfor.into = 0;
  screen->mfor.mixer = NULL;
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  CTUI_POPMENU_ITEM *sub = screen->menu_sub[3];
  int number = 0;

  if (device) {
    items[number++] =
        (CTUI_POPMENU_ITEM){.label = device->bypass ? "Turn &on" : "Turn &off",
                            .keys = "b",
                            .act = DAW_SCREEN_ACT_DEV,
                            .arg = DAW_SCREEN_DEV_BYPASS};
    if (device->type->plugin) {
      items[number++] = (CTUI_POPMENU_ITEM){.label = "Open its &editor",
                                            .keys = "e",
                                            .act = DAW_SCREEN_ACT_DEV,
                                            .arg = DAW_SCREEN_DEV_EDIT};
      items[number++] = (CTUI_POPMENU_ITEM){.label = "&Configure its knobs...",
                                            .keys = "c",
                                            .act = DAW_SCREEN_ACT_DEV,
                                            .arg = DAW_SCREEN_DEV_CONFIGURE};
    }

    else if (daw_ui_fm_is(device)) {
      items[number++] = (CTUI_POPMENU_ITEM){.label = "Open the FM &view",
                                            .keys = "e",
                                            .act = DAW_SCREEN_ACT_DEV,
                                            .arg = DAW_SCREEN_DEV_EDIT};
    }

    else if (device->type->matrix) {
      items[number++] = (CTUI_POPMENU_ITEM){.label = "Open an LFO's &editor",
                                            .keys = "e",
                                            .act = DAW_SCREEN_ACT_DEV,
                                            .arg = DAW_SCREEN_DEV_EDIT};
    }

    items[number++] =
        (CTUI_POPMENU_ITEM){.label = "&Fold",
                            .act = DAW_SCREEN_ACT_DEV,
                            .arg = DAW_SCREEN_DEV_FOLD,
                            .flags = device->folded ? CTUI_POPMENU_CHECKED : 0};
    const int idx = section_items(device, screen->menu_sub[2]);

    if (idx && !device->folded) {
      items[number++] = (CTUI_POPMENU_ITEM){.label = "Fold &sections",
                                            .sub = screen->menu_sub[2],
                                            .sub_count = idx};
    }

    if (device->type->role == DAW_ROLE_RACK && !device->folded) {
      items[number++] = (CTUI_POPMENU_ITEM){
          .label = !strcmp(device->type->id, DAW_DRUM_RACK)
                       ? "Show its pa&ds"
                       : "Show its chain &list",
          .act = DAW_SCREEN_ACT_DEV,
          .arg = DAW_SCREEN_DEV_RACK_LIST,
          .flags = daw_ui_rack_list(device) ? CTUI_POPMENU_CHECKED : 0};
      items[number++] = (CTUI_POPMENU_ITEM){
          .label = "Show its &macros",
          .act = DAW_SCREEN_ACT_DEV,
          .arg = DAW_SCREEN_DEV_RACK_KNOBS,
          .flags = daw_ui_rack_knobs(device) ? CTUI_POPMENU_CHECKED : 0};
    }

    if (device->type->role == DAW_ROLE_RACK &&
        strcmp(device->type->id, DAW_DRUM_RACK) != 0) {
      items[number++] = (CTUI_POPMENU_ITEM){.label = "Add a c&hain",
                                            .act = DAW_SCREEN_ACT_DEV,
                                            .arg = DAW_SCREEN_DEV_CHAIN_ADD};
      if (device->n_chains > 1) {
        items[number++] =
            (CTUI_POPMENU_ITEM){.label = "Delete the shown chai&n",
                                .act = DAW_SCREEN_ACT_DEV,
                                .arg = DAW_SCREEN_DEV_CHAIN_REMOVE};
      }
    }

    if (!strcmp(device->type->id, DAW_EFFECT_RACK)) {
      items[number++] = (CTUI_POPMENU_ITEM){
          .label = "Spli&t",
          .sub = screen->menu_sub[4],
          .sub_count = split_items(device, screen->menu_sub[4])};
      items[number++] =
          (CTUI_POPMENU_ITEM){.label = "Modulators' &notes from",
                              .sub = screen->menu_sub[5],
                              .sub_count = notes_items(screen, device)};
    }

    if (device->type->sends_midi) {
      items[number++] = (CTUI_POPMENU_ITEM){.label = "MIDI po&rt...",
                                            .keys = "k",
                                            .act = DAW_SCREEN_ACT_DEV,
                                            .arg = DAW_SCREEN_DEV_PORT};
    }

    if (device->type->takes_audio) {
      items[number++] = (CTUI_POPMENU_ITEM){.label = "&Audio from...",
                                            .keys = "K",
                                            .act = DAW_SCREEN_ACT_DEV,
                                            .arg = DAW_SCREEN_DEV_AUDIO};
    }

    if (daw_ui_route(device, NULL)) {
      items[number++] =
          (CTUI_POPMENU_ITEM){.label = "Sidechain fro&m",
                              .keys = "k",
                              .sub = screen->menu_sub[6],
                              .sub_count = sidechain_items(screen, device)};
    }

    size_t at;
    size_t lo;
    size_t hi;
    int owner;
    const DAW_CHAIN *chain = daw_project_find(screen->p, device, &at, &owner);

    if (chain) {
      daw_edit_device_range(chain, at, &lo, &hi);
      if (at > lo) {
        items[number++] = (CTUI_POPMENU_ITEM){.label = "Move left",
                                              .keys = "alt+←",
                                              .act = DAW_SCREEN_ACT_DEV,
                                              .arg = DAW_SCREEN_DEV_LEFT};
      }

      if (at < hi) {
        items[number++] = (CTUI_POPMENU_ITEM){.label = "Move right",
                                              .keys = "alt+→",
                                              .act = DAW_SCREEN_ACT_DEV,
                                              .arg = DAW_SCREEN_DEV_RIGHT};
      }
    }

    items[number++] = (CTUI_POPMENU_ITEM){.label = "&Group into a rack",
                                          .keys = "g",
                                          .act = DAW_SCREEN_ACT_DEV,
                                          .arg = DAW_SCREEN_DEV_GROUP};
    items[number++] = (CTUI_POPMENU_ITEM){.label = "Save a &preset...",
                                          .keys = "w",
                                          .act = DAW_SCREEN_ACT_DEV,
                                          .arg = DAW_SCREEN_DEV_PRESET};
    items[number++] = (CTUI_POPMENU_ITEM){.label = "&Delete",
                                          .keys = "x",
                                          .act = DAW_SCREEN_ACT_DEV,
                                          .arg = DAW_SCREEN_DEV_REMOVE};
    items[number++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }

  const int idx = add_items(screen, sub);
  if (idx) {
    items[number++] = (CTUI_POPMENU_ITEM){
        .label = device ? "&Add after it"
                 : screen->pk.n && screen->pk.e[0].instrument
                     ? "&Add an instrument or effect"
                     : "&Add an effect",
        .keys = "a",
        .sub = sub,
        .sub_count = idx};
  }

  items[number++] =
      (CTUI_POPMENU_ITEM){.label = "&Browse presets, samples, plugins...",
                          .keys = daw_screen_act_keys(screen, DAW_ACT_BROWSER),
                          .act = DAW_SCREEN_ACT_ARR,
                          .arg = DAW_SCREEN_ARR_BROWSE};
  daw_screen_menu_show(screen, number, row, col);
}

void daw_screen_add_menu_in(SCREEN *screen, DAW_DEVICE *rack, int row,
                            int col) {
  screen->n_menu_text = 0;
  screen->mfor.dev = rack; /* "after" an empty-chained rack: into its chain */
  screen->mfor.mixer = NULL;
  const int number = add_items(screen, screen->menu_items);

  screen->mfor.into = 1; /* the picker's too, from its Search */
  daw_screen_menu_show(screen, number, row, col);
}

void daw_screen_add_menu(SCREEN *screen, int row, int col) {
  screen->n_menu_text = 0;
  screen->mfor.dev = NULL; /* at the track's end */
  screen->mfor.mixer = NULL;
  screen->mfor.into = 0;
  const int number = add_items(screen, screen->menu_items);

  if (!number) {
    snprintf(screen->msg, sizeof screen->msg, "No track to put a device on.");
  }

  daw_screen_menu_show(screen, number, row, col);
}

/* the picker's box (picker_view's), the mouse: the wheel moves the cursor,
 * a click on a category folds it, on an entry adds it, one outside closes
 * the box */
void daw_screen_picker_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                             int rows, int cols) {
  int x0;
  int y0;
  int w;
  int h;
  const int visible = daw_screen_pick_box(screen, rows, cols, &x0, &y0, &w, &h);

  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    daw_picker_move(&screen->pk,
                    mouse->action == CTUI_MOUSE_SCROLL_UP ? -1 : 1);
    return;
  }

  if (mouse->action != CTUI_MOUSE_PRESS) {
    return;
  }

  const int r = mouse->row - y0 - 2;
  const int i = screen->pk.top + r;

  if (mouse->col < x0 || mouse->col >= x0 + w || mouse->row < y0 ||
      mouse->row >= y0 + h) {
    screen->picking = 0;
  }

  else if (r >= 0 && r < visible && i < (int)screen->pk.n_rows) {
    const DAW_PICK_ROW *row = &screen->pk.rows[i];
    if (row->kind == DAW_PICK_ROW_HEAD && !screen->pk.search[0]) {
      daw_picker_fold(&screen->pk, row->cat, -1);
    }

    else if (row->kind == DAW_PICK_ROW_ITEM) {
      screen->pk.sel = i;
      screen->picking = 0;
      daw_screen_pick_add(screen, (size_t)row->entry);
    }
  }
}

void daw_screen_device_act(SCREEN *screen, DAW_DEVICE *device, int act) {
  size_t at;
  int owner;

  if (device && !daw_project_find(screen->p, device, &at, &owner)) {
    return; /* gone meanwhile */
  }

  /* the device's first knob focused: what the keys' versions act on; one
   * with none (folded) selected */
  if (device) {
    daw_screen_select_device(screen, device);
  }

  for (int i = 0; device && i < screen->lo.n_slots; i++) {
    if (screen->lo.panel[screen->lo.slot[i].panel].dev == device) {
      screen->focus = i;
      break;
    }
  }

  switch (act) {
  case DAW_SCREEN_DEV_BYPASS:
    if (device) {
      daw_screen_bypass(screen, device);
    }

    return;
  case DAW_SCREEN_DEV_REMOVE:
    if (device) {
      DAW_CHAIN *chain = daw_project_find(screen->p, device, &at, &owner);
      char label[96];

      snprintf(label, sizeof label, "Remove %s", device->type->name);
      daw_screen_edit(screen, label);
      daw_edit_remove(screen->h, chain, at);
      daw_screen_done(screen);
      daw_screen_reinstall(screen);
    }

    return;
  case DAW_SCREEN_DEV_LEFT:
  case DAW_SCREEN_DEV_RIGHT:
    daw_screen_device_step(screen, act == DAW_SCREEN_DEV_LEFT ? -1 : 1);
    return;
  case DAW_SCREEN_DEV_GROUP:
    daw_screen_group_focused(screen);
    return;
  case DAW_SCREEN_DEV_PORT:
    daw_screen_open_ports(screen, device);
    return;
  case DAW_SCREEN_DEV_AUDIO:
    daw_screen_open_audio_from(screen, device);
    return;
  case DAW_SCREEN_DEV_PRESET:
    daw_screen_begin_preset(screen);
    return;
  case DAW_SCREEN_DEV_CONFIGURE:
    daw_screen_params_open(screen, device);
    return;
  case DAW_SCREEN_DEV_EDIT:
    if (device && device->type->plugin) {
      daw_screen_plugin_editor(screen, device);
    }

    else if (daw_ui_fm_is(device)) {
      daw_screen_fm_open(screen, device, -1, 0);
    }

    else {
      daw_screen_lfo_open_focused(screen);
    }

    return;
  case DAW_SCREEN_DEV_PICKER:
    daw_screen_open_picker(screen);
    return;
  case DAW_SCREEN_DEV_FOLD:
    if (device) {
      daw_screen_fold(screen, device, -1);
    }

    return;
  case DAW_SCREEN_DEV_RACK_LIST:
  case DAW_SCREEN_DEV_RACK_KNOBS:
    if (device) {
      daw_screen_rack_view(screen, device, act == DAW_SCREEN_DEV_RACK_KNOBS);
    }

    return;
  case DAW_SCREEN_DEV_CHAIN_ADD:
    if (device) {
      daw_screen_chain_add(screen, device);
    }

    return;
  case DAW_SCREEN_DEV_CHAIN_REMOVE:
    if (device) {
      daw_screen_chain_remove(screen, device);
    }

    return;
  case DAW_SCREEN_DEV_SC_TAP:
    if (device) {
      daw_screen_route_next(screen, 1);
    }

    return;
  default:
    if (device && act >= DAW_SCREEN_DEV_SIDECHAIN) {
      const int i = act - DAW_SCREEN_DEV_SIDECHAIN - 1;
      daw_screen_route_set(screen, device,
                           i >= 0 && i < (int)screen->p->n_tracks
                               ? screen->p->tracks[i]->id
                               : 0);
    }

    else if (device && act >= DAW_SCREEN_DEV_NOTES) {
      const int i = act - DAW_SCREEN_DEV_NOTES - 1;
      const uint32_t id =
          i >= 0 && i < (int)screen->p->n_tracks ? screen->p->tracks[i]->id : 0;

      if (id != device->notes_from) {
        daw_screen_edit(screen, "Modulators' notes");
        daw_edit_touch(screen->h, &device->notes_from,
                       sizeof device->notes_from);
        device->notes_from = id;
        daw_screen_done(screen);
        daw_screen_reinstall(screen);
      }
    }

    else if (device && act >= DAW_SCREEN_DEV_SPLIT) {
      daw_screen_split(screen, device, act - DAW_SCREEN_DEV_SPLIT);
    }

    else if (device && act >= DAW_SCREEN_DEV_SECTION) {
      daw_screen_fold(screen, device, act - DAW_SCREEN_DEV_SECTION);
    }

    return;
  }
}

/* `device` to index to of its chain, or the reason on the line */
static void device_to(SCREEN *screen, DAW_DEVICE *device, DAW_CHAIN *chain,
                      size_t at, size_t to) {
  char label[96];
  snprintf(label, sizeof label, "Move %s", device->type->name);
  daw_screen_edit(screen, label);

  if (daw_edit_device_move(screen->h, chain, at, to)) {
    daw_screen_done(screen);
    daw_screen_reinstall(screen);
  }

  else {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg,
             "It stays among its own: MIDI effects, the instrument, effects.");
  }
}

/* alt+<- ->: the focused device a place along its chain */
void daw_screen_device_step(SCREEN *screen, int dir) {
  DAW_DEVICE *device = daw_screen_selected(screen);
  size_t at;
  int owner;
  DAW_CHAIN *chain =
      device ? daw_project_find(screen->p, device, &at, &owner) : NULL;

  if (chain && !daw_screen_frozen(screen, daw_screen_track(screen)) &&
      (dir > 0 ? at + 1 < chain->n_devices : at > 0)) {
    device_to(screen, device, chain, at, dir > 0 ? at + 1 : at - 1);
  }
}

int daw_screen_device_drop(SCREEN *screen, int *col, int *row, int *h) {
  DAW_DEVICE *device = screen->dev_drag && screen->dev_moved
                           ? daw_project_device(screen->p, screen->dev_drag)
                           : NULL;
  size_t at;
  int owner;
  const DAW_CHAIN *chain =
      device ? daw_project_find(screen->p, device, &at, &owner) : NULL;
  const int p = chain ? daw_ui_panel_of(&screen->lo, device) : -1;

  if (p < 0 || screen->dev_row < 0 || screen->dev_row >= screen->area_h) {
    return 0;
  }

  *row = screen->lo.panel[p].row;
  *h = screen->lo.panel[p].h;
  return daw_ui_drop(&screen->lo, chain, at,
                     screen->dev_col - screen->area_col + screen->scroll,
                     col) != at;
}

void daw_screen_device_drag_end(SCREEN *screen) {
  screen->dev_drag = 0;
  screen->dev_moved = 0;
  ctui_pointer_shape("default");
}

void daw_screen_device_drag_tick(SCREEN *screen, long long now) {
  if (!screen->dev_drag || !screen->dev_moved || screen->dev_row < 0 ||
      screen->dev_row >= screen->area_h) {
    return;
  }

  const int dir = screen->dev_col <= screen->area_col + 1 ? -1
                  : screen->dev_col >= screen->area_col + screen->area_w - 2
                      ? 1
                      : 0;
  const int most =
      screen->lo.w > screen->area_w ? screen->lo.w - screen->area_w : 0;
  const int to = screen->scroll + dir * 2;
  const int in = to < 0 ? 0 : to > most ? most : to;

  if (dir && in != screen->scroll) {
    screen->scroll = in;
    screen->moving_until = now + 100;
  }
}

/* the pointer at (`row`, col); moved, its press is no click a second one
 * doubles */
static void dragged_to(SCREEN *screen, int row, int col) {
  if (row - screen->area_row != screen->dev_row || col != screen->dev_col) {
    screen->dev_moved = 1;
    screen->click_ms = 0;
  }

  screen->dev_row = row - screen->area_row;
  screen->dev_col = col;
}

/* a device's handle (its title, a folded one) dragged: let go on another
 * device of its chain, it takes that place; past its own kind, the last
 * one there; off the devices, it stays. The wheel scrolls them meanwhile */
int daw_screen_device_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                           int r, int col) {
  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    screen->scroll += mouse->action == CTUI_MOUSE_SCROLL_UP ? -4 : 4;
    screen->scroll = screen->scroll < 0 ? 0 : screen->scroll;
    return 1;
  }

  if (mouse->action == CTUI_MOUSE_SCROLL) {
    screen->scroll += daw_screen_wheel_x(screen, mouse, 4);
    screen->scroll = screen->scroll < 0 ? 0 : screen->scroll;
    return 1;
  }

  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
    dragged_to(screen, r, col);
    ctui_pointer_shape("grabbing");
    return 1;
  }

  if (mouse->action != CTUI_MOUSE_RELEASE && mouse->button >= 0) {
    return 0;
  }

  DAW_DEVICE *device = daw_project_device(screen->p, screen->dev_drag);
  int mark;
  int row;
  int h;
  size_t at;
  int owner;

  dragged_to(screen, r, col);
  if (device && daw_screen_device_drop(screen, &mark, &row, &h) &&
      !daw_screen_frozen(screen, daw_screen_track(screen))) {
    DAW_CHAIN *chain = daw_project_find(screen->p, device, &at, &owner);
    device_to(screen, device, chain, at,
              daw_ui_drop(&screen->lo, chain, at,
                          col - screen->area_col + screen->scroll, &mark));
  }

  daw_screen_device_drag_end(screen);
  return 1;
}

void daw_screen_remove_focused(SCREEN *screen) {
  DAW_DEVICE *device = daw_screen_selected(screen);
  size_t at;
  int owner;
  DAW_CHAIN *chain =
      device ? daw_project_find(screen->p, device, &at, &owner) : NULL;

  if (chain) {
    char label[96];
    snprintf(label, sizeof label, "Remove %s", device->type->name);
    daw_screen_edit(screen, label);
    daw_edit_remove(screen->h, chain, at); /* the mappings onto it pruned */
    daw_screen_done(screen);
    daw_screen_reinstall(screen);
  }
}

void daw_screen_route_set(SCREEN *screen, DAW_DEVICE *device, uint32_t id) {
  DAW_ROUTE *route = device ? daw_ui_route(device, NULL) : NULL;
  if (!route || route->track == id) {
    return;
  }

  char err[256] = "";
  const DAW_ROUTE was = *route;

  daw_screen_edit(screen, "Change the sidechain");
  daw_edit_touch(screen->h, route, sizeof *route);
  route->track = id;

  if (!id || daw_engine_install(screen->e, screen->p, err, sizeof err)) {
    daw_screen_done(screen);
    if (!id) {
      daw_screen_reinstall(screen);
    }

    return;
  }

  *route = was;
  daw_screen_done(screen); /* nothing changed: nothing to undo */
  daw_screen_reinstall(screen);
  daw_screen_fail(screen, "%s", err);
}

/* the focused device's sidechain from the next track that builds (none,
 * then each track but its own, in order); with tap, the same source
 * post FX <-> post mixer */
void daw_screen_route_next(SCREEN *screen, int tap) {
  DAW_DEVICE *device = daw_screen_selected(screen);
  uint32_t bus;
  DAW_ROUTE *route = device ? daw_ui_route(device, &bus) : NULL;

  if (!route) {
    snprintf(screen->msg, sizeof screen->msg, "%s",
             device ? "This device has no sidechain."
                    : "Pick a device first (click it).");
    return;
  }

  char err[256] = "";
  daw_screen_edit(screen, "Change the sidechain");
  daw_edit_touch(screen->h, route, sizeof *route);

  if (tap) {
    if (route->track) {
      route->tap =
          route->tap == DAW_TAP_POST_FX ? DAW_TAP_POST_MIXER : DAW_TAP_POST_FX;
      daw_screen_done(screen);
      daw_screen_reinstall(screen);
    }

    daw_screen_done(screen);
    return;
  }

  size_t at;
  int owner;
  daw_project_find(screen->p, device, &at, &owner);

  const DAW_ROUTE was = *route;
  /* a source that would loop doesn't build: on to the next */
  for (int tries = 0; tries <= (int)screen->p->n_tracks; tries++) {
    route->track = daw_ui_route_next(screen->p, route->track, owner);
    if (!route->track ||
        daw_engine_install(screen->e, screen->p, err, sizeof err)) {
      daw_screen_done(screen);
      if (!route->track) {
        daw_screen_reinstall(screen);
      }

      return;
    }
  }

  *route = was;
  daw_screen_done(screen); /* nothing changed: nothing to undo */
  daw_screen_reinstall(screen);
  daw_screen_fail(screen, "%s", err);
}

/* the picker's keys: up / down the rows, right / Enter unfolds a
 * category, left folds it (from an entry in it too), Enter adds an
 * entry; typing searches, Backspace takes it back, Esc empties it, then
 * closes the box */
void daw_screen_picker_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  DAW_PICKER *picker = &screen->pk;
  const DAW_PICK_ROW *row =
      picker->sel >= 0 && (size_t)picker->sel < picker->n_rows
          ? &picker->rows[picker->sel]
          : NULL;
  const int searching = picker->search[0] != '\0';

  switch (keypress->type) {
  case CTUI_KEY_ESC:
    if (searching) {
      picker->search[0] = '\0';
      daw_picker_layout(picker);
    }

    else {
      screen->picking = 0;
    }

    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    daw_picker_move(picker, keypress->type == CTUI_KEY_UP ? -1 : 1);
    return;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    for (int i = 0; i < 10; i++) {
      daw_picker_move(picker, keypress->type == CTUI_KEY_PGUP ? -1 : 1);
    }

    return;
  case CTUI_KEY_RIGHT:
    if (row && row->kind == DAW_PICK_ROW_HEAD && !searching) {
      daw_picker_fold(picker, row->cat, 1);
    }

    return;
  case CTUI_KEY_LEFT:
    if (row && !searching) {
      daw_picker_fold(picker, row->cat, 0);
    }

    return;
  case CTUI_KEY_ENTER:
    if (row && row->kind == DAW_PICK_ROW_ITEM) {
      screen->picking = 0;
      daw_screen_pick_add(screen, (size_t)row->entry);
    }

    else if (row && row->kind == DAW_PICK_ROW_HEAD && !searching) {
      daw_picker_fold(picker, row->cat, -1);
    }

    return;
  case CTUI_KEY_CHAR:
    if (keypress->ch == 0x7f || keypress->ch == '\b') {
      daw_picker_erase(picker);
    }

    else if (!(keypress->mods & (CTUI_MOD_CTRL | CTUI_MOD_ALT)) &&
             keypress->ch >= ' ' && keypress->ch < 0x7f) {
      daw_picker_type(picker, (char)keypress->ch);
    }

    return;
  default:
    return;
  }
}

/* the focused device in a rack of its own (ctrl+G's): its macros then */
void daw_screen_group_focused(SCREEN *screen) {
  DAW_DEVICE *device = daw_screen_selected(screen);
  size_t at;
  int owner;
  DAW_CHAIN *chain =
      device ? daw_project_find(screen->p, device, &at, &owner) : NULL;
  char label[96];

  snprintf(label, sizeof label, "Group %s", device ? device->type->name : "");
  daw_screen_edit(screen, label);
  DAW_DEVICE *rack = chain ? daw_edit_group(screen->h, chain, at) : NULL;

  daw_screen_done(screen);
  if (!rack) {
    snprintf(screen->msg, sizeof screen->msg, "%s",
             device ? "Out of memory." : "Pick a device first (click it).");
    return;
  }

  screen->focus_dev = device->id; /* its knob still: what 1-8 puts on a macro */
  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg,
           "%s in an %s: 1-8 on a knob puts it on a macro.", device->type->name,
           rack->type->name);
}

/* the focused knob onto macro `count` of its rack, or off it */
void daw_screen_macro_key(SCREEN *screen, uint32_t count) {
  DAW_DEVICE *device = daw_screen_focused(screen);
  if (!device) {
    snprintf(screen->msg, sizeof screen->msg, "Focus a device's knob.");
    return;
  }

  char label[32];
  snprintf(label, sizeof label, "Macro %u", count + 1);
  daw_screen_edit(screen, label);
  daw_edit_touch_mappings(screen->h);
  int changed =
      daw_ui_macro_key(screen->p, device, screen->lo.slot[screen->focus].param,
                       count, screen->msg, sizeof screen->msg);

  daw_screen_done(screen);
  if (changed) {
    daw_screen_reinstall(screen);
  }
}

void daw_screen_learn_toggle(SCREEN *screen) {
  screen->learning = !screen->learning;
  screen->typing = 0;

  if (screen->learning && screen->focus < 0) {
    daw_screen_move_focus(screen, 1);
  }
}

/* a seen event while learning: the focused knob takes it, unless it has
 * it already (a CC turning sends many) */
void daw_screen_learn_event(SCREEN *screen, const DAW_MIDI_EVENT *event) {
  DAW_DEVICE *device = daw_screen_focused(screen);
  const int cc = event->kind == DAW_MIDI_CC && event->data1 < 120;

  if (!device || (!cc && event->kind != DAW_MIDI_NOTE_ON)) {
    return;
  }

  const uint32_t param = screen->lo.slot[screen->focus].param;
  const DAW_LEARN *learn = daw_learn_of(screen->p, device->id, param);

  if (learn && learn->channel == event->channel &&
      (learn->kind == DAW_LEARN_NOTE) == (event->kind == DAW_MIDI_NOTE_ON) &&
      (learn->number == event->data1 ||
       (learn->kind == DAW_LEARN_CC14 && learn->number + 32 == event->data1))) {
    return;
  }

  int pair;
  daw_screen_edit(screen, "MIDI learn");
  daw_edit_touch_mappings(screen->h);
  learn = daw_learn_set(screen->p, device, param, event, &pair);
  daw_screen_done(screen);
  const char *name = daw_ui_label(&device->type->params[param]);

  if (!learn) {
    snprintf(screen->msg, sizeof screen->msg, "%s",
             daw_macro_of(screen->p, device->id, param, NULL)
                 ? "A macro moves it: learn the macro instead."
                 : "This knob can't be learned.");
    return;
  }

  char what[32];
  daw_learn_name(learn, what, sizeof what);
  snprintf(screen->msg, sizeof screen->msg, "%s: %s%s", name, what,
           pair ? " (a 14-bit pair)" : "");
  daw_screen_reinstall(screen);
}

void daw_screen_learn_forget(SCREEN *screen) {
  DAW_DEVICE *device = daw_screen_focused(screen);
  if (!device) {
    return;
  }

  daw_screen_edit(screen, "Forget the controller");
  daw_edit_touch_mappings(screen->h);
  int gone = daw_learn_remove(screen->p, device->id,
                              screen->lo.slot[screen->focus].param);

  daw_screen_done(screen);
  if (gone) {
    daw_screen_reinstall(screen);
  }
}

void daw_screen_begin_range(SCREEN *screen) {
  DAW_DEVICE *device = daw_screen_focused(screen);
  if (!device || !daw_ui_range_text(screen->p, device,
                                    screen->lo.slot[screen->focus].param,
                                    screen->text_in, sizeof screen->text_in)) {
    snprintf(screen->msg, sizeof screen->msg,
             "Neither a macro nor a controller moves this knob.");
    return;
  }

  screen->typing = 1;
  screen->typing_for = TYPE_RANGE;
}

void daw_screen_range_set(SCREEN *screen, const char *text) {
  DAW_DEVICE *device = daw_screen_focused(screen);
  daw_screen_edit(screen, "Change the range");
  daw_edit_touch_mappings(screen->h);
  int set =
      device && daw_ui_range_set(screen->p, device,
                                 screen->lo.slot[screen->focus].param, text);

  daw_screen_done(screen);
  if (!set) {
    snprintf(screen->msg, sizeof screen->msg, "Not a range: %s (min .. max)",
             text);
    return;
  }

  screen->typing = 0;
  daw_screen_reinstall(screen); /* the plan's mappings */
}

void daw_screen_begin_preset(SCREEN *screen) {
  DAW_DEVICE *device = daw_screen_selected(screen);
  if (!device) {
    snprintf(screen->msg, sizeof screen->msg,
             "Pick a device first (click it; a rack: the whole rack).");
    return;
  }

  snprintf(screen->text_in, sizeof screen->text_in, "%s", device->type->name);
  screen->typing = 1;
  screen->typing_for = TYPE_PRESET;
}

void daw_screen_save_preset(SCREEN *screen, const char *name) {
  DAW_DEVICE *device = daw_screen_selected(screen);
  char dir[2048];
  char path[4096];
  char err[512];

  if (!device) {
    return;
  }

  /* a plugin's state as it is now, a rack's plugins' too */
  daw_plugins_keep(screen->p, daw_engine_plan(screen->e), 1);
  if (!daw_preset_dir(dir, sizeof dir)) {
    snprintf(screen->msg, sizeof screen->msg, "No home to save presets in.");
  }

  else if (!daw_preset_save(device, dir, name, path, sizeof path, err,
                            sizeof err)) {
    daw_screen_fail(screen, "%s", err);
  }

  else {
    daw_browser_add_place(&screen->br, "Presets", dir);
    /* the browser's Presets place shows it from there */
    snprintf(screen->msg, sizeof screen->msg, "Saved as Presets/%.512s",
             path + strlen(dir) + 1);
  }
}

/* the pointer's place on handle `slot`'s track, a cell's middle its column
 * (the track's start maybe scrolled off: still where it would be), and up
 * from its bottom row */
static void pointer_on(const SCREEN *screen, const DAW_UI_SLOT *slot,
                       const CTUI_MOUSE_EVENT_DATA *mouse, double *x,
                       double *up) {
  int sr;
  int screen_col;
  (void)daw_screen_area_cell(screen, slot->row, slot->col, &sr, &screen_col);

  int cell_w = 0;
  int ch = 0;

  ctui_cell_px(&cell_w, &ch);
  *x = screen->drag_px && mouse->px >= 0 && cell_w > 0
           ? (double)mouse->px / cell_w - 0.5 - screen_col
           : (double)(mouse->col - screen_col);
  /* (the pointer's rows count the menu bar's, the area's don't) */
  const double at = screen->drag_px && mouse->py >= 0 && ch > 0
                        ? (double)mouse->py / ch - 0.5 - DAW_SCREEN_BAR_H
                        : (double)(mouse->row - DAW_SCREEN_BAR_H);

  *up = sr + slot->h - 1 - at;
}

void daw_screen_handle_press(SCREEN *screen,
                             const CTUI_MOUSE_EVENT_DATA *mouse) {
  const DAW_UI_SLOT *slot = &screen->lo.slot[screen->drag_slot];
  screen->grab_x = screen->grab_y = 0.0;
  screen->draw_col = -1;

  if (!slot->node) {
    /* put at the pointer */
    daw_screen_drag_to(screen, mouse);
    return;
  }

  /* a node: grabbed where it's pressed */
  double x;
  double up;
  pointer_on(screen, slot, mouse, &x, &up);
  screen->grab_x =
      daw_ui_handle_x(slot, daw_ui_slot_value(&screen->lo, screen->drag_slot)) -
      x;

  if (slot->pair) {
    const int other = screen->drag_slot + slot->pair;
    screen->grab_y = daw_ui_handle_x(&screen->lo.slot[other],
                                     daw_ui_slot_value(&screen->lo, other)) -
                     up;
  }
}

/* a graphic EQ's bars drawn to the pointer (x across from `slot`'s column, up
 * its rows): each band's column from the last one set to this one at the
 * height between, one undo step */
static void draw_bars(SCREEN *screen, const DAW_UI_SLOT *slot, double x,
                      double up) {
  const int at = (int)lround(slot->col + x);
  const int from = screen->draw_col >= 0 ? screen->draw_col : at;
  const double draw_up = screen->draw_col >= 0 ? screen->draw_up : up;

  screen->key_param = screen->lo.slot[screen->drag_slot].param + 1;
  for (int c = from;; c += at >= from ? 1 : -1) {
    const double u =
        at == from ? up : draw_up + (up - draw_up) * (c - from) / (at - from);
    for (int i = 0; i < screen->lo.n_slots; i++) {
      const DAW_UI_SLOT *ui_slot = &screen->lo.slot[i];
      if (ui_slot->panel == slot->panel && ui_slot->draw && ui_slot->col == c) {
        daw_screen_set_param(screen, i, daw_ui_handle_value(ui_slot, u));
        break; /* (columns shared, too narrow: the first's) */
      }
    }

    if (c == at) {
      break;
    }
  }

  screen->key_param = 0;
  screen->draw_col = at;
  screen->draw_up = up;
}

void daw_screen_drag_to(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse) {
  if (screen->drag_depth) {
    daw_screen_depth_drag(screen, mouse);
    return;
  }

  const DAW_PARAM_INFO *info =
      daw_screen_slot_info(screen, screen->drag_slot, NULL);
  const DAW_UI_SLOT *slot = &screen->lo.slot[screen->drag_slot];

  if (screen->drag_handle) {
    double x;
    double up;
    pointer_on(screen, slot, mouse, &x, &up);
    x += screen->grab_x; /* (a node: from where it was grabbed) */

    if (slot->draw) {
      draw_bars(screen, slot, x, up);
      return;
    }

    if (!slot->pair) {
      /* (one up its track alone: by the rows) */
      daw_screen_set_param(screen, screen->drag_slot,
                           daw_ui_handle_value(slot, slot->axis ? up : x));
      return;
    }

    /* a node's other axis too: one step */
    const int other = screen->drag_slot + slot->pair;
    screen->key_param = slot->param + 1;
    daw_screen_set_param(screen, screen->drag_slot,
                         daw_ui_handle_value(slot, x));
    daw_screen_set_param(
        screen, other,
        daw_ui_handle_value(&screen->lo.slot[other], up + screen->grab_y));
    screen->key_param = 0;

    return;
  }

  int dy;
  /* none when the terminal gives no pixel size */
  int cell_w = 0;
  int ch = 0;

  if (screen->drag_across) {
    /* right is up */
    ctui_cell_px(&cell_w, &ch);
    dy = screen->drag_px && mouse->px >= 0
             ? screen->drag_x0 - mouse->px
             : (screen->drag_x0 - mouse->col) * (cell_w > 0 ? cell_w : 8);
  }

  else if (screen->drag_px && mouse->py >= 0) {
    dy = mouse->py - screen->drag_y0;
  }

  else {
    ctui_cell_px(&cell_w, &ch);
    dy = (mouse->row - screen->drag_y0) * (ch > 0 ? ch : 10);
  }

  daw_screen_set_param(
      screen, screen->drag_slot,
      daw_ui_drag(info, screen->drag_norm0, dy, DRAG_PX, screen->drag_fine));
}
