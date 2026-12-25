#define _POSIX_C_SOURCE 200809L

/* The knobs' right-click menu (mod_view.c draws the modulation matrix):
 * reset, the knob's automation lane, its modulation, a row's source and
 * target picked from lists; a rack's modulators -- their menu, a route's
 * depth dragged or typed. */

#include "screen_internal.h"

/* --- the right-click menu --------------------------------------------------
 */

enum {
  ACT_RESET = 1,
  ACT_LANE_ADD,
  ACT_LANE_SHOW,
  ACT_LANE_DELETE,
  ACT_LANE_ON,
  ACT_MOD_WITH, /* arg: a source */
  ACT_MOD_DROP, /* arg: a row */
  ACT_SET,      /* arg: the parameter's value (a list's) */
  ACT_AMT_FLIP,
  /* a rack's modulators (d13b): arg a rack (mfor.racks) * 8 + a
   * modulator, or a kind */
  ACT_RMOD_WITH,
  ACT_RMOD_NEW,   /* arg: a rack: an LFO added, onto the knob */
  ACT_RMOD_DEPTH, /* the route's depth typed */
  ACT_RMOD_FLIP,
  ACT_RMOD_DROP,
  ACT_RMOD_KIND, /* arg: a kind; mfor.dev the rack, mfor.row the modulator */
  ACT_RMOD_REMOVE,
  ACT_RMOD_DRAW, /* mfor.dev the rack, mfor.row the modulator: its editor */
};

static const char *text_of(SCREEN *screen, const char *fmt, const char *arg,
                           const char *text) {
  if (screen->n_menu_text >=
      (int)(sizeof screen->menu_text / sizeof *screen->menu_text)) {
    return "";
  }

  char *menu_text = screen->menu_text[screen->n_menu_text++];
  snprintf(menu_text, sizeof screen->menu_text[0], fmt, arg, text ? text : "");
  return menu_text;
}

/* the slot the menu is about, found again (-1: gone) */
static int menu_slot(const SCREEN *screen) {
  for (int i = 0; i < screen->lo.n_slots; i++) {
    const DAW_UI_SLOT *slot = &screen->lo.slot[i];
    const DAW_UI_PANEL *panel = &screen->lo.panel[slot->panel];

    if (slot->param == screen->mfor.param && panel->dev == screen->mfor.dev &&
        (panel->dev || panel->mixer == screen->mfor.mixer)) {
      return i;
    }
  }

  return -1;
}

/* the lane the menu's knob has on the track (made when make), NULL none
 * or not automatable (a rack chain's mixer) */
static DAW_ENVELOPE *menu_env(SCREEN *screen, int make) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track) {
    return NULL;
  }

  DAW_AUTO_KIND kind = screen->mfor.dev ? DAW_AUTO_DEVICE : DAW_AUTO_MIXER;
  if (!screen->mfor.dev && screen->mfor.mixer != &track->chain.mixer) {
    return NULL;
  }

  const uint32_t id = screen->mfor.dev ? screen->mfor.dev->id : 0;
  return make ? daw_env_get(track, kind, id, screen->mfor.param)
              : daw_env_find(track, kind, id, screen->mfor.param);
}

/* a list parameter's values as radio items into out: how many */
static int list_items(SCREEN *screen, CTUI_POPMENU_ITEM *out, int cap,
                      const DAW_PARAM_INFO *info, float now, int from, int to) {
  int count = 0;
  for (int value = from; value <= to && count < cap; value++) {
    char text[32];
    daw_param_text(info, (float)value, text, sizeof text);
    out[count++] = (CTUI_POPMENU_ITEM){
        .label = text_of(screen, "%s%s", text, NULL),
        .act = ACT_SET,
        .arg = value,
        .flags = CTUI_POPMENU_RADIO |
                 ((int)now == value ? CTUI_POPMENU_CHECKED : 0)};
  }

  return count;
}

/* a row's target: the destinations under their knobs' groups, those with
 * no knob (pitch, amp) on top, the rows' amounts in a submenu */
