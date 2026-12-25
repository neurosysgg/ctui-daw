#define _POSIX_C_SOURCE 200809L

/* ctui-daw's screen: the frame (the transport, the tracks, the piano
 * strip, the status line), the help, the keys and the mouse handed to
 * the parts, undo and the project file, running it all. */

#include "screen.h"

#include "screen_internal.h"

#include "ui/palette.h"

#include <errno.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <unistd.h>

#include "import/files.h"
#include "io/config.h"
#include "io/cpu.h"
#include "io/kitty.h"
#include "io/livehint.h"
#include "link/hostwin.h"
#include "ui/theme.h"
#ifdef DAW_OWN_WINDOW
#include "os/os.h"
#include "vk/host.h"
#endif

void daw_screen_save_project(SCREEN *screen, const char *folder);

long long daw_screen_now_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static CTUI_CELL rgb_fg(const unsigned char color[3], unsigned attr) {
  CTUI_CELL style = {0};
  style.color_mode = CTUI_COLOR_MODE_RGB_FG;
  style.fg_r = color[0];
  style.fg_g = color[1];
  style.fg_b = color[2];
  style.attr = (unsigned char)attr;

  return style;
}

static void styles(SCREEN *screen) {
  screen->text = (CTUI_CELL){0};
  screen->dim = (CTUI_CELL){.attr = CTUI_ATTR_DIM};
  screen->frame = (CTUI_CELL){.attr = CTUI_ATTR_DIM};
  screen->warn = (CTUI_CELL){.fg = CTUI_COLOR_RED};

  if (screen->look_on) {
    const unsigned char *accent = screen->look.color[CTUI_LOOK_ACCENT];
    const unsigned char *at = screen->look.color[CTUI_LOOK_ACCENT_TEXT];

    screen->accent = rgb_fg(accent, CTUI_ATTR_BOLD);
    screen->sel = (CTUI_CELL){0};
    screen->sel.color_mode = CTUI_COLOR_MODE_RGB;
    screen->sel.fg_r = at[0];
    screen->sel.fg_g = at[1];
    screen->sel.fg_b = at[2];
    screen->sel.bg_r = accent[0];
    screen->sel.bg_g = accent[1];
    screen->sel.bg_b = accent[2];
    /* the dialogs': the groove a step lighter -- kitty leaves a cell on
     * the terminal's own colour clear, and that's often the groove */
    const unsigned char *gzip = screen->look.color[CTUI_LOOK_GROOVE];

    for (int i = 0; i < 3; i++) {
      screen->dialog_bg[i] = (unsigned char)(gzip[i] < 255 ? gzip[i] + 1 : 254);
    }
  }

  else {
    screen->accent =
        (CTUI_CELL){.fg = CTUI_COLOR_MAGENTA, .attr = CTUI_ATTR_BOLD};
    screen->sel = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = CTUI_COLOR_MAGENTA};
  }

  static const int ZONES[3] = {CTUI_COLOR_GREEN, CTUI_COLOR_YELLOW,
                               CTUI_COLOR_RED};
  for (int k = 0; k < 3; k++) {
    screen->zone[k] = screen->look_on ? rgb_fg(daw_ui_bands_colors.zone[k], 0)
                                      : (CTUI_CELL){.fg = ZONES[k]};
  }

  /* an EQ's spectrum, behind its curve: faint */
  static const unsigned char SPEC[3] = {0x2a, 0x3c, 0x52};
  screen->spec = screen->look_on ? rgb_fg(daw_ui_pal_c(SPEC), 0)
                                 : (CTUI_CELL){.fg = CTUI_COLOR_BLUE,
                                               .attr = CTUI_ATTR_DIM};
  daw_screen_menu_style(screen);
}

void daw_screen_look_apply(SCREEN *screen) {
  char why[300];
  screen->look_on = daw_screen_find_look(&screen->look, why, sizeof why);
  ctui_drawn_set_look(screen->look_on ? &screen->look : NULL);
  styles(screen);
  screen->look_serial++;

  if (why[0]) {
    snprintf(screen->msg, sizeof screen->msg, "%s", why);
  }
}

/* a number from ctui-daw's config.json, fallback when it isn't there */
double daw_screen_config_number(const char *key, double fallback) {
  return daw_config_number(daw_config_user(), key, fallback);
}

int daw_screen_config_bool(const char *key, int fallback) {
  return daw_config_bool(daw_config_user(), key, fallback);
}

/* key from ctui-daw's config, else the desktop shell's (look,
 * browser.places) */
const CTUI_JSON *daw_screen_config_shared(const char *key) {
  const CTUI_JSON *value = daw_config_get(daw_config_user(), key);
  return value ? value : daw_config_get(daw_config_shell(), key);
}

void daw_screen_desktop_scaling(SCREEN *screen, int on) {
#ifdef DAW_OWN_WINDOW
  if (!screen->window) {
    return;
  }

  screen->native_scale = !on;
  ctui_host_glyph_scale(screen->window, on ? 0 : 120);
  snprintf(screen->msg, sizeof screen->msg, "Desktop scaling %s.",
           on ? "on" : "off: the text at 100 %");
#else
  (void)screen;
  (void)on;
#endif
}

void daw_screen_projects_root(char *out, size_t cap) {
  daw_projects_root(daw_config_str(daw_config_user(), "projects", ""), out,
                    cap);
}

/* the theme's look (config.json's "theme" named one), NULL without */
static CTUI_JSON *theme_look;

int daw_screen_theme_load(char *why, size_t cap) {
  const char *name =
      daw_config_str(daw_config_user(), "theme", DAW_THEME_DEFAULT);
  DAW_UI_PALETTE palette = daw_ui_palette_default;
  CTUI_JSON *look = NULL;
  char err[512];

  why[0] = '\0';
  if (!daw_theme_load(name, &palette, &look, err, sizeof err)) {
    snprintf(why, cap, "Theme: %.400s", err);
    palette = daw_ui_palette_default;
    look = NULL;
  }

  daw_ui_palette_set(&palette);
  ctui_json_free(theme_look);
  theme_look = look;

  return !why[0];
}

/* the look: config.json's own, else the theme's, else the desktop
 * shell's, else nt-dark (a broken one says why in why) */
int daw_screen_find_look(CTUI_LOOK *out, char *why, size_t cap) {
  const CTUI_JSON *const vs[] = {daw_config_get(daw_config_user(), "look"),
                                 theme_look,
                                 daw_config_get(daw_config_shell(), "look")};
  why[0] = '\0';

  for (int i = 0; i < 3; i++) {
    const CTUI_JSON *value = vs[i];
    char err[256];
    const int rc = value ? ctui_look_parse(value, out, err, sizeof err) : 0;

    if (rc == 1) {
      return 1;
    }

    if (rc < 0 && !why[0]) {
      snprintf(why, cap, "look: %.200s", err);
    }
  }

  return ctui_look_builtin("nt-dark", out) == 0;
}

DAW_TRACK *daw_screen_track(SCREEN *screen) {
  return screen->track >= 0 && screen->track < (int)screen->p->n_tracks
             ? screen->p->tracks[screen->track]
             : NULL;
}

int daw_screen_shown_chain(void *user, const DAW_DEVICE *rack) {
  SCREEN *screen = user;
  for (int i = 0; i < screen->n_shown; i++) {
    if (screen->shown[i].id == rack->id) {
      return screen->shown[i].chain;
    }
  }

  return 0;
}

void daw_screen_show_chain(SCREEN *screen, const DAW_DEVICE *rack, int chain) {
  for (int i = 0; i < screen->n_shown; i++) {
    if (screen->shown[i].id == rack->id) {
      screen->shown[i].chain = chain;
      return;
    }
  }

  if (screen->n_shown < DAW_UI_PANELS) {
    screen->shown[screen->n_shown].id = rack->id;
    screen->shown[screen->n_shown].chain = chain;
    screen->n_shown++;
  }
}

/* an install refused: the reason; the engine busy with the driver's
 * cycles not moving for a second, the driver stopped (nothing reaches
 * the realtime side until it runs again) */
