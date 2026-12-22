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
static DAW_DEVICE *device(SCREEN *s) {
  DAW_DEVICE *d = s->plist_on ? daw_project_device(s->p, s->plist_dev) : NULL;
  if (s->plist_on && (!d || d != s->plist.d)) {
    s->plist_on = 0;
    daw_ui_plist_free(&s->plist);
    return NULL;
  }
  return d;
}

DAW_DEVICE *daw_screen_params_target(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_selected(s);
  if (d && d->type->plugin) {
    return d;
  }
  DAW_TRACK *t = daw_screen_track(s);
  for (size_t i = 0; t && i < t->chain.n_devices; i++) {
    if (t->chain.devices[i]->type->plugin) {
      return t->chain.devices[i];
    }
  }
  return NULL;
}

void daw_screen_plugin_restart(SCREEN *s, DAW_DEVICE *d) {
  char title[300];
  if (!d || !daw_plugins_restart(s->p, d)) {
    return;
  }
  daw_screen_reinstall(s);
  const DAW_PLUGIN_STATUS st =
      daw_plugins_status(d, daw_engine_plan(s->e), NULL);
  snprintf(s->msg, sizeof s->msg,
           st == DAW_PLUGIN_RUNNING ? "%.200s started again."
                                    : "%.200s didn't start: %.300s",
           daw_device_title(d, title, sizeof title), daw_plugins_error(0));
}

void daw_screen_plugin_editor(SCREEN *s, DAW_DEVICE *d) {
  char title[300], name[400], err[256];
  if (!d || !d->type->plugin) {
    snprintf(s->msg, sizeof s->msg, "No plugin here.");
    return;
  }
  const DAW_PLAN *pl = daw_engine_plan(s->e);
  const int show = !daw_plugins_editor_shown(d, pl);
  daw_device_title(d, title, sizeof title);
  const DAW_TRACK *t = daw_screen_track(s);
  snprintf(name, sizeof name, "%s%s%s", title, t ? " - " : "",
           t ? t->name : "");
  if (!daw_plugins_editor(d, pl, show, name, err, sizeof err)) {
    snprintf(s->msg, sizeof s->msg,
             "%.200s: no editor: %.200s. shift+C "
             "starts it again.",
             title, err);
    ctui_logf(E_WRN, "[DAW:PLUGIN] %s: no editor: %s", title, err);
  } else {
    snprintf(s->msg, sizeof s->msg,
             show ? "%.200s's editor open (e closes it)."
                  : "%.200s's editor closed.",
             title);
  }
}

/* a preset the plugin loaded itself: its values into the model, an undo
 * step (its hidden state isn't: an undo sends the values back alone) */
static void plugin_reread(SCREEN *s, DAW_DEVICE *d) {
  daw_edit_begin(s->h, "Plugin preset", 0);
  daw_edit_touch_params(s->h, d);
  if (!daw_plugins_reread(d, daw_engine_plan(s->e))) {
    daw_edit_cancel(s->h);
    return;
  }
  daw_screen_done(s);
}

static void plugin_event(void *user, uint32_t device,
                         const DAW_VST3_EVENT *ev) {
  SCREEN *s = user;
  DAW_DEVICE *d = daw_project_device(s->p, device);
  char title[300];
  uint32_t index;
  float plain;
  if (!d) {
    return;
  }
  switch (ev->kind) {
  case DAW_VST3_EV_CLOSED:
    snprintf(s->msg, sizeof s->msg, "%.200s's editor closed.",
             daw_device_title(d, title, sizeof title));
    break;
  case DAW_VST3_EV_BEGIN: /* a gesture in its editor: one undo step */
  case DAW_VST3_EV_END:
    s->gesture++;
    break;
  case DAW_VST3_EV_PERFORM: /* as a knob turned: the model, the lane, undo */
    if (daw_plugins_param(d, ev->id, ev->value, &index, &plain)) {
      daw_screen_device_param(s, d, index, plain);
    }
    break;
  case DAW_VST3_EV_RESTART:
    if (ev->id & (1u << 2)) { /* kParamValuesChanged */
      plugin_reread(s, d);
    }
    break;
  default:
    break;
  }
}

