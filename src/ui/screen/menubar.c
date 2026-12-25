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
static int bar_left(const SCREEN *screen) {
  return screen->framed ? DAW_UI_FRAME_LEFT : 0;
}

static int title_col(const SCREEN *screen, int idx) {
  int col = bar_left(screen) + (int)strlen(APP_NAME) + 1;
  for (int i = 0; i < idx; i++) {
    col += (int)strlen(TITLES[i]) + 2;
  }

  return col;
}

static int title_at(const SCREEN *screen, int col) {
  for (int k = 0; k < N_TITLES; k++) {
    const int col_at = title_col(screen, k);
    if (col >= col_at && col < col_at + (int)strlen(TITLES[k]) + 2) {
      return k;
    }
  }

  return -1;
}

static int bar_item(CTUI_POPMENU_ITEM *items, int count, const char *label,
                    const char *keys, int arg, unsigned flags) {
  items[count] = (CTUI_POPMENU_ITEM){.label = label,
                                     .keys = keys,
                                     .act = DAW_SCREEN_ACT_BAR,
                                     .arg = arg,
                                     .flags = flags};
  return count + 1;
}

static int arr_item(CTUI_POPMENU_ITEM *items, int count, const char *label,
                    const char *keys, int arg, unsigned flags) {
  items[count] = (CTUI_POPMENU_ITEM){.label = label,
                                     .keys = keys,
                                     .act = DAW_SCREEN_ACT_ARR,
                                     .arg = arg,
                                     .flags = flags};
  return count + 1;
}

static int build(SCREEN *screen, int idx) {
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = 0;

  screen->n_menu_text = 0;
  screen->menu_view = 0;

  switch (idx) {
  case 0:
    count = bar_item(items, count, "&New", NULL, BAR_NEW, 0);
    count =
        bar_item(items, count, "&Open...",
                 daw_screen_act_keys(screen, DAW_ACT_PROJECTS), BAR_OPEN, 0);
    count = bar_item(items, count, "Sta&rt screen...", NULL, BAR_START, 0);
    count = bar_item(items, count, "&Save",
                     daw_screen_act_keys(screen, DAW_ACT_SAVE), BAR_SAVE, 0);
    count =
        bar_item(items, count, "Save &as...",
                 daw_screen_act_keys(screen, DAW_ACT_SAVE_AS), BAR_SAVE_AS, 0);
    count =
        bar_item(items, count, "Save as tem&plate...", NULL, BAR_TEMPLATE, 0);
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    count =
        bar_item(items, count, "&Export audio...",
                 daw_screen_act_keys(screen, DAW_ACT_EXPORT), BAR_EXPORT, 0);
    count = bar_item(items, count, "Export &MIDI...", NULL, BAR_EXPORT_MIDI, 0);
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    count = bar_item(items, count, "Project &info...", NULL, BAR_INFO, 0);
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    count = bar_item(items, count, "Se&ttings...",
                     daw_screen_act_keys(screen, DAW_ACT_SETTINGS),
                     BAR_SETTINGS, 0);
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    count = bar_item(items, count, "&Quit",
                     daw_screen_act_keys(screen, DAW_ACT_QUIT), BAR_QUIT, 0);
    break;
  case 1: {
    const char *undo = daw_history_next_undo(screen->h);
    const char *redo = daw_history_next_redo(screen->h);

    count = bar_item(items, count,
                     undo ? daw_screen_menu_text(screen, "&Undo: %s", undo)
                          : "&Undo",
                     "Ctrl+Z", BAR_UNDO, undo ? 0 : CTUI_POPMENU_OFF);
    count = bar_item(items, count,
                     redo ? daw_screen_menu_text(screen, "&Redo: %s", redo)
                          : "&Redo",
                     "Ctrl+Y", BAR_REDO, redo ? 0 : CTUI_POPMENU_OFF);
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    count = arr_item(items, count, "&Group the tracks",
                     daw_screen_act_keys(screen, DAW_ACT_GROUP),
                     DAW_SCREEN_ARR_GROUP,
                     screen->p->n_tracks && daw_screen_tracks_level(screen)
                         ? 0
                         : CTUI_POPMENU_OFF);
    count = arr_item(items, count, "&Delete the tracks", "Ctrl+Del",
                     DAW_SCREEN_ARR_DELETE_TRACKS,
                     screen->p->n_tracks ? 0 : CTUI_POPMENU_OFF);
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    count = bar_item(items, count, "MIDI &outputs...", NULL, BAR_MIDI_OUTS, 0);
    count = bar_item(items, count, "Sys&Ex...", NULL, BAR_SYSEX, 0);
    break;
  }

  case 2:
    count = arr_item(items, count, "&Audio track",
                     daw_screen_act_keys(screen, DAW_ACT_AUDIO_TRACK),
                     DAW_SCREEN_ARR_AUDIO_TRACK, 0);
    count = arr_item(items, count, "&MIDI track",
                     daw_screen_act_keys(screen, DAW_ACT_MIDI_TRACK),
                     DAW_SCREEN_ARR_MIDI_TRACK, 0);
    count = arr_item(items, count, "&Return track",
                     daw_screen_act_keys(screen, DAW_ACT_RETURN_TRACK),
                     DAW_SCREEN_ARR_RETURN, 0);
    break;
  case 3:
    count = bar_item(items, count, "&Browser",
                     daw_screen_act_keys(screen, DAW_ACT_BROWSER), BAR_BROWSER,
                     screen->br_on ? CTUI_POPMENU_CHECKED : 0);
    count = bar_item(items, count, "&Mixer", "Tab", BAR_MIXER,
                     screen->mixer ? CTUI_POPMENU_CHECKED : 0);
    count =
        bar_item(items, count, "&Automation",
                 daw_screen_act_keys(screen, DAW_ACT_AUTOMATION),
                 BAR_AUTOMATION, screen->auto_mode ? CTUI_POPMENU_CHECKED : 0);
    count = bar_item(items, count, "&Follow the playhead",
                     daw_screen_act_keys(screen, DAW_ACT_FOLLOW), BAR_FOLLOW,
                     screen->follow ? CTUI_POPMENU_CHECKED : 0);
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    /* a window of its own's: elsewhere the terminal's or ctui-wm's */
    count = bar_item(items, count, "Desktop &scaling", NULL, BAR_SCALING,
                     !screen->window        ? CTUI_POPMENU_OFF
                     : screen->native_scale ? 0
                                            : CTUI_POPMENU_CHECKED);
    break;
  default:
    count = bar_item(items, count, "The &keys",
                     daw_screen_act_keys(screen, DAW_ACT_HELP), BAR_HELP, 0);
    break;
  }

  return count;
}

