#define _POSIX_C_SOURCE 200809L
#include "screen_internal.h"

/* --- the devices' menus ----------------------------------------------------
 */

/* the picker's entries as a submenu into sub (the menu's device: after
 * it): a submenu per category; how many */
static int add_items(SCREEN *s, CTUI_POPMENU_ITEM *sub) {
  return daw_screen_pick_menu(s, sub);
}

/* d's groups as a submenu (checked: folded), each once, in their order
 * on the panel's layout -- those with knobs; how many */
static int section_items(const DAW_DEVICE *d, CTUI_POPMENU_ITEM *sub) {
  int n = 0;
  uint32_t seen = 0;
  for (uint32_t i = 0; d->type->groups && i < d->type->n_params && n < 32;
       i++) {
    const DAW_PARAM_INFO *pi = &d->type->params[i];
    const uint32_t g = pi->group;
    if (g >= d->type->n_groups || g >= 32 || (seen & (1u << g)) ||
        (pi->flags & (DAW_PARAM_HIDDEN | DAW_PARAM_EDITOR))) {
      continue;
    }
    seen |= 1u << g;
    sub[n++] = (CTUI_POPMENU_ITEM){
        .label = d->type->groups[g],
        .act = DAW_SCREEN_ACT_DEV,
        .arg = DAW_SCREEN_DEV_SECTION + (int)g,
        .flags = d->folded_groups & (1u << g) ? CTUI_POPMENU_CHECKED : 0};
  }
  return n > 1 ? n : 0;
}

void daw_screen_fold(SCREEN *s, DAW_DEVICE *d, int group) {
  if (group < 0) {
    d->folded = !d->folded; /* the view's: no undo step (Ableton's) */
  } else if (group < 32) {
    d->folded_groups ^= 1u << group;
  }
  /* the focus on its first knob left, none folded away */
  s->focus = -1;
  daw_screen_select_device(s, d); /* selected still, folded */
  s->focus_dev = d->folded ? 0 : d->id;
}

void daw_screen_rack_view(SCREEN *s, DAW_DEVICE *rack, int knobs) {
  /* the view's, as a fold is: no undo step */
  if (knobs) {
    rack->show_knobs = daw_ui_rack_knobs(rack) ? -1 : 1;
  } else {
    rack->show_list = daw_ui_rack_list(rack) ? -1 : 1;
  }
  s->focus = -1;
  daw_screen_select_device(s, rack);
  s->focus_dev = knobs && rack->show_knobs > 0 ? rack->id : 0;
}

/* a new chain's name: its part of the rack's split, else Chain n */
static void part_name(const DAW_DEVICE *rack, size_t k, char *buf, size_t n) {
  static const char *const PARTS[][2] = {
      [DAW_RACK_MID_SIDE] = {"Mid", "Side"},
      [DAW_RACK_LEFT_RIGHT] = {"Left", "Right"}};
  const int effect = !strcmp(rack->type->id, DAW_EFFECT_RACK);
  if (effect && daw_rack_banded(rack->split) && k < DAW_RACK_BANDS_MAX) {
    snprintf(buf, n, "Band %zu", k + 1);
  } else if (effect &&
             (rack->split == DAW_RACK_MID_SIDE ||
              rack->split == DAW_RACK_LEFT_RIGHT) &&
             k < 2) {
    snprintf(buf, n, "%s", PARTS[rack->split][k]);
  } else {
    snprintf(buf, n, "Chain %zu", k + 1);
  }
}

static int add_chain(SCREEN *s, DAW_DEVICE *rack) {
  char name[32];
  part_name(rack, rack->n_chains, name, sizeof name);
  return daw_rack_add_chain(rack, name) &&
         daw_edit_chain_added(s->h, rack, rack->n_chains - 1);
}

void daw_screen_chain_add(SCREEN *s, DAW_DEVICE *rack) {
  daw_screen_edit(s, "Add a chain");
  const int ok = add_chain(s, rack);
  daw_screen_done(s);
  if (!ok) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  daw_screen_show_chain(s, rack, (int)rack->n_chains - 1);
  daw_screen_reinstall(s);
}

void daw_screen_chain_remove(SCREEN *s, DAW_DEVICE *rack) {
  const int k = daw_screen_shown_chain(s, rack);
  if (k < 0 || k >= (int)rack->n_chains || rack->n_chains < 2) {
    snprintf(s->msg, sizeof s->msg, "A rack keeps one chain at least.");
    return;
  }
  daw_screen_edit(s, "Delete a chain");
  daw_edit_chain_remove(s->h, rack, (size_t)k);
  daw_screen_done(s);
  daw_screen_show_chain(s, rack, k > 0 ? k - 1 : 0);
  daw_screen_reinstall(s);
}

void daw_screen_split(SCREEN *s, DAW_DEVICE *rack, int mode) {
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
  daw_screen_edit(s, LABELS[mode]);
  daw_edit_touch(s->h, &rack->split, sizeof rack->split);
  rack->split = mode;
  while (rack->n_chains < WANT[mode] && add_chain(s, rack)) {
  }
  daw_screen_done(s);
  daw_screen_reinstall(s);
}