void daw_screen_plugin_events(SCREEN *s) {
  daw_plugins_events(daw_engine_plan(s->e), plugin_event, s);
}

DAW_PLUGIN_STATUS daw_screen_plugin_status(SCREEN *s, const DAW_DEVICE *d,
                                           char *buf, size_t cap) {
  uint32_t lat;
  const DAW_PLUGIN_STATUS st =
      daw_plugins_status(d, daw_engine_plan(s->e), &lat);
  buf[0] = 0;
  if (st == DAW_PLUGIN_CRASHED) {
    snprintf(buf, cap, " ✕ crashed · C restarts ");
  } else if (st == DAW_PLUGIN_FAILED) {
    snprintf(buf, cap, " ✕ didn't load · C retries ");
  } else if (st == DAW_PLUGIN_LOADING) {
    snprintf(buf, cap, " loading… ");
  } else if (st == DAW_PLUGIN_RUNNING && lat) {
    daw_screen_ms_text(s, lat, buf, cap);
    buf[strlen(buf) - 1] = 0; /* the editor's mark after it */
  }
  return st;
}

void daw_screen_ms_text(const SCREEN *s, int64_t frames, char *buf,
                        size_t cap) {
  const double ms = (double)frames * 1000.0 / s->p->rate;
  snprintf(buf, cap, ms < 100 ? " %.1f ms " : " %.0f ms ", ms);
}

void daw_screen_params_open(SCREEN *s, DAW_DEVICE *d) {
  if (!d || !d->type->plugin) {
    snprintf(s->msg, sizeof s->msg, "No plugin here.");
    return;
  }
  if (s->plist_on) {
    daw_ui_plist_free(&s->plist);
  }
  s->plist_on = daw_ui_plist_open(&s->plist, d);
  s->plist_dev = d->id;
}

static void close_list(SCREEN *s) {
  s->plist_on = 0;
  daw_ui_plist_free(&s->plist);
}

/* the box: where it is, its list's rows */
static void box(int rows, int cols, int *y0, int *x0, int *h, int *w) {
  *w = cols - 4 < BOX_W ? cols - 4 : BOX_W;
  *h = rows - 4;
  *y0 = 2;
  *x0 = (cols - *w) / 2;
}

static int list_rows(int h) { return h - 5 > 1 ? h - 5 : 1; }

