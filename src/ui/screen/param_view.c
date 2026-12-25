#define _POSIX_C_SOURCE 200809L

/* A plugin's parameters (d6c2; decided: Ableton's Configure plus
 * a list): a box over the screen listing every parameter that could be
 * a knob, in sections by the plugin's units, searched as typed; Enter
 * picks one for the panel's knobs (or takes it off), ← → move its value,
 * shown in the plugin's own words. ui/paramlist.c is its logic. */

#include "screen_internal.h"

#include "io/plugins/vst3proto_kinds.h" /* the helpers' events' kinds */

#define BOX_W 72
#define MARK_W 2 /* "● " */
#define BAR_W 10

/* the device the list is of, NULL once it's gone (an undo) */
static DAW_DEVICE *device(SCREEN *screen) {
  DAW_DEVICE *device = screen->plist_on
                           ? daw_project_device(screen->p, screen->plist_dev)
                           : NULL;
  if (screen->plist_on && (!device || device != screen->plist.d)) {
    screen->plist_on = 0;
    daw_ui_plist_free(&screen->plist);
    return NULL;
  }

  return device;
}

DAW_DEVICE *daw_screen_params_target(SCREEN *screen) {
  DAW_DEVICE *device = daw_screen_selected(screen);
  if (device && device->type->plugin) {
    return device;
  }

  DAW_TRACK *track = daw_screen_track(screen);
  for (size_t i = 0; track && i < track->chain.n_devices; i++) {
    if (track->chain.devices[i]->type->plugin) {
      return track->chain.devices[i];
    }
  }

  return NULL;
}

void daw_screen_plugin_restart(SCREEN *screen, DAW_DEVICE *device) {
  char title[300];
  if (!device || !daw_plugins_restart(screen->p, device)) {
    return;
  }

  daw_screen_reinstall(screen);
  const DAW_PLUGIN_STATUS status =
      daw_plugins_status(device, daw_engine_plan(screen->e), NULL);

  snprintf(screen->msg, sizeof screen->msg,
           status == DAW_PLUGIN_RUNNING ? "%.200s started again."
                                        : "%.200s didn't start: %.300s",
           daw_device_title(device, title, sizeof title), daw_plugins_error(0));
}

void daw_screen_plugin_editor(SCREEN *screen, DAW_DEVICE *device) {
  char title[300];
  char name[400];
  char err[256];

  if (!device || !device->type->plugin) {
    snprintf(screen->msg, sizeof screen->msg, "No plugin here.");
    return;
  }

  const DAW_PLAN *plan = daw_engine_plan(screen->e);
  const int show = !daw_plugins_editor_shown(device, plan);
  daw_device_title(device, title, sizeof title);
  const DAW_TRACK *track = daw_screen_track(screen);

  snprintf(name, sizeof name, "%s%s%s", title, track ? " - " : "",
           track ? track->name : "");
  if (!daw_plugins_editor(device, plan, show, name, err, sizeof err)) {
    snprintf(screen->msg, sizeof screen->msg,
             "%.200s: no editor: %.200s. shift+C "
             "starts it again.",
             title, err);
    ctui_logf(E_WRN, "[DAW:PLUGIN] %s: no editor: %s", title, err);
  }

  else {
    snprintf(screen->msg, sizeof screen->msg,
             show ? "%.200s's editor open (e closes it)."
                  : "%.200s's editor closed.",
             title);
  }
}

/* a preset the plugin loaded itself: its values into the model, an undo
 * step (its hidden state isn't: an undo sends the values back alone) */
static void plugin_reread(SCREEN *screen, DAW_DEVICE *device) {
  daw_edit_begin(screen->h, "Plugin preset", 0);
  daw_edit_touch_params(screen->h, device);

  if (!daw_plugins_reread(device, daw_engine_plan(screen->e))) {
    daw_edit_cancel(screen->h);
    return;
  }

  daw_screen_done(screen);
}