static void install_failed(SCREEN *screen, const char *err) {
  if (strcmp(err, DAW_ENGINE_BUSY) || !screen->d) {
    daw_screen_fail(screen, "%s", err);
    return;
  }

  DAW_DRIVER_INFO info;
  daw_driver_info(screen->d, &info);

  const long long now = daw_screen_now_ms();
  if (info.cycles != screen->busy_cycles || !screen->busy_ms) {
    screen->busy_cycles = info.cycles;
    screen->busy_ms = now;
  }

  if (now - screen->busy_ms < 1000) {
    daw_screen_fail(screen, "%s", err);
    return;
  }

  daw_screen_fail(screen,
                  "The audio has stopped: the driver isn't running the DAW "
                  "(%s; cycle %llu) -- changes wait for it.",
                  info.state, (unsigned long long)info.cycles);
}

/* the song again (a structural change: bypass, mute, solo) */
void daw_screen_reinstall(SCREEN *screen) {
  char err[256];
  daw_screen_patch(screen);   /* the tracks' input slots first */
  daw_screen_renders(screen); /* the clips' renders: each its own, or made */
  /* a plugin whose instance goes (removed, restarted) leaves its state
   * with its device: an undo brings it back as it was */
  daw_plugins_keep(screen->p, daw_engine_plan(screen->e), 0);

  if (!daw_engine_install(screen->e, screen->p, err, sizeof err)) {
    install_failed(screen, err);
  }

  /* a plugin just added: its own values and state into the model, from
   * the instance the plan made */
  daw_plugins_adopt(screen->p, daw_engine_plan(screen->e));
}

/* a command: begun, then done (its changes recorded) */
void daw_screen_edit(SCREEN *screen, const char *label) {
  daw_edit_begin(screen->h, label, 0);
}

void daw_screen_done(SCREEN *screen) {
  if (daw_edit_end(screen->h)) {
    screen->quit_asked = screen->new_asked = 0;
  }
}

void daw_screen_loop_set(SCREEN *screen, int on, int64_t a, int64_t b) {
  DAW_PROJECT *project = screen->p;
  daw_screen_edit(screen, on ? "Loop" : "Loop off");
  daw_edit_touch(screen->h, project->loop, sizeof project->loop);
  daw_edit_touch(screen->h, &project->looping, sizeof project->looping);
  project->loop[0] = a;
  project->loop[1] = b;
  project->looping = on;
  daw_screen_done(screen);
  daw_engine_loop(screen->e, on, a, b);
}

/* a note on the tracks hearing the keyboard (its off to the tracks its
 * on went to: the route changes only with every note off) */
void daw_screen_note(SCREEN *screen, int on, uint8_t pitch) {
  DAW_NOTE_EVENT event = {(uint8_t)on, pitch,
                          on ? screen->keys.velocity / 127.0f : 0, 0};
  int any = 0;

  for (size_t i = 0; i < screen->n_listen; i++) {
    if (daw_ui_hears_keys(screen->p, &screen->listen[i])) {
      daw_engine_note(screen->e, screen->listen[i].track_id, event);
      any = 1;
    }
  }

  if (!any) {
    return;
  }

  daw_screen_step_note(screen, on, pitch, event.velocity);
  screen->held[pitch] += on ? 1 : (screen->held[pitch] > 0 ? -1 : 0);
}

void daw_screen_preview(SCREEN *screen, uint8_t pitch) {
  if (screen->n_pending >= DAW_KEYS_HELD) {
    return;
  }

  daw_screen_note(screen, 1, pitch);
  screen->pending[screen->n_pending].pitch = pitch;
  screen->pending[screen->n_pending].off_ms = daw_screen_now_ms() + NOTE_MS;
  screen->n_pending++;
  daw_driver_active(screen->d, 1);
  screen->active = 1;
}

void daw_screen_all_notes_off(SCREEN *screen) {
  uint8_t pitch;
  while (screen->keys.n_held &&
         daw_keys_release(&screen->keys, screen->keys.held[0].key, &pitch)) {
    daw_screen_note(screen, 0, pitch);
  }

  screen->n_pending = 0;
}

/* the tracks the keyboard and MIDI in play (m3: ui/inputs.h's
 * daw_ui_midi_listen -- the armed MIDI tracks, those on In, else the
 * selected one), their ports' slots given first */
void daw_screen_route(SCREEN *screen) {
  const char *names[DAW_MIDI_IN_SLOTS];
  daw_ui_midi_in_patch(screen->p, names, DAW_MIDI_IN_SLOTS);
  DAW_ENGINE_LISTENER listeners[DAW_ENGINE_LISTENERS];
  const size_t len = daw_ui_midi_listen(screen->p, screen->sel_id, listeners,
                                        DAW_ENGINE_LISTENERS);

  if (len != screen->n_listen ||
      memcmp(listeners, screen->listen, len * sizeof *listeners)) {
    daw_screen_all_notes_off(screen);
    memcpy(screen->listen, listeners, len * sizeof *listeners);
    screen->n_listen = len;
  }

  daw_engine_midi_listen(screen->e, screen->listen, screen->n_listen);
}

/* whether track id hears the MIDI in at all */
int daw_screen_listens(const SCREEN *screen, uint32_t id) {
  for (size_t i = 0; i < screen->n_listen; i++) {
    if (screen->listen[i].track_id == id) {
      return 1;
    }
  }

  return 0;
}

/* whether track id hears what came on port and channel (0-15; port 0xff
 * the keyboard) */
int daw_screen_hears(const SCREEN *screen, uint32_t id, uint8_t port,
                     uint8_t channel) {
  for (size_t i = 0; i < screen->n_listen; i++) {
    const DAW_ENGINE_LISTENER *listener = &screen->listen[i];
    if (listener->track_id == id) {
      return port == 0xff ? daw_ui_hears_keys(screen->p, listener)
                          : (listener->port == DAW_MIDI_PORT_ANY ||
                             listener->port == port) &&
                                (listener->mpe || !listener->channel ||
                                 listener->channel == channel + 1);
    }
  }

  return 0;
}

/* m7 e5a: MPE's configuration from a controller onto the tracks hearing
 * it (inputs.h's daw_ui_mpe_seen): one undo step */
static void mpe_heard(SCREEN *screen, const DAW_MIDI_EVENT *event) {
  uint8_t zone;
  uint8_t count;
  const int what = daw_ui_mpe_seen(&screen->mpe_seen, event, &zone, &count);

  if (what == DAW_UI_MPE_NONE) {
    return;
  }

  int changed = 0;
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    DAW_TRACK *track = screen->p->tracks[i];
    DAW_TRACK probe = {.kind = track->kind,
                       .midi_mpe = track->midi_mpe,
                       .mpe_bend = track->mpe_bend};

    if (!daw_screen_hears(screen, track->id, event->port, event->channel) ||
        !daw_ui_mpe_apply(&probe, what, zone, count)) {
      continue;
    }

    if (!changed++) {
      daw_screen_edit(screen, "MPE from the controller");
    }

    daw_edit_touch(screen->h, &track->midi_mpe, sizeof track->midi_mpe);
    daw_edit_touch(screen->h, &track->mpe_bend, sizeof track->mpe_bend);
    daw_ui_mpe_apply(track, what, zone, count);

    if (what == DAW_UI_MPE_ZONE) {
      snprintf(screen->msg, sizeof screen->msg,
               "%s: MPE %s from the controller.", track->name,
               track->midi_mpe == DAW_MPE_OFF     ? "off"
               : track->midi_mpe == DAW_MPE_LOWER ? "lower zone"
                                                  : "upper zone");
    }

    else {
      snprintf(screen->msg, sizeof screen->msg,
               "%s: MPE notes' bend range %u semitones, from the controller.",
               track->name, count);
    }
  }

  if (changed) {
    daw_screen_done(screen);
    daw_screen_route(screen);
    daw_screen_reinstall(screen);
  }
}

/* the small quantum while anything may sound live */
/* how long frames go on after the sound stops: the meters' hold and fall,
 * the analyzers' */
#define MOVING_TAIL_MS 2000

void daw_screen_activity(SCREEN *screen) {
  int want = screen->keys_on || screen->st.playing ||
             daw_screen_armed(screen) ||
             daw_screen_now_ms() < screen->preview_until;
  if (want != screen->active) {
    daw_driver_active(screen->d, want);
    screen->active = want;
  }
}

int daw_screen_frame_ms(const SCREEN *screen) {
  (void)screen;
  return ctui_gfx_sunk() ? 4 : 33;
}