void daw_screen_params_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  DAW_DEVICE *d = device(s);
  if (!d) {
    return;
  }
  int y0, x0, h, w;
  box(rows, cols, &y0, &x0, &h, &w);
  const int y1 = y0 + h - 1;
  for (int y = y0; y <= y1; y++) {
    daw_screen_fill(s, c, y, x0, w, " ", &s->text);
  }
  daw_screen_fill(s, c, y0, x0 + 1, w - 2, "─", &s->accent);
  daw_screen_fill(s, c, y1, x0 + 1, w - 2, "─", &s->accent);
  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(s, c, y, x0, "│", &s->accent);
    daw_screen_put(s, c, y, x0 + w - 1, "│", &s->accent);
  }
  daw_screen_put(s, c, y0, x0, "┌", &s->accent);
  daw_screen_put(s, c, y0, x0 + w - 1, "┐", &s->accent);
  daw_screen_put(s, c, y1, x0, "└", &s->accent);
  daw_screen_put(s, c, y1, x0 + w - 1, "┘", &s->accent);
  char line[512], title[300];
  snprintf(line, sizeof line, " %s: PARAMETERS ",
           daw_device_title(d, title, sizeof title));
  daw_screen_put_cut(s, c, y0, x0 + 2, line, w - 4, &s->accent);
  snprintf(line, sizeof line, "Search: %s▏", s->plist.filter);
  daw_screen_put_cut(s, c, y0 + 1, x0 + 2, line, w - 20, &s->text);
  uint32_t knobs[DAW_UI_SLOTS];
  const int n_knobs = daw_ui_plugin_knobs(d, knobs, DAW_UI_SLOTS);
  snprintf(line, sizeof line, "%d listed, %d knobs", s->plist.n_params,
           n_knobs);
  daw_screen_put_cut(s, c, y0 + 1, x0 + w - 2 - (int)strlen(line), line,
                     (int)strlen(line), &s->dim);
  const int n = list_rows(h);
  daw_ui_plist_move(&s->plist, 0, n);
  const int name_w = w - 4 - MARK_W - BAR_W - 2 - 16;
  int top = s->plist.scroll;
  const int drawn =
      daw_screen_list_glide(s, c, &s->plist_glide, s->plist.scroll, y0 + 3,
                            x0 + 1, n, w - 2, s->plist.n, &top);
  for (int i = 0; i < drawn && top + i < s->plist.n; i++) {
    const int r = top + i;
    const DAW_UI_PLIST_ROW *row = &s->plist.rows[r];
    const int y = y0 + 3 + i;
    if (row->header) {
      snprintf(line, sizeof line, "── %s ",
               d->type->groups[row->group][0] ? d->type->groups[row->group]
                                              : "Parameters");
      daw_screen_put_cut(s, c, y, x0 + 2, line, w - 4, &s->dim);
      continue;
    }
    const int cur = r == s->plist.cursor;
    const CTUI_CELL *st = cur ? &s->sel : &s->text;
    if (cur) {
      daw_screen_fill(s, c, y, x0 + 1, w - 2, " ", st);
    }
    /* picked: a knob on the panel (by default too, for a small plugin) */
    int picked = 0;
    for (int k = 0; k < n_knobs; k++) {
      picked |= knobs[k] == row->param;
    }
    daw_screen_put(s, c, y, x0 + 2, picked ? "●" : "○",
                   cur      ? st
                   : picked ? &s->accent
                            : &s->dim);
    const DAW_PARAM_INFO *pi = &d->type->params[row->param];
    daw_screen_put_cut(s, c, y, x0 + 2 + MARK_W, pi->name, name_w, st);
    char val[64], bar[64];
    daw_screen_param_text(s, d, row->param, d->params[row->param], val,
                          sizeof val);
    daw_screen_put_cut(s, c, y, x0 + 2 + MARK_W + name_w + 1, val, 16, st);
    daw_ui_bar(bar, sizeof bar, daw_param_to_norm(pi, d->params[row->param]),
               BAR_W);
    daw_screen_put_cut(s, c, y, x0 + w - 2 - BAR_W, bar, BAR_W,
                       cur ? st : &s->accent);
  }
  daw_screen_list_layer(s, c, &s->plist_glide);
  if (!s->plist.n) {
    daw_screen_put_cut(s, c, y0 + 3, x0 + 2, "Nothing matches.", w - 4,
                       &s->dim);
  }
  daw_screen_put_cut(s, c, y1 - 1, x0 + 2,
                     "Enter knob on/off  ← → value  type to search  Esc close",
                     w - 4, &s->dim);
}

/* the cursor's parameter picked for the panel, or taken off it */
static void pick(SCREEN *s, DAW_DEVICE *d) {
  const int i = daw_ui_plist_param(&s->plist);
  if (i < 0) {
    return;
  }
  uint32_t knobs[DAW_UI_SLOTS];
  const int n = daw_ui_plugin_knobs(d, knobs, DAW_UI_SLOTS);
  if (!d->configured) {
    /* the default made the device's own first: a small plugin's all */
    for (int k = 0; k < n; k++) {
      daw_device_show(d, knobs[k], 1);
    }
    d->configured = 1;
  }
  const int on = daw_device_shown(d, (uint32_t)i) < 0;
  if (!daw_device_show(d, (uint32_t)i, on)) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  s->focus = -1; /* the knobs moved */
  snprintf(s->msg, sizeof s->msg, "%s %s the panel", d->type->params[i].name,
           on ? "on" : "off");
}

