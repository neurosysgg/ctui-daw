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

static CTUI_POPMENU_ITEM *items(size_t n) {
  if (n_pool + n > MAX_ITEMS) {
    return NULL;
  }
  CTUI_POPMENU_ITEM *it = &pool[n_pool];
  n_pool += n;
  return it;
}

/* a label kept while the menu's open ('&' doubled: no letter); fallback
 * when they've run out */
static const char *label(const char *fallback, const char *fmt, ...) {
  if (n_text >= MAX_TEXT) {
    return fallback;
  }
  char raw[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(raw, sizeof raw, fmt, ap);
  va_end(ap);
  char *out = text[n_text++];
  size_t o = 0;
  for (const char *c = raw; *c && o + 2 < sizeof text[0]; c++) {
    if (*c == '&') {
      out[o++] = '&';
    }
    out[o++] = *c;
  }
  out[o] = 0;
  return out;
}

static int has_points(const DAW_UI_ENV_TARGET *g) {
  return g->env && g->env->n_points;
}

/* target k's parameter's name ("volume", "send B", "cutoff") */
static const char *param_name(SCREEN *s, DAW_TRACK *t, size_t k) {
  const DAW_UI_ENV_TARGET *g = &targets[k];
  if (g->kind == DAW_AUTO_MIXER && g->param >= DAW_MIXER_SEND) {
    return label("send", "send %c", (char)('A' + (g->param - DAW_MIXER_SEND)));
  }
  const DAW_ENVELOPE e = {
      .kind = g->kind, .device = g->device, .param = g->param};
  const DAW_PARAM_INFO *pi = daw_env_info(s->p, t, &e, NULL);
  if (!pi) {
    return "?";
  }
  return strchr(pi->name, '&') ? label(pi->name, "%s", pi->name) : pi->name;
}

static CTUI_POPMENU_ITEM pick_item(SCREEN *s, DAW_TRACK *t, size_t k,
                                   int full) {
  const DAW_UI_ENV_TARGET *g = &targets[k];
  const char *name;
  if (full) { /* the device's name with it */
    char buf[160];
    const DAW_ENVELOPE e = {
        .kind = g->kind, .device = g->device, .param = g->param};
    daw_ui_env_label(s->p, t, &e, buf, sizeof buf);
    name = label("?", "%s", buf);
  } else {
    name = param_name(s, t, k);
    if (has_points(g)) {
      name = label(name, "%s ●", name);
    }
  }
  return (CTUI_POPMENU_ITEM){
      .label = name,
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_LANE + (int)k,
      .flags = CTUI_POPMENU_RADIO |
               (g->env && g->env->shown ? CTUI_POPMENU_CHECKED : 0)};
}

/* the targets idx[0 .. n) as a list of at most fit items: themselves, or
 * runs of them in submenus ("attack … cutoff"); its items, *count of them;
 * NULL out of room */
static CTUI_POPMENU_ITEM *list(SCREEN *s, DAW_TRACK *t, const size_t *idx,
                               size_t n, int fit, int full, int *count) {
  if ((int)n <= fit) {
    CTUI_POPMENU_ITEM *it = items(n);
    for (size_t i = 0; it && i < n; i++) {
      it[i] = pick_item(s, t, idx[i], full);
    }
    *count = (int)n;
    return it;
  }
  const size_t runs = (n + (size_t)fit - 1) / (size_t)fit;
  if ((int)runs > fit) { /* past what two levels hold: the first ones */
    return list(s, t, idx, (size_t)fit * (size_t)fit, fit, full, count);
  }
  CTUI_POPMENU_ITEM *it = items(runs);
  for (size_t r = 0; it && r < runs; r++) {
    const size_t a = r * (size_t)fit;
    const size_t b = a + (size_t)fit < n ? a + (size_t)fit : n;
    int k = 0;
    CTUI_POPMENU_ITEM *sub = list(s, t, idx + a, b - a, fit, full, &k);
    it[r] = (CTUI_POPMENU_ITEM){.label = label("…", "%s … %s",
                                               param_name(s, t, idx[a]),
                                               param_name(s, t, idx[b - 1])),
                                .sub = sub,
                                .sub_count = sub ? k : 0,
                                .flags = sub ? 0 : CTUI_POPMENU_OFF};
  }
  *count = (int)runs;
  return it;
}

/* group g's submenu: its lanes with points, a line, the rest */
static CTUI_POPMENU_ITEM *group_menu(SCREEN *s, DAW_TRACK *t, uint32_t g,
                                     int fit, int *count, int *moving) {
  static size_t idx[MAX_TARGETS];
  size_t n = 0, with = 0;
  for (int pass = 0; pass < 2; pass++) {
    for (size_t k = 0; k < n_targets; k++) {
      if (targets[k].group == g && has_points(&targets[k]) == !pass) {
        idx[n++] = k;
      }
    }
    with = pass ? with : n;
  }
  *moving = (int)with;
  if (!with || with == n || (int)n > fit) {
    return list(s, t, idx, n, fit, 0, count); /* one list */
  }
  CTUI_POPMENU_ITEM *it = items(n + 1);
  for (size_t i = 0; it && i < n; i++) {
    it[i + (i >= with)] = pick_item(s, t, idx[i], 0);
  }
  if (it) {
    it[with] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }
  *count = (int)n + 1;
  return it;
}

void daw_screen_auto_lanes_menu(SCREEN *s, int row, int col) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t) {
    return;
  }
  daw_ui_env_shown(t); /* one shown, as the header says */
  n_targets = daw_ui_env_targets(s->p, t, targets, MAX_TARGETS);
  n_targets = n_targets < MAX_TARGETS ? n_targets : MAX_TARGETS;
  menu_track = t->id;
  n_pool = n_text = 0;
  /* a level's items: what fits under the menu's frame */
  int fit = s->popup_w.h - 4;
  fit = fit < 8 ? 8 : fit > 40 ? 40 : fit;
  CTUI_POPMENU_ITEM *top = items((size_t)fit);
  if (!top) {
    return;
  }
  int n = 0;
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
      top[n++] = pick_item(s, t, moving[i], 1);
    }
  } else if (n_moving) {
    int k = 0;
    CTUI_POPMENU_ITEM *sub = list(s, t, moving, n_moving, fit, 1, &k);
    top[n++] = (CTUI_POPMENU_ITEM){
        .label =
            label("Lanes with points", "&Lanes with points (%zu)", n_moving),
        .sub = sub,
        .sub_count = sub ? k : 0};
  }
  if (n) {
    top[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }
  /* the mixer, then each device: a submenu of its parameters */
  for (uint32_t g = 0; g <= groups && n < fit; g++) {
    size_t first = 0;
    while (first < n_targets && targets[first].group != g) {
      first++;
    }
    if (first == n_targets) {
      continue; /* a device with nothing to automate */
    }
    int k = 0, with = 0;
    CTUI_POPMENU_ITEM *sub = group_menu(s, t, g, fit, &k, &with);
    const char *name = "&Mixer";
    if (g) {
      char buf[128];
      const char *title = "Elsewhere";
      DAW_DEVICE *d = daw_project_device(s->p, targets[first].device);
      int mixed = 0; /* the group of lanes elsewhere: several devices' */
      for (size_t j = first; j < n_targets && targets[j].group == g; j++) {
        mixed |= targets[j].device != targets[first].device ||
                 targets[j].kind != DAW_AUTO_DEVICE;
      }
      if (d && !mixed) {
        title = daw_device_title(d, buf, sizeof buf);
      }
      name = label("Device", with ? "%s ●" : "%s", title);
    }
    top[n++] = (CTUI_POPMENU_ITEM){.label = name,
                                   .sub = sub,
                                   .sub_count = sub ? k : 0,
                                   .flags = sub ? 0 : CTUI_POPMENU_OFF};
  }
  s->bar_open = -1;
  s->menu.style = &s->menu_style;
  ctui_popmenu_open(&s->menu, top, n, row, col, s->popup_w.h, s->popup_w.w);
}