/* an audio track's input monitored: its meter moves with no song playing */
static int audio_in(const SCREEN *screen) {
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    const DAW_TRACK *track = screen->p->tracks[i];
    if (track->kind == DAW_TRACK_AUDIO && track->input.source &&
        (track->arm || track->monitor == DAW_MONITOR_IN)) {
      return 1;
    }
  }

  return 0;
}

void daw_screen_moving(SCREEN *screen) {
  const long long now = daw_screen_now_ms();
  daw_engine_state(screen->e, &screen->st);
  /* the master's meter over the meters' floor: something sounding (the
   * keys played, MIDI in, a tail ringing out after a stop), or the meter
   * itself still falling */
  const DAW_METER meter = daw_engine_meter(screen->e, 0);
  const float floor = 1e-3f; /* -60 dB, ui/levels.h's DAW_UI_LEVELS_LO_DB */
  const int sound =
      screen->active && (meter.peak[0] > floor || meter.peak[1] > floor);

  if (screen->st.playing || screen->st.recording || audio_in(screen) ||
      now < screen->preview_until || sound) {
    screen->moving_until = now + MOVING_TAIL_MS;
  }

  if (now < screen->moving_until) {
    ctui_timer_frame_vsync(daw_screen_frame_ms(screen));
  }
}

void daw_screen_fail(SCREEN *screen, const char *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  vsnprintf(screen->msg, sizeof screen->msg, fmt, args);
  va_end(args);

  /* logged once while it repeats (a retry every tick), its count once it
   * stops */
  if (!strcmp(screen->msg, screen->fail_last)) {
    screen->fail_repeats++;
    return;
  }

  if (screen->fail_repeats) {
    ctui_logf(E_WRN, "[DAW:SCREEN] (%u times more)\n", screen->fail_repeats);
  }

  screen->fail_repeats = 0;
  snprintf(screen->fail_last, sizeof screen->fail_last, "%s", screen->msg);
  ctui_logf(E_WRN, "[DAW:SCREEN] %s\n", screen->msg);
}

/* `style` in a dialog under the look: on its own background where it'd be on
 * the terminal's. The look's pictures under the text (the groups' wells,
 * frames, buttons) show through every cell on the terminal's background
 * -- kitty's placement under the cells, the window's painter the same --
 * so a dialog left on it would have them through its text; on its own
 * they're hidden, and the look stays drawn around it. A basic colour
 * becomes its RGB: the look's text, a warning the meters' red */
static const CTUI_CELL *dialog_cell(const SCREEN *screen,
                                    const CTUI_CELL *style, CTUI_CELL *out) {
  if (!screen->dialog || !screen->look_on) {
    return style;
  }

  if (style->color_mode == CTUI_COLOR_MODE_BASIC &&
      style->bg == CTUI_COLOR_DEFAULT) {
    const unsigned char *fg =
        style->fg == CTUI_COLOR_RED      ? daw_ui_bands_colors.zone[2]
        : style->fg == CTUI_COLOR_YELLOW ? daw_ui_bands_colors.zone[1]
                                         : screen->look.color[CTUI_LOOK_TEXT];
    *out = *style;
    out->fg_r = fg[0];
    out->fg_g = fg[1];
    out->fg_b = fg[2];
  }

  else if (style->color_mode == CTUI_COLOR_MODE_RGB_FG &&
           style->bg == CTUI_COLOR_DEFAULT) {
    *out = *style;
  }

  else {
    return style;
  }

  out->color_mode = CTUI_COLOR_MODE_RGB;
  out->bg_r = screen->dialog_bg[0];
  out->bg_g = screen->dialog_bg[1];
  out->bg_b = screen->dialog_bg[2];

  return out;
}

void daw_screen_put(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                    const char *str, const CTUI_CELL *style) {
  CTUI_CELL cell;
  ctui_widget_puts_cell(&screen->w, comp, row, col, str, (size_t)-1,
                        dialog_cell(screen, style, &cell));
}

void daw_screen_put_cut(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                        const char *str, int width, const CTUI_CELL *style) {
  CTUI_CELL cell;
  ctui_widget_puts_cut_cell(&screen->w, comp, row, col, str, width,
                            dialog_cell(screen, style, &cell));
}

/* str centred in width cells from col, cut */
void daw_screen_put_mid(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                        const char *str, int width, const CTUI_CELL *style) {
  int count = ctui_utf8_width(str);
  int at = count < width ? (width - count) / 2 : 0;

  daw_screen_put_cut(screen, comp, row, col + at, str, width - at, style);
}

void daw_screen_fill(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                     int count, const char *glyph, const CTUI_CELL *style) {
  for (int i = 0; i < count; i++) {
    daw_screen_put(screen, comp, row, col + i, glyph, style);
  }
}

int daw_screen_drawn_put(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                         int col, const CTUI_LOOK_CONTROL *control, int cols,
                         int rows) {
  if (!ctui_drawn_on()) {
    return 0;
  }

  unsigned id = ctui_drawn_id(control, ctui_drawn_look(), cols, rows);
  if (!id) {
    return 0;
  }

  ctui_drawn_put(&screen->w, comp, row, col, id, cols, rows,
                 CTUI_COLOR_DEFAULT);
  return 1;
}

void daw_screen_automated_knobs(SCREEN *screen) {
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    daw_ui_env_knobs(screen->p, screen->p->tracks[i]);
  }
}

/* the dialogs over the screen don't turn it off: they're drawn on a
 * background of their own (dialog_cell) */
int daw_screen_look_drawn(const SCREEN *screen) {
  return screen->look_on && ctui_drawn_on();
}

int daw_screen_under(SCREEN *screen, int row, int col,
                     const CTUI_LOOK_CONTROL *control, int cols, int z) {
  if (!daw_screen_look_drawn(screen)) {
    return 0;
  }

  /* a gliding layer's row or column coming in: the put goes with it */
  screen->w.layer_spill = daw_screen_glide_spill_row(screen, row) ||
                          daw_screen_glide_spill_col(screen, row, col);
  const int on = ctui_drawn_under_z(&screen->under, &screen->w, row, col,
                                    control, cols, 1, z);

  screen->w.layer_spill = 0;
  return on;
}

CTUI_CELL daw_screen_clear_bg(const CTUI_CELL *style) {
  CTUI_CELL cell = *style;
  if (cell.color_mode == CTUI_COLOR_MODE_RGB) {
    cell.color_mode = CTUI_COLOR_MODE_RGB_FG;
  }

  else if (cell.color_mode == CTUI_COLOR_MODE_BASIC) {
    cell.bg = CTUI_COLOR_DEFAULT;
  }

  return cell;
}

void daw_screen_toggle(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                       const char *glyph, int on, const CTUI_CELL *style) {
  CTUI_LOOK_CONTROL control = {.kind = CTUI_LOOK_CTL_BUTTON,
                               .flags = on ? CTUI_LOOK_CTL_PRESSED : 0};
  /* over the panels and wells (theirs are lower) */
  if (daw_screen_under(screen, row, col, &control, 1, CTUI_DRAWN_UNDER_Z)) {
    /* on its face: the look's text while it's up (`style`'s own colour, lit,
     * once it's down) */
    CTUI_CELL clear = daw_screen_clear_bg(style);
    if (!on) {
      const unsigned char *bytes = screen->look.color[CTUI_LOOK_TEXT];
      clear = (CTUI_CELL){.color_mode = CTUI_COLOR_MODE_RGB_FG,
                          .fg_r = bytes[0],
                          .fg_g = bytes[1],
                          .fg_b = bytes[2]};
    }

    daw_screen_put(screen, comp, row, col, glyph, &clear);
    return;
  }

  daw_screen_put(screen, comp, row, col, glyph, style);
}

uint32_t *daw_screen_mini(SCREEN *screen, int w, int h) {
  const size_t len = (size_t)(w > 0 ? w : 0) * (size_t)(h > 0 ? h : 0);
  if (!len) {
    return NULL;
  }

  if (len > screen->mini_cap) {
    uint32_t *count = realloc(screen->mini, len * sizeof *count);
    if (!count) {
      return NULL;
    }

    screen->mini = count;
    screen->mini_cap = len;
  }

  memset(screen->mini, 0, len * sizeof *screen->mini);
  return screen->mini;
}