/* what can't be left for a menu: a popup of its own, a prompt */
static int blocked(const SCREEN *screen) {
  return screen->help || screen->pj_on || screen->sv_on || screen->set_on ||
         screen->plist_on || screen->in_picking || screen->ex.on ||
         screen->mx.on || screen->nf.on || screen->sx.on || screen->fz.f ||
         screen->fz.waiting || screen->picking || screen->typing ||
         screen->drag;
}

static void open_title(SCREEN *screen, int idx) {
  daw_screen_menu_show(screen, build(screen, idx), 1, title_col(screen, idx));
  screen->bar_open =
      idx; /* after: every other opening says it isn't the bar's */
}

static int is_open(const SCREEN *screen) {
  return screen->bar_open >= 0 && ctui_popmenu_is_open(&screen->menu);
}

void daw_screen_bar_do(SCREEN *screen, int arg) {
  switch (arg) {
  case BAR_NEW:
    if (daw_history_dirty(screen->h) && !screen->new_asked) {
      screen->new_asked = 1;
      snprintf(screen->msg, sizeof screen->msg,
               "Unsaved changes: File > New again starts a new project "
               "without them.");
      break;
    }

    screen->new_asked = 0;
    daw_screen_new_project(screen);
    break;
  case BAR_START:
    daw_screen_start_open(screen);
    break;
  case BAR_OPEN:
    daw_screen_projects_open(screen);
    break;
  case BAR_SAVE:
    daw_screen_begin_save(screen, 0);
    break;
  case BAR_SAVE_AS:
    daw_screen_begin_save(screen, 1);
    break;
  case BAR_TEMPLATE:
    daw_screen_begin_template(screen);
    break;
  case BAR_EXPORT:
    daw_screen_export_open(screen);
    break;
  case BAR_EXPORT_MIDI:
    daw_screen_midi_export_open(screen);
    break;
  case BAR_INFO:
    daw_screen_info_open(screen);
    break;
  case BAR_SETTINGS:
    daw_screen_settings_open(screen);
    break;
  case BAR_QUIT:
    daw_screen_quit(screen);
    break;
  case BAR_UNDO:
    daw_screen_undo(screen, 0);
    break;
  case BAR_REDO:
    daw_screen_undo(screen, 1);
    break;
  case BAR_MIDI_OUTS:
    daw_screen_open_clock(screen);
    break;
  case BAR_SYSEX:
    daw_screen_sysex_open(screen);
    break;
  case BAR_BROWSER:
    screen->br_on = screen->br_focus = !screen->br_on;
    break;
  case BAR_MIXER:
    screen->mixer = !screen->mixer;
    break;
  case BAR_AUTOMATION:
    daw_screen_auto_toggle(screen);
    break;
  case BAR_FOLLOW:
    screen->follow = !screen->follow;
    break;
  case BAR_SCALING:
    daw_screen_desktop_scaling(screen, screen->native_scale);
    break;
  case BAR_HELP:
    screen->help = 1;
    screen->help_scroll = 0;
    break;
  default:
    break;
  }
}

