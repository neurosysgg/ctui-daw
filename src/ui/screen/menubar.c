#define _POSIX_C_SOURCE 200809L

/* The menu bar: the top row, a macOS app's -- the app's name, then the
 * menus of what's global to the song. Each is the popup menu the right
 * clicks use, opened under its title: a click (or F10) opens one, Left and
 * Right walk them, a press on another title while one's open or a drag along
 * the titles goes there. Its own widget over the screen's (s->w starts a row
 * down), so nothing else counts rows for it. A menu's items are what the keys
 * do; what depends on where the keys are stays with the right clicks.
 *
 * In a window of its own it's the window's header bar too (winframe.h):
 * the project's name in the middle, minimize / maximize / close at the
 * right, a drag on the rest moving the window (the host's: those presses
 * never come here). */

#include "screen_internal.h"

enum {
  BAR_OPEN,
  BAR_SAVE,
  BAR_SAVE_AS,
  BAR_EXPORT,
  BAR_EXPORT_MIDI,
  BAR_QUIT,
  BAR_UNDO,
  BAR_REDO,
  BAR_MIDI_OUTS,
  BAR_SYSEX,
  BAR_BROWSER,
  BAR_MIXER,
  BAR_FOLLOW,
  BAR_AUTOMATION,
  BAR_HELP,
};

static const char *const TITLES[] = {"File", "Edit", "Create", "View", "Help"};
#define N_TITLES (int)(sizeof TITLES / sizeof *TITLES)
#define APP_NAME " ctui-daw "

static int title_col(int k) {
  int col = (int)strlen(APP_NAME) + 1;
  for (int i = 0; i < k; i++) {
    col += (int)strlen(TITLES[i]) + 2;
  }
  return col;
}

static int title_at(int col) {
  for (int k = 0; k < N_TITLES; k++) {
    const int a = title_col(k);
    if (col >= a && col < a + (int)strlen(TITLES[k]) + 2) {
      return k;
    }
  }
  return -1;
}

static int bar_item(CTUI_POPMENU_ITEM *it, int n, const char *label,
                    const char *keys, int arg, unsigned flags) {
  it[n] = (CTUI_POPMENU_ITEM){.label = label,
                              .keys = keys,
                              .act = DAW_SCREEN_ACT_BAR,
                              .arg = arg,
                              .flags = flags};
  return n + 1;
}

static int arr_item(CTUI_POPMENU_ITEM *it, int n, const char *label,
                    const char *keys, int arg, unsigned flags) {
  it[n] = (CTUI_POPMENU_ITEM){.label = label,
                              .keys = keys,
                              .act = DAW_SCREEN_ACT_ARR,
                              .arg = arg,
                              .flags = flags};
  return n + 1;
}

static int build(SCREEN *s, int k) {
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = 0;
  s->n_menu_text = 0;
  s->menu_view = 0;
  switch (k) {
  case 0:
    n = bar_item(it, n, "&Open...", "Ctrl+O", BAR_OPEN, 0);
    n = bar_item(it, n, "&Save", "Ctrl+S", BAR_SAVE, 0);
    n = bar_item(it, n, "Save &as...", "Ctrl+Alt+S", BAR_SAVE_AS, 0);
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    n = bar_item(it, n, "&Export audio...", "Ctrl+Alt+E", BAR_EXPORT, 0);
    n = bar_item(it, n, "Export &MIDI...", NULL, BAR_EXPORT_MIDI, 0);
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    n = bar_item(it, n, "&Quit", "Ctrl+Q", BAR_QUIT, 0);
    break;
  case 1: {
    const char *undo = daw_history_next_undo(s->h);
    const char *redo = daw_history_next_redo(s->h);
    n = bar_item(it, n,
                 undo ? daw_screen_menu_text(s, "&Undo: %s", undo) : "&Undo",
                 "Ctrl+Z", BAR_UNDO, undo ? 0 : CTUI_POPMENU_OFF);
    n = bar_item(it, n,
                 redo ? daw_screen_menu_text(s, "&Redo: %s", redo) : "&Redo",
                 "Ctrl+Y", BAR_REDO, redo ? 0 : CTUI_POPMENU_OFF);
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    n = arr_item(
        it, n, "&Group the tracks", "Ctrl+G", DAW_SCREEN_ARR_GROUP,
        s->p->n_tracks && daw_screen_tracks_level(s) ? 0 : CTUI_POPMENU_OFF);
    n = arr_item(it, n, "&Delete the tracks", "Ctrl+Del",
                 DAW_SCREEN_ARR_DELETE_TRACKS,
                 s->p->n_tracks ? 0 : CTUI_POPMENU_OFF);
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    n = bar_item(it, n, "MIDI &outputs...", NULL, BAR_MIDI_OUTS, 0);
    n = bar_item(it, n, "Sys&Ex...", NULL, BAR_SYSEX, 0);
    break;
  }
  case 2:
    n = arr_item(it, n, "&Audio track", "Ctrl+T", DAW_SCREEN_ARR_AUDIO_TRACK,
                 0);
    n = arr_item(it, n, "&MIDI track", "Ctrl+Alt+M", DAW_SCREEN_ARR_MIDI_TRACK,
                 0);
    n = arr_item(it, n, "&Return track", "Ctrl+Alt+T", DAW_SCREEN_ARR_RETURN,
                 0);
    break;
  case 3:
    n = bar_item(it, n, "&Browser", "Ctrl+B", BAR_BROWSER,
                 s->br_on ? CTUI_POPMENU_CHECKED : 0);
    n = bar_item(it, n, "&Mixer", "Tab", BAR_MIXER,
                 s->mixer ? CTUI_POPMENU_CHECKED : 0);
    n = bar_item(it, n, "&Automation", "Shift+A", BAR_AUTOMATION,
                 s->auto_mode ? CTUI_POPMENU_CHECKED : 0);
    n = bar_item(it, n, "&Follow the playhead", "Ctrl+F", BAR_FOLLOW,
                 s->follow ? CTUI_POPMENU_CHECKED : 0);
    break;
  default:
    n = bar_item(it, n, "The &keys", "?", BAR_HELP, 0);
    break;
  }
  return n;
}