static int target_items(SCREEN *screen, const DAW_DEVICE *device,
                        uint32_t param) {
  const DAW_MOD_MATRIX *matrix = device->type->matrix;
  const DAW_PARAM_INFO *info = &device->type->params[param];
  const int now = (int)device->params[param];
  const int ndst = (int)info->max + 1;
  int count = 0;
  int used = 0;
  CTUI_POPMENU_ITEM *items = screen->menu_items;

  for (int dst = 0; dst < ndst; dst++) {
    if (matrix->dst_param(dst) < 0 && count < 20) {
      count += list_items(screen, &items[count], 1, info, (float)now, dst, dst);
    }
  }

  for (uint32_t g = 0; g < device->type->n_groups && count < 20; g++) {
    if (g == matrix->group) {
      continue;
    }

    CTUI_POPMENU_ITEM *sub = &screen->menu_sub[0][used];
    int total = 0;
    int checked = 0;

    for (int dst = 0; dst < ndst && used + total < 63; dst++) {
      const int param_at = matrix->dst_param(dst);
      if (param_at >= 0 && device->type->params[param_at].group == g) {
        list_items(screen, &sub[total++], 1, info, (float)now, dst, dst);
        checked |= dst == now;
      }
    }

    if (total) {
      items[count++] = (CTUI_POPMENU_ITEM){
          .label = text_of(screen, "%s", device->type->groups[g], NULL),
          .flags = checked ? CTUI_POPMENU_CHECKED : 0,
          .sub = sub,
          .sub_count = total};
      used += total;
    }
  }

  /* the amounts */
  CTUI_POPMENU_ITEM *sub = &screen->menu_sub[1][0];
  int total = 0;
  int checked = 0;

  for (int dst = 0; dst < ndst && total < 32; dst++) {
    const int param_at = matrix->dst_param(dst);
    if (param_at >= 0 &&
        device->type->params[param_at].group == matrix->group) {
      list_items(screen, &sub[total++], 1, info, (float)now, dst, dst);
      checked |= dst == now;
    }
  }

  if (total && count < 24) {
    items[count++] =
        (CTUI_POPMENU_ITEM){.label = "Row amounts",
                            .flags = checked ? CTUI_POPMENU_CHECKED : 0,
                            .sub = sub,
                            .sub_count = total};
  }

  return count;
}

/* the racks' modulators onto `device`'s knob param (d13b): those in use to pick
 * (ticked where routed; an LFO added onto it when there are none), then
 * each route on it -- its depth typed, inverted, taken out; matrix: the
 * device's own "Modulate with" is there already. Items from it[`count`]; the
 * count after. */
static int rack_items(SCREEN *screen, DAW_DEVICE *device, uint32_t param,
                      CTUI_POPMENU_ITEM *items, int count, int matrix) {
  screen->mfor.n_racks =
      daw_ui_mod_racks(screen->p, device, param, screen->mfor.racks, 4);
  int reach = 0;

  for (int ri = 0; ri < screen->mfor.n_racks; ri++) {
    reach |=
        daw_ui_mod_reaches(screen->p, screen->mfor.racks[ri], device, param);
  }

  if (!reach || count > 24) {
    return count;
  }

  CTUI_POPMENU_ITEM *sub = screen->menu_sub[3];
  int total = 0;

  for (int ri = 0; ri < screen->mfor.n_racks; ri++) {
    DAW_DEVICE *rack = screen->mfor.racks[ri];
    if (!daw_ui_mod_reaches(screen->p, rack, device, param)) {
      continue;
    }

    int any = 0;
    for (int len = 0; len < DAW_RACK_MODS && total < 60; len++) {
      if (daw_ui_rack_mod_kind(rack, len) == DAW_MOD_OFF) {
        continue;
      }

      char name[32];
      daw_ui_rack_mod_name(rack, len, name, sizeof name);
      any = 1;
      sub[total++] = (CTUI_POPMENU_ITEM){
          .label = screen->mfor.n_racks > 1
                       ? text_of(screen, "%s (%s)", name, rack->type->name)
                       : text_of(screen, "%s", name, NULL),
          .act = ACT_RMOD_WITH,
          .arg = ri * DAW_RACK_MODS + len,
          .flags = daw_mod_route_of(rack, (uint32_t)len, device->id, param)
                       ? CTUI_POPMENU_CHECKED
                       : 0};
    }

    if (!any && daw_ui_rack_mod_free(rack) >= 0 && total < 60) {
      sub[total++] = (CTUI_POPMENU_ITEM){
          .label = text_of(screen, "New LFO in %s", rack->type->name, NULL),
          .act = ACT_RMOD_NEW,
          .arg = ri};
    }
  }

  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  items[count++] = (CTUI_POPMENU_ITEM){.label = matrix ? "&Rack modulators"
                                                       : "Modulate &with",
                                       .sub = sub,
                                       .sub_count = total};
  /* the routes on it, a submenu each */
  int used = 4;

  for (int ri = 0; ri < screen->mfor.n_racks && used < 8; ri++) {
    DAW_DEVICE *rack = screen->mfor.racks[ri];
    for (size_t j = 0; j < rack->n_routes && used < 8 && count < 30; j++) {
      const DAW_MOD_ROUTE *route = &rack->routes[j];
      if (route->device != device->id || route->param != param) {
        continue;
      }

      char name[32];
      daw_ui_rack_mod_name(rack, (int)route->mod, name, sizeof name);
      CTUI_POPMENU_ITEM *menu_sub = screen->menu_sub[used++];
      const int arg = ri * DAW_RACK_MODS + (int)route->mod;

      menu_sub[0] = (CTUI_POPMENU_ITEM){
          .label = "Set &depth…", .act = ACT_RMOD_DEPTH, .arg = arg};
      menu_sub[1] = (CTUI_POPMENU_ITEM){
          .label = "&Invert", .act = ACT_RMOD_FLIP, .arg = arg};
      menu_sub[2] = (CTUI_POPMENU_ITEM){
          .label = "&Remove", .act = ACT_RMOD_DROP, .arg = arg};
      char depth[16];

      snprintf(depth, sizeof depth, "%+.0f %%", (double)route->depth * 100.0);
      items[count++] =
          (CTUI_POPMENU_ITEM){.label = text_of(screen, "%s: %s", name, depth),
                              .sub = menu_sub,
                              .sub_count = 3};
    }
  }

  return count;
}