int daw_screen_bar_key(SCREEN *screen,
                       const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (is_open(screen) && screen->menu.depth == 1 &&
      (keypress->type == CTUI_KEY_LEFT || keypress->type == CTUI_KEY_RIGHT)) {
    ctui_popmenu_close(&screen->menu);
    const int dir = keypress->type == CTUI_KEY_LEFT ? N_TITLES - 1 : 1;

    open_title(screen, (screen->bar_open + dir) % N_TITLES);
    return 1;
  }

  if (keypress->type == CTUI_KEY_F10 && !keypress->mods && !blocked(screen) &&
      !ctui_popmenu_is_open(&screen->menu)) {
    open_title(screen, 0);
    return 1;
  }

  return 0;
}

/* the frame's buttons: lit under the pointer, acting on a release over the
 * one pressed. 1 when `mouse` was theirs */
static int frame_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse) {
  const int part = mouse->row == 0
                       ? daw_ui_frame_hit(&screen->winframe, mouse->col)
                       : DAW_UI_FRAME_NONE;
  const int button = part >= DAW_UI_FRAME_MIN ? part : DAW_UI_FRAME_NONE;

  if (mouse->action == CTUI_MOUSE_MOTION) {
    const int was = screen->frame_hover;
    screen->frame_hover = button;
    return button || was;
  }

  if (mouse->button != 0) {
    return button != DAW_UI_FRAME_NONE;
  }

  if (mouse->action == CTUI_MOUSE_PRESS) {
    screen->frame_pressed = button;
    return button != DAW_UI_FRAME_NONE;
  }

  if (mouse->action == CTUI_MOUSE_RELEASE && screen->frame_pressed) {
    const int was = screen->frame_pressed;
    screen->frame_pressed = DAW_UI_FRAME_NONE;

    if (button == was) {
      daw_screen_frame_act(screen, was);
    }

    return 1;
  }

  return 0;
}

int daw_screen_bar_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse) {
  /* the window's buttons whatever's open: close asks as quit does */
  if (screen->framed && !is_open(screen) && frame_mouse(screen, mouse)) {
    return 1;
  }

  if (mouse->row != 0) {
    return 0;
  }

  const int at = title_at(screen, mouse->col);
  if (!is_open(screen) && mouse->action != CTUI_MOUSE_PRESS) {
    return 0; /* a drag that strayed up here stays that drag's */
  }

  if (blocked(screen)) {
    return 1;
  }

  if (is_open(screen)) {
    const int moved = mouse->action == CTUI_MOUSE_MOTION && at >= 0;
    const int pressed = mouse->action == CTUI_MOUSE_PRESS;

    if ((moved || pressed) && at != screen->bar_open) {
      ctui_popmenu_close(&screen->menu);
      if (at >= 0) {
        open_title(screen, at);
      }
    }

    else if (pressed) {
      ctui_popmenu_close(&screen->menu); /* its own title again */
    }

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_PRESS &&
      !ctui_popmenu_is_open(&screen->menu) && at >= 0) {
    open_title(screen, at);
  }

  return 1;
}

/* the title's cells: the transport's state (▶, ● recording, ■), the
 * position's bar and beat, the project's name and a dot while it's
 * unsaved (the tempo is the transport row's); short: the name alone */
static void frame_status(SCREEN *screen, char *out, size_t cap, int full) {
  const char *name = screen->title;
  const char *dirty = daw_history_dirty(screen->h) ? " •" : "";

  if (!full) {
    snprintf(out, cap, "%s%s", name, dirty);
    return;
  }

  int64_t bar;
  int64_t beat;
  int64_t rest;
  daw_tempo_map_bbt(&screen->p->tempo,
                    daw_tempo_map_tick(&screen->p->tempo, screen->st.frame),
                    &bar, &beat, &rest);
  snprintf(out, cap, "  %lld.%lld · %s%s", (long long)bar, (long long)beat,
           name, dirty);
}

