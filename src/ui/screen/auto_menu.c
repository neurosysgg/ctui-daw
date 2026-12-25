#define _POSIX_C_SOURCE 200809L

/* The automation lane's chooser (Ableton's, under the track's name): a
 * click on the lane's name in the header, alt+E, or the header's menu
 * opens it. On top the lanes with points (an import's), each by its
 * device and parameter; then the mixer and every device of the track,
 * each a submenu of its parameters -- those with points first, marked --
 * a long plugin's in runs that fit the screen. Picking one shows it (an
 * empty lane made for it: Enter adds points there). */

#include "screen_internal.h"

#include <stdarg.h>

#define MAX_TARGETS 4096
#define MAX_ITEMS (MAX_TARGETS + 512)
#define MAX_TEXT 768

/* what the menu was built from: an item's arg is DAW_SCREEN_ARR_LANE + its
 * target's index; the menu's items and labels, alive while it's open */
static DAW_UI_ENV_TARGET targets[MAX_TARGETS];
static size_t n_targets;
static uint32_t menu_track; /* its track's id */
static CTUI_POPMENU_ITEM pool[MAX_ITEMS];
static size_t n_pool;
static char text[MAX_TEXT][64];
static size_t n_text;

static CTUI_POPMENU_ITEM *items(size_t count) {
  if (n_pool + count > MAX_ITEMS) {
    return NULL;
  }

  CTUI_POPMENU_ITEM *items = &pool[n_pool];
  n_pool += count;
  return items;
}

/* a label kept while the menu's open ('&' doubled: no letter); fallback
 * when they've run out */
static const char *label(const char *fallback, const char *fmt, ...) {
  if (n_text >= MAX_TEXT) {
    return fallback;
  }

  char raw[160];
  va_list args;

  va_start(args, fmt);
  vsnprintf(raw, sizeof raw, fmt, args);
  va_end(args);
  char *out = text[n_text++];
  size_t off = 0;

  for (const char *c = raw; *c && off + 2 < sizeof text[0]; c++) {
    if (*c == '&') {
      out[off++] = '&';
    }

    out[off++] = *c;
  }

  out[off] = 0;
  return out;
}

static int has_points(const DAW_UI_ENV_TARGET *target) {
  return target->env && target->env->n_points;
}

/* target `idx`'s parameter's name ("volume", "send B", "cutoff") */
static const char *param_name(SCREEN *screen, DAW_TRACK *track, size_t idx) {
  const DAW_UI_ENV_TARGET *target = &targets[idx];
  if (target->kind == DAW_AUTO_MIXER && target->param >= DAW_MIXER_SEND) {
    return label("send", "send %c",
                 (char)('A' + (target->param - DAW_MIXER_SEND)));
  }

  const DAW_ENVELOPE env = {
      .kind = target->kind, .device = target->device, .param = target->param};
  const DAW_PARAM_INFO *info = daw_env_info(screen->p, track, &env, NULL);

  if (!info) {
    return "?";
  }

  return strchr(info->name, '&') ? label(info->name, "%s", info->name)
                                 : info->name;
}

static CTUI_POPMENU_ITEM pick_item(SCREEN *screen, DAW_TRACK *track, size_t idx,
                                   int full) {
  const DAW_UI_ENV_TARGET *target = &targets[idx];
  const char *name;

  if (full) {
    /* the device's name with it */
    char buf[160];
    const DAW_ENVELOPE env = {
        .kind = target->kind, .device = target->device, .param = target->param};

    daw_ui_env_label(screen->p, track, &env, buf, sizeof buf);
    name = label("?", "%s", buf);
  }

  else {
    name = param_name(screen, track, idx);
    if (has_points(target)) {
      name = label(name, "%s ●", name);
    }
  }

  return (CTUI_POPMENU_ITEM){
      .label = name,
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_LANE + (int)idx,
      .flags = CTUI_POPMENU_RADIO |
               (target->env && target->env->shown ? CTUI_POPMENU_CHECKED : 0)};
}