static void plugin_event(void *user, uint32_t device,
                         const DAW_VST3_EVENT *event) {
  SCREEN *screen = user;
  DAW_DEVICE *dev = daw_project_device(screen->p, device);
  char title[300];
  uint32_t index;
  float plain;

  if (!dev) {
    return;
  }

  switch (event->kind) {
  case DAW_VST3_EV_CLOSED:
    snprintf(screen->msg, sizeof screen->msg, "%.200s's editor closed.",
             daw_device_title(dev, title, sizeof title));
    break;
  case DAW_VST3_EV_BEGIN: /* a gesture in its editor: one undo step */
  case DAW_VST3_EV_END:
    screen->gesture++;
    break;
  case DAW_VST3_EV_PERFORM: /* as a knob turned: the model, the lane, undo */
    if (daw_plugins_param(dev, event->id, event->value, &index, &plain)) {
      daw_screen_device_param(screen, dev, index, plain);
    }

    break;
  case DAW_VST3_EV_RESTART:
    if (event->id & (1u << 2)) {
      /* kParamValuesChanged */
      plugin_reread(screen, dev);
    }

    break;
  default:
    break;
  }
}

void daw_screen_plugin_events(SCREEN *screen) {
  daw_plugins_events(daw_engine_plan(screen->e), plugin_event, screen);
}

DAW_PLUGIN_STATUS daw_screen_plugin_status(SCREEN *screen,
                                           const DAW_DEVICE *device, char *buf,
                                           size_t cap) {
  uint32_t lat;
  const DAW_PLUGIN_STATUS status =
      daw_plugins_status(device, daw_engine_plan(screen->e), &lat);

  buf[0] = 0;
  if (status == DAW_PLUGIN_CRASHED) {
    snprintf(buf, cap, " ✕ crashed · C restarts ");
  }

  else if (status == DAW_PLUGIN_FAILED) {
    snprintf(buf, cap, " ✕ didn't load · C retries ");
  }

  else if (status == DAW_PLUGIN_LOADING) {
    snprintf(buf, cap, " loading… ");
  }

  else if (status == DAW_PLUGIN_RUNNING && lat) {
    daw_screen_ms_text(screen, lat, buf, cap);
    buf[strlen(buf) - 1] = 0; /* the editor's mark after it */
  }

  return status;
}

void daw_screen_ms_text(const SCREEN *screen, int64_t frames, char *buf,
                        size_t cap) {
  const double ms = (double)frames * 1000.0 / screen->p->rate;
  snprintf(buf, cap, ms < 100 ? " %.1f ms " : " %.0f ms ", ms);
}

void daw_screen_params_open(SCREEN *screen, DAW_DEVICE *device) {
  if (!device || !device->type->plugin) {
    snprintf(screen->msg, sizeof screen->msg, "No plugin here.");
    return;
  }

  if (screen->plist_on) {
    daw_ui_plist_free(&screen->plist);
  }

  screen->plist_on = daw_ui_plist_open(&screen->plist, device);
  screen->plist_dev = device->id;
}

static void close_list(SCREEN *screen) {
  screen->plist_on = 0;
  daw_ui_plist_free(&screen->plist);
}

/* the box: where it is, its list's rows */
static void box(int rows, int cols, int *y0, int *x0, int *h, int *w) {
  *w = cols - 4 < BOX_W ? cols - 4 : BOX_W;
  *h = rows - 4;
  *y0 = 2;
  *x0 = (cols - *w) / 2;
}

static int list_rows(int h) { return h - 5 > 1 ? h - 5 : 1; }