/* an effect rack's splits as a submenu (checked: its own); how many */
static int split_items(const DAW_DEVICE *d, CTUI_POPMENU_ITEM *sub) {
  static const char *const NAMES[] = {
      "&Whole (no split)", "&Bands",          "&Mid / Side",
      "&Left / Right",     "Bands at &12 dB", "Bands at li&near phase"};
  for (int k = 0; k <= DAW_RACK_BANDS_LINEAR; k++) {
    sub[k] =
        (CTUI_POPMENU_ITEM){.label = NAMES[k],
                            .act = DAW_SCREEN_ACT_DEV,
                            .arg = DAW_SCREEN_DEV_SPLIT + k,
                            .flags = d->split == k ? CTUI_POPMENU_CHECKED : 0};
  }
  return DAW_RACK_BANDS_LINEAR + 1;
}

/* where an effect rack's modulators hear notes from (d13b): its track,
 * or a MIDI track's -- a submenu in menu_sub[5]; how many */
static int notes_items(SCREEN *s, const DAW_DEVICE *d) {
  CTUI_POPMENU_ITEM *sub = s->menu_sub[5];
  uint32_t ids[32];
  const int n = daw_ui_notes_sources(s->p, d, ids, 32);
  const DAW_TRACK *on =
      d->notes_from ? daw_ui_track_by_id(s->p, d->notes_from) : NULL;
  int k = 0;
  sub[k++] = (CTUI_POPMENU_ITEM){.label = "&Its own track",
                                 .act = DAW_SCREEN_ACT_DEV,
                                 .arg = DAW_SCREEN_DEV_NOTES,
                                 .flags = CTUI_POPMENU_RADIO |
                                          (on ? 0 : CTUI_POPMENU_CHECKED)};
  for (int i = 0; i < n && k < 33; i++) {
    const DAW_TRACK *t = daw_ui_track_by_id(s->p, ids[i]);
    sub[k++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(s, "%s", t->name),
        .act = DAW_SCREEN_ACT_DEV,
        .arg = DAW_SCREEN_DEV_NOTES + 1 + daw_track_index(s->p, t),
        .flags = CTUI_POPMENU_RADIO | (t == on ? CTUI_POPMENU_CHECKED : 0)};
  }
  return k;
}

/* where a device's sidechain comes from: none, each track but its own
 * and the returns (daw_ui_route_next's; a source that would loop is
 * refused when picked), then post FX or post mixer -- a submenu in
 * menu_sub[6]; how many */