/* the first colour set in map's [x0, x1) x [y0, y1) (a cell each way at
 * least), 0 none */
static uint32_t map_first(const uint32_t *map, int map_w, int map_h, int x0,
                          int x1, int y0, int y1) {
  x1 = x1 > x0 ? x1 : x0 + 1;
  y1 = y1 > y0 ? y1 : y0 + 1;

  for (int y = y0; y < y1 && y < map_h; y++) {
    for (int x = x0; x < x1 && x < map_w; x++) {
      if (map[(size_t)y * (size_t)map_w + (size_t)x] & CTUI_LOOK_CTL_TINT) {
        return map[(size_t)y * (size_t)map_w + (size_t)x];
      }
    }
  }

  return 0;
}

/* a colour of the map as a cell's half: lit inside the thumb, dimmed
 * outside it; nothing there the trough's (lighter in the thumb) */
static void map_rgb(unsigned char out[3], uint32_t value, int in) {
  unsigned char TROUGH[3];
  unsigned char WINDOW[3];

  daw_ui_pal((const unsigned char[3]){0x1c, 0x1c, 0x22}, TROUGH);
  daw_ui_pal((const unsigned char[3]){0x3a, 0x3a, 0x44}, WINDOW);

  if (!value) {
    memcpy(out, in ? WINDOW : TROUGH, 3);
    return;
  }

  const unsigned char rgb[3] = {(unsigned char)(value >> 16),
                                (unsigned char)(value >> 8),
                                (unsigned char)value};
  daw_screen_mix(out, rgb, TROUGH, in ? 0 : 65);
}

void daw_screen_overview(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                         int col, int len, int vertical, int first, int total,
                         int shown, const uint32_t *map, int map_w, int map_h,
                         uint64_t key) {
  if (len <= 0 || total <= shown) {
    return;
  }

  map = map_w > 0 && map_h > 0 ? map : NULL;
  CTUI_LOOK_CONTROL control = {.kind = CTUI_LOOK_CTL_SCROLL,
                               .value = first,
                               .max = total,
                               .span = shown,
                               .map = map,
                               .map_w = map_w,
                               .map_h = map_h,
                               .map_key = map ? key : 0};

  if (daw_screen_look_drawn(screen) &&
      daw_screen_drawn_put(screen, comp, row, col, &control, vertical ? 1 : len,
                           vertical ? len : 1)) {
    return;
  }

  /* the thumb: shown of total, at first, a cell at least */
  int tl = (int)((int64_t)len * shown / total);
  tl = tl < 1 ? 1 : (tl > len ? len : tl);
  const int room = total - shown;
  const int at = room > 0 ? (int)((int64_t)(len - tl) * first / room) : 0;

  for (int i = 0; i < len; i++) {
    const int thumb = i >= at && i < at + tl;
    const int r = vertical ? row + i : row;
    const int x = vertical ? col : col + i;

    if (!map) {
      daw_screen_put(screen, comp, r, x,
                     thumb ? (vertical ? "┃" : "━") : (vertical ? "│" : "─"),
                     thumb ? &screen->accent : &screen->frame);
      continue;
    }

    /* the map in half blocks: across, its top and bottom halves; down,
     * the cell's first and second half along it */
    const int along = vertical ? map_h : map_w;
    const int a0 = i * along / len;
    const int a1 = (i + 1) * along / len;
    const int am = (a0 + a1 + 1) / 2;
    uint32_t hi;
    uint32_t lo;

    if (vertical) {
      hi = map_first(map, map_w, map_h, 0, map_w, a0, am);
      lo = map_first(map, map_w, map_h, 0, map_w, am, a1);
    }

    else {
      hi = map_first(map, map_w, map_h, a0, a1, 0, (map_h + 1) / 2);
      lo = map_first(map, map_w, map_h, a0, a1, (map_h + 1) / 2, map_h);
    }

    if (screen->look_on) {
      unsigned char fg[3];
      unsigned char bg[3];

      map_rgb(fg, hi, thumb);
      map_rgb(bg, lo, thumb);
      const CTUI_CELL style = daw_screen_rgb(fg, bg, 0);

      daw_screen_put(screen, comp, r, x, "▀", &style);
    }

    else if (!hi && !lo) {
      daw_screen_put(screen, comp, r, x,
                     thumb ? (vertical ? "┃" : "━") : (vertical ? "│" : "─"),
                     thumb ? &screen->accent : &screen->frame);
    }

    else {
      /* no RGB: the content's mark, bold in the thumb, dim outside */
      CTUI_CELL style = thumb ? screen->accent : screen->dim;
      style.attr = thumb ? CTUI_ATTR_BOLD : CTUI_ATTR_DIM;
      daw_screen_put(screen, comp, r, x,
                     hi && lo ? "█"
                     : hi     ? "▀"
                              : "▄",
                     &style);
    }
  }
}

int daw_screen_scroll_at(int pos, int len, int total, int shown) {
  if (len <= 0 || total <= shown) {
    return 0;
  }

  int first = (int)((int64_t)pos * total / len) - shown / 2;
  first = first > total - shown ? total - shown : first;
  return first < 0 ? 0 : first;
}

/* a level 0..1 with a held peak, METER_W cells */
void daw_screen_meter(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                      DAW_METER meter) {
  float peak = meter.peak[0] > meter.peak[1] ? meter.peak[0] : meter.peak[1];
  float rms = meter.rms[0] > meter.rms[1] ? meter.rms[0] : meter.rms[1];
  double db = udsp_analyze_dbfs(rms);
  double dbp = udsp_analyze_dbfs(peak);
  double level = db <= -60.0 ? 0.0 : (db >= 0.0 ? 1.0 : (db + 60.0) / 60.0);
  double lp = dbp <= -60.0 ? 0.0 : (dbp >= 0.0 ? 1.0 : (dbp + 60.0) / 60.0);
  CTUI_LOOK_CONTROL control = {.kind = CTUI_LOOK_CTL_METER,
                               .value = (int)(level * 1000),
                               .max = 1000,
                               .span = (int)(lp * 1000),
                               .flags =
                                   peak >= 1.0f ? CTUI_LOOK_CTL_CHECKED : 0};

  if (daw_screen_drawn_put(screen, comp, row, col, &control, METER_W, 1)) {
    return;
  }

  char bar[64];
  daw_ui_bar(bar, sizeof bar, level, METER_W);
  daw_screen_put(screen, comp, row, col, bar,
                 peak >= 1.0f ? &screen->warn : &screen->accent);
}

void daw_screen_select_track(SCREEN *screen, int i) {
  if (i < 0 || i >= (int)screen->p->n_tracks ||
      (i == screen->track && screen->p->tracks[i]->id == screen->sel_id)) {
    return;
  }

  daw_screen_all_notes_off(screen);
  screen->track = i;
  screen->lane_take = -1;
  screen->sel_id = screen->p->tracks[i]->id;
  daw_screen_route(screen);
  screen->focus = screen->focus_seen = -1;
  screen->scroll = 0;
  screen->typing = 0;
}

size_t daw_screen_loads_left(SCREEN *screen) {
  /* not an import: it's another project (held if it comes); nor a
   * package being written */
  const size_t len = daw_loader_pending(screen->loader, NULL);
  const size_t other = (size_t)daw_loader_has(screen->loader, IMPORT_KEY) +
                       (size_t)daw_loader_has(screen->loader, PACK_KEY);
  return len > other ? len - other : 0;
}

void daw_screen_loads_wait(SCREEN *screen) {
  screen->in_wait = 1;
  while (daw_screen_loads_left(screen)) {
    if (daw_loader_wait(screen->loader, 100)) {
      daw_loader_collect(screen->loader, screen);
    }
  }

  screen->in_wait = 0;
}

/* a job the loader finished: its result into the model (u1) */
static int on_loaded(CTUI_WIDGET *self, CTUI_EVENT *event) {
  SCREEN *screen = self->widget_data;
  (void)event;
  daw_loader_collect(screen->loader, screen);

  return 1;
}