/* the load meter's cells: the look's LEDs (green, amber, red), else bars
 * rising; the percentage after them, warned once there are xruns */
#define FRAME_LEDS 4
#define FRAME_METER_W (FRAME_LEDS + 5) /* "▂▃▅▇ 100%" */
static void frame_meter(SCREEN *screen, CTUI_WIDGET *self,
                        CTUI_COMPOSITOR *comp, const CTUI_CELL *style) {
  const DAW_UI_FRAME *frame = &screen->winframe;
  if (!frame->meter_w) {
    return;
  }

  double load = screen->st.load;
  load = load < 0.0 ? 0.0 : (load > 1.0 ? 1.0 : load);
  const int lit = (int)(load * FRAME_LEDS + 0.999);
  CTUI_LOOK_CONTROL control = {.kind = CTUI_LOOK_CTL_METER,
                               .value = (int)(load * 4 * FRAME_LEDS + 0.5),
                               .max = 4 * FRAME_LEDS};

  if (daw_screen_look_drawn(screen) &&
      ctui_drawn_under_z(&screen->bar_under, self, 0, frame->meter_col,
                         &control, FRAME_LEDS, 1, CTUI_DRAWN_UNDER_Z)) {
    const CTUI_CELL clear = daw_screen_clear_bg(style);
    for (int i = 0; i < FRAME_LEDS; i++) {
      ctui_widget_puts_cell(self, comp, 0, frame->meter_col + i, " ",
                            (size_t)-1, &clear);
    }
  }

  else {
    static const char *const BARS[FRAME_LEDS] = {"▂", "▃", "▅", "▇"};
    const CTUI_CELL *on = load >= 0.75 ? &screen->warn : &screen->accent;

    for (int i = 0; i < FRAME_LEDS; i++) {
      ctui_widget_puts_cell(self, comp, 0, frame->meter_col + i, BARS[i],
                            (size_t)-1,
                            i < lit && screen->win_active ? on : &screen->dim);
    }
  }

  char pct[8];
  snprintf(pct, sizeof pct, "%3.0f%%", load * 100.0);
  ctui_widget_puts_cell(self, comp, 0, frame->meter_col + FRAME_LEDS + 1, pct,
                        (size_t)-1, screen->st.xruns ? &screen->warn : style);
}

/* the frame on the row: the buttons at the left (the look's chips, else
 * glyphs), the status in the middle, the load meter at the right, a line
 * under it all parting it from the window's body (the look's: none as
 * text); dim while the window hasn't the keyboard */