void daw_screen_params_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                            int cols) {
  DAW_DEVICE *dev = device(screen);
  if (!dev) {
    return;
  }

  int y0;
  int x0;
  int h;
  int w;
  box(rows, cols, &y0, &x0, &h, &w);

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
  char line[512];
  char title[300];

  snprintf(line, sizeof line, " %s: PARAMETERS ",
           daw_device_title(dev, title, sizeof title));
  daw_screen_put_cut(screen, comp, y0, x0 + 2, line, w - 4, &screen->accent);
  snprintf(line, sizeof line, "Search: %s▏", screen->plist.filter);
  daw_screen_put_cut(screen, comp, y0 + 1, x0 + 2, line, w - 20, &screen->text);
  uint32_t knobs[DAW_UI_SLOTS];
  const int n_knobs = daw_ui_plugin_knobs(dev, knobs, DAW_UI_SLOTS);

  snprintf(line, sizeof line, "%d listed, %d knobs", screen->plist.n_params,
           n_knobs);
  daw_screen_put_cut(screen, comp, y0 + 1, x0 + w - 2 - (int)strlen(line), line,
                     (int)strlen(line), &screen->dim);
  const int n_rows = list_rows(h);
  daw_ui_plist_move(&screen->plist, 0, n_rows);
  const int name_w = w - 4 - MARK_W - BAR_W - 2 - 16;
  int top = screen->plist.scroll;
  const int drawn = daw_screen_list_glide(screen, comp, &screen->plist_glide,
                                          screen->plist.scroll, y0 + 3, x0 + 1,
                                          n_rows, w - 2, screen->plist.n, &top);

  for (int i = 0; i < drawn && top + i < screen->plist.n; i++) {
    const int r = top + i;
    const DAW_UI_PLIST_ROW *row = &screen->plist.rows[r];
    const int y = y0 + 3 + i;

    if (row->header) {
      snprintf(line, sizeof line, "── %s ",
               dev->type->groups[row->group][0] ? dev->type->groups[row->group]
                                                : "Parameters");
      daw_screen_put_cut(screen, comp, y, x0 + 2, line, w - 4, &screen->dim);
      continue;
    }

    const int cur = r == screen->plist.cursor;
    const CTUI_CELL *style = cur ? &screen->sel : &screen->text;

    if (cur) {
      daw_screen_fill(screen, comp, y, x0 + 1, w - 2, " ", style);
    }

    /* picked: a knob on the panel (by default too, for a small plugin) */
    int picked = 0;
    for (int k = 0; k < n_knobs; k++) {
      picked |= knobs[k] == row->param;
    }

    daw_screen_put(screen, comp, y, x0 + 2, picked ? "●" : "○",
                   cur      ? style
                   : picked ? &screen->accent
                            : &screen->dim);
    const DAW_PARAM_INFO *info = &dev->type->params[row->param];
    daw_screen_put_cut(screen, comp, y, x0 + 2 + MARK_W, info->name, name_w,
                       style);
    char val[64];
    char bar[64];

    daw_screen_param_text(screen, dev, row->param, dev->params[row->param], val,
                          sizeof val);
    daw_screen_put_cut(screen, comp, y, x0 + 2 + MARK_W + name_w + 1, val, 16,
                       style);
    daw_ui_bar(bar, sizeof bar,
               daw_param_to_norm(info, dev->params[row->param]), BAR_W);
    daw_screen_put_cut(screen, comp, y, x0 + w - 2 - BAR_W, bar, BAR_W,
                       cur ? style : &screen->accent);
  }

  daw_screen_list_layer(screen, comp, &screen->plist_glide);
  if (!screen->plist.n) {
    daw_screen_put_cut(screen, comp, y0 + 3, x0 + 2, "Nothing matches.", w - 4,
                       &screen->dim);
  }

  daw_screen_put_cut(screen, comp, y1 - 1, x0 + 2,
                     "Enter knob on/off  ← → value  type to search  Esc close",
                     w - 4, &screen->dim);
}

/* the cursor's parameter picked for the panel, or taken off it */
static void pick(SCREEN *screen, DAW_DEVICE *device) {
  const int i = daw_ui_plist_param(&screen->plist);
  if (i < 0) {
    return;
  }

  uint32_t knobs[DAW_UI_SLOTS];
  const int n_rows = daw_ui_plugin_knobs(device, knobs, DAW_UI_SLOTS);

  if (!device->configured) {
    /* the default made the device's own first: a small plugin's all */
    for (int k = 0; k < n_rows; k++) {
      daw_device_show(device, knobs[k], 1);
    }

    device->configured = 1;
  }

  const int on = daw_device_shown(device, (uint32_t)i) < 0;
  if (!daw_device_show(device, (uint32_t)i, on)) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  screen->focus = -1; /* the knobs moved */
  snprintf(screen->msg, sizeof screen->msg, "%s %s the panel",
           device->type->params[i].name, on ? "on" : "off");
}