static void step(SCREEN *s, DAW_DEVICE *d, int dir, int fine) {
  const int i = daw_ui_plist_param(&s->plist);
  if (i >= 0) {
    const DAW_PARAM_INFO *pi = &d->type->params[i];
    daw_screen_device_param(s, d, (uint32_t)i,
                            daw_ui_step(pi, d->params[i], dir, fine));
  }
}

void daw_screen_params_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  DAW_DEVICE *d = device(s);
  if (!d) {
    return;
  }
  int rows, cols;
  ctui_get_termsize(&rows, &cols);
  int y0, x0, h, w;
  box(rows, cols, &y0, &x0, &h, &w);
  const int n = list_rows(h);
  char f[64];
  const size_t len = strlen(s->plist.filter);
  switch (k->type) {
  case CTUI_KEY_ESC:
    if (len) {
      daw_ui_plist_filter(&s->plist, "");
    } else {
      close_list(s);
    }
    return;
  case CTUI_KEY_UP:
    daw_ui_plist_move(&s->plist, -1, n);
    return;
  case CTUI_KEY_DOWN:
    daw_ui_plist_move(&s->plist, 1, n);
    return;
  case CTUI_KEY_PGUP:
    daw_ui_plist_move(&s->plist, -(n - 1), n);
    return;
  case CTUI_KEY_PGDN:
    daw_ui_plist_move(&s->plist, n - 1, n);
    return;
  case CTUI_KEY_HOME:
    daw_ui_plist_move(&s->plist, -s->plist.n, n);
    return;
  case CTUI_KEY_END:
    daw_ui_plist_move(&s->plist, s->plist.n, n);
    return;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    s->gesture++;
    step(s, d, k->type == CTUI_KEY_RIGHT ? 1 : -1,
         (k->mods & CTUI_MOD_SHIFT) != 0);
    return;
  case CTUI_KEY_ENTER:
    pick(s, d);
    return;
  case CTUI_KEY_CHAR:
    if (k->ch == 0x7f || k->ch == 8) {
      snprintf(f, sizeof f, "%.*s", len ? (int)len - 1 : 0, s->plist.filter);
      daw_ui_plist_filter(&s->plist, f);
    } else if (k->ch >= 0x20 && k->ch < 0x7f && len + 1 < sizeof f &&
               !(k->mods & CTUI_MOD_CTRL)) {
      snprintf(f, sizeof f, "%s%c", s->plist.filter, (char)k->ch);
      daw_ui_plist_filter(&s->plist, f);
    }
    return;
  default:
    return;
  }
}

int daw_screen_params_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                            int col, int rows, int cols) {
  DAW_DEVICE *d = device(s);
  if (!d) {
    return 0;
  }
  int y0, x0, h, w;
  box(rows, cols, &y0, &x0, &h, &w);
  const int n = list_rows(h);
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    daw_ui_plist_move(&s->plist, m->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3, n);
    return 1;
  }
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0) {
    return 1;
  }
  if (r < y0 || r > y0 + h - 1 || col < x0 || col > x0 + w - 1) {
    close_list(s); /* a click outside: closed */
    return 1;
  }
  const int at = s->plist.scroll + r - (y0 + 3);
  if (r >= y0 + 3 && r < y0 + 3 + n && daw_ui_plist_at(&s->plist, at)) {
    const long long t = daw_screen_now_ms();
    const int again = t - s->click_ms < DOUBLE_MS && s->click_slot == -2 - at;
    s->click_ms = t;
    s->click_slot = -2 - at;
    /* the mark, or a double click: picked; elsewhere: the cursor */
    if (col <= x0 + 2 + MARK_W - 1 || again) {
      pick(s, d);
      s->click_ms = 0;
    }
  }
  return 1;
}