/* the keyboard's notes whose release never came ended at their time */
static void release_pending(SCREEN *screen, long long ticks) {
  for (int i = 0; i < screen->n_pending;) {
    if (ticks >= screen->pending[i].off_ms) {
      /* no release came: the note ends here, its key free again */
      uint8_t pitch = screen->pending[i].pitch;
      for (int h = 0; h < screen->keys.n_held; h++) {
        if (screen->keys.held[h].pitch == pitch) {
          uint8_t p2;
          daw_keys_release(&screen->keys, screen->keys.held[h].key, &p2);
          break;
        }
      }

      daw_screen_note(screen, 0, pitch);
      screen->pending[i] = screen->pending[--screen->n_pending];
    }

    else {
      i++;
    }
  }
}

/* the window's title: the project's name, a dot before it while unsaved
 * (the status bar's), given again when either changes */
static void window_title(SCREEN *screen) {
  if (!screen->window && !screen->hostwin) {
    return;
  }

  char text[300];
  snprintf(text, sizeof text, "%s%.255s - ctui-daw",
           daw_history_dirty(screen->h) ? "\u2022 " : "", screen->title);

  if (!strcmp(text, screen->win_title)) {
    return;
  }

  snprintf(screen->win_title, sizeof screen->win_title, "%s", text);
  if (screen->hostwin) {
    ctui_hostwin_title(screen->hostwin, text);
  }
#ifdef DAW_OWN_WINDOW
  if (screen->window) {
    ctui_host_title(screen->window, text);
  }
#endif
}

/* what the tick's work shows, hashed: a frame when it changes */
static uint64_t idle_mix(uint64_t hash, uint64_t value) {
  return (hash ^ value) * 1099511628211ull;
}

static uint64_t idle_text(uint64_t hash, const char *text) {
  for (; *text; text++) {
    hash = idle_mix(hash, (unsigned char)*text);
  }

  return hash;
}

static uint64_t idle_sig(const SCREEN *screen) {
  const DAW_ENGINE_STATE *state = &screen->st;
  uint64_t hash = 1469598103934665603ull;

  hash = idle_mix(hash, (uint64_t)state->frame);
  hash = idle_mix(hash, (uint64_t)state->song_end);
  hash = idle_mix(hash, state->generation);
  hash = idle_mix(hash, state->playing | state->looping << 1 |
                            state->metronome << 2 | state->recording << 3);
  hash = idle_mix(hash, state->counting);
  hash = idle_mix(hash, state->xruns);
  hash = idle_mix(hash, state->threads);
  hash = idle_mix(hash, (uint64_t)lround(state->load * 100.0)); /* as shown */
  hash = idle_mix(hash, (uint64_t)daw_history_dirty(screen->h));
  hash = idle_mix(hash, (uint64_t)(uintptr_t)screen->p);
  hash = idle_mix(hash, (uint64_t)(uintptr_t)daw_engine_plan(screen->e));
  hash = idle_mix(hash,
                  daw_screen_now_ms() - screen->midi_seen_ms < 150); /* lit */

  for (int i = 0; i < 128; i++) {
    /* the keys lit: notes on, off */
    hash = idle_mix(hash, (uint64_t)(screen->held[i] > 0) |
                              (uint64_t)screen->midi_held[i] << 1);
  }

  hash = idle_mix(hash, (uint64_t)screen->n_pending);
  hash = idle_text(hash, screen->msg);
  hash = idle_text(hash, screen->midi_last);

  return idle_text(hash, screen->midi_names);
}

/* the tick's frame: drawn when what it shows changed, the last frame had
 * something live in it that moved, or IDLE_MS on (what's missed here
 * shows that late at worst) -- not 30 times a second for nothing */
#define IDLE_MS 250
static int idle_due(SCREEN *screen, long long ticks) {
  const uint64_t sig = idle_sig(screen);
  const int due = screen->live_drawn || sig != screen->idle_sig ||
                  ticks - screen->idle_ms >= IDLE_MS ||
                  ticks < screen->moving_until;

  screen->idle_sig = sig;
  return due;
}

static int on_tick(CTUI_WIDGET *self, CTUI_EVENT *event) {
  SCREEN *screen = self->widget_data;
  (void)event;

  if (daw_screen_export_busy(screen)) {
    /* its thread reads the model: what would write it (a plugin's
     * values adopted or moved, learned controllers, a reinstall, the
     * takes, autosave) waits in its queue until the export's done */
    daw_engine_collect(screen->e);
    daw_engine_state(screen->e, &screen->st);
    daw_screen_export_tick(screen);
    release_pending(screen, daw_screen_now_ms());
    daw_screen_activity(screen);

    return 1;
  }

  daw_screen_open_imported(screen); /* one held through a save's wait (u1f) */
  window_title(screen);

  /* the scan behind finished: its types in -- not while a project's
   * loaded behind, which looks them up (u1f) */
  if (!daw_loader_has(screen->loader, IMPORT_KEY) && daw_plugins_poll()) {
    daw_screen_plugins(screen);
  }

  daw_screen_plugin_events(screen);
  /* plugins loading behind (u1d): those up now adopted (their values
   * into the model) */
  const DAW_DEVICE *up;
  int loading;
  int failed;
  const DAW_PLAN *plan = daw_engine_plan(screen->e);

  if (daw_plugins_settle(screen->p, plan, &up, &loading, &failed)) {
    daw_plugins_adopt(screen->p, plan);
    char title[128];

    snprintf(screen->msg, sizeof screen->msg, "%s: %u parameters%s",
             daw_device_title(up, title, sizeof title), up->type->n_params,
             loading ? ", others still loading" : "");
  }

  else if (failed) {
    daw_screen_fail(screen, "%s", daw_plugins_error(0));
  }

  daw_engine_collect(screen->e);
  /* a device's latency moved while it played (d9c): the plan's delays
   * made again for it */
  if (daw_plan_latency_moved(daw_engine_plan(screen->e))) {
    daw_screen_reinstall(screen);
  }

  daw_engine_state(screen->e, &screen->st);
  if (screen->st.ahead_wants && screen->st.ahead_wants != screen->ahead_kept) {
    /* a track played on the keyboard while it's ahead (a window late):
     * live in the song made again, a window from now (a4) */
    screen->ahead_kept = screen->st.ahead_wants;
    daw_engine_keep_live(screen->e, screen->ahead_kept);
    daw_screen_reinstall(screen);
  }

  long long ms = daw_screen_now_ms();
  DAW_MIDI_EVENT seen[64];
  size_t len;

  while ((len = daw_engine_midi_seen(screen->e, seen, 64)) > 0) {
    for (size_t i = 0; i < len; i++) {
      const DAW_MIDI_EVENT *incoming = &seen[i];
      /* what the realtime side's learned controllers did, in the model;
       * then, learning, the focused knob takes it */
      daw_ui_learned(screen->p, incoming, daw_screen_auto_learned, screen);

      if (screen->learning && !screen->typing) {
        daw_screen_learn_event(screen, incoming);
      }

      screen->midi_seen_ms = ms;
      mpe_heard(screen, incoming);

      if (incoming->kind == DAW_MIDI_NOTE_ON ||
          incoming->kind == DAW_MIDI_NOTE_OFF) {
        screen->midi_held[incoming->data1 & 0x7f] =
            incoming->kind == DAW_MIDI_NOTE_ON;
        const DAW_TRACK *sel = daw_screen_track(screen);

        if (!screen->learning && sel &&
            daw_screen_hears(screen, sel->id, incoming->port,
                             incoming->channel)) {
          daw_screen_step_note(screen, incoming->kind == DAW_MIDI_NOTE_ON,
                               incoming->data1 & 0x7f, incoming->value);
        }

        if (incoming->kind == DAW_MIDI_NOTE_ON) {
          char name[8];
          daw_keys_name(incoming->data1, name, sizeof name);
          snprintf(screen->midi_last, sizeof screen->midi_last, "%s %d", name,
                   (int)lroundf(incoming->value * 127.0f));
        }
      }

      else if (incoming->kind == DAW_MIDI_CC) {
        snprintf(screen->midi_last, sizeof screen->midi_last, "CC%u %d",
                 incoming->data1, (int)lroundf(incoming->value * 127.0f));
        if (incoming->data1 == DAW_MIDI_CC_ALL_NOTES_OFF ||
            incoming->data1 == DAW_MIDI_CC_ALL_SOUND_OFF) {
          memset(screen->midi_held, 0, sizeof screen->midi_held);
        }
      }
    }
  }

  daw_screen_sysex_tick(screen);
  daw_screen_auto_tick(screen);
  daw_screen_device_drag_tick(screen, ms);
  daw_screen_autosave_tick(screen, ms);
  daw_screen_export_tick(screen);
  daw_screen_freeze_tick(screen);

  if (ms - screen->midi_names_ms >= 1000) {
    daw_driver_midi_inputs(screen->d, screen->midi_names,
                           sizeof screen->midi_names);
    screen->midi_names_ms = ms;
    daw_screen_sources(screen);
    daw_screen_midi_delay(screen);
  }

  release_pending(screen, ms);
  daw_screen_takes(screen);
  daw_screen_activity(screen);

  return idle_due(screen, ms);
}