/* what can't be left for a menu: a popup of its own, a prompt */
static int blocked(const SCREEN *s) {
  return s->help || s->pj_on || s->plist_on || s->in_picking || s->ex.on ||
         s->mx.on || s->sx.on || s->fz.f || s->picking || s->typing || s->drag;
}

static void open_title(SCREEN *s, int k) {
  daw_screen_menu_show(s, build(s, k), 1, title_col(k));
  s->bar_open = k; /* after: every other opening says it isn't the bar's */
}

static int is_open(const SCREEN *s) {
  return s->bar_open >= 0 && ctui_popmenu_is_open(&s->menu);
}

void daw_screen_bar_do(SCREEN *s, int arg) {
  switch (arg) {
  case BAR_OPEN:
    daw_screen_projects_open(s);
    break;
  case BAR_SAVE:
    daw_screen_begin_save(s, 0);
    break;
  case BAR_SAVE_AS:
    daw_screen_begin_save(s, 1);
    break;
  case BAR_EXPORT:
    daw_screen_export_open(s);
    break;
  case BAR_EXPORT_MIDI:
    daw_screen_midi_export_open(s);
    break;
  case BAR_QUIT:
    daw_screen_quit(s);
    break;
  case BAR_UNDO:
    daw_screen_undo(s, 0);
    break;
  case BAR_REDO:
    daw_screen_undo(s, 1);
    break;
  case BAR_MIDI_OUTS:
    daw_screen_open_clock(s);
    break;
  case BAR_SYSEX:
    daw_screen_sysex_open(s);
    break;
  case BAR_BROWSER:
    s->br_on = s->br_focus = !s->br_on;
    break;
  case BAR_MIXER:
    s->mixer = !s->mixer;
    break;
  case BAR_AUTOMATION:
    daw_screen_auto_toggle(s);
    break;
  case BAR_FOLLOW:
    s->follow = !s->follow;
    break;
  case BAR_HELP:
    s->help = 1;
    s->help_scroll = 0;
    break;
  default:
    break;
  }
}

int daw_screen_bar_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (is_open(s) && s->menu.depth == 1 &&
      (k->type == CTUI_KEY_LEFT || k->type == CTUI_KEY_RIGHT)) {
    ctui_popmenu_close(&s->menu);
    const int dir = k->type == CTUI_KEY_LEFT ? N_TITLES - 1 : 1;
    open_title(s, (s->bar_open + dir) % N_TITLES);
    return 1;
  }
  if (k->type == CTUI_KEY_F10 && !k->mods && !blocked(s) &&
      !ctui_popmenu_is_open(&s->menu)) {
    open_title(s, 0);
    return 1;
  }
  return 0;
}

/* the frame's buttons: lit under the pointer, acting on a release over the
 * one pressed. 1 when m was theirs */