static int sidechain_items(SCREEN *s, DAW_DEVICE *d) {
  CTUI_POPMENU_ITEM *sub = s->menu_sub[6];
  DAW_ROUTE *r = daw_ui_route(d, NULL);
  size_t at;
  int owner = -1;
  daw_project_find(s->p, d, &at, &owner);
  int k = 0;
  sub[k++] = (CTUI_POPMENU_ITEM){
      .label = "&None",
      .act = DAW_SCREEN_ACT_DEV,
      .arg = DAW_SCREEN_DEV_SIDECHAIN,
      .flags = CTUI_POPMENU_RADIO | (r->track ? 0 : CTUI_POPMENU_CHECKED)};
  for (size_t i = 0; i < s->p->n_tracks && k < 61; i++) {
    const DAW_TRACK *t = s->p->tracks[i];
    if ((int)i == owner || t->kind == DAW_TRACK_RETURN) {
      continue;
    }
    sub[k++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(s, "%s", t->name),
        .act = DAW_SCREEN_ACT_DEV,
        .arg = DAW_SCREEN_DEV_SIDECHAIN + 1 + (int)i,
        .flags = CTUI_POPMENU_RADIO |
                 (t->id == r->track ? CTUI_POPMENU_CHECKED : 0)};
  }
  if (r->track) {
    sub[k++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    sub[k++] = (CTUI_POPMENU_ITEM){
        .label = "After its &mixer",
        .keys = "K",
        .act = DAW_SCREEN_ACT_DEV,
        .arg = DAW_SCREEN_DEV_SC_TAP,
        .flags = r->tap == DAW_TAP_POST_MIXER ? CTUI_POPMENU_CHECKED : 0};
  }
  return k;
}

void daw_screen_device_menu(SCREEN *s, DAW_DEVICE *dev, int row, int col) {
  s->n_menu_text = 0;
  s->mfor.dev = dev;
  s->mfor.into = 0;
  s->mfor.mixer = NULL;
  CTUI_POPMENU_ITEM *it = s->menu_items, *sub = s->menu_sub[3];
  int n = 0;
  if (dev) {
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = dev->bypass ? "Turn &on" : "Turn &off",
                            .keys = "b",
                            .act = DAW_SCREEN_ACT_DEV,
                            .arg = DAW_SCREEN_DEV_BYPASS};
    if (dev->type->plugin) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Open its &editor",
                                    .keys = "e",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_EDIT};
      it[n++] = (CTUI_POPMENU_ITEM){.label = "&Configure its knobs...",
                                    .keys = "c",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_CONFIGURE};
    } else if (daw_ui_fm_is(dev)) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Open the FM &view",
                                    .keys = "e",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_EDIT};
    } else if (dev->type->matrix) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Open an LFO's &editor",
                                    .keys = "e",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_EDIT};
    }
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = "&Fold",
                            .act = DAW_SCREEN_ACT_DEV,
                            .arg = DAW_SCREEN_DEV_FOLD,
                            .flags = dev->folded ? CTUI_POPMENU_CHECKED : 0};
    const int k = section_items(dev, s->menu_sub[2]);
    if (k && !dev->folded) {
      it[n++] = (CTUI_POPMENU_ITEM){
          .label = "Fold &sections", .sub = s->menu_sub[2], .sub_count = k};
    }
    if (dev->type->role == DAW_ROLE_RACK && !dev->folded) {
      it[n++] = (CTUI_POPMENU_ITEM){
          .label = !strcmp(dev->type->id, DAW_DRUM_RACK)
                       ? "Show its pa&ds"
                       : "Show its chain &list",
          .act = DAW_SCREEN_ACT_DEV,
          .arg = DAW_SCREEN_DEV_RACK_LIST,
          .flags = daw_ui_rack_list(dev) ? CTUI_POPMENU_CHECKED : 0};
      it[n++] = (CTUI_POPMENU_ITEM){
          .label = "Show its &macros",
          .act = DAW_SCREEN_ACT_DEV,
          .arg = DAW_SCREEN_DEV_RACK_KNOBS,
          .flags = daw_ui_rack_knobs(dev) ? CTUI_POPMENU_CHECKED : 0};
    }
    if (dev->type->role == DAW_ROLE_RACK &&
        strcmp(dev->type->id, DAW_DRUM_RACK) != 0) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Add a c&hain",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_CHAIN_ADD};
      if (dev->n_chains > 1) {
        it[n++] = (CTUI_POPMENU_ITEM){.label = "Delete the shown chai&n",
                                      .act = DAW_SCREEN_ACT_DEV,
                                      .arg = DAW_SCREEN_DEV_CHAIN_REMOVE};
      }
    }
    if (!strcmp(dev->type->id, DAW_EFFECT_RACK)) {
      it[n++] =
          (CTUI_POPMENU_ITEM){.label = "Spli&t",
                              .sub = s->menu_sub[4],
                              .sub_count = split_items(dev, s->menu_sub[4])};
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Modulators' &notes from",
                                    .sub = s->menu_sub[5],
                                    .sub_count = notes_items(s, dev)};
    }
    if (dev->type->sends_midi) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "MIDI po&rt...",
                                    .keys = "k",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_PORT};
    }
    if (dev->type->takes_audio) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "&Audio from...",
                                    .keys = "K",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_AUDIO};
    }
    if (daw_ui_route(dev, NULL)) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Sidechain fro&m",
                                    .keys = "k",
                                    .sub = s->menu_sub[6],
                                    .sub_count = sidechain_items(s, dev)};
    }
    size_t at, lo, hi;
    int owner;
    const DAW_CHAIN *c = daw_project_find(s->p, dev, &at, &owner);
    if (c) {
      daw_edit_device_range(c, at, &lo, &hi);
      if (at > lo) {
        it[n++] = (CTUI_POPMENU_ITEM){.label = "Move left",
                                      .keys = "alt+←",
                                      .act = DAW_SCREEN_ACT_DEV,
                                      .arg = DAW_SCREEN_DEV_LEFT};
      }
      if (at < hi) {
        it[n++] = (CTUI_POPMENU_ITEM){.label = "Move right",
                                      .keys = "alt+→",
                                      .act = DAW_SCREEN_ACT_DEV,
                                      .arg = DAW_SCREEN_DEV_RIGHT};
      }
    }
    it[n++] = (CTUI_POPMENU_ITEM){.label = "&Group into a rack",
                                  .keys = "g",
                                  .act = DAW_SCREEN_ACT_DEV,
                                  .arg = DAW_SCREEN_DEV_GROUP};
    it[n++] = (CTUI_POPMENU_ITEM){.label = "Save a &preset...",
                                  .keys = "w",
                                  .act = DAW_SCREEN_ACT_DEV,
                                  .arg = DAW_SCREEN_DEV_PRESET};
    it[n++] = (CTUI_POPMENU_ITEM){.label = "&Delete",
                                  .keys = "x",
                                  .act = DAW_SCREEN_ACT_DEV,
                                  .arg = DAW_SCREEN_DEV_REMOVE};
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }
  const int k = add_items(s, sub);
  if (k) {
    it[n++] = (CTUI_POPMENU_ITEM){.label = dev ? "&Add after it"
                                           : s->pk.n && s->pk.e[0].instrument
                                               ? "&Add an instrument or effect"
                                               : "&Add an effect",
                                  .keys = "a",
                                  .sub = sub,
                                  .sub_count = k};
  }
  it[n++] = (CTUI_POPMENU_ITEM){.label = "&Browse presets, samples, plugins...",
                                .keys = daw_screen_act_keys(s, DAW_ACT_BROWSER),
                                .act = DAW_SCREEN_ACT_ARR,
                                .arg = DAW_SCREEN_ARR_BROWSE};
  daw_screen_menu_show(s, n, row, col);
}