static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *cycle) {
  DAW_ENGINE *engine = user;
  daw_engine_report(engine, cycle->load, cycle->xruns);
  daw_engine_midi(engine, cycle->midi, cycle->n_midi);
  daw_engine_input(engine, cycle->in, DAW_DRIVER_INPUTS);
  daw_engine_process(engine, out, frames);

  if (cycle->midi_out && cycle->n_midi_out) {
    DAW_ENGINE_MIDI_OUT midi_outs[DAW_DRIVER_MIDI];
    const size_t cap = cycle->midi_out_cap < DAW_DRIVER_MIDI
                           ? cycle->midi_out_cap
                           : DAW_DRIVER_MIDI;
    const size_t count = daw_engine_midi_out(engine, midi_outs, cap);

    for (size_t i = 0; i < count; i++) {
      cycle->midi_out[i] = (DAW_DRIVER_MIDI_OUT){
          midi_outs[i].offset,
          midi_outs[i].slot,
          midi_outs[i].len,
          {midi_outs[i].b[0], midi_outs[i].b[1], midi_outs[i].b[2]},
          midi_outs[i].sx_len,
          midi_outs[i].sx};
    }

    *cycle->n_midi_out = (uint32_t)count;
  }
}

_Static_assert(DAW_DRIVER_MIDI_OUTS == DAW_ENGINE_MIDI_OUTS &&
                   DAW_ENGINE_MIDI_OUTS == DAW_UI_MIDI_SLOTS,
               "one count of MIDI output slots from the driver to the screen");

_Static_assert(DAW_DRIVER_INPUTS == DAW_ENGINE_INPUTS &&
                   DAW_ENGINE_INPUTS == DAW_PLAN_INPUTS &&
                   DAW_PLAN_INPUTS == DAW_UI_INPUT_SLOTS,
               "one count of input slots from the driver to the screen");

/* after the engine (its instances let their slots go): the reader
 * stopped, the slots, the browser freed -- before the project (the
 * reader reads its samples' files) */
static void run_end(SCREEN *screen) {
  ctui_json_free(theme_look);
  theme_look = NULL;
  daw_screen_export_end(screen);   /* one still running: its files removed */
  daw_loader_free(screen->loader); /* what's still loading dropped */
  free(screen->tonal);
  daw_project_free(screen->opened);
  daw_projects_free(&screen->pj);
  daw_recorder_free(screen->recorder); /* what's in flight kept on disk */
  daw_streamer_free(screen->streamer);
  daw_streams_free(screen->streams);
  daw_pool_free(screen->pool); /* no render on it any more */
  daw_pool_free(screen->live); /* the engine's gone */
  daw_browser_free(&screen->br);
  daw_screen_library_free(screen);
  ctui_drawn_under_clear(&screen->under);
  ctui_drawn_under_clear(&screen->bar_under);
  free(screen->plugin_info);
  free(screen->md.from);
  daw_picker_free(&screen->pk);
}

/* the log in the state folder, not wherever the program was started; ctui
 * appends to it, so a big one starts over. Where it went instead, into
 * why (empty when it's there) */
static void log_file(char *why, size_t cap) {
  static char path[4096];
  char state[3900];
  char dir[4000];
  /* ctui's own fallback: ./ctui.log, else stderr (under the screen) */
  const char *instead =
      access(".", W_OK) == 0 ? "./ctui.log" : "nowhere (stderr)";

  why[0] = 0;
  if (!daw_os_folder(DAW_OS_STATE, state, sizeof state)) {
    snprintf(why, cap, "The log is %s: no state folder (HOME unset)", instead);
    return;
  }

  snprintf(dir, sizeof dir, "%s/ctui-daw", state);
  if (!daw_file_mkdirs(dir)) {
    snprintf(why, cap, "The log is %s: %.300s: %s", instead, dir,
             strerror(errno));
    return;
  }

  snprintf(path, sizeof path, "%s/ctui.log", dir);
  struct stat file_info;

  if (!stat(path, &file_info) && file_info.st_size > (1 << 24)) {
    remove(path);
  }

  ctui_log_set_path(path);
}

void daw_screen_frame_sync(SCREEN *screen) {
#ifdef DAW_OWN_WINDOW
  screen->framed = screen->window && ctui_host_own_frame(screen->window);
  screen->maximized = screen->window && (ctui_host_states(screen->window) &
                                         CTUI_HOST_MAXIMIZED) != 0;
#else
  screen->framed = screen->maximized = 0;
#endif
}

void daw_screen_frame_act(SCREEN *screen, int part) {
  if (part == DAW_UI_FRAME_CLOSE) {
    daw_screen_quit(screen);
    return;
  }
#ifdef DAW_OWN_WINDOW
  if (screen->window && part == DAW_UI_FRAME_MIN) {
    ctui_host_minimize(screen->window);
  }

  else if (screen->window && part == DAW_UI_FRAME_MAX) {
    ctui_host_maximize(screen->window, !screen->maximized);
  }
#endif
}

#ifdef DAW_OWN_WINDOW
/* the host asks: is (row, col) the title bar's? Not while a menu's open
 * (that press closes it) */
static int frame_caption(void *ctx, int row, int col) {
  SCREEN *screen = ctx;
  return row == 0 && screen->framed && screen->bar_open < 0 &&
         !ctui_popmenu_is_open(&screen->menu) &&
         daw_ui_frame_hit(&screen->winframe, col) == DAW_UI_FRAME_CAPTION;
}
#endif

/* the window's close asked for (the compositor's, its key): quit's own
 * way, asking once when there's anything unsaved */
#ifdef DAW_OWN_WINDOW
static int on_close(CTUI_WIDGET *self, CTUI_EVENT *event) {
  (void)event;
  return daw_screen_quit(self->widget_data);
}
#endif

/* the window's keyboard focus: its frame dimmed without it */
static int on_focus(CTUI_WIDGET *self, CTUI_EVENT *event) {
  SCREEN *screen = self->widget_data;
  const CTUI_FOCUS_EVENT_DATA *focus_event_data = event->event_data;

  screen->win_active = focus_event_data->focused;
  return screen->framed;
}

#ifdef DAW_OWN_WINDOW
/* our own window drawn as kitty would: kitty's colours (the default
 * background its, not black), the glyphs its font lacks from the
 * system's fonts as a terminal's fallbacks would */
static void window_look(SCREEN *screen) {
  uint32_t palette[DAW_KITTY_COLOURS];
  char why[256];

  if (daw_kitty_palette(palette, why, sizeof why)) {
    ctui_host_set_palette(screen->window, palette);
    ctui_host_set_default(screen->window, palette[DAW_KITTY_FG],
                          palette[DAW_KITTY_BG]);
  }

  else {
    ctui_logf(E_WRN, "[DAW:SCREEN] no colours from kitty: %s\n", why);
  }

  screen->glyphs = daw_screen_glyphs_new();
  if (screen->glyphs) {
    ctui_host_set_glyph_fn(screen->window, daw_screen_glyph_provide,
                           screen->glyphs);
  }

  else {
    ctui_logf(E_WRN, "[DAW:SCREEN] no fontconfig: no fallback glyphs\n");
  }
}
#endif

/* the window of our own closed: the screen's sink and the input given
 * back (before the screen's freed) */
static void screen_host_close(SCREEN *screen) {
#ifdef DAW_OWN_WINDOW
  ctui_host_close(screen->window);
  daw_screen_glyphs_free(screen->glyphs);
#endif
  screen->window = NULL;
  screen->glyphs = NULL;
}