/* the targets idx[0 .. `total`) as a list of at most fit items: themselves, or
 * runs of them in submenus ("attack … cutoff"); its items, *count of them;
 * NULL out of room */
static CTUI_POPMENU_ITEM *list(SCREEN *screen, DAW_TRACK *track,
                               const size_t *idx, size_t total, int fit,
                               int full, int *count) {
  if ((int)total <= fit) {
    CTUI_POPMENU_ITEM *the_items = items(total);
    for (size_t i = 0; the_items && i < total; i++) {
      the_items[i] = pick_item(screen, track, idx[i], full);
    }

    *count = (int)total;
    return the_items;
  }

  const size_t runs = (total + (size_t)fit - 1) / (size_t)fit;
  if ((int)runs > fit) {
    /* past what two levels hold: the first ones */
    return list(screen, track, idx, (size_t)fit * (size_t)fit, fit, full,
                count);
  }

  CTUI_POPMENU_ITEM *the_items = items(runs);
  for (size_t r = 0; the_items && r < runs; r++) {
    const size_t a = r * (size_t)fit;
    const size_t b = a + (size_t)fit < total ? a + (size_t)fit : total;
    int k = 0;
    CTUI_POPMENU_ITEM *sub = list(screen, track, idx + a, b - a, fit, full, &k);

    the_items[r] = (CTUI_POPMENU_ITEM){
        .label = label("…", "%s … %s", param_name(screen, track, idx[a]),
                       param_name(screen, track, idx[b - 1])),
        .sub = sub,
        .sub_count = sub ? k : 0,
        .flags = sub ? 0 : CTUI_POPMENU_OFF};
  }

  *count = (int)runs;
  return the_items;
}

/* group g's submenu: its lanes with points, a line, the rest */
static CTUI_POPMENU_ITEM *group_menu(SCREEN *screen, DAW_TRACK *track,
                                     uint32_t g, int fit, int *count,
                                     int *moving) {
  static size_t idx[MAX_TARGETS];
  size_t total = 0;
  size_t with = 0;

  for (int pass = 0; pass < 2; pass++) {
    for (size_t k = 0; k < n_targets; k++) {
      if (targets[k].group == g && has_points(&targets[k]) == !pass) {
        idx[total++] = k;
      }
    }

    with = pass ? with : total;
  }

  *moving = (int)with;
  if (!with || with == total || (int)total > fit) {
    return list(screen, track, idx, total, fit, 0, count); /* one list */
  }

  CTUI_POPMENU_ITEM *the_items = items(total + 1);
  for (size_t i = 0; the_items && i < total; i++) {
    the_items[i + (i >= with)] = pick_item(screen, track, idx[i], 0);
  }

  if (the_items) {
    the_items[with] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }

  *count = (int)total + 1;
  return the_items;
}