void daw_screen_add_menu_in(SCREEN *s, DAW_DEVICE *rack, int row, int col) {
  s->n_menu_text = 0;
  s->mfor.dev = rack; /* "after" an empty-chained rack: into its chain */
  s->mfor.mixer = NULL;
  const int n = add_items(s, s->menu_items);
  s->mfor.into = 1; /* the picker's too, from its Search */
  daw_screen_menu_show(s, n, row, col);
}

void daw_screen_add_menu(SCREEN *s, int row, int col) {
  s->n_menu_text = 0;
  s->mfor.dev = NULL; /* at the track's end */
  s->mfor.mixer = NULL;
  s->mfor.into = 0;
  const int n = add_items(s, s->menu_items);
  if (!n) {
    snprintf(s->msg, sizeof s->msg, "No track to put a device on.");
  }
  daw_screen_menu_show(s, n, row, col);
}

/* the picker's box (picker_view's), the mouse: the wheel moves the cursor,
 * a click on a category folds it, on an entry adds it, one outside closes
 * the box */
void daw_screen_picker_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                             int rows, int cols) {
  int x0, y0, w, h;
  const int vis = daw_screen_pick_box(s, rows, cols, &x0, &y0, &w, &h);
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    daw_picker_move(&s->pk, m->action == CTUI_MOUSE_SCROLL_UP ? -1 : 1);
    return;
  }
  if (m->action != CTUI_MOUSE_PRESS) {
    return;
  }
  const int r = m->row - y0 - 2, i = s->pk.top + r;
  if (m->col < x0 || m->col >= x0 + w || m->row < y0 || m->row >= y0 + h) {
    s->picking = 0;
  } else if (r >= 0 && r < vis && i < (int)s->pk.n_rows) {
    const DAW_PICK_ROW *row = &s->pk.rows[i];
    if (row->kind == DAW_PICK_ROW_HEAD && !s->pk.search[0]) {
      daw_picker_fold(&s->pk, row->cat, -1);
    } else if (row->kind == DAW_PICK_ROW_ITEM) {
      s->pk.sel = i;
      s->picking = 0;
      daw_screen_pick_add(s, (size_t)row->entry);
    }
  }
}

void daw_screen_device_act(SCREEN *s, DAW_DEVICE *dev, int act) {
  size_t at;
  int owner;
  if (dev && !daw_project_find(s->p, dev, &at, &owner)) {
    return; /* gone meanwhile */
  }
  /* the device's first knob focused: what the keys' versions act on; one
   * with none (folded) selected */
  if (dev) {
    daw_screen_select_device(s, dev);
  }
  for (int i = 0; dev && i < s->lo.n_slots; i++) {
    if (s->lo.panel[s->lo.slot[i].panel].dev == dev) {
      s->focus = i;
      break;
    }
  }
  switch (act) {
  case DAW_SCREEN_DEV_BYPASS:
    if (dev) {
      daw_screen_bypass(s, dev);
    }
    return;
  case DAW_SCREEN_DEV_REMOVE:
    if (dev) {
      DAW_CHAIN *c = daw_project_find(s->p, dev, &at, &owner);
      char label[96];
      snprintf(label, sizeof label, "Remove %s", dev->type->name);
      daw_screen_edit(s, label);
      daw_edit_remove(s->h, c, at);
      daw_screen_done(s);
      daw_screen_reinstall(s);
    }
    return;
  case DAW_SCREEN_DEV_LEFT:
  case DAW_SCREEN_DEV_RIGHT:
    daw_screen_device_step(s, act == DAW_SCREEN_DEV_LEFT ? -1 : 1);
    return;
  case DAW_SCREEN_DEV_GROUP:
    daw_screen_group_focused(s);
    return;
  case DAW_SCREEN_DEV_PORT:
    daw_screen_open_ports(s, dev);
    return;
  case DAW_SCREEN_DEV_AUDIO:
    daw_screen_open_audio_from(s, dev);
    return;
  case DAW_SCREEN_DEV_PRESET:
    daw_screen_begin_preset(s);
    return;
  case DAW_SCREEN_DEV_CONFIGURE:
    daw_screen_params_open(s, dev);
    return;
  case DAW_SCREEN_DEV_EDIT:
    if (dev && dev->type->plugin) {
      daw_screen_plugin_editor(s, dev);
    } else if (daw_ui_fm_is(dev)) {
      daw_screen_fm_open(s, dev, -1, 0);
    } else {
      daw_screen_lfo_open_focused(s);
    }
    return;
  case DAW_SCREEN_DEV_PICKER:
    daw_screen_open_picker(s);
    return;
  case DAW_SCREEN_DEV_FOLD:
    if (dev) {
      daw_screen_fold(s, dev, -1);
    }
    return;
  case DAW_SCREEN_DEV_RACK_LIST:
  case DAW_SCREEN_DEV_RACK_KNOBS:
    if (dev) {
      daw_screen_rack_view(s, dev, act == DAW_SCREEN_DEV_RACK_KNOBS);
    }
    return;
  case DAW_SCREEN_DEV_CHAIN_ADD:
    if (dev) {
      daw_screen_chain_add(s, dev);
    }
    return;
  case DAW_SCREEN_DEV_CHAIN_REMOVE:
    if (dev) {
      daw_screen_chain_remove(s, dev);
    }
    return;
  case DAW_SCREEN_DEV_SC_TAP:
    if (dev) {
      daw_screen_route_next(s, 1);
    }
    return;
  default:
    if (dev && act >= DAW_SCREEN_DEV_SIDECHAIN) {
      const int i = act - DAW_SCREEN_DEV_SIDECHAIN - 1;
      daw_screen_route_set(
          s, dev, i >= 0 && i < (int)s->p->n_tracks ? s->p->tracks[i]->id : 0);
    } else if (dev && act >= DAW_SCREEN_DEV_NOTES) {
      const int i = act - DAW_SCREEN_DEV_NOTES - 1;
      const uint32_t id =
          i >= 0 && i < (int)s->p->n_tracks ? s->p->tracks[i]->id : 0;
      if (id != dev->notes_from) {
        daw_screen_edit(s, "Modulators' notes");
        daw_edit_touch(s->h, &dev->notes_from, sizeof dev->notes_from);
        dev->notes_from = id;
        daw_screen_done(s);
        daw_screen_reinstall(s);
      }
    } else if (dev && act >= DAW_SCREEN_DEV_SPLIT) {
      daw_screen_split(s, dev, act - DAW_SCREEN_DEV_SPLIT);
    } else if (dev && act >= DAW_SCREEN_DEV_SECTION) {
      daw_screen_fold(s, dev, act - DAW_SCREEN_DEV_SECTION);
    }
    return;
  }
}

