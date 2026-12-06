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
 * close / minimize / maximize at the left, the menus after them, the
 * status in the middle, the load meter at the right, a drag on the rest
 * moving the window (the host's: those presses never come here). */

#include "screen_internal.h"

enum {
  BAR_NEW,
  BAR_START,
  BAR_OPEN,
  BAR_SAVE,
  BAR_SAVE_AS,
  BAR_TEMPLATE,
  BAR_EXPORT,
  BAR_EXPORT_MIDI,
  BAR_INFO,
  BAR_SETTINGS,
  BAR_QUIT,
  BAR_UNDO,
  BAR_REDO,
  BAR_MIDI_OUTS,
  BAR_SYSEX,
  BAR_BROWSER,
  BAR_MIXER,
  BAR_FOLLOW,
  BAR_SCALING,
  BAR_AUTOMATION,
  BAR_HELP,
};

static const char *const TITLES[] = {"File", "Edit", "Create", "View", "Help"};
#define N_TITLES (int)(sizeof TITLES / sizeof *TITLES)
#define APP_NAME " ctui-daw "

/* where the app's name starts: after the window's buttons when it's
 * framed */
static int bar_left(const SCREEN *s) {
  return s->framed ? DAW_UI_FRAME_LEFT : 0;
}

static int title_col(const SCREEN *s, int k) {
  int col = bar_left(s) + (int)strlen(APP_NAME) + 1;
  for (int i = 0; i < k; i++) {
    col += (int)strlen(TITLES[i]) + 2;
  }
  return col;
}

static int title_at(const SCREEN *s, int col) {
  for (int k = 0; k < N_TITLES; k++) {
    const int a = title_col(s, k);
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
    n = bar_item(it, n, "&New", NULL, BAR_NEW, 0);
    n = bar_item(it, n, "&Open...", daw_screen_act_keys(s, DAW_ACT_PROJECTS),
                 BAR_OPEN, 0);
    n = bar_item(it, n, "Sta&rt screen...", NULL, BAR_START, 0);
    n = bar_item(it, n, "&Save", daw_screen_act_keys(s, DAW_ACT_SAVE), BAR_SAVE,
                 0);
    n = bar_item(it, n, "Save &as...", daw_screen_act_keys(s, DAW_ACT_SAVE_AS),
                 BAR_SAVE_AS, 0);
    n = bar_item(it, n, "Save as tem&plate...", NULL, BAR_TEMPLATE, 0);
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    n = bar_item(it, n, "&Export audio...",
                 daw_screen_act_keys(s, DAW_ACT_EXPORT), BAR_EXPORT, 0);
    n = bar_item(it, n, "Export &MIDI...", NULL, BAR_EXPORT_MIDI, 0);
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    n = bar_item(it, n, "Project &info...", NULL, BAR_INFO, 0);
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    n = bar_item(it, n, "Se&ttings...",
                 daw_screen_act_keys(s, DAW_ACT_SETTINGS), BAR_SETTINGS, 0);
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    n = bar_item(it, n, "&Quit", daw_screen_act_keys(s, DAW_ACT_QUIT), BAR_QUIT,
                 0);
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
        it, n, "&Group the tracks", daw_screen_act_keys(s, DAW_ACT_GROUP),
        DAW_SCREEN_ARR_GROUP,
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
    n = arr_item(it, n, "&Audio track",
                 daw_screen_act_keys(s, DAW_ACT_AUDIO_TRACK),
                 DAW_SCREEN_ARR_AUDIO_TRACK, 0);
    n = arr_item(it, n, "&MIDI track",
                 daw_screen_act_keys(s, DAW_ACT_MIDI_TRACK),
                 DAW_SCREEN_ARR_MIDI_TRACK, 0);
    n = arr_item(it, n, "&Return track",
                 daw_screen_act_keys(s, DAW_ACT_RETURN_TRACK),
                 DAW_SCREEN_ARR_RETURN, 0);
    break;
  case 3:
    n = bar_item(it, n, "&Browser", daw_screen_act_keys(s, DAW_ACT_BROWSER),
                 BAR_BROWSER, s->br_on ? CTUI_POPMENU_CHECKED : 0);
    n = bar_item(it, n, "&Mixer", "Tab", BAR_MIXER,
                 s->mixer ? CTUI_POPMENU_CHECKED : 0);
    n = bar_item(it, n, "&Automation",
                 daw_screen_act_keys(s, DAW_ACT_AUTOMATION), BAR_AUTOMATION,
                 s->auto_mode ? CTUI_POPMENU_CHECKED : 0);
    n = bar_item(it, n, "&Follow the playhead",
                 daw_screen_act_keys(s, DAW_ACT_FOLLOW), BAR_FOLLOW,
                 s->follow ? CTUI_POPMENU_CHECKED : 0);
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    /* a window of its own's: elsewhere the terminal's or ctui-wm's */
    n = bar_item(it, n, "Desktop &scaling", NULL, BAR_SCALING,
                 !s->window        ? CTUI_POPMENU_OFF
                 : s->native_scale ? 0
                                   : CTUI_POPMENU_CHECKED);
    break;
  default:
    n = bar_item(it, n, "The &keys", daw_screen_act_keys(s, DAW_ACT_HELP),
                 BAR_HELP, 0);
    break;
  }
  return n;
}

/* what can't be left for a menu: a popup of its own, a prompt */
static int blocked(const SCREEN *s) {
  return s->help || s->pj_on || s->sv_on || s->set_on || s->plist_on ||
         s->in_picking || s->ex.on || s->mx.on || s->nf.on || s->sx.on ||
         s->fz.f || s->fz.waiting || s->picking || s->typing || s->drag;
}

static void open_title(SCREEN *s, int k) {
  daw_screen_menu_show(s, build(s, k), 1, title_col(s, k));
  s->bar_open = k; /* after: every other opening says it isn't the bar's */
}

static int is_open(const SCREEN *s) {
  return s->bar_open >= 0 && ctui_popmenu_is_open(&s->menu);
}

void daw_screen_bar_do(SCREEN *s, int arg) {
  switch (arg) {
  case BAR_NEW:
    if (daw_history_dirty(s->h) && !s->new_asked) {
      s->new_asked = 1;
      snprintf(s->msg, sizeof s->msg,
               "Unsaved changes: File > New again starts a new project "
               "without them.");
      break;
    }
    s->new_asked = 0;
    daw_screen_new_project(s);
    break;
  case BAR_START:
    daw_screen_start_open(s);
    break;
  case BAR_OPEN:
    daw_screen_projects_open(s);
    break;
  case BAR_SAVE:
    daw_screen_begin_save(s, 0);
    break;
  case BAR_SAVE_AS:
    daw_screen_begin_save(s, 1);
    break;
  case BAR_TEMPLATE:
    daw_screen_begin_template(s);
    break;
  case BAR_EXPORT:
    daw_screen_export_open(s);
    break;
  case BAR_EXPORT_MIDI:
    daw_screen_midi_export_open(s);
    break;
  case BAR_INFO:
    daw_screen_info_open(s);
    break;
  case BAR_SETTINGS:
    daw_screen_settings_open(s);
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
  case BAR_SCALING:
    daw_screen_desktop_scaling(s, s->native_scale);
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
  const int k = title_at(s, m->col);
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

/* the title's cells: the transport's state (▶, ● recording, ■), the
 * position's bar and beat, the project's name and a dot while it's
 * unsaved (the tempo is the transport row's); short: the name alone */
static void frame_status(SCREEN *s, char *out, size_t cap, int full) {
  const char *name = s->title;
  const char *dirty = daw_history_dirty(s->h) ? " •" : "";
  if (!full) {
    snprintf(out, cap, "%s%s", name, dirty);
    return;
  }
  int64_t bar, beat, rest;
  daw_tempo_map_bbt(&s->p->tempo, daw_tempo_map_tick(&s->p->tempo, s->st.frame),
                    &bar, &beat, &rest);
  snprintf(out, cap, "  %lld.%lld · %s%s", (long long)bar, (long long)beat,
           name, dirty);
}

/* the load meter's cells: the look's LEDs (green, amber, red), else bars
 * rising; the percentage after them, warned once there are xruns */
#define FRAME_LEDS 4
#define FRAME_METER_W (FRAME_LEDS + 5) /* "▂▃▅▇ 100%" */
static void frame_meter(SCREEN *s, CTUI_WIDGET *self, CTUI_COMPOSITOR *c,
                        const CTUI_CELL *style) {
  const DAW_UI_FRAME *f = &s->winframe;
  if (!f->meter_w) {
    return;
  }
  double load = s->st.load;
  load = load < 0.0 ? 0.0 : (load > 1.0 ? 1.0 : load);
  const int lit = (int)(load * FRAME_LEDS + 0.999);
  CTUI_LOOK_CONTROL m = {.kind = CTUI_LOOK_CTL_METER,
                         .value = (int)(load * 4 * FRAME_LEDS + 0.5),
                         .max = 4 * FRAME_LEDS};
  if (daw_screen_look_drawn(s) &&
      ctui_drawn_under_z(&s->bar_under, self, 0, f->meter_col, &m, FRAME_LEDS,
                         1, CTUI_DRAWN_UNDER_Z)) {
    const CTUI_CELL clear = daw_screen_clear_bg(style);
    for (int i = 0; i < FRAME_LEDS; i++) {
      ctui_widget_puts_cell(self, c, 0, f->meter_col + i, " ", (size_t)-1,
                            &clear);
    }
  } else {
    static const char *const BARS[FRAME_LEDS] = {"▂", "▃", "▅", "▇"};
    const CTUI_CELL *on = load >= 0.75 ? &s->warn : &s->accent;
    for (int i = 0; i < FRAME_LEDS; i++) {
      ctui_widget_puts_cell(self, c, 0, f->meter_col + i, BARS[i], (size_t)-1,
                            i < lit && s->win_active ? on : &s->dim);
    }
  }
  char pct[8];
  snprintf(pct, sizeof pct, "%3.0f%%", load * 100.0);
  ctui_widget_puts_cell(self, c, 0, f->meter_col + FRAME_LEDS + 1, pct,
                        (size_t)-1, s->st.xruns ? &s->warn : style);
}

/* the frame on the row: the buttons at the left (the look's chips, else
 * glyphs), the status in the middle, the load meter at the right, a line
 * under it all parting it from the window's body (the look's: none as
 * text); dim while the window hasn't the keyboard */
static void frame_render(SCREEN *s, CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  CTUI_LOOK_CONTROL line = {.kind = CTUI_LOOK_CTL_BOX,
                            .box = CTUI_LOOK_BOX_SOLID,
                            .sides = 1u << 2, /* the bottom alone */
                            .place = CTUI_LOOK_BOX_BOTTOM | CTUI_LOOK_BOX_FLUSH,
                            .span = self->w};
  if (daw_screen_look_drawn(s)) {
    /* under the chips */
    ctui_drawn_under_z(&s->bar_under, self, 0, 0, &line, self->w, 1,
                       CTUI_DRAWN_UNDER_Z - 1);
  }
  char t[400];
  frame_status(s, t, sizeof t, 1);
  int full = 1;
  daw_ui_frame_layout(&s->winframe, self->w, title_col(s, 0),
                      title_col(s, N_TITLES), ctui_utf8_width(t),
                      FRAME_METER_W);
  if (s->winframe.title_w < ctui_utf8_width(t)) {
    full = 0;
    frame_status(s, t, sizeof t, 0);
    daw_ui_frame_layout(&s->winframe, self->w, title_col(s, 0),
                        title_col(s, N_TITLES), ctui_utf8_width(t),
                        FRAME_METER_W);
  }
  const CTUI_CELL *style = s->win_active ? &s->text : &s->dim;
  const DAW_UI_FRAME *f = &s->winframe;
  if (f->title_w > 0) {
    int col = f->title_col, w = f->title_w;
    if (full) {
      /* the state lit: recording's red, playing's the accent */
      const int rec = s->rec, play = s->st.playing;
      const CTUI_CELL *st = !s->win_active ? &s->dim
                            : rec          ? &s->warn
                            : play         ? &s->accent
                                           : &s->dim;
      ctui_widget_puts_cell(self, c, 0, col,
                            rec    ? "●"
                            : play ? "▶"
                                   : "■",
                            (size_t)-1, st);
    }
    ctui_util_truncate_str(t, (size_t)w, "...");
    ctui_widget_puts_cell(self, c, 0, col + full, t + full, (size_t)-1, style);
  }
  frame_meter(s, self, c, style);
  /* close lit red, the others as the menus' titles are */
  CTUI_CELL close = {.fg = CTUI_COLOR_WHITE, .bg = CTUI_COLOR_RED};
  for (int part = DAW_UI_FRAME_MIN; part <= DAW_UI_FRAME_CLOSE; part++) {
    const int col = daw_ui_frame_button_col(f, part); /* close first */
    const int hover = s->frame_hover == part, down = s->frame_pressed == part;
    CTUI_LOOK_CONTROL chip = {
        .kind = CTUI_LOOK_CTL_CHIP,
        .flags = (hover ? CTUI_LOOK_CTL_HOVER : 0) |
                 (down ? CTUI_LOOK_CTL_PRESSED : 0) |
                 (s->win_active ? 0 : CTUI_LOOK_CTL_OFF),
        .glyph = part == DAW_UI_FRAME_MIN ? CTUI_LOOK_GLYPH_MINIMIZE
                 : part == DAW_UI_FRAME_MAX
                     ? (s->maximized ? CTUI_LOOK_GLYPH_RESTORE
                                     : CTUI_LOOK_GLYPH_MAXIMIZE)
                     : CTUI_LOOK_GLYPH_CLOSE,
        .tint = part == DAW_UI_FRAME_CLOSE && (hover || down)
                    ? CTUI_LOOK_CTL_TINT | 0xe04040u
                    : 0};
    if (daw_screen_look_drawn(s) &&
        ctui_drawn_under_z(&s->bar_under, self, 0, col, &chip,
                           DAW_UI_FRAME_BUTTON, 1, CTUI_DRAWN_UNDER_Z)) {
      const CTUI_CELL clear = daw_screen_clear_bg(style);
      ctui_widget_puts_cell(self, c, 0, col, "   ", (size_t)-1, &clear);
      continue;
    }
    const char *glyph = part == DAW_UI_FRAME_MIN ? " ─ "
                        : part == DAW_UI_FRAME_MAX
                            ? (s->maximized ? " ■ " : " □ ")
                            : " ✕ ";
    ctui_widget_puts_cell(self, c, 0, col, glyph, (size_t)-1,
                          !(hover || down)             ? style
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
  ctui_widget_puts_cell(self, c, 0, bar_left(s), APP_NAME, (size_t)-1, &name);
  for (int k = 0; k < N_TITLES; k++) {
    char t[16];
    snprintf(t, sizeof t, " %s ", TITLES[k]);
    ctui_widget_puts_cell(self, c, 0, title_col(s, k), t, (size_t)-1,
                          is_open(s) && s->bar_open == k ? &s->sel : &s->text);
  }
  ctui_drawn_under_begin(&s->bar_under);
  if (s->framed) {
    frame_render(s, self, c);
  }
  ctui_drawn_under_end(&s->bar_under);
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