void daw_screen_auto_lanes_menu(SCREEN *screen, int row, int col) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track) {
    return;
  }

  daw_ui_env_shown(track); /* one shown, as the header says */
  n_targets = daw_ui_env_targets(screen->p, track, targets, MAX_TARGETS);
  n_targets = n_targets < MAX_TARGETS ? n_targets : MAX_TARGETS;
  menu_track = track->id;
  n_pool = n_text = 0;
  /* a level's items: what fits under the menu's frame */
  int fit = screen->popup_w.h - 4;
  fit = fit < 8 ? 8 : fit > 40 ? 40 : fit;
  CTUI_POPMENU_ITEM *top = items((size_t)fit);

  if (!top) {
    return;
  }

  int count = 0;
  /* the lanes with points, by name: themselves when few, else a submenu */
  static size_t moving[MAX_TARGETS];
  size_t n_moving = 0;
  uint32_t groups = 0;

  for (size_t k = 0; k < n_targets; k++) {
    if (has_points(&targets[k])) {
      moving[n_moving++] = k;
    }

    groups = targets[k].group > groups ? targets[k].group : groups;
  }

  if (n_moving && (int)n_moving <= fit / 2) {
    for (size_t i = 0; i < n_moving; i++) {
      top[count++] = pick_item(screen, track, moving[i], 1);
    }
  }

  else if (n_moving) {
    int idx = 0;
    CTUI_POPMENU_ITEM *sub =
        list(screen, track, moving, n_moving, fit, 1, &idx);

    top[count++] = (CTUI_POPMENU_ITEM){
        .label =
            label("Lanes with points", "&Lanes with points (%zu)", n_moving),
        .sub = sub,
        .sub_count = sub ? idx : 0};
  }

  if (count) {
    top[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }

  /* the mixer, then each device: a submenu of its parameters */
  for (uint32_t g = 0; g <= groups && count < fit; g++) {
    size_t first = 0;
    while (first < n_targets && targets[first].group != g) {
      first++;
    }

    if (first == n_targets) {
      continue; /* a device with nothing to automate */
    }

    int idx = 0;
    int with = 0;
    CTUI_POPMENU_ITEM *sub = group_menu(screen, track, g, fit, &idx, &with);
    const char *name = "&Mixer";

    if (g) {
      char buf[128];
      const char *title = "Elsewhere";
      DAW_DEVICE *device = daw_project_device(screen->p, targets[first].device);
      int mixed = 0; /* the group of lanes elsewhere: several devices' */

      for (size_t j = first; j < n_targets && targets[j].group == g; j++) {
        mixed |= targets[j].device != targets[first].device ||
                 targets[j].kind != DAW_AUTO_DEVICE;
      }

      if (device && !mixed) {
        title = daw_device_title(device, buf, sizeof buf);
      }

      name = label("Device", with ? "%s ●" : "%s", title);
    }

    top[count++] = (CTUI_POPMENU_ITEM){.label = name,
                                       .sub = sub,
                                       .sub_count = sub ? idx : 0,
                                       .flags = sub ? 0 : CTUI_POPMENU_OFF};
  }

  screen->bar_open = -1;
  screen->menu.style = &screen->menu_style;
  ctui_popmenu_open(&screen->menu, top, count, row, col, screen->popup_w.h,
                    screen->popup_w.w);
}

void daw_screen_auto_lanes_open(SCREEN *screen) {
  daw_screen_lanes_make(screen);
  /* under the lane's name in the track's header, else mid-screen */
  const int at =
      daw_arr_lane_find(screen->lanes, screen->n_lanes, screen->track, -1);
  int row = DAW_SCREEN_BAR_H + screen->lane_row + screen->lane_rows / 2;
  int col = daw_screen_left(screen) + 2;

  if (at >= 0) {
    const int r =
        screen->lane_row + screen->lanes[at].row - screen->view.top + 1;
    if (r >= screen->lane_row && r < screen->lane_row + screen->lane_rows) {
      row = DAW_SCREEN_BAR_H + r + 1;
      col = daw_screen_left(screen) + 2 + screen->lanes[at].depth * 2;
    }
  }

  screen->n_menu_text = 0;
  daw_screen_auto_lanes_menu(screen, row, col);
}

void daw_screen_auto_pick(SCREEN *screen, int idx) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track || track->id != menu_track || idx < 0 ||
      (size_t)idx >= n_targets) {
    return;
  }

  DAW_ENVELOPE *env = daw_ui_env_pick(track, &targets[idx]);
  if (!env) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  if (!screen->auto_mode) {
    daw_screen_auto_toggle(screen);
  }

  char buf[160];
  daw_ui_env_label(screen->p, track, env, buf, sizeof buf);
  snprintf(screen->msg, sizeof screen->msg,
           env->n_points ? "Lane: %s."
                         : "Lane: %s (no points yet: Enter adds "
                           "one at the cursor).",
           buf);
}