void daw_screen_rack_mod_menu(SCREEN *screen, int panel, int idx, int add,
                              int row, int col) {
  DAW_DEVICE *rack = screen->lo.panel[panel].dev;
  screen->mfor.dev = rack;
  screen->mfor.mixer = NULL;
  screen->mfor.row = idx;
  screen->n_menu_text = 0;
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  const int kind = daw_ui_rack_mod_kind(rack, idx);
  int count = 0;

  items[count++] = (CTUI_POPMENU_ITEM){
      .label = add ? "Add an &LFO" : "&LFO",
      .act = ACT_RMOD_KIND,
      .arg = DAW_MOD_LFO,
      .flags = add ? 0
                   : CTUI_POPMENU_RADIO |
                         (kind == DAW_MOD_LFO ? CTUI_POPMENU_CHECKED : 0)};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = add ? "Add a &random one" : "&Random",
      .act = ACT_RMOD_KIND,
      .arg = DAW_MOD_RANDOM,
      .flags = add ? 0
                   : CTUI_POPMENU_RADIO |
                         (kind == DAW_MOD_RANDOM ? CTUI_POPMENU_CHECKED : 0)};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = add ? "Add an &envelope" : "&Envelope",
      .act = ACT_RMOD_KIND,
      .arg = DAW_MOD_ENV,
      .flags = add ? 0
                   : CTUI_POPMENU_RADIO |
                         (kind == DAW_MOD_ENV ? CTUI_POPMENU_CHECKED : 0)};

  if (!add) {
    char name[32];
    daw_ui_rack_mod_name(rack, idx, name, sizeof name);

    if (kind == DAW_MOD_LFO) {
      /* its points (the synth's LFO editor) */
      items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
      items[count++] = (CTUI_POPMENU_ITEM){.label = "&Draw its shape…",
                                           .act = ACT_RMOD_DRAW};
    }

    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    items[count++] =
        (CTUI_POPMENU_ITEM){.label = text_of(screen, "Re&move %s", name, NULL),
                            .act = ACT_RMOD_REMOVE};
  }

  daw_screen_menu_show(screen, count, row, col);
}