static void frame_render(SCREEN *screen, CTUI_WIDGET *self,
                         CTUI_COMPOSITOR *comp) {
  CTUI_LOOK_CONTROL line = {.kind = CTUI_LOOK_CTL_BOX,
                            .box = CTUI_LOOK_BOX_SOLID,
                            .sides = 1u << 2, /* the bottom alone */
                            .place = CTUI_LOOK_BOX_BOTTOM | CTUI_LOOK_BOX_FLUSH,
                            .span = self->w};
  if (daw_screen_look_drawn(screen)) {
    /* under the chips */
    ctui_drawn_under_z(&screen->bar_under, self, 0, 0, &line, self->w, 1,
                       CTUI_DRAWN_UNDER_Z - 1);
  }

  char text[400];
  frame_status(screen, text, sizeof text, 1);
  int full = 1;

  daw_ui_frame_layout(&screen->winframe, self->w, title_col(screen, 0),
                      title_col(screen, N_TITLES), ctui_utf8_width(text),
                      FRAME_METER_W);
  if (screen->winframe.title_w < ctui_utf8_width(text)) {
    full = 0;
    frame_status(screen, text, sizeof text, 0);
    daw_ui_frame_layout(&screen->winframe, self->w, title_col(screen, 0),
                        title_col(screen, N_TITLES), ctui_utf8_width(text),
                        FRAME_METER_W);
  }

  const CTUI_CELL *style = screen->win_active ? &screen->text : &screen->dim;
  const DAW_UI_FRAME *frame = &screen->winframe;

  if (frame->title_w > 0) {
    int col = frame->title_col;
    int w = frame->title_w;

    if (full) {
      /* the state lit: recording's red, playing's the accent */
      const int rec = screen->rec;
      const int play = screen->st.playing;
      const CTUI_CELL *cell = !screen->win_active ? &screen->dim
                              : rec               ? &screen->warn
                              : play              ? &screen->accent
                                                  : &screen->dim;

      ctui_widget_puts_cell(self, comp, 0, col,
                            rec    ? "●"
                            : play ? "▶"
                                   : "■",
                            (size_t)-1, cell);
    }

    ctui_util_truncate_str(text, (size_t)w, "...");
    ctui_widget_puts_cell(self, comp, 0, col + full, text + full, (size_t)-1,
                          style);
  }

  frame_meter(screen, self, comp, style);
  /* close lit red, the others as the menus' titles are */
  CTUI_CELL close = {.fg = CTUI_COLOR_WHITE, .bg = CTUI_COLOR_RED};

  for (int part = DAW_UI_FRAME_MIN; part <= DAW_UI_FRAME_CLOSE; part++) {
    const int col = daw_ui_frame_button_col(frame, part); /* close first */
    const int hover = screen->frame_hover == part;
    const int down = screen->frame_pressed == part;
    CTUI_LOOK_CONTROL chip = {
        .kind = CTUI_LOOK_CTL_CHIP,
        .flags = (hover ? CTUI_LOOK_CTL_HOVER : 0) |
                 (down ? CTUI_LOOK_CTL_PRESSED : 0) |
                 (screen->win_active ? 0 : CTUI_LOOK_CTL_OFF),
        .glyph = part == DAW_UI_FRAME_MIN ? CTUI_LOOK_GLYPH_MINIMIZE
                 : part == DAW_UI_FRAME_MAX
                     ? (screen->maximized ? CTUI_LOOK_GLYPH_RESTORE
                                          : CTUI_LOOK_GLYPH_MAXIMIZE)
                     : CTUI_LOOK_GLYPH_CLOSE,
        .tint = part == DAW_UI_FRAME_CLOSE && (hover || down)
                    ? CTUI_LOOK_CTL_TINT | 0xe04040u
                    : 0};

    if (daw_screen_look_drawn(screen) &&
        ctui_drawn_under_z(&screen->bar_under, self, 0, col, &chip,
                           DAW_UI_FRAME_BUTTON, 1, CTUI_DRAWN_UNDER_Z)) {
      const CTUI_CELL clear = daw_screen_clear_bg(style);
      ctui_widget_puts_cell(self, comp, 0, col, "   ", (size_t)-1, &clear);
      continue;
    }

    const char *glyph = part == DAW_UI_FRAME_MIN ? " ─ "
                        : part == DAW_UI_FRAME_MAX
                            ? (screen->maximized ? " ■ " : " □ ")
                            : " ✕ ";
    ctui_widget_puts_cell(self, comp, 0, col, glyph, (size_t)-1,
                          !(hover || down)             ? style
                          : part == DAW_UI_FRAME_CLOSE ? &close
                                                       : &screen->sel);
  }
}

void daw_screen_bar_render(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp) {
  SCREEN *screen = self->widget_data;
  daw_screen_frame_sync(screen);
  CTUI_CELL name = screen->text;

  name.attr |= CTUI_ATTR_BOLD;
  for (int col = 0; col < self->w; col++) {
    ctui_widget_puts_cell(self, comp, 0, col, " ", (size_t)-1, &screen->text);
  }

  ctui_widget_puts_cell(self, comp, 0, bar_left(screen), APP_NAME, (size_t)-1,
                        &name);
  for (int k = 0; k < N_TITLES; k++) {
    char text[16];
    snprintf(text, sizeof text, " %s ", TITLES[k]);
    ctui_widget_puts_cell(self, comp, 0, title_col(screen, k), text, (size_t)-1,
                          is_open(screen) && screen->bar_open == k
                              ? &screen->sel
                              : &screen->text);
  }

  ctui_drawn_under_begin(&screen->bar_under);
  if (screen->framed) {
    frame_render(screen, self, comp);
  }

  ctui_drawn_under_end(&screen->bar_under);
}

/* the popup menus: cells of the whole terminal, as the mouse reports them, so
 * a widget from its top-left, not the screen's a row down */
void daw_screen_popup_render(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp) {
  daw_screen_menu_view(self->widget_data, comp, self->h, self->w);
}

void daw_screen_popup_layout(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp) {
  self->x = self->y = 0;
  self->w = comp->cols;
  self->h = comp->rows;
}

void daw_screen_bar_layout(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp) {
  self->x = self->y = 0;
  self->w = comp->cols;
  self->h = 1;
}