/* a window asked of the desktop's ctui-host (over the link), NULL when
 * there's none (why in why) */
static CTUI_HOSTWIN *host_window(const SCREEN *screen, int *rows, int *cols,
                                 char *why, size_t cap) {
  char full_title[300];
  snprintf(full_title, sizeof full_title, "%s - ctui-daw", screen->title);
  return ctui_hostwin_open(full_title, "ctui-daw", 1600, 1000, rows, cols, why,
                           cap);
}

int daw_screen_run(DAW_PROJECT *project, const char *title, const char *dir,
                   const char *driver, uint32_t quantum, int projects,
                   int window, const char *warn) {
  static SCREEN scr;
  memset(&scr, 0, sizeof scr);
  scr.cv_marker = -1; /* no warp marker picked */
  scr.p = project;
  daw_screen_automated_knobs(&scr);
  snprintf(scr.title, sizeof scr.title, "%s", title);
  snprintf(scr.dir, sizeof scr.dir, "%s", dir ? dir : "");
  scr.h = daw_history_new(project, UNDO_STEPS);

  if (!scr.h) {
    fprintf(stderr, "ctui-daw: out of memory\n");
    daw_project_free(project);
    return 1;
  }

  scr.focus = -1;
  scr.click_slot = -1;
  scr.anchor = -1;
  scr.chain_h = -1;
  scr.focus_seen = -1;
  scr.follow = 1;
  daw_arr_view_init(&scr.view);
  scr.view.grid = scr.p->grid_arrange;
  scr.roll.time.grid = scr.p->grid_roll;
  daw_keys_init(&scr.keys);
  scr.keys_on = 1;
  daw_screen_keys_load(&scr); /* the commands' keys, the help's lines */
  scr.pad_note = -1;
  daw_browser_init(&scr.br);
  daw_screen_browser_places(&scr.br);
  char presets[2048];

  daw_browser_add_place(&scr.br, "Library", DAW_BROWSER_LIBRARY);
  if (daw_preset_dir(presets, sizeof presets)) {
    daw_browser_add_place(&scr.br, "Presets", presets); /* once there's one */
  }

  if (daw_preset_factory_dir(presets, sizeof presets)) {
    daw_browser_add_place(&scr.br, "Factory", presets);
  }

  char err[256];
  /* impulse responses: the factory set written the first time (d12) */
  if (daw_impulses_dir(presets, sizeof presets)) {
    if (daw_impulses_make(presets, err, sizeof err) < 0) {
      snprintf(scr.msg, sizeof scr.msg, "Impulses: %s", err);
    }

    daw_browser_add_place(&scr.br, "Impulses", presets);
  }

  scr.e = daw_engine_new(project->rate);
  /* playing ahead (notes/daw-threads.md "a"): config.json's
   * "ahead" (ms; 0 off), DAW_ENGINE_AHEAD_MS without one -- before the
   * driver calls it */
  const double ahead_ms =
      daw_screen_config_number("ahead", DAW_ENGINE_AHEAD_MS);

  if (scr.e && ahead_ms > 0) {
    daw_engine_set_thread_start(scr.e, daw_driver_rt_thread);
    daw_engine_set_ahead(scr.e, 1, (uint32_t)ahead_ms);
  }

  /* streaming: the slots, the reader's thread (samples past their heads) */
  scr.streams = daw_streams_new();
  scr.streamer = scr.streams ? daw_streamer_new(scr.streams) : NULL;
  scr.recorder = daw_recorder_new();

  if (scr.recorder && !daw_recorder_start(scr.recorder)) {
    daw_recorder_free(scr.recorder);
    scr.recorder = NULL;
  }

  scr.loader = daw_loader_new();
  if (projects) {
    /* no song asked for: the start screen, when there's a project to offer
     * (a recent one, or one in the projects folder) */
    daw_screen_projects_open(&scr);
    const int any = scr.pj.n > 0;

    scr.pj_on = 0;
    scr.msg[0] = '\0';
    daw_screen_start_open(&scr);

    if (!any && !scr.sv_recent.n) {
      scr.sv_on = 0;
    }
  }

  daw_screen_recent_note(&scr); /* a project named: first in the list */
  scr.rec_offset_ms = daw_screen_config_number("record_offset_ms", 0.0);
  scr.auto_ms =
      (long long)(daw_screen_config_number("autosave", 60.0) * 1000.0);
  const unsigned threads = daw_cpu_threads(
      daw_cpu_setting(daw_screen_config_number("threads", 0.0)));

  scr.pool = threads > 1 ? daw_pool_new(threads) : NULL;
  if (scr.streamer && daw_streamer_start(scr.streamer)) {
    scr.host.streams = scr.streams;
  }

  daw_plugins_bridge(&scr.host, 0); /* plugins live: within a block's time */
  if (scr.e) {
    daw_engine_set_host(scr.e, &scr.host);
  }

  /* what's new or changed since the cache: scanned behind */
  daw_plugins_rescan();
  daw_screen_plugins(&scr);

  if (!scr.e || !daw_engine_install(scr.e, project, err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s\n", scr.e ? err : "out of memory");
    daw_engine_free(scr.e);
    run_end(&scr);
    daw_history_free(scr.h);
    daw_project_free(project);

    return 1;
  }

  daw_engine_loop(scr.e, project->looping, project->loop[0],
                  project->loop[1]); /* as saved */
  scr.lane_take = -1;

  if (project->n_tracks) {
    scr.sel_id = project->tracks[0]->id;
    daw_screen_route(&scr);
  }

  scr.quantum = quantum;
  DAW_DRIVER_CONFIG config = {"ctui-daw", project->rate, quantum,
                              on_cycle,   scr.e,         1};

  scr.d = daw_driver_open(driver, &config, err, sizeof err);
  if (!scr.d) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_engine_free(scr.e);
    run_end(&scr);
    daw_history_free(scr.h);
    daw_project_free(project);

    return 1;
  }

  /* the songs' ops on threads from the next install (p3) */
  unsigned realtime = 0;
  scr.live = daw_driver_pool(scr.d, threads, &realtime);
  daw_engine_set_pool(scr.e, scr.live);
  daw_screen_live_start(&scr);
  daw_screen_sources(&scr);
  daw_screen_reinstall(&scr); /* the tracks' inputs patched, on the pool */
  CTUI_GFX_MODE gfx_mode = CTUI_GFX_KITTY;
  char log_why[512];
  log_file(log_why, sizeof log_why);
  /* drawn by a host when there's one (no terminal: the link is the
   * input, the screen and kitty's images at exactly the kitty tier,
   * kitty measured at 10-12.5 % of a core playing): a ctui-term pane's
   * link, else a window asked for -- one of our own (DAW_OWN_WINDOW: our
   * frame), else ctui-host's over the link; --ctui-host the other way
   * round -- else the terminal */
  int rows = 0;
  int cols = 0;
  char host_why[256] = "";
  char own_why[256] = "";
  CTUI_HOSTWIN *hostwin = NULL;
  const char *pane = getenv(CTUI_HOSTWIN_TERM_ENV);

  if ((pane && *pane) || window) {
    ctui_log_init(E_WRN | E_ERR);
    if (pane && *pane) {
      hostwin = ctui_hostwin_term(&rows, &cols, host_why, sizeof host_why);
    }

    if (!hostwin && window == DAW_SCREEN_WINDOW_HOST) {
      hostwin = host_window(&scr, &rows, &cols, host_why, sizeof host_why);
    }
#ifdef DAW_OWN_WINDOW
    if (!hostwin && window) {
      char full_title[300];
      snprintf(full_title, sizeof full_title, "%s - ctui-daw", scr.title);
#ifdef _WIN32
      if (!daw_os_has_library("vulkan-1.dll")) {
        snprintf(own_why, sizeof own_why,
                 "Windows has no Vulkan here (vulkan-1.dll): the graphics "
                 "card's driver brings it");
      }

      else
#endif
      {
        scr.window = ctui_host_open(full_title, "ctui-daw", 1600, 1000, &rows,
                                    &cols, own_why, sizeof own_why);
      }

      if (scr.window) {
        /* the menu bar its header bar: before the first frame, so the
         * compositor's never shows */
        ctui_host_frame(scr.window, frame_caption, &scr);
        ctui_host_ask_close(scr.window, 1);

        if (!daw_screen_config_bool("desktop_scaling", 1)) {
          scr.native_scale = 1; /* a resize on the loop's first round */
          ctui_host_glyph_scale(scr.window, 120);
        }

        window_look(&scr);
        ctui_gfx_set_mode(gfx_mode);
        ctui_logf(E_INF, "[DAW:SCREEN] a window of its own: %dx%d\n", cols,
                  rows);
      }

      else {
        ctui_logf(E_WRN, "[DAW:SCREEN] no window of its own: %s\n", own_why);
      }
    }
#endif
    /* ctui-host's when there's no window of our own (not built, or none
     * could be had) */
    if (!hostwin && !scr.window && window == DAW_SCREEN_WINDOW_OWN) {
      hostwin = host_window(&scr, &rows, &cols, host_why, sizeof host_why);
    }

    if (hostwin) {
      ctui_logf(E_INF, "[DAW:SCREEN] drawn over a link: %dx%d\n", cols, rows);
    }

    else if (!scr.window) {
      ctui_logf(E_INF, "[DAW:SCREEN] the terminal: %s\n", host_why);
      ctui_log_shutdown();
    }
  }

  int hosted = hostwin || scr.window;
#ifdef _WIN32
  if (!hosted) {
    /* no terminal to fall back on */
    fprintf(stderr,
            "ctui-daw's window couldn't be opened: %s.\n\nIt needs Vulkan: "
            "README.txt beside the program says how to get it, in a virtual "
            "machine too.\n",
            own_why[0] ? own_why : "this build has none");
  }
#endif
  if (!hosted && ctui_init(E_WRN | E_ERR, &gfx_mode) != 0) {
    daw_driver_close(scr.d);
    daw_engine_free(scr.e);
    run_end(&scr);
    daw_history_free(scr.h);
    daw_project_free(project);

    return 1;
  }

  if (!hosted) {
    ctui_get_termsize(&rows, &cols);
  }

  CTUI_SCREEN *screen = ctui_screen_create(rows, cols);
  scr.w = ctui_widget_make(0, DAW_SCREEN_BAR_H, cols, rows - DAW_SCREEN_BAR_H,
                           &scr, daw_screen_render, daw_screen_layout_full);
  scr.bar_w = ctui_widget_make(0, 0, cols, DAW_SCREEN_BAR_H, &scr,
                               daw_screen_bar_render, daw_screen_bar_layout);
  scr.popup_w = ctui_widget_make(
      0, 0, cols, rows, &scr, daw_screen_popup_render, daw_screen_popup_layout);
  scr.bar_open = -1;
  /* the lanes' images go out after the text: a widget of their own */
  scr.lanes_w = ctui_widget_make(0, 0, 1, 1, &scr, daw_screen_lanes_none, NULL);
  scr.px.on = gfx_mode == CTUI_GFX_KITTY;

  if (scr.live && strcmp(driver, "null") && realtime + 1 < threads) {
    snprintf(scr.msg, sizeof scr.msg,
             "%u of %u worker threads realtime: the system's limits? Expect "
             "dropouts on big projects.",
             realtime, threads - 1);
    ctui_logf(E_WRN, "[DAW:LIVE] %s", scr.msg);
  }

  if (log_why[0]) {
    snprintf(scr.msg, sizeof scr.msg, "%s", log_why);
    ctui_logf(E_WRN, "[DAW:LOG] %s\n", log_why);
  }

  daw_screen_load_warnings(&scr, warn ? warn : "");
  if (scr.px.on) {
    ctui_widget_set_gfx_renderer(&scr.lanes_w, CTUI_GFX_KITTY,
                                 daw_screen_lanes_gfx);
  }

  CTUI_WIDGET *widgets[] = {&scr.bar_w, &scr.w, &scr.popup_w, &scr.lanes_w};
  if (!screen || ctui_app_init(&scr.app, widgets, 4, rows, cols) != 0) {
    ctui_hostwin_close(hostwin);
    screen_host_close(&scr);
    ctui_shutdown();
    daw_driver_close(scr.d);
    daw_engine_free(scr.e);
    run_end(&scr);
    daw_history_free(scr.h);
    daw_project_free(project);

    return 1;
  }

  scr.app.quit_on_esc = 0;
  char look_why[600];

  if (!daw_screen_theme_load(look_why, sizeof look_why)) {
    snprintf(scr.msg, sizeof scr.msg, "%s", look_why);
  }

  scr.look_on = daw_screen_find_look(&scr.look, look_why, sizeof look_why);
  if (look_why[0]) {
    snprintf(scr.msg, sizeof scr.msg, "%s", look_why);
  }

  int kitty = hosted || (ctui_gfx_detect_caps() & CTUI_GFX_KITTY) != 0;
  ctui_icon_enable(scr.look_on && kitty);
  ctui_drawn_set_look(scr.look_on ? &scr.look : NULL);
  styles(&scr);
  ctui_event_register("input", CTUI_KEYPRESS_EVENT, &scr.w, daw_screen_on_key);
  ctui_event_register("input", CTUI_KEYRELEASE_EVENT, &scr.w,
                      daw_screen_on_release);
  ctui_event_register("input", CTUI_MOUSE_EVENT, &scr.w, daw_screen_on_mouse);
  scr.win_active = 1;
  ctui_event_register("input", CTUI_FOCUS_EVENT, &scr.w, on_focus);
#ifdef DAW_OWN_WINDOW
  ctui_event_register("terminal", CTUI_CLOSE_EVENT, &scr.w, on_close);
#endif
  ctui_timer_register(33, &scr.w, on_tick);

  if (scr.loader) {
    ctui_io_watch((int)daw_loader_waitable(scr.loader), CTUI_IO_READ, &scr.w,
                  on_loaded);
  }

  ctui_mouse_enable(CTUI_MOUSE_TRACK_DRAG);
  ctui_mouse_pixels_enable();
  /* a hi-res wheel's, a touchpad's and a tilt's amounts where the window
   * or the host has them (screen_mouse.c's fine_scroll) */
  ctui_mouse_scroll_fine();
  ctui_kitty_keys_enable_events();
  daw_screen_activity(&scr);
  daw_screen_autosave_offer(&scr);

  if (hostwin) {
    ctui_hostwin_attach(hostwin, screen);
  }

  scr.hostwin = hostwin;
  snprintf(scr.win_title, sizeof scr.win_title, "%s - ctui-daw", scr.title);
#ifdef DAW_OWN_WINDOW
  if (scr.window) {
    ctui_host_attach(scr.window, screen);
  }
#endif
  ctui_app_run(&scr.app, screen, 0);

  daw_screen_live_end(&scr);
  daw_screen_all_notes_off(&scr);
  daw_clip_free(scr.board);
  daw_screen_monitors_free(&scr);
  daw_screen_bands_free(&scr);
  daw_screen_curve_free(&scr);
  daw_screen_transfer_free(&scr);
  daw_screen_bars_free(&scr);
  daw_screen_fbank_free(&scr);
  daw_screen_shaper_free(&scr);
  daw_screen_levels_free(&scr);
  daw_screen_onset_free(&scr);
  daw_screen_taps_free(&scr);
  daw_screen_decay_free(&scr);
  daw_screen_widths_free(&scr);
  daw_screen_response_free(&scr);
  daw_screen_steps_free(&scr);
  daw_screen_lanes_free(&scr);
  daw_screen_detail_free(&scr);
  daw_ui_env_board_free(&scr.env_board);
  free(scr.mini);
  daw_screen_range_board_free(&scr);
  daw_roll_sel_free(&scr.rsel);
  daw_screen_roll_free(&scr);
  ctui_app_free(&scr.app);
  /* the link gives the screen its sink back: before it's freed */
  ctui_hostwin_close(hostwin);
  screen_host_close(&scr);
  ctui_screen_free(screen);
  ctui_shutdown();
  daw_driver_close(scr.d);
  daw_engine_free(scr.e);
  daw_screen_sysex_free(&scr);
  run_end(&scr);
  daw_history_free(scr.h);
  daw_project_free(scr.p);

  for (size_t i = 0; i < scr.n_retired; i++) {
    daw_project_free(scr.retired[i]);
  }

  free(scr.retired);
  return 0;
}