/* a rack's modulator in use as kind, or (0) taken out with its routes */
static void rack_mod_set(SCREEN *screen, DAW_DEVICE *rack, int idx, int kind) {
  char name[32];
  daw_screen_edit(screen, kind == DAW_MOD_OFF ? "Remove modulator"
                          : daw_ui_rack_mod_kind(rack, idx) == DAW_MOD_OFF
                              ? "Add modulator"
                              : "Change modulator");
  daw_edit_touch_params(screen->h, rack);
  daw_edit_touch_mappings(screen->h);
  const int done = kind == DAW_MOD_OFF ? daw_ui_rack_mod_remove(rack, idx)
                                       : daw_ui_rack_mod_add(rack, idx, kind);

  daw_screen_done(screen);
  if (done) {
    daw_screen_reinstall(screen);
    if (kind != DAW_MOD_OFF) {
      snprintf(screen->msg, sizeof screen->msg,
               "%s: drag its ✥ onto a knob to modulate it.",
               daw_ui_rack_mod_name(rack, idx, name, sizeof name));
    }
  }
}

/* the menu's route (arg: a rack * 8 + a modulator): NULL gone */
static DAW_MOD_ROUTE *menu_route(SCREEN *screen, int arg, DAW_DEVICE **rack) {
  const int ri = arg / DAW_RACK_MODS;
  const int part = arg % DAW_RACK_MODS;

  if (ri >= screen->mfor.n_racks || !screen->mfor.dev) {
    return NULL;
  }

  *rack = screen->mfor.racks[ri];
  return daw_mod_route_of(*rack, (uint32_t)part, screen->mfor.dev->id,
                          screen->mfor.param);
}

int daw_screen_depth_drag_start(SCREEN *screen,
                                const CTUI_MOUSE_EVENT_DATA *mouse) {
  const DAW_UI_SLOT *slot = &screen->lo.slot[screen->focus];
  DAW_DEVICE *device = screen->lo.panel[slot->panel].dev;
  DAW_DEVICE *rack;
  const DAW_MOD_ROUTE *route =
      daw_ui_slot_knob(slot) && device
          ? daw_ui_mod_route_on(screen->p, device, slot->param,
                                screen->mroute.dev == device->id &&
                                        screen->mroute.param == slot->param
                                    ? screen->mroute.rack
                                    : 0,
                                screen->mroute.k, &rack)
          : NULL;

  if (!route) {
    return 0;
  }

  screen->mroute.rack = rack->id;
  screen->mroute.k = (int)route->mod;
  screen->mroute.dev = device->id;
  screen->mroute.param = slot->param;
  screen->drag = 1;
  screen->drag_depth = 1;
  screen->gesture++; /* a drag of its own: one undo */
  screen->drag_slot = screen->focus;
  screen->drag_px = mouse->py >= 0;
  screen->drag_y0 = screen->drag_px ? mouse->py : mouse->row;
  screen->drag_across = 0;
  screen->drag_fine = (mouse->mods & CTUI_MOD_SHIFT) != 0;
  screen->depth0 = route->depth;
  ctui_pointer_shape("ns-resize");
  char name[32];

  daw_ui_rack_mod_name(rack, (int)route->mod, name, sizeof name);
  snprintf(screen->msg, sizeof screen->msg, "%s → %s: %+.0f %%", name,
           daw_ui_label(&device->type->params[slot->param]),
           (double)route->depth * 100);
  return 1;
}

void daw_screen_depth_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse) {
  DAW_DEVICE *rack = daw_project_device(screen->p, screen->mroute.rack);
  DAW_DEVICE *device = daw_project_device(screen->p, screen->mroute.dev);
  DAW_MOD_ROUTE *route =
      rack && device ? daw_mod_route_of(rack, (uint32_t)screen->mroute.k,
                                        device->id, screen->mroute.param)
                     : NULL;

  if (!route) {
    return;
  }

  int dy;
  int cell_w = 0;
  int ch = 0;

  if (screen->drag_px && mouse->py >= 0) {
    dy = mouse->py - screen->drag_y0;
  }

  else {
    ctui_cell_px(&cell_w, &ch);
    dy = (mouse->row - screen->drag_y0) * (ch > 0 ? ch : 10);
  }

  const float depth =
      daw_ui_depth_drag(screen->depth0, dy, DRAG_PX, screen->drag_fine);
  if (depth != route->depth) {
    daw_edit_begin(screen->h, "Modulation depth",
                   ((uint64_t)(uintptr_t)route << 1) ^ (screen->gesture << 1) ^
                       1);
    daw_edit_touch_mappings(screen->h);
    route->depth = depth;
    daw_screen_done(screen);
    daw_screen_reinstall(screen);
  }

  char name[32];
  daw_ui_rack_mod_name(rack, screen->mroute.k, name, sizeof name);
  snprintf(screen->msg, sizeof screen->msg, "%s → %s: %+.0f %%", name,
           daw_ui_label(&device->type->params[screen->mroute.param]),
           (double)route->depth * 100);
}