/* d to index to of its chain, or the reason on the line */
static void device_to(SCREEN *s, DAW_DEVICE *d, DAW_CHAIN *c, size_t at,
                      size_t to) {
  char label[96];
  snprintf(label, sizeof label, "Move %s", d->type->name);
  daw_screen_edit(s, label);
  if (daw_edit_device_move(s->h, c, at, to)) {
    daw_screen_done(s);
    daw_screen_reinstall(s);
  } else {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg,
             "It stays among its own: MIDI effects, the instrument, effects.");
  }
}

/* alt+<- ->: the focused device a place along its chain */
void daw_screen_device_step(SCREEN *s, int dir) {
  DAW_DEVICE *d = daw_screen_selected(s);
  size_t at;
  int owner;
  DAW_CHAIN *c = d ? daw_project_find(s->p, d, &at, &owner) : NULL;
  if (c && !daw_screen_frozen(s, daw_screen_track(s)) &&
      (dir > 0 ? at + 1 < c->n_devices : at > 0)) {
    device_to(s, d, c, at, dir > 0 ? at + 1 : at - 1);
  }
}

int daw_screen_device_drop(SCREEN *s, int *col, int *row, int *h) {
  DAW_DEVICE *d = s->dev_drag && s->dev_moved
                      ? daw_project_device(s->p, s->dev_drag)
                      : NULL;
  size_t at;
  int owner;
  const DAW_CHAIN *c = d ? daw_project_find(s->p, d, &at, &owner) : NULL;
  const int p = c ? daw_ui_panel_of(&s->lo, d) : -1;
  if (p < 0 || s->dev_row < 0 || s->dev_row >= s->area_h) {
    return 0;
  }
  *row = s->lo.panel[p].row;
  *h = s->lo.panel[p].h;
  return daw_ui_drop(&s->lo, c, at, s->dev_col - s->area_col + s->scroll,
                     col) != at;
}

void daw_screen_device_drag_end(SCREEN *s) {
  s->dev_drag = 0;
  s->dev_moved = 0;
  ctui_pointer_shape("default");
}

void daw_screen_device_drag_tick(SCREEN *s, long long now) {
  if (!s->dev_drag || !s->dev_moved || s->dev_row < 0 ||
      s->dev_row >= s->area_h) {
    return;
  }
  const int dir = s->dev_col <= s->area_col + 1               ? -1
                  : s->dev_col >= s->area_col + s->area_w - 2 ? 1
                                                              : 0;
  const int most = s->lo.w > s->area_w ? s->lo.w - s->area_w : 0;
  const int to = s->scroll + dir * 2;
  const int in = to < 0 ? 0 : to > most ? most : to;
  if (dir && in != s->scroll) {
    s->scroll = in;
    s->moving_until = now + 100;
  }
}

/* the pointer at (r, col); moved, its press is no click a second one doubles */
static void dragged_to(SCREEN *s, int r, int col) {
  if (r - s->area_row != s->dev_row || col != s->dev_col) {
    s->dev_moved = 1;
    s->click_ms = 0;
  }
  s->dev_row = r - s->area_row;
  s->dev_col = col;
}

/* a device's handle (its title, a folded one) dragged: let go on another
 * device of its chain, it takes that place; past its own kind, the last
 * one there; off the devices, it stays. The wheel scrolls them meanwhile */