void daw_screen_auto_lanes_open(SCREEN *s) {
  daw_screen_lanes_make(s);
  /* under the lane's name in the track's header, else mid-screen */
  const int k = daw_arr_lane_find(s->lanes, s->n_lanes, s->track, -1);
  int row = DAW_SCREEN_BAR_H + s->lane_row + s->lane_rows / 2;
  int col = daw_screen_left(s) + 2;
  if (k >= 0) {
    const int r = s->lane_row + s->lanes[k].row - s->view.top + 1;
    if (r >= s->lane_row && r < s->lane_row + s->lane_rows) {
      row = DAW_SCREEN_BAR_H + r + 1;
      col = daw_screen_left(s) + 2 + s->lanes[k].depth * 2;
    }
  }
  s->n_menu_text = 0;
  daw_screen_auto_lanes_menu(s, row, col);
}

void daw_screen_auto_pick(SCREEN *s, int k) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || t->id != menu_track || k < 0 || (size_t)k >= n_targets) {
    return;
  }
  DAW_ENVELOPE *e = daw_ui_env_pick(t, &targets[k]);
  if (!e) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  if (!s->auto_mode) {
    daw_screen_auto_toggle(s);
  }
  char buf[160];
  daw_ui_env_label(s->p, t, e, buf, sizeof buf);
  snprintf(s->msg, sizeof s->msg,
           e->n_points ? "Lane: %s."
                       : "Lane: %s (no points yet: Enter adds "
                         "one at the cursor).",
           buf);
}