void daw_screen_depth_typed(SCREEN *screen) {
  DAW_DEVICE *rack = daw_project_device(screen->p, screen->mroute.rack);
  DAW_MOD_ROUTE *route =
      rack ? daw_mod_route_of(rack, (uint32_t)screen->mroute.k,
                              screen->mroute.dev, screen->mroute.param)
           : NULL;
  float depth;

  if (!route) {
    screen->typing = 0;
    return;
  }

  if (!daw_ui_depth_parse(screen->text_in, &depth)) {
    snprintf(screen->msg, sizeof screen->msg,
             "Not a depth: %.64s (-100 .. 100 %%)", screen->text_in);
    return;
  }

  screen->typing = 0;
  daw_screen_edit(screen, "Modulation depth");
  daw_edit_touch_mappings(screen->h);
  route->depth = depth;
  daw_screen_done(screen);
  daw_screen_reinstall(screen);
}

void daw_screen_menu_open(SCREEN *screen, int slot, int row, int col) {
  const DAW_UI_SLOT *ui_slot = &screen->lo.slot[slot];
  const DAW_UI_PANEL *panel = &screen->lo.panel[ui_slot->panel];
  DAW_DEVICE *device = panel->dev;

  screen->mfor.dev = device;
  screen->mfor.mixer = panel->mixer;
  screen->mfor.param = ui_slot->param;
  screen->mfor.row = ui_slot->row_of;
  screen->n_menu_text = 0;
  screen->focus = slot;
  screen->typing = 0;
  const DAW_PARAM_INFO *info = daw_screen_slot_info(screen, slot, NULL);
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = 0;

  if (ui_slot->kind == DAW_UI_SLOT_MOD_SRC) {
    count = list_items(screen, items, 24, info, device->params[ui_slot->param],
                       (int)info->min, (int)info->max);
  }

  else if (ui_slot->kind == DAW_UI_SLOT_MOD_DST) {
    count = target_items(screen, device, ui_slot->param);
  }

  else {
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = "&Reset to default", .keys = "Del", .act = ACT_RESET};
    if (ui_slot->kind == DAW_UI_SLOT_MOD_AMT) {
      items[count++] =
          (CTUI_POPMENU_ITEM){.label = "&Invert", .act = ACT_AMT_FLIP};
      items[count++] = (CTUI_POPMENU_ITEM){.label = "Remove &modulation",
                                           .act = ACT_MOD_DROP,
                                           .arg = ui_slot->row_of};
    }

    const DAW_ENVELOPE *env = menu_env(screen, 0);
    const DAW_TRACK *track = daw_screen_track(screen);
    const int automatable =
        (info->flags & DAW_PARAM_AUTOMATE) &&
        (device || (track && panel->mixer == &track->chain.mixer));

    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    if (env && env->n_points) {
      items[count++] = (CTUI_POPMENU_ITEM){.label = "&Show automation lane",
                                           .act = ACT_LANE_SHOW};
      if (env->off) {
        items[count++] = (CTUI_POPMENU_ITEM){
            .label = "Re-&enable automation", .keys = "R", .act = ACT_LANE_ON};
      }

      items[count++] = (CTUI_POPMENU_ITEM){.label = "&Delete automation",
                                           .act = ACT_LANE_DELETE};
    }

    else {
      items[count++] =
          (CTUI_POPMENU_ITEM){.label = "&Add automation lane",
                              .act = ACT_LANE_ADD,
                              .flags = automatable ? 0 : CTUI_POPMENU_OFF};
    }

    const DAW_MOD_MATRIX *matrix = device ? device->type->matrix : NULL;
    if (matrix && daw_ui_slot_knob(ui_slot) &&
        matrix->dst_of(ui_slot->param) >= 0) {
      /* sources onto it; the rows already on it to drop */
      const DAW_PARAM_INFO *param = &device->type->params[matrix->row(0)];
      CTUI_POPMENU_ITEM *sub = screen->menu_sub[2];
      int total = 0;

      for (int src = 1; src <= (int)param->max && total < 16; src++) {
        char txt[32];
        daw_param_text(param, (float)src, txt, sizeof txt);
        sub[total++] = (CTUI_POPMENU_ITEM){
            .label = text_of(screen, "%s", txt, NULL),
            .act = ACT_MOD_WITH,
            .arg = src,
            .flags = daw_ui_mod_find(device, src, ui_slot->param) >= 0
                         ? CTUI_POPMENU_CHECKED
                         : 0};
      }

      items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
      items[count++] = (CTUI_POPMENU_ITEM){
          .label = "Modulate &with", .sub = sub, .sub_count = total};
      int rows[16];
      const int row_count =
          daw_ui_mod_rows_on(device, ui_slot->param, rows, 16);

      for (int j = 0; j < row_count && count < 22; j++) {
        char txt[32];
        daw_param_text(param, device->params[daw_ui_mod_src(device, rows[j])],
                       txt, sizeof txt);
        items[count++] = (CTUI_POPMENU_ITEM){
            .label = text_of(screen, "Remove %s modulation", txt, NULL),
            .act = ACT_MOD_DROP,
            .arg = rows[j]};
      }
    }

    if (device && daw_ui_slot_knob(ui_slot)) {
      count = rack_items(screen, device, ui_slot->param, items, count,
                         matrix != NULL);
    }
  }

  if (!count) {
    return;
  }

  daw_screen_menu_show(screen, count, row, col);
}