int daw_screen_device_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                           int col) {
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    s->scroll += m->action == CTUI_MOUSE_SCROLL_UP ? -4 : 4;
    s->scroll = s->scroll < 0 ? 0 : s->scroll;
    return 1;
  }
  if (m->action == CTUI_MOUSE_SCROLL) {
    s->scroll += daw_screen_wheel_x(s, m, 4);
    s->scroll = s->scroll < 0 ? 0 : s->scroll;
    return 1;
  }
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
    dragged_to(s, r, col);
    ctui_pointer_shape("grabbing");
    return 1;
  }
  if (m->action != CTUI_MOUSE_RELEASE && m->button >= 0) {
    return 0;
  }
  DAW_DEVICE *d = daw_project_device(s->p, s->dev_drag);
  int mark, row, h;
  size_t at;
  int owner;
  dragged_to(s, r, col);
  if (d && daw_screen_device_drop(s, &mark, &row, &h) &&
      !daw_screen_frozen(s, daw_screen_track(s))) {
    DAW_CHAIN *c = daw_project_find(s->p, d, &at, &owner);
    device_to(s, d, c, at,
              daw_ui_drop(&s->lo, c, at, col - s->area_col + s->scroll, &mark));
  }
  daw_screen_device_drag_end(s);
  return 1;
}

void daw_screen_remove_focused(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_selected(s);
  size_t at;
  int owner;
  DAW_CHAIN *c = d ? daw_project_find(s->p, d, &at, &owner) : NULL;
  if (c) {
    char label[96];
    snprintf(label, sizeof label, "Remove %s", d->type->name);
    daw_screen_edit(s, label);
    daw_edit_remove(s->h, c, at); /* the mappings onto it pruned */
    daw_screen_done(s);
    daw_screen_reinstall(s);
  }
}

void daw_screen_route_set(SCREEN *s, DAW_DEVICE *d, uint32_t id) {
  DAW_ROUTE *r = d ? daw_ui_route(d, NULL) : NULL;
  if (!r || r->track == id) {
    return;
  }
  char err[256] = "";
  const DAW_ROUTE was = *r;
  daw_screen_edit(s, "Change the sidechain");
  daw_edit_touch(s->h, r, sizeof *r);
  r->track = id;
  if (!id || daw_engine_install(s->e, s->p, err, sizeof err)) {
    daw_screen_done(s);
    if (!id) {
      daw_screen_reinstall(s);
    }
    return;
  }
  *r = was;
  daw_screen_done(s); /* nothing changed: nothing to undo */
  daw_screen_reinstall(s);
  daw_screen_fail(s, "%s", err);
}

/* the focused device's sidechain from the next track that builds (none,
 * then each track but its own, in order); with tap, the same source
 * post FX <-> post mixer */
void daw_screen_route_next(SCREEN *s, int tap) {
  DAW_DEVICE *d = daw_screen_selected(s);
  uint32_t bus;
  DAW_ROUTE *r = d ? daw_ui_route(d, &bus) : NULL;
  if (!r) {
    snprintf(s->msg, sizeof s->msg, "%s",
             d ? "This device has no sidechain."
               : "Pick a device first (click it).");
    return;
  }
  char err[256] = "";
  daw_screen_edit(s, "Change the sidechain");
  daw_edit_touch(s->h, r, sizeof *r);
  if (tap) {
    if (r->track) {
      r->tap = r->tap == DAW_TAP_POST_FX ? DAW_TAP_POST_MIXER : DAW_TAP_POST_FX;
      daw_screen_done(s);
      daw_screen_reinstall(s);
    }
    daw_screen_done(s);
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
      daw_screen_done(s);
      if (!r->track) {
        daw_screen_reinstall(s);
      }
      return;
    }
  }
  *r = was;
  daw_screen_done(s); /* nothing changed: nothing to undo */
  daw_screen_reinstall(s);
  daw_screen_fail(s, "%s", err);
}

/* the picker's keys: up / down the rows, right / Enter unfolds a
 * category, left folds it (from an entry in it too), Enter adds an
 * entry; typing searches, Backspace takes it back, Esc empties it, then
 * closes the box */
void daw_screen_picker_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  DAW_PICKER *pk = &s->pk;
  const DAW_PICK_ROW *row =
      pk->sel >= 0 && (size_t)pk->sel < pk->n_rows ? &pk->rows[pk->sel] : NULL;
  const int searching = pk->search[0] != '\0';
  switch (k->type) {
  case CTUI_KEY_ESC:
    if (searching) {
      pk->search[0] = '\0';
      daw_picker_layout(pk);
    } else {
      s->picking = 0;
    }
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    daw_picker_move(pk, k->type == CTUI_KEY_UP ? -1 : 1);
    return;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    for (int i = 0; i < 10; i++) {
      daw_picker_move(pk, k->type == CTUI_KEY_PGUP ? -1 : 1);
    }
    return;
  case CTUI_KEY_RIGHT:
    if (row && row->kind == DAW_PICK_ROW_HEAD && !searching) {
      daw_picker_fold(pk, row->cat, 1);
    }
    return;
  case CTUI_KEY_LEFT:
    if (row && !searching) {
      daw_picker_fold(pk, row->cat, 0);
    }
    return;
  case CTUI_KEY_ENTER:
    if (row && row->kind == DAW_PICK_ROW_ITEM) {
      s->picking = 0;
      daw_screen_pick_add(s, (size_t)row->entry);
    } else if (row && row->kind == DAW_PICK_ROW_HEAD && !searching) {
      daw_picker_fold(pk, row->cat, -1);
    }
    return;
  case CTUI_KEY_CHAR:
    if (k->ch == 0x7f || k->ch == '\b') {
      daw_picker_erase(pk);
    } else if (!(k->mods & (CTUI_MOD_CTRL | CTUI_MOD_ALT)) && k->ch >= ' ' &&
               k->ch < 0x7f) {
      daw_picker_type(pk, (char)k->ch);
    }
    return;
  default:
    return;
  }
}