static void step(SCREEN *screen, DAW_DEVICE *device, int dir, int fine) {
  const int i = daw_ui_plist_param(&screen->plist);
  if (i >= 0) {
    const DAW_PARAM_INFO *info = &device->type->params[i];
    daw_screen_device_param(screen, device, (uint32_t)i,
                            daw_ui_step(info, device->params[i], dir, fine));
  }
}

void daw_screen_params_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  DAW_DEVICE *dev = device(screen);
  if (!dev) {
    return;
  }

  int rows;
  int cols;
  ctui_get_termsize(&rows, &cols);

  int y0;
  int x0;
  int h;
  int w;
  box(rows, cols, &y0, &x0, &h, &w);

  const int n_rows = list_rows(h);
  char words[64];
  const size_t len = strlen(screen->plist.filter);

  switch (keypress->type) {
  case CTUI_KEY_ESC:
    if (len) {
      daw_ui_plist_filter(&screen->plist, "");
    }

    else {
      close_list(screen);
    }

    return;
  case CTUI_KEY_UP:
    daw_ui_plist_move(&screen->plist, -1, n_rows);
    return;
  case CTUI_KEY_DOWN:
    daw_ui_plist_move(&screen->plist, 1, n_rows);
    return;
  case CTUI_KEY_PGUP:
    daw_ui_plist_move(&screen->plist, -(n_rows - 1), n_rows);
    return;
  case CTUI_KEY_PGDN:
    daw_ui_plist_move(&screen->plist, n_rows - 1, n_rows);
    return;
  case CTUI_KEY_HOME:
    daw_ui_plist_move(&screen->plist, -screen->plist.n, n_rows);
    return;
  case CTUI_KEY_END:
    daw_ui_plist_move(&screen->plist, screen->plist.n, n_rows);
    return;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    screen->gesture++;
    step(screen, dev, keypress->type == CTUI_KEY_RIGHT ? 1 : -1,
         (keypress->mods & CTUI_MOD_SHIFT) != 0);
    return;
  case CTUI_KEY_ENTER:
    pick(screen, dev);
    return;
  case CTUI_KEY_CHAR:
    if (keypress->ch == 0x7f || keypress->ch == 8) {
      snprintf(words, sizeof words, "%.*s", len ? (int)len - 1 : 0,
               screen->plist.filter);
      daw_ui_plist_filter(&screen->plist, words);
    }

    else if (keypress->ch >= 0x20 && keypress->ch < 0x7f &&
             len + 1 < sizeof words && !(keypress->mods & CTUI_MOD_CTRL)) {
      snprintf(words, sizeof words, "%s%c", screen->plist.filter,
               (char)keypress->ch);
      daw_ui_plist_filter(&screen->plist, words);
    }

    return;
  default:
    return;
  }
}

int daw_screen_params_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                            int row, int col, int rows, int cols) {
  DAW_DEVICE *dev = device(screen);
  if (!dev) {
    return 0;
  }

  int y0;
  int x0;
  int h;
  int w;
  box(rows, cols, &y0, &x0, &h, &w);

  const int n_rows = list_rows(h);
  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    daw_ui_plist_move(&screen->plist,
                      mouse->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3, n_rows);
    return 1;
  }

  if (mouse->action != CTUI_MOUSE_PRESS || mouse->button != 0) {
    return 1;
  }

  if (row < y0 || row > y0 + h - 1 || col < x0 || col > x0 + w - 1) {
    close_list(screen); /* a click outside: closed */
    return 1;
  }

  const int at = screen->plist.scroll + row - (y0 + 3);
  if (row >= y0 + 3 && row < y0 + 3 + n_rows &&
      daw_ui_plist_at(&screen->plist, at)) {
    const long long ms = daw_screen_now_ms();
    const int again =
        ms - screen->click_ms < DOUBLE_MS && screen->click_slot == -2 - at;

    screen->click_ms = ms;
    screen->click_slot = -2 - at;

    /* the mark, or a double click: picked; elsewhere: the cursor */
    if (col <= x0 + 2 + MARK_W - 1 || again) {
      pick(screen, dev);
      screen->click_ms = 0;
    }
  }

  return 1;
}