/* the focused slot's menu by key (shift+F10), under it */
void daw_screen_menu_key_open(SCREEN *screen) {
  if (screen->focus < 0) {
    snprintf(screen->msg, sizeof screen->msg, "Focus a knob first (Tab).");
    return;
  }

  const DAW_UI_SLOT *slot = &screen->lo.slot[screen->focus];
  int row;
  int col;

  if (!daw_screen_area_cell(screen, slot->row + (slot->h > 1 ? 1 : 0),
                            slot->col, &row, &col)) {
    row = screen->area_row;
    col = screen->area_col;
  }

  daw_screen_menu_open(screen, screen->focus, row + DAW_SCREEN_BAR_H + 1, col);
}

static void menu_do(SCREEN *screen, const CTUI_POPMENU_ITEM *items) {
  if (daw_screen_menus_do(screen, items)) {
    return;
  }

  if (items->act == DAW_SCREEN_ACT_LFO_SHAPE) {
    daw_screen_lfo_shape(screen, items->arg);
    return;
  }

  if (items->act == DAW_SCREEN_ACT_LFO_BACK) {
    screen->detail = DETAIL_DEVICES;
    return;
  }

  if (items->act >= DAW_SCREEN_ACT_FM_ALGO &&
      items->act <= DAW_SCREEN_ACT_FM_BACK) {
    daw_screen_fm_act(screen, items->act, items->arg);
    return;
  }

  if (items->act == ACT_RMOD_DRAW) {
    if (screen->mfor.dev) {
      daw_screen_lfo_open(screen, screen->mfor.dev, screen->mfor.row);
    }

    return;
  }

  if (items->act == ACT_RMOD_KIND || items->act == ACT_RMOD_REMOVE) {
    if (screen->mfor.dev) {
      rack_mod_set(screen, screen->mfor.dev, screen->mfor.row,
                   items->act == ACT_RMOD_KIND ? items->arg : DAW_MOD_OFF);
    }

    return;
  }

  const int slot = menu_slot(screen);
  if (slot < 0) {
    return;
  }

  DAW_DEVICE *device = screen->mfor.dev;
  const DAW_PARAM_INFO *info = daw_screen_slot_info(screen, slot, NULL);
  DAW_TRACK *track = daw_screen_track(screen);

  switch (items->act) {
  case ACT_RESET:
    daw_screen_set_param(screen, slot, info->def);
    return;
  case ACT_SET:
    daw_screen_set_param(screen, slot, (float)items->arg);
    return;
  case ACT_AMT_FLIP:
    daw_screen_set_param(screen, slot, -daw_screen_slot_value(screen, slot));
    return;
  case ACT_LANE_ADD: {
    DAW_ENVELOPE *env = menu_env(screen, 1);
    if (!env) {
      return;
    }

    /* one point at the start, at the value it's set to: it holds there */
    daw_screen_edit(screen, "Add automation lane");
    daw_ui_env_add(
        screen->h, env, 0,
        (float)daw_param_to_norm(info, daw_screen_slot_value(screen, slot)));
    daw_screen_done(screen);
    env->off = 0;

    if (!screen->auto_mode) {
      daw_screen_auto_toggle(screen);
    }

    daw_ui_env_show(track, env);
    daw_screen_reinstall(screen);
    snprintf(screen->msg, sizeof screen->msg,
             "%s's lane holds it at its value: Enter adds points there "
             "(A: automation mode).",
             daw_ui_label(info));

    return;
  }

  case ACT_LANE_SHOW: {
    DAW_ENVELOPE *env = menu_env(screen, 0);
    if (env) {
      if (!screen->auto_mode) {
        daw_screen_auto_toggle(screen);
      }

      daw_ui_env_show(track, env);
    }

    return;
  }

  case ACT_LANE_ON: {
    DAW_ENVELOPE *env = menu_env(screen, 0);
    if (env && env->off) {
      env->off = 0;
      daw_screen_reinstall(screen);
    }

    return;
  }

  case ACT_LANE_DELETE: {
    DAW_ENVELOPE *env = menu_env(screen, 0);
    if (env) {
      daw_screen_edit(screen, "Delete automation");
      daw_ui_env_clear(screen->h, env, INT64_MIN, INT64_MAX);
      daw_screen_done(screen);
      env->off = 0;
      daw_screen_reinstall(screen);
    }

    return;
  }

  case ACT_MOD_WITH:
    if (device) {
      daw_screen_modulate(screen, device, items->arg, screen->mfor.param);
    }

    return;
  case ACT_RMOD_WITH:
    if (device && items->arg / DAW_RACK_MODS < screen->mfor.n_racks) {
      DAW_DEVICE *rack = screen->mfor.racks[items->arg / DAW_RACK_MODS];
      const int part = items->arg % DAW_RACK_MODS;

      if (daw_mod_route_of(rack, (uint32_t)part, device->id,
                           screen->mfor.param)) {
        daw_screen_edit(screen, "Remove modulation"); /* ticked: off it */
        daw_edit_touch_mappings(screen->h);
        daw_mod_unroute(rack, (uint32_t)part, device->id, screen->mfor.param);
        daw_screen_done(screen);
        daw_screen_reinstall(screen);
      }

      else {
        daw_screen_mod_rack_route(screen, rack, part, device,
                                  screen->mfor.param);
      }
    }

    return;
  case ACT_RMOD_NEW:
    if (device && items->arg < screen->mfor.n_racks) {
      DAW_DEVICE *rack = screen->mfor.racks[items->arg];
      const int idx = daw_ui_rack_mod_free(rack);

      if (idx >= 0) {
        daw_screen_edit(screen, "Add modulation");
        daw_edit_touch_params(screen->h, rack);
        daw_edit_touch_mappings(screen->h);
        daw_ui_rack_mod_add(rack, idx, DAW_MOD_LFO);
        daw_ui_mod_route(screen->p, rack, idx, device, screen->mfor.param,
                         DAW_UI_MOD_DEPTH);
        daw_screen_done(screen);
        daw_screen_reinstall(screen);
        char name[32];

        snprintf(screen->msg, sizeof screen->msg, "%s → %s at %+.0f %%.",
                 daw_ui_rack_mod_name(rack, idx, name, sizeof name),
                 daw_ui_label(info), (double)DAW_UI_MOD_DEPTH * 100.0);
      }
    }

    return;
  case ACT_RMOD_DEPTH:
  case ACT_RMOD_FLIP:
  case ACT_RMOD_DROP: {
    DAW_DEVICE *rack;
    DAW_MOD_ROUTE *route = menu_route(screen, items->arg, &rack);

    if (!route) {
      return;
    }

    if (items->act == ACT_RMOD_DEPTH) {
      screen->mroute.rack = rack->id;
      screen->mroute.k = (int)route->mod;
      screen->mroute.dev = route->device;
      screen->mroute.param = route->param;
      snprintf(screen->text_in, sizeof screen->text_in, "%+.0f",
               (double)route->depth * 100);
      screen->typing = 1;
      screen->typing_for = TYPE_DEPTH;

      return;
    }

    daw_screen_edit(screen, items->act == ACT_RMOD_FLIP ? "Invert modulation"
                                                        : "Remove modulation");
    daw_edit_touch_mappings(screen->h);

    if (items->act == ACT_RMOD_FLIP) {
      route->depth = -route->depth;
    }

    else {
      daw_mod_unroute(rack, route->mod, route->device, route->param);
    }

    daw_screen_done(screen);
    daw_screen_reinstall(screen);
    return;
  }

  case ACT_MOD_DROP:
    if (device) {
      daw_screen_edit(screen, "Remove modulation");
      daw_edit_touch_params(screen->h, device);
      daw_ui_mod_clear(device, items->arg);
      daw_screen_done(screen);
      daw_screen_mod_send_row(screen, device, items->arg);
    }

    return;
  default:
    return;
  }
}