/* the focused device in a rack of its own (ctrl+G's): its macros then */
void daw_screen_group_focused(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_selected(s);
  size_t at;
  int owner;
  DAW_CHAIN *c = d ? daw_project_find(s->p, d, &at, &owner) : NULL;
  char label[96];
  snprintf(label, sizeof label, "Group %s", d ? d->type->name : "");
  daw_screen_edit(s, label);
  DAW_DEVICE *r = c ? daw_edit_group(s->h, c, at) : NULL;
  daw_screen_done(s);
  if (!r) {
    snprintf(s->msg, sizeof s->msg, "%s",
             d ? "Out of memory." : "Pick a device first (click it).");
    return;
  }
  s->focus_dev = d->id; /* its knob still: what 1-8 puts on a macro */
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg,
           "%s in an %s: 1-8 on a knob puts it on a macro.", d->type->name,
           r->type->name);
}

/* the focused knob onto macro m of its rack, or off it */
void daw_screen_macro_key(SCREEN *s, uint32_t m) {
  DAW_DEVICE *d = daw_screen_focused(s);
  if (!d) {
    snprintf(s->msg, sizeof s->msg, "Focus a device's knob.");
    return;
  }
  char label[32];
  snprintf(label, sizeof label, "Macro %u", m + 1);
  daw_screen_edit(s, label);
  daw_edit_touch_mappings(s->h);
  int changed = daw_ui_macro_key(s->p, d, s->lo.slot[s->focus].param, m, s->msg,
                                 sizeof s->msg);
  daw_screen_done(s);
  if (changed) {
    daw_screen_reinstall(s);
  }
}

void daw_screen_learn_toggle(SCREEN *s) {
  s->learning = !s->learning;
  s->typing = 0;
  if (s->learning && s->focus < 0) {
    daw_screen_move_focus(s, 1);
  }
}

/* a seen event while learning: the focused knob takes it, unless it has
 * it already (a CC turning sends many) */
void daw_screen_learn_event(SCREEN *s, const DAW_MIDI_EVENT *ev) {
  DAW_DEVICE *d = daw_screen_focused(s);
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
  daw_screen_edit(s, "MIDI learn");
  daw_edit_touch_mappings(s->h);
  l = daw_learn_set(s->p, d, param, ev, &pair);
  daw_screen_done(s);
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
  daw_screen_reinstall(s);
}

void daw_screen_learn_forget(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_focused(s);
  if (!d) {
    return;
  }
  daw_screen_edit(s, "Forget the controller");
  daw_edit_touch_mappings(s->h);
  int gone = daw_learn_remove(s->p, d->id, s->lo.slot[s->focus].param);
  daw_screen_done(s);
  if (gone) {
    daw_screen_reinstall(s);
  }
}

void daw_screen_begin_range(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_focused(s);
  if (!d || !daw_ui_range_text(s->p, d, s->lo.slot[s->focus].param, s->text_in,
                               sizeof s->text_in)) {
    snprintf(s->msg, sizeof s->msg,
             "Neither a macro nor a controller moves this knob.");
    return;
  }
  s->typing = 1;
  s->typing_for = TYPE_RANGE;
}

void daw_screen_range_set(SCREEN *s, const char *text) {
  DAW_DEVICE *d = daw_screen_focused(s);
  daw_screen_edit(s, "Change the range");
  daw_edit_touch_mappings(s->h);
  int set = d && daw_ui_range_set(s->p, d, s->lo.slot[s->focus].param, text);
  daw_screen_done(s);
  if (!set) {
    snprintf(s->msg, sizeof s->msg, "Not a range: %s (min .. max)", text);
    return;
  }
  s->typing = 0;
  daw_screen_reinstall(s); /* the plan's mappings */
}

void daw_screen_begin_preset(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_selected(s);
  if (!d) {
    snprintf(s->msg, sizeof s->msg,
             "Pick a device first (click it; a rack: the whole rack).");
    return;
  }
  snprintf(s->text_in, sizeof s->text_in, "%s", d->type->name);
  s->typing = 1;
  s->typing_for = TYPE_PRESET;
}

void daw_screen_save_preset(SCREEN *s, const char *name) {
  DAW_DEVICE *d = daw_screen_selected(s);
  char dir[2048], path[4096], err[512];
  if (!d) {
    return;
  }
  /* a plugin's state as it is now, a rack's plugins' too */
  daw_plugins_keep(s->p, daw_engine_plan(s->e), 1);
  if (!daw_preset_dir(dir, sizeof dir)) {
    snprintf(s->msg, sizeof s->msg, "No home to save presets in.");
  } else if (!daw_preset_save(d, dir, name, path, sizeof path, err,
                              sizeof err)) {
    daw_screen_fail(s, "%s", err);
  } else {
    daw_browser_add_place(&s->br, "Presets", dir);
    /* the browser's Presets place shows it from there */
    snprintf(s->msg, sizeof s->msg, "Saved as Presets/%.512s",
             path + strlen(dir) + 1);
  }
}