static int frame_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  const int part =
      m->row == 0 ? daw_ui_frame_hit(&s->winframe, m->col) : DAW_UI_FRAME_NONE;
  const int button = part >= DAW_UI_FRAME_MIN ? part : DAW_UI_FRAME_NONE;
  if (m->action == CTUI_MOUSE_MOTION) {
    const int was = s->frame_hover;
    s->frame_hover = button;
    return button || was;
  }
  if (m->button != 0) {
    return button != DAW_UI_FRAME_NONE;
  }
  if (m->action == CTUI_MOUSE_PRESS) {
    s->frame_pressed = button;
    return button != DAW_UI_FRAME_NONE;
  }
  if (m->action == CTUI_MOUSE_RELEASE && s->frame_pressed) {
    const int was = s->frame_pressed;
    s->frame_pressed = DAW_UI_FRAME_NONE;
    if (button == was) {
      daw_screen_frame_act(s, was);
    }
    return 1;
  }
  return 0;
}

int daw_screen_bar_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  /* the window's buttons whatever's open: close asks as quit does */
  if (s->framed && !is_open(s) && frame_mouse(s, m)) {
    return 1;
  }
  if (m->row != 0) {
    return 0;
  }
  const int k = title_at(m->col);
  if (!is_open(s) && m->action != CTUI_MOUSE_PRESS) {
    return 0; /* a drag that strayed up here stays that drag's */
  }
  if (blocked(s)) {
    return 1;
  }
  if (is_open(s)) {
    const int moved = m->action == CTUI_MOUSE_MOTION && k >= 0;
    const int pressed = m->action == CTUI_MOUSE_PRESS;
    if ((moved || pressed) && k != s->bar_open) {
      ctui_popmenu_close(&s->menu);
      if (k >= 0) {
        open_title(s, k);
      }
    } else if (pressed) {
      ctui_popmenu_close(&s->menu); /* its own title again */
    }
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS && !ctui_popmenu_is_open(&s->menu) &&
      k >= 0) {
    open_title(s, k);
  }
  return 1;
}

/* the frame on the row: the project's name (unsaved: a dot after it),
 * the buttons; dim while the window hasn't the keyboard */
static void frame_render(SCREEN *s, CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  char t[300];
  snprintf(t, sizeof t, "%s%s", s->title,
           daw_history_dirty(s->h) ? " \u2022" : "");
  daw_ui_frame_layout(&s->winframe, self->w, title_col(0), title_col(N_TITLES),
                      ctui_utf8_width(t));
  const CTUI_CELL *style = s->win_active ? &s->text : &s->dim;
  if (s->winframe.title_w > 0) {
    ctui_util_truncate_str(t, (size_t)s->winframe.title_w, "...");
    ctui_widget_puts_cell(self, c, 0, s->winframe.title_col, t, (size_t)-1,
                          style);
  }
  /* close lit red, the others as the menus' titles are */
  CTUI_CELL close = {.fg = CTUI_COLOR_WHITE, .bg = CTUI_COLOR_RED};
  for (int part = DAW_UI_FRAME_MIN; part <= DAW_UI_FRAME_CLOSE; part++) {
    const char *glyph = part == DAW_UI_FRAME_MIN ? " ─ "
                        : part == DAW_UI_FRAME_MAX
                            ? (s->maximized ? " ■ " : " □ ")
                            : " ✕ ";
    const int lit = s->frame_hover == part || s->frame_pressed == part;
    ctui_widget_puts_cell(self, c, 0,
                          daw_ui_frame_button_col(&s->winframe, part), glyph,
                          (size_t)-1,
                          !lit                         ? style
                          : part == DAW_UI_FRAME_CLOSE ? &close
                                                       : &s->sel);
  }
}

void daw_screen_bar_render(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  SCREEN *s = self->widget_data;
  daw_screen_frame_sync(s);
  CTUI_CELL name = s->text;
  name.attr |= CTUI_ATTR_BOLD;
  for (int col = 0; col < self->w; col++) {
    ctui_widget_puts_cell(self, c, 0, col, " ", (size_t)-1, &s->text);
  }
  ctui_widget_puts_cell(self, c, 0, 0, APP_NAME, (size_t)-1, &name);
  for (int k = 0; k < N_TITLES; k++) {
    char t[16];
    snprintf(t, sizeof t, " %s ", TITLES[k]);
    ctui_widget_puts_cell(self, c, 0, title_col(k), t, (size_t)-1,
                          is_open(s) && s->bar_open == k ? &s->sel : &s->text);
  }
  if (s->framed) {
    frame_render(s, self, c);
  }
}

/* the popup menus: cells of the whole terminal, as the mouse reports them, so
 * a widget from its top-left, not the screen's a row down */
void daw_screen_popup_render(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  daw_screen_menu_view(self->widget_data, c, self->h, self->w);
}

void daw_screen_popup_layout(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  self->x = self->y = 0;
  self->w = c->cols;
  self->h = c->rows;
}

void daw_screen_bar_layout(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  self->x = self->y = 0;
  self->w = c->cols;
  self->h = 1;
}