int daw_screen_menu_key(SCREEN *screen,
                        const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (!ctui_popmenu_is_open(&screen->menu)) {
    return 0;
  }

  if (ctui_popmenu_key(&screen->menu, keypress) == CTUI_POPMENU_CHOSEN &&
      screen->menu.chosen) {
    menu_do(screen, screen->menu.chosen);
  }

  return 1;
}

int daw_screen_menu_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse) {
  if (!ctui_popmenu_is_open(&screen->menu)) {
    return 0;
  }

  if (ctui_popmenu_mouse(&screen->menu, mouse) == CTUI_POPMENU_CHOSEN &&
      screen->menu.chosen) {
    menu_do(screen, screen->menu.chosen);
  }

  return 1;
}

void daw_screen_menu_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                          int cols) {
  if (!ctui_popmenu_is_open(&screen->menu)) {
    return;
  }

  CTUI_WIDGET widget =
      screen->popup_w; /* its cells: a widget writes through its own */
  widget.x = widget.y = 0;
  widget.w = cols;
  widget.h = rows;
  widget.widget_data = &screen->menu;
  ctui_popmenu_render(&widget, comp);
}

/* its colours: the look's text on the dialogs' background (screen.c's
 * styles(): the groups' wells under the text don't show through it), the
 * cursor in the accent, as the rest of the screen; without
 * one the picker's */