/* the pointer's place on handle sl's track, a cell's middle its column
 * (the track's start maybe scrolled off: still where it would be), and up
 * from its bottom row */
static void pointer_on(const SCREEN *s, const DAW_UI_SLOT *sl,
                       const CTUI_MOUSE_EVENT_DATA *m, double *x, double *up) {
  int sr, sc;
  (void)daw_screen_area_cell(s, sl->row, sl->col, &sr, &sc);
  int cw = 0, ch = 0;
  ctui_cell_px(&cw, &ch);
  *x = s->drag_px && m->px >= 0 && cw > 0 ? (double)m->px / cw - 0.5 - sc
                                          : (double)(m->col - sc);
  /* (the pointer's rows count the menu bar's, the area's don't) */
  const double at = s->drag_px && m->py >= 0 && ch > 0
                        ? (double)m->py / ch - 0.5 - DAW_SCREEN_BAR_H
                        : (double)(m->row - DAW_SCREEN_BAR_H);
  *up = sr + sl->h - 1 - at;
}

void daw_screen_handle_press(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  const DAW_UI_SLOT *sl = &s->lo.slot[s->drag_slot];
  s->grab_x = s->grab_y = 0.0;
  s->draw_col = -1;
  if (!sl->node) { /* put at the pointer */
    daw_screen_drag_to(s, m);
    return;
  }
  /* a node: grabbed where it's pressed */
  double x, up;
  pointer_on(s, sl, m, &x, &up);
  s->grab_x = daw_ui_handle_x(sl, daw_ui_slot_value(&s->lo, s->drag_slot)) - x;
  if (sl->pair) {
    const int other = s->drag_slot + sl->pair;
    s->grab_y =
        daw_ui_handle_x(&s->lo.slot[other], daw_ui_slot_value(&s->lo, other)) -
        up;
  }
}

/* a graphic EQ's bars drawn to the pointer (x across from sl's column, up
 * its rows): each band's column from the last one set to this one at the
 * height between, one undo step */
static void draw_bars(SCREEN *s, const DAW_UI_SLOT *sl, double x, double up) {
  const int at = (int)lround(sl->col + x);
  const int from = s->draw_col >= 0 ? s->draw_col : at;
  const double up0 = s->draw_col >= 0 ? s->draw_up : up;
  s->key_param = s->lo.slot[s->drag_slot].param + 1;
  for (int c = from;; c += at >= from ? 1 : -1) {
    const double u =
        at == from ? up : up0 + (up - up0) * (c - from) / (at - from);
    for (int i = 0; i < s->lo.n_slots; i++) {
      const DAW_UI_SLOT *o = &s->lo.slot[i];
      if (o->panel == sl->panel && o->draw && o->col == c) {
        daw_screen_set_param(s, i, daw_ui_handle_value(o, u));
        break; /* (columns shared, too narrow: the first's) */
      }
    }
    if (c == at) {
      break;
    }
  }
  s->key_param = 0;
  s->draw_col = at;
  s->draw_up = up;
}

void daw_screen_drag_to(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  if (s->drag_depth) {
    daw_screen_depth_drag(s, m);
    return;
  }
  const DAW_PARAM_INFO *pi = daw_screen_slot_info(s, s->drag_slot, NULL);
  const DAW_UI_SLOT *sl = &s->lo.slot[s->drag_slot];
  if (s->drag_handle) {
    double x, up;
    pointer_on(s, sl, m, &x, &up);
    x += s->grab_x; /* (a node: from where it was grabbed) */
    if (sl->draw) {
      draw_bars(s, sl, x, up);
      return;
    }
    if (!sl->pair) { /* (one up its track alone: by the rows) */
      daw_screen_set_param(s, s->drag_slot,
                           daw_ui_handle_value(sl, sl->axis ? up : x));
      return;
    }
    /* a node's other axis too: one step */
    const int other = s->drag_slot + sl->pair;
    s->key_param = sl->param + 1;
    daw_screen_set_param(s, s->drag_slot, daw_ui_handle_value(sl, x));
    daw_screen_set_param(
        s, other, daw_ui_handle_value(&s->lo.slot[other], up + s->grab_y));
    s->key_param = 0;
    return;
  }
  int dy;
  int cw = 0, ch = 0;   /* none when the terminal gives no pixel size */
  if (s->drag_across) { /* right is up */
    ctui_cell_px(&cw, &ch);
    dy = s->drag_px && m->px >= 0 ? s->drag_x0 - m->px
                                  : (s->drag_x0 - m->col) * (cw > 0 ? cw : 8);
  } else if (s->drag_px && m->py >= 0) {
    dy = m->py - s->drag_y0;
  } else {
    ctui_cell_px(&cw, &ch);
    dy = (m->row - s->drag_y0) * (ch > 0 ? ch : 10);
  }
  daw_screen_set_param(
      s, s->drag_slot,
      daw_ui_drag(pi, s->drag_norm0, dy, DRAG_PX, s->drag_fine));
}