void daw_screen_menu_style(SCREEN *screen) {
  CTUI_STYLE *style = &screen->menu_style;
  *style = ctui_style_default;
  style->fg = CTUI_COLOR_DEFAULT;
  style->bg = CTUI_COLOR_DEFAULT;
  style->sel_fg = CTUI_COLOR_BLACK;
  style->sel_bg = CTUI_COLOR_MAGENTA;

  if (!screen->look_on) {
    return;
  }

  const unsigned char *accent = screen->look.color[CTUI_LOOK_ACCENT];
  const unsigned char *at = screen->look.color[CTUI_LOOK_ACCENT_TEXT];
  const unsigned char *dis = screen->look.color[CTUI_LOOK_DISABLED];
  const unsigned char *bg = screen->dialog_bg;
  const unsigned char *tx = screen->look.color[CTUI_LOOK_TEXT];

  style->rgb[CTUI_STYLE_FG] =
      CTUI_STYLE_RGB | (uint32_t)tx[0] << 16 | (uint32_t)tx[1] << 8 | tx[2];
  style->rgb[CTUI_STYLE_BG] =
      CTUI_STYLE_RGB | (uint32_t)bg[0] << 16 | (uint32_t)bg[1] << 8 | bg[2];
  style->rgb[CTUI_STYLE_SEL_BG] = CTUI_STYLE_RGB | (uint32_t)accent[0] << 16 |
                                  (uint32_t)accent[1] << 8 | accent[2];
  style->rgb[CTUI_STYLE_SEL_FG] =
      CTUI_STYLE_RGB | (uint32_t)at[0] << 16 | (uint32_t)at[1] << 8 | at[2];
  style->rgb[CTUI_STYLE_DIM] =
      CTUI_STYLE_RGB | (uint32_t)dis[0] << 16 | (uint32_t)dis[1] << 8 | dis[2];
}
