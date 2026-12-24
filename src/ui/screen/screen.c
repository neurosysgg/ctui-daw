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

void daw_screen_save_project(SCREEN *s, const char *folder);

long long daw_screen_now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static CTUI_CELL rgb_fg(const unsigned char c[3], unsigned attr) {
  CTUI_CELL s = {0};
  s.color_mode = CTUI_COLOR_MODE_RGB_FG;
  s.fg_r = c[0];
  s.fg_g = c[1];
  s.fg_b = c[2];
  s.attr = (unsigned char)attr;
  return s;
}

static void styles(SCREEN *s) {
  s->text = (CTUI_CELL){0};
  s->dim = (CTUI_CELL){.attr = CTUI_ATTR_DIM};
  s->frame = (CTUI_CELL){.attr = CTUI_ATTR_DIM};
  s->warn = (CTUI_CELL){.fg = CTUI_COLOR_RED};
  if (s->look_on) {
    const unsigned char *a = s->look.color[CTUI_LOOK_ACCENT];
    const unsigned char *at = s->look.color[CTUI_LOOK_ACCENT_TEXT];
    s->accent = rgb_fg(a, CTUI_ATTR_BOLD);
    s->sel = (CTUI_CELL){0};
    s->sel.color_mode = CTUI_COLOR_MODE_RGB;
    s->sel.fg_r = at[0];
    s->sel.fg_g = at[1];
    s->sel.fg_b = at[2];
    s->sel.bg_r = a[0];
    s->sel.bg_g = a[1];
    s->sel.bg_b = a[2];
    /* the dialogs': the groove a step lighter -- kitty leaves a cell on
     * the terminal's own colour clear, and that's often the groove */
    const unsigned char *g = s->look.color[CTUI_LOOK_GROOVE];
    for (int i = 0; i < 3; i++) {
      s->dialog_bg[i] = (unsigned char)(g[i] < 255 ? g[i] + 1 : 254);
    }
  } else {
    s->accent = (CTUI_CELL){.fg = CTUI_COLOR_MAGENTA, .attr = CTUI_ATTR_BOLD};
    s->sel = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = CTUI_COLOR_MAGENTA};
  }
  static const int ZONES[3] = {CTUI_COLOR_GREEN, CTUI_COLOR_YELLOW,
                               CTUI_COLOR_RED};
  for (int k = 0; k < 3; k++) {
    s->zone[k] = s->look_on ? rgb_fg(daw_ui_bands_colors.zone[k], 0)
                            : (CTUI_CELL){.fg = ZONES[k]};
  }
  /* an EQ's spectrum, behind its curve: faint */
  static const unsigned char SPEC[3] = {0x2a, 0x3c, 0x52};
  s->spec = s->look_on
                ? rgb_fg(daw_ui_pal_c(SPEC), 0)
                : (CTUI_CELL){.fg = CTUI_COLOR_BLUE, .attr = CTUI_ATTR_DIM};
  daw_screen_menu_style(s);
}

void daw_screen_look_apply(SCREEN *s) {
  char why[300];
  s->look_on = daw_screen_find_look(&s->look, why, sizeof why);
  ctui_drawn_set_look(s->look_on ? &s->look : NULL);
  styles(s);
  s->look_serial++;
  if (why[0]) {
    snprintf(s->msg, sizeof s->msg, "%s", why);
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
  const CTUI_JSON *v = daw_config_get(daw_config_user(), key);
  return v ? v : daw_config_get(daw_config_shell(), key);
}

void daw_screen_desktop_scaling(SCREEN *s, int on) {
#ifdef DAW_OWN_WINDOW
  if (!s->window) {
    return;
  }
  s->native_scale = !on;
  ctui_host_glyph_scale(s->window, on ? 0 : 120);
  snprintf(s->msg, sizeof s->msg, "Desktop scaling %s.",
           on ? "on" : "off: the text at 100 %");
#else
  (void)s;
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
  DAW_UI_PALETTE pal = daw_ui_palette_default;
  CTUI_JSON *look = NULL;
  char err[512];
  why[0] = '\0';
  if (!daw_theme_load(name, &pal, &look, err, sizeof err)) {
    snprintf(why, cap, "Theme: %.400s", err);
    pal = daw_ui_palette_default;
    look = NULL;
  }
  daw_ui_palette_set(&pal);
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
    const CTUI_JSON *v = vs[i];
    char err[256];
    const int r = v ? ctui_look_parse(v, out, err, sizeof err) : 0;
    if (r == 1) {
      return 1;
    }
    if (r < 0 && !why[0]) {
      snprintf(why, cap, "look: %.200s", err);
    }
  }
  return ctui_look_builtin("nt-dark", out) == 0;
}

DAW_TRACK *daw_screen_track(SCREEN *s) {
  return s->track >= 0 && s->track < (int)s->p->n_tracks
             ? s->p->tracks[s->track]
             : NULL;
}

int daw_screen_shown_chain(void *user, const DAW_DEVICE *rack) {
  SCREEN *s = user;
  for (int i = 0; i < s->n_shown; i++) {
    if (s->shown[i].id == rack->id) {
      return s->shown[i].chain;
    }
  }
  return 0;
}

void daw_screen_show_chain(SCREEN *s, const DAW_DEVICE *rack, int chain) {
  for (int i = 0; i < s->n_shown; i++) {
    if (s->shown[i].id == rack->id) {
      s->shown[i].chain = chain;
      return;
    }
  }
  if (s->n_shown < DAW_UI_PANELS) {
    s->shown[s->n_shown].id = rack->id;
    s->shown[s->n_shown].chain = chain;
    s->n_shown++;
  }
}

/* an install refused: the reason; the engine busy with the driver's
 * cycles not moving for a second, the driver stopped (nothing reaches
 * the realtime side until it runs again) */
static void install_failed(SCREEN *s, const char *err) {
  if (strcmp(err, DAW_ENGINE_BUSY) || !s->d) {
    daw_screen_fail(s, "%s", err);
    return;
  }
  DAW_DRIVER_INFO info;
  daw_driver_info(s->d, &info);
  const long long now = daw_screen_now_ms();
  if (info.cycles != s->busy_cycles || !s->busy_ms) {
    s->busy_cycles = info.cycles;
    s->busy_ms = now;
  }
  if (now - s->busy_ms < 1000) {
    daw_screen_fail(s, "%s", err);
    return;
  }
  daw_screen_fail(s,
                  "The audio has stopped: the driver isn't running the DAW "
                  "(%s; cycle %llu) -- changes wait for it.",
                  info.state, (unsigned long long)info.cycles);
}

/* the song again (a structural change: bypass, mute, solo) */
void daw_screen_reinstall(SCREEN *s) {
  char err[256];
  daw_screen_patch(s);   /* the tracks' input slots first */
  daw_screen_renders(s); /* the clips' renders: each its own, or made */
  /* a plugin whose instance goes (removed, restarted) leaves its state
   * with its device: an undo brings it back as it was */
  daw_plugins_keep(s->p, daw_engine_plan(s->e), 0);
  if (!daw_engine_install(s->e, s->p, err, sizeof err)) {
    install_failed(s, err);
  }
  /* a plugin just added: its own values and state into the model, from
   * the instance the plan made */
  daw_plugins_adopt(s->p, daw_engine_plan(s->e));
}

/* a command: begun, then done (its changes recorded) */
void daw_screen_edit(SCREEN *s, const char *label) {
  daw_edit_begin(s->h, label, 0);
}

void daw_screen_done(SCREEN *s) {
  if (daw_edit_end(s->h)) {
    s->quit_asked = s->new_asked = 0;
  }
}

void daw_screen_loop_set(SCREEN *s, int on, int64_t a, int64_t b) {
  DAW_PROJECT *p = s->p;
  daw_screen_edit(s, on ? "Loop" : "Loop off");
  daw_edit_touch(s->h, p->loop, sizeof p->loop);
  daw_edit_touch(s->h, &p->looping, sizeof p->looping);
  p->loop[0] = a;
  p->loop[1] = b;
  p->looping = on;
  daw_screen_done(s);
  daw_engine_loop(s->e, on, a, b);
}

/* a note on the tracks hearing the keyboard (its off to the tracks its
 * on went to: the route changes only with every note off) */
void daw_screen_note(SCREEN *s, int on, uint8_t pitch) {
  DAW_NOTE_EVENT ev = {(uint8_t)on, pitch, on ? s->keys.velocity / 127.0f : 0,
                       0};
  int any = 0;
  for (size_t i = 0; i < s->n_listen; i++) {
    if (daw_ui_hears_keys(s->p, &s->listen[i])) {
      daw_engine_note(s->e, s->listen[i].track_id, ev);
      any = 1;
    }
  }
  if (!any) {
    return;
  }
  daw_screen_step_note(s, on, pitch, ev.velocity);
  s->held[pitch] += on ? 1 : (s->held[pitch] > 0 ? -1 : 0);
}

void daw_screen_preview(SCREEN *s, uint8_t pitch) {
  if (s->n_pending >= DAW_KEYS_HELD) {
    return;
  }
  daw_screen_note(s, 1, pitch);
  s->pending[s->n_pending].pitch = pitch;
  s->pending[s->n_pending].off_ms = daw_screen_now_ms() + NOTE_MS;
  s->n_pending++;
  daw_driver_active(s->d, 1);
  s->active = 1;
}

void daw_screen_all_notes_off(SCREEN *s) {
  uint8_t pitch;
  while (s->keys.n_held &&
         daw_keys_release(&s->keys, s->keys.held[0].key, &pitch)) {
    daw_screen_note(s, 0, pitch);
  }
  s->n_pending = 0;
}

/* the tracks the keyboard and MIDI in play (m3: ui/inputs.h's
 * daw_ui_midi_listen -- the armed MIDI tracks, those on In, else the
 * selected one), their ports' slots given first */
void daw_screen_route(SCREEN *s) {
  const char *names[DAW_MIDI_IN_SLOTS];
  daw_ui_midi_in_patch(s->p, names, DAW_MIDI_IN_SLOTS);
  DAW_ENGINE_LISTENER l[DAW_ENGINE_LISTENERS];
  const size_t n = daw_ui_midi_listen(s->p, s->sel_id, l, DAW_ENGINE_LISTENERS);
  if (n != s->n_listen || memcmp(l, s->listen, n * sizeof *l)) {
    daw_screen_all_notes_off(s);
    memcpy(s->listen, l, n * sizeof *l);
    s->n_listen = n;
  }
  daw_engine_midi_listen(s->e, s->listen, s->n_listen);
}

/* whether track id hears the MIDI in at all */
int daw_screen_listens(const SCREEN *s, uint32_t id) {
  for (size_t i = 0; i < s->n_listen; i++) {
    if (s->listen[i].track_id == id) {
      return 1;
    }
  }
  return 0;
}

/* whether track id hears what came on port and channel (0-15; port 0xff
 * the keyboard) */
int daw_screen_hears(const SCREEN *s, uint32_t id, uint8_t port,
                     uint8_t channel) {
  for (size_t i = 0; i < s->n_listen; i++) {
    const DAW_ENGINE_LISTENER *l = &s->listen[i];
    if (l->track_id == id) {
      return port == 0xff
                 ? daw_ui_hears_keys(s->p, l)
                 : (l->port == DAW_MIDI_PORT_ANY || l->port == port) &&
                       (l->mpe || !l->channel || l->channel == channel + 1);
    }
  }
  return 0;
}

/* m7 e5a: MPE's configuration from a controller onto the tracks hearing
 * it (inputs.h's daw_ui_mpe_seen): one undo step */
static void mpe_heard(SCREEN *s, const DAW_MIDI_EVENT *me) {
  uint8_t zone, n;
  const int what = daw_ui_mpe_seen(&s->mpe_seen, me, &zone, &n);
  if (what == DAW_UI_MPE_NONE) {
    return;
  }
  int changed = 0;
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    DAW_TRACK *t = s->p->tracks[i];
    DAW_TRACK probe = {
        .kind = t->kind, .midi_mpe = t->midi_mpe, .mpe_bend = t->mpe_bend};
    if (!daw_screen_hears(s, t->id, me->port, me->channel) ||
        !daw_ui_mpe_apply(&probe, what, zone, n)) {
      continue;
    }
    if (!changed++) {
      daw_screen_edit(s, "MPE from the controller");
    }
    daw_edit_touch(s->h, &t->midi_mpe, sizeof t->midi_mpe);
    daw_edit_touch(s->h, &t->mpe_bend, sizeof t->mpe_bend);
    daw_ui_mpe_apply(t, what, zone, n);
    if (what == DAW_UI_MPE_ZONE) {
      snprintf(s->msg, sizeof s->msg, "%s: MPE %s from the controller.",
               t->name,
               t->midi_mpe == DAW_MPE_OFF     ? "off"
               : t->midi_mpe == DAW_MPE_LOWER ? "lower zone"
                                              : "upper zone");
    } else {
      snprintf(s->msg, sizeof s->msg,
               "%s: MPE notes' bend range %u semitones, from the controller.",
               t->name, n);
    }
  }
  if (changed) {
    daw_screen_done(s);
    daw_screen_route(s);
    daw_screen_reinstall(s);
  }
}

/* the small quantum while anything may sound live */
/* how long frames go on after the sound stops: the meters' hold and fall,
 * the analyzers' */
#define MOVING_TAIL_MS 2000

void daw_screen_activity(SCREEN *s) {
  int want = s->keys_on || s->st.playing || daw_screen_armed(s) ||
             daw_screen_now_ms() < s->preview_until;
  if (want != s->active) {
    daw_driver_active(s->d, want);
    s->active = want;
  }
}

int daw_screen_frame_ms(const SCREEN *s) {
  (void)s;
  return ctui_gfx_sunk() ? 4 : 33;
}

/* an audio track's input monitored: its meter moves with no song playing */
static int audio_in(const SCREEN *s) {
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    const DAW_TRACK *t = s->p->tracks[i];
    if (t->kind == DAW_TRACK_AUDIO && t->input.source &&
        (t->arm || t->monitor == DAW_MONITOR_IN)) {
      return 1;
    }
  }
  return 0;
}

void daw_screen_moving(SCREEN *s) {
  const long long now = daw_screen_now_ms();
  daw_engine_state(s->e, &s->st);
  /* the master's meter over the meters' floor: something sounding (the
   * keys played, MIDI in, a tail ringing out after a stop), or the meter
   * itself still falling */
  const DAW_METER m = daw_engine_meter(s->e, 0);
  const float floor = 1e-3f; /* -60 dB, ui/levels.h's DAW_UI_LEVELS_LO_DB */
  const int sound = s->active && (m.peak[0] > floor || m.peak[1] > floor);
  if (s->st.playing || s->st.recording || audio_in(s) ||
      now < s->preview_until || sound) {
    s->moving_until = now + MOVING_TAIL_MS;
  }
  if (now < s->moving_until) {
    ctui_timer_frame_vsync(daw_screen_frame_ms(s));
  }
}

void daw_screen_fail(SCREEN *s, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(s->msg, sizeof s->msg, fmt, ap);
  va_end(ap);
  /* logged once while it repeats (a retry every tick), its count once it
   * stops */
  if (!strcmp(s->msg, s->fail_last)) {
    s->fail_repeats++;
    return;
  }
  if (s->fail_repeats) {
    ctui_logf(E_WRN, "[DAW:SCREEN] (%u times more)\n", s->fail_repeats);
  }
  s->fail_repeats = 0;
  snprintf(s->fail_last, sizeof s->fail_last, "%s", s->msg);
  ctui_logf(E_WRN, "[DAW:SCREEN] %s\n", s->msg);
}

/* st in a dialog under the look: on its own background where it'd be on
 * the terminal's. The look's pictures under the text (the groups' wells,
 * frames, buttons) show through every cell on the terminal's background
 * -- kitty's placement under the cells, the window's painter the same --
 * so a dialog left on it would have them through its text; on its own
 * they're hidden, and the look stays drawn around it. A basic colour
 * becomes its RGB: the look's text, a warning the meters' red */
static const CTUI_CELL *dialog_cell(const SCREEN *s, const CTUI_CELL *st,
                                    CTUI_CELL *out) {
  if (!s->dialog || !s->look_on) {
    return st;
  }
  if (st->color_mode == CTUI_COLOR_MODE_BASIC && st->bg == CTUI_COLOR_DEFAULT) {
    const unsigned char *fg =
        st->fg == CTUI_COLOR_RED      ? daw_ui_bands_colors.zone[2]
        : st->fg == CTUI_COLOR_YELLOW ? daw_ui_bands_colors.zone[1]
                                      : s->look.color[CTUI_LOOK_TEXT];
    *out = *st;
    out->fg_r = fg[0];
    out->fg_g = fg[1];
    out->fg_b = fg[2];
  } else if (st->color_mode == CTUI_COLOR_MODE_RGB_FG &&
             st->bg == CTUI_COLOR_DEFAULT) {
    *out = *st;
  } else {
    return st;
  }
  out->color_mode = CTUI_COLOR_MODE_RGB;
  out->bg_r = s->dialog_bg[0];
  out->bg_g = s->dialog_bg[1];
  out->bg_b = s->dialog_bg[2];
  return out;
}

void daw_screen_put(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                    const char *str, const CTUI_CELL *st) {
  CTUI_CELL d;
  ctui_widget_puts_cell(&s->w, c, row, col, str, (size_t)-1,
                        dialog_cell(s, st, &d));
}

void daw_screen_put_cut(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                        const char *str, int width, const CTUI_CELL *st) {
  CTUI_CELL d;
  ctui_widget_puts_cut_cell(&s->w, c, row, col, str, width,
                            dialog_cell(s, st, &d));
}

/* str centred in width cells from col, cut */
void daw_screen_put_mid(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                        const char *str, int width, const CTUI_CELL *st) {
  int n = ctui_utf8_width(str);
  int at = n < width ? (width - n) / 2 : 0;
  daw_screen_put_cut(s, c, row, col + at, str, width - at, st);
}

void daw_screen_fill(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col, int n,
                     const char *glyph, const CTUI_CELL *st) {
  for (int i = 0; i < n; i++) {
    daw_screen_put(s, c, row, col + i, glyph, st);
  }
}

int daw_screen_drawn_put(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                         const CTUI_LOOK_CONTROL *ctl, int cols, int rows) {
  if (!ctui_drawn_on()) {
    return 0;
  }
  unsigned id = ctui_drawn_id(ctl, ctui_drawn_look(), cols, rows);
  if (!id) {
    return 0;
  }
  ctui_drawn_put(&s->w, c, row, col, id, cols, rows, CTUI_COLOR_DEFAULT);
  return 1;
}

void daw_screen_automated_knobs(SCREEN *s) {
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    daw_ui_env_knobs(s->p, s->p->tracks[i]);
  }
}

/* the dialogs over the screen don't turn it off: they're drawn on a
 * background of their own (dialog_cell) */
int daw_screen_look_drawn(const SCREEN *s) {
  return s->look_on && ctui_drawn_on();
}

int daw_screen_under(SCREEN *s, int row, int col, const CTUI_LOOK_CONTROL *ctl,
                     int cols, int z) {
  if (!daw_screen_look_drawn(s)) {
    return 0;
  }
  /* a gliding layer's row or column coming in: the put goes with it */
  s->w.layer_spill = daw_screen_glide_spill_row(s, row) ||
                     daw_screen_glide_spill_col(s, row, col);
  const int on =
      ctui_drawn_under_z(&s->under, &s->w, row, col, ctl, cols, 1, z);
  s->w.layer_spill = 0;
  return on;
}

CTUI_CELL daw_screen_clear_bg(const CTUI_CELL *st) {
  CTUI_CELL c = *st;
  if (c.color_mode == CTUI_COLOR_MODE_RGB) {
    c.color_mode = CTUI_COLOR_MODE_RGB_FG;
  } else if (c.color_mode == CTUI_COLOR_MODE_BASIC) {
    c.bg = CTUI_COLOR_DEFAULT;
  }
  return c;
}

void daw_screen_toggle(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                       const char *glyph, int on, const CTUI_CELL *st) {
  CTUI_LOOK_CONTROL b = {.kind = CTUI_LOOK_CTL_BUTTON,
                         .flags = on ? CTUI_LOOK_CTL_PRESSED : 0};
  /* over the panels and wells (theirs are lower) */
  if (daw_screen_under(s, row, col, &b, 1, CTUI_DRAWN_UNDER_Z)) {
    /* on its face: the look's text while it's up (st's own colour, lit,
     * once it's down) */
    CTUI_CELL clear = daw_screen_clear_bg(st);
    if (!on) {
      const unsigned char *t = s->look.color[CTUI_LOOK_TEXT];
      clear = (CTUI_CELL){.color_mode = CTUI_COLOR_MODE_RGB_FG,
                          .fg_r = t[0],
                          .fg_g = t[1],
                          .fg_b = t[2]};
    }
    daw_screen_put(s, c, row, col, glyph, &clear);
    return;
  }
  daw_screen_put(s, c, row, col, glyph, st);
}

uint32_t *daw_screen_mini(SCREEN *s, int w, int h) {
  const size_t n = (size_t)(w > 0 ? w : 0) * (size_t)(h > 0 ? h : 0);
  if (!n) {
    return NULL;
  }
  if (n > s->mini_cap) {
    uint32_t *m = realloc(s->mini, n * sizeof *m);
    if (!m) {
      return NULL;
    }
    s->mini = m;
    s->mini_cap = n;
  }
  memset(s->mini, 0, n * sizeof *s->mini);
  return s->mini;
}

/* the first colour set in map's [x0, x1) x [y0, y1) (a cell each way at
 * least), 0 none */
static uint32_t map_first(const uint32_t *map, int mw, int mh, int x0, int x1,
                          int y0, int y1) {
  x1 = x1 > x0 ? x1 : x0 + 1;
  y1 = y1 > y0 ? y1 : y0 + 1;
  for (int y = y0; y < y1 && y < mh; y++) {
    for (int x = x0; x < x1 && x < mw; x++) {
      if (map[(size_t)y * (size_t)mw + (size_t)x] & CTUI_LOOK_CTL_TINT) {
        return map[(size_t)y * (size_t)mw + (size_t)x];
      }
    }
  }
  return 0;
}

/* a colour of the map as a cell's half: lit inside the thumb, dimmed
 * outside it; nothing there the trough's (lighter in the thumb) */
static void map_rgb(unsigned char out[3], uint32_t v, int in) {
  unsigned char TROUGH[3], WINDOW[3];
  daw_ui_pal((const unsigned char[3]){0x1c, 0x1c, 0x22}, TROUGH);
  daw_ui_pal((const unsigned char[3]){0x3a, 0x3a, 0x44}, WINDOW);
  if (!v) {
    memcpy(out, in ? WINDOW : TROUGH, 3);
    return;
  }
  const unsigned char rgb[3] = {(unsigned char)(v >> 16),
                                (unsigned char)(v >> 8), (unsigned char)v};
  daw_screen_mix(out, rgb, TROUGH, in ? 0 : 65);
}

void daw_screen_overview(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                         int len, int vertical, int first, int total, int shown,
                         const uint32_t *map, int mw, int mh, uint64_t key) {
  if (len <= 0 || total <= shown) {
    return;
  }
  map = mw > 0 && mh > 0 ? map : NULL;
  CTUI_LOOK_CONTROL ctl = {.kind = CTUI_LOOK_CTL_SCROLL,
                           .value = first,
                           .max = total,
                           .span = shown,
                           .map = map,
                           .map_w = mw,
                           .map_h = mh,
                           .map_key = map ? key : 0};
  if (daw_screen_look_drawn(s) &&
      daw_screen_drawn_put(s, c, row, col, &ctl, vertical ? 1 : len,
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
    const int r = vertical ? row + i : row, x = vertical ? col : col + i;
    if (!map) {
      daw_screen_put(s, c, r, x,
                     thumb ? (vertical ? "┃" : "━") : (vertical ? "│" : "─"),
                     thumb ? &s->accent : &s->frame);
      continue;
    }
    /* the map in half blocks: across, its top and bottom halves; down,
     * the cell's first and second half along it */
    const int along = vertical ? mh : mw, a0 = i * along / len,
              a1 = (i + 1) * along / len, am = (a0 + a1 + 1) / 2;
    uint32_t hi, lo;
    if (vertical) {
      hi = map_first(map, mw, mh, 0, mw, a0, am);
      lo = map_first(map, mw, mh, 0, mw, am, a1);
    } else {
      hi = map_first(map, mw, mh, a0, a1, 0, (mh + 1) / 2);
      lo = map_first(map, mw, mh, a0, a1, (mh + 1) / 2, mh);
    }
    if (s->look_on) {
      unsigned char fg[3], bg[3];
      map_rgb(fg, hi, thumb);
      map_rgb(bg, lo, thumb);
      const CTUI_CELL st = daw_screen_rgb(fg, bg, 0);
      daw_screen_put(s, c, r, x, "▀", &st);
    } else if (!hi && !lo) {
      daw_screen_put(s, c, r, x,
                     thumb ? (vertical ? "┃" : "━") : (vertical ? "│" : "─"),
                     thumb ? &s->accent : &s->frame);
    } else {
      /* no RGB: the content's mark, bold in the thumb, dim outside */
      CTUI_CELL st = thumb ? s->accent : s->dim;
      st.attr = thumb ? CTUI_ATTR_BOLD : CTUI_ATTR_DIM;
      daw_screen_put(s, c, r, x, hi && lo ? "█" : hi ? "▀" : "▄", &st);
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
void daw_screen_meter(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                      DAW_METER m) {
  float pk = m.peak[0] > m.peak[1] ? m.peak[0] : m.peak[1];
  float rms = m.rms[0] > m.rms[1] ? m.rms[0] : m.rms[1];
  double db = udsp_analyze_dbfs(rms), dbp = udsp_analyze_dbfs(pk);
  double lv = db <= -60.0 ? 0.0 : (db >= 0.0 ? 1.0 : (db + 60.0) / 60.0);
  double lp = dbp <= -60.0 ? 0.0 : (dbp >= 0.0 ? 1.0 : (dbp + 60.0) / 60.0);
  CTUI_LOOK_CONTROL ctl = {.kind = CTUI_LOOK_CTL_METER,
                           .value = (int)(lv * 1000),
                           .max = 1000,
                           .span = (int)(lp * 1000),
                           .flags = pk >= 1.0f ? CTUI_LOOK_CTL_CHECKED : 0};
  if (daw_screen_drawn_put(s, c, row, col, &ctl, METER_W, 1)) {
    return;
  }
  char bar[64];
  daw_ui_bar(bar, sizeof bar, lv, METER_W);
  daw_screen_put(s, c, row, col, bar, pk >= 1.0f ? &s->warn : &s->accent);
}

void daw_screen_select_track(SCREEN *s, int i) {
  if (i < 0 || i >= (int)s->p->n_tracks ||
      (i == s->track && s->p->tracks[i]->id == s->sel_id)) {
    return;
  }
  daw_screen_all_notes_off(s);
  s->track = i;
  s->lane_take = -1;
  s->sel_id = s->p->tracks[i]->id;
  daw_screen_route(s);
  s->focus = s->focus_seen = -1;
  s->scroll = 0;
  s->typing = 0;
}

size_t daw_screen_loads_left(SCREEN *s) {
  /* not an import: it's another project (held if it comes); nor a
   * package being written */
  const size_t n = daw_loader_pending(s->loader, NULL),
               other = (size_t)daw_loader_has(s->loader, IMPORT_KEY) +
                       (size_t)daw_loader_has(s->loader, PACK_KEY);
  return n > other ? n - other : 0;
}

void daw_screen_loads_wait(SCREEN *s) {
  s->in_wait = 1;
  while (daw_screen_loads_left(s)) {
    if (daw_loader_wait(s->loader, 100)) {
      daw_loader_collect(s->loader, s);
    }
  }
  s->in_wait = 0;
}

/* a job the loader finished: its result into the model (u1) */
static int on_loaded(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  (void)ev;
  daw_loader_collect(s->loader, s);
  return 1;
}

/* the keyboard's notes whose release never came ended at their time */
static void release_pending(SCREEN *s, long long t) {
  for (int i = 0; i < s->n_pending;) {
    if (t >= s->pending[i].off_ms) {
      /* no release came: the note ends here, its key free again */
      uint8_t pitch = s->pending[i].pitch;
      for (int h = 0; h < s->keys.n_held; h++) {
        if (s->keys.held[h].pitch == pitch) {
          uint8_t p2;
          daw_keys_release(&s->keys, s->keys.held[h].key, &p2);
          break;
        }
      }
      daw_screen_note(s, 0, pitch);
      s->pending[i] = s->pending[--s->n_pending];
    } else {
      i++;
    }
  }
}

/* the window's title: the project's name, a dot before it while unsaved
 * (the status bar's), given again when either changes */
static void window_title(SCREEN *s) {
  if (!s->window && !s->hostwin) {
    return;
  }
  char t[300];
  snprintf(t, sizeof t, "%s%.255s - ctui-daw",
           daw_history_dirty(s->h) ? "\u2022 " : "", s->title);
  if (!strcmp(t, s->win_title)) {
    return;
  }
  snprintf(s->win_title, sizeof s->win_title, "%s", t);
  if (s->hostwin) {
    ctui_hostwin_title(s->hostwin, t);
  }
#ifdef DAW_OWN_WINDOW
  if (s->window) {
    ctui_host_title(s->window, t);
  }
#endif
}

/* what the tick's work shows, hashed: a frame when it changes */
static uint64_t idle_mix(uint64_t h, uint64_t v) {
  return (h ^ v) * 1099511628211ull;
}

static uint64_t idle_text(uint64_t h, const char *t) {
  for (; *t; t++) {
    h = idle_mix(h, (unsigned char)*t);
  }
  return h;
}

static uint64_t idle_sig(const SCREEN *s) {
  const DAW_ENGINE_STATE *st = &s->st;
  uint64_t h = 1469598103934665603ull;
  h = idle_mix(h, (uint64_t)st->frame);
  h = idle_mix(h, (uint64_t)st->song_end);
  h = idle_mix(h, st->generation);
  h = idle_mix(h, st->playing | st->looping << 1 | st->metronome << 2 |
                      st->recording << 3);
  h = idle_mix(h, st->counting);
  h = idle_mix(h, st->xruns);
  h = idle_mix(h, st->threads);
  h = idle_mix(h, (uint64_t)lround(st->load * 100.0)); /* as shown */
  h = idle_mix(h, (uint64_t)daw_history_dirty(s->h));
  h = idle_mix(h, (uint64_t)(uintptr_t)s->p);
  h = idle_mix(h, (uint64_t)(uintptr_t)daw_engine_plan(s->e));
  h = idle_mix(h, daw_screen_now_ms() - s->midi_seen_ms < 150); /* lit */
  for (int i = 0; i < 128; i++) { /* the keys lit: notes on, off */
    h = idle_mix(h,
                 (uint64_t)(s->held[i] > 0) | (uint64_t)s->midi_held[i] << 1);
  }
  h = idle_mix(h, (uint64_t)s->n_pending);
  h = idle_text(h, s->msg);
  h = idle_text(h, s->midi_last);
  return idle_text(h, s->midi_names);
}

/* the tick's frame: drawn when what it shows changed, the last frame had
 * something live in it that moved, or IDLE_MS on (what's missed here
 * shows that late at worst) -- not 30 times a second for nothing */
#define IDLE_MS 250
static int idle_due(SCREEN *s, long long t) {
  const uint64_t sig = idle_sig(s);
  const int due = s->live_drawn || sig != s->idle_sig ||
                  t - s->idle_ms >= IDLE_MS || t < s->moving_until;
  s->idle_sig = sig;
  return due;
}

static int on_tick(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  (void)ev;
  if (daw_screen_export_busy(s)) {
    /* its thread reads the model: what would write it (a plugin's
     * values adopted or moved, learned controllers, a reinstall, the
     * takes, autosave) waits in its queue until the export's done */
    daw_engine_collect(s->e);
    daw_engine_state(s->e, &s->st);
    daw_screen_export_tick(s);
    release_pending(s, daw_screen_now_ms());
    daw_screen_activity(s);
    return 1;
  }
  daw_screen_open_imported(s); /* one held through a save's wait (u1f) */
  window_title(s);
  /* the scan behind finished: its types in -- not while a project's
   * loaded behind, which looks them up (u1f) */
  if (!daw_loader_has(s->loader, IMPORT_KEY) && daw_plugins_poll()) {
    daw_screen_plugins(s);
  }
  daw_screen_plugin_events(s);
  /* plugins loading behind (u1d): those up now adopted (their values
   * into the model) */
  const DAW_DEVICE *up;
  int loading, failed;
  const DAW_PLAN *plan = daw_engine_plan(s->e);
  if (daw_plugins_settle(s->p, plan, &up, &loading, &failed)) {
    daw_plugins_adopt(s->p, plan);
    char title[128];
    snprintf(s->msg, sizeof s->msg, "%s: %u parameters%s",
             daw_device_title(up, title, sizeof title), up->type->n_params,
             loading ? ", others still loading" : "");
  } else if (failed) {
    daw_screen_fail(s, "%s", daw_plugins_error(0));
  }
  daw_engine_collect(s->e);
  /* a device's latency moved while it played (d9c): the plan's delays
   * made again for it */
  if (daw_plan_latency_moved(daw_engine_plan(s->e))) {
    daw_screen_reinstall(s);
  }
  daw_engine_state(s->e, &s->st);
  if (s->st.ahead_wants && s->st.ahead_wants != s->ahead_kept) {
    /* a track played on the keyboard while it's ahead (a window late):
     * live in the song made again, a window from now (a4) */
    s->ahead_kept = s->st.ahead_wants;
    daw_engine_keep_live(s->e, s->ahead_kept);
    daw_screen_reinstall(s);
  }
  long long t = daw_screen_now_ms();
  DAW_MIDI_EVENT seen[64];
  size_t n;
  while ((n = daw_engine_midi_seen(s->e, seen, 64)) > 0) {
    for (size_t i = 0; i < n; i++) {
      const DAW_MIDI_EVENT *me = &seen[i];
      /* what the realtime side's learned controllers did, in the model;
       * then, learning, the focused knob takes it */
      daw_ui_learned(s->p, me, daw_screen_auto_learned, s);
      if (s->learning && !s->typing) {
        daw_screen_learn_event(s, me);
      }
      s->midi_seen_ms = t;
      mpe_heard(s, me);
      if (me->kind == DAW_MIDI_NOTE_ON || me->kind == DAW_MIDI_NOTE_OFF) {
        s->midi_held[me->data1 & 0x7f] = me->kind == DAW_MIDI_NOTE_ON;
        const DAW_TRACK *sel = daw_screen_track(s);
        if (!s->learning && sel &&
            daw_screen_hears(s, sel->id, me->port, me->channel)) {
          daw_screen_step_note(s, me->kind == DAW_MIDI_NOTE_ON,
                               me->data1 & 0x7f, me->value);
        }
        if (me->kind == DAW_MIDI_NOTE_ON) {
          char name[8];
          daw_keys_name(me->data1, name, sizeof name);
          snprintf(s->midi_last, sizeof s->midi_last, "%s %d", name,
                   (int)lroundf(me->value * 127.0f));
        }
      } else if (me->kind == DAW_MIDI_CC) {
        snprintf(s->midi_last, sizeof s->midi_last, "CC%u %d", me->data1,
                 (int)lroundf(me->value * 127.0f));
        if (me->data1 == DAW_MIDI_CC_ALL_NOTES_OFF ||
            me->data1 == DAW_MIDI_CC_ALL_SOUND_OFF) {
          memset(s->midi_held, 0, sizeof s->midi_held);
        }
      }
    }
  }
  daw_screen_sysex_tick(s);
  daw_screen_auto_tick(s);
  daw_screen_device_drag_tick(s, t);
  daw_screen_autosave_tick(s, t);
  daw_screen_export_tick(s);
  daw_screen_freeze_tick(s);
  if (t - s->midi_names_ms >= 1000) {
    daw_driver_midi_inputs(s->d, s->midi_names, sizeof s->midi_names);
    s->midi_names_ms = t;
    daw_screen_sources(s);
    daw_screen_midi_delay(s);
  }
  release_pending(s, t);
  daw_screen_takes(s);
  daw_screen_activity(s);
  return idle_due(s, t);
}

static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *c) {
  DAW_ENGINE *e = user;
  daw_engine_report(e, c->load, c->xruns);
  daw_engine_midi(e, c->midi, c->n_midi);
  daw_engine_input(e, c->in, DAW_DRIVER_INPUTS);
  daw_engine_process(e, out, frames);
  if (c->midi_out && c->n_midi_out) {
    DAW_ENGINE_MIDI_OUT m[DAW_DRIVER_MIDI];
    const size_t cap =
        c->midi_out_cap < DAW_DRIVER_MIDI ? c->midi_out_cap : DAW_DRIVER_MIDI;
    const size_t n = daw_engine_midi_out(e, m, cap);
    for (size_t i = 0; i < n; i++) {
      c->midi_out[i] = (DAW_DRIVER_MIDI_OUT){
          m[i].offset, m[i].slot, m[i].len, {m[i].b[0], m[i].b[1], m[i].b[2]},
          m[i].sx_len, m[i].sx};
    }
    *c->n_midi_out = (uint32_t)n;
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
static void run_end(SCREEN *s) {
  ctui_json_free(theme_look);
  theme_look = NULL;
  daw_screen_export_end(s);   /* one still running: its files removed */
  daw_loader_free(s->loader); /* what's still loading dropped */
  free(s->tonal);
  daw_project_free(s->opened);
  daw_projects_free(&s->pj);
  daw_recorder_free(s->recorder); /* what's in flight kept on disk */
  daw_streamer_free(s->streamer);
  daw_streams_free(s->streams);
  daw_pool_free(s->pool); /* no render on it any more */
  daw_pool_free(s->live); /* the engine's gone */
  daw_browser_free(&s->br);
  daw_screen_library_free(s);
  ctui_drawn_under_clear(&s->under);
  ctui_drawn_under_clear(&s->bar_under);
  free(s->plugin_info);
  free(s->md.from);
  daw_picker_free(&s->pk);
}

/* the log in the state folder, not wherever the program was started; ctui
 * appends to it, so a big one starts over. Where it went instead, into
 * why (empty when it's there) */
static void log_file(char *why, size_t cap) {
  static char path[4096];
  char state[3900], dir[4000];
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
  struct stat st;
  if (!stat(path, &st) && st.st_size > (1 << 24)) {
    remove(path);
  }
  ctui_log_set_path(path);
}

void daw_screen_frame_sync(SCREEN *s) {
#ifdef DAW_OWN_WINDOW
  s->framed = s->window && ctui_host_own_frame(s->window);
  s->maximized =
      s->window && (ctui_host_states(s->window) & CTUI_HOST_MAXIMIZED) != 0;
#else
  s->framed = s->maximized = 0;
#endif
}

void daw_screen_frame_act(SCREEN *s, int part) {
  if (part == DAW_UI_FRAME_CLOSE) {
    daw_screen_quit(s);
    return;
  }
#ifdef DAW_OWN_WINDOW
  if (s->window && part == DAW_UI_FRAME_MIN) {
    ctui_host_minimize(s->window);
  } else if (s->window && part == DAW_UI_FRAME_MAX) {
    ctui_host_maximize(s->window, !s->maximized);
  }
#endif
}

#ifdef DAW_OWN_WINDOW
/* the host asks: is (row, col) the title bar's? Not while a menu's open
 * (that press closes it) */
static int frame_caption(void *ctx, int row, int col) {
  SCREEN *s = ctx;
  return row == 0 && s->framed && s->bar_open < 0 &&
         !ctui_popmenu_is_open(&s->menu) &&
         daw_ui_frame_hit(&s->winframe, col) == DAW_UI_FRAME_CAPTION;
}
#endif

/* the window's close asked for (the compositor's, its key): quit's own
 * way, asking once when there's anything unsaved */
#ifdef DAW_OWN_WINDOW
static int on_close(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  (void)ev;
  return daw_screen_quit(self->widget_data);
}
#endif

/* the window's keyboard focus: its frame dimmed without it */
static int on_focus(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  const CTUI_FOCUS_EVENT_DATA *f = ev->event_data;
  s->win_active = f->focused;
  return s->framed;
}

#ifdef DAW_OWN_WINDOW
/* our own window drawn as kitty would: kitty's colours (the default
 * background its, not black), the glyphs its font lacks from the
 * system's fonts as a terminal's fallbacks would */
static void window_look(SCREEN *s) {
  uint32_t pal[DAW_KITTY_COLOURS];
  char why[256];
  if (daw_kitty_palette(pal, why, sizeof why)) {
    ctui_host_set_palette(s->window, pal);
    ctui_host_set_default(s->window, pal[DAW_KITTY_FG], pal[DAW_KITTY_BG]);
  } else {
    ctui_logf(E_WRN, "[DAW:SCREEN] no colours from kitty: %s\n", why);
  }
  s->glyphs = daw_screen_glyphs_new();
  if (s->glyphs) {
    ctui_host_set_glyph_fn(s->window, daw_screen_glyph_provide, s->glyphs);
  } else {
    ctui_logf(E_WRN, "[DAW:SCREEN] no fontconfig: no fallback glyphs\n");
  }
}
#endif

/* the window of our own closed: the screen's sink and the input given
 * back (before the screen's freed) */
static void screen_host_close(SCREEN *s) {
#ifdef DAW_OWN_WINDOW
  ctui_host_close(s->window);
  daw_screen_glyphs_free(s->glyphs);
#endif
  s->window = NULL;
  s->glyphs = NULL;
}

/* a window asked of the desktop's ctui-host (over the link), NULL when
 * there's none (why in why) */
static CTUI_HOSTWIN *host_window(const SCREEN *s, int *rows, int *cols,
                                 char *why, size_t cap) {
  char t[300];
  snprintf(t, sizeof t, "%s - ctui-daw", s->title);
  return ctui_hostwin_open(t, "ctui-daw", 1600, 1000, rows, cols, why, cap);
}

int daw_screen_run(DAW_PROJECT *p, const char *title, const char *dir,
                   const char *driver, uint32_t quantum, int projects,
                   int window, const char *warn) {
  static SCREEN s;
  memset(&s, 0, sizeof s);
  s.cv_marker = -1; /* no warp marker picked */
  s.p = p;
  daw_screen_automated_knobs(&s);
  snprintf(s.title, sizeof s.title, "%s", title);
  snprintf(s.dir, sizeof s.dir, "%s", dir ? dir : "");
  s.h = daw_history_new(p, UNDO_STEPS);
  if (!s.h) {
    fprintf(stderr, "ctui-daw: out of memory\n");
    daw_project_free(p);
    return 1;
  }
  s.focus = -1;
  s.click_slot = -1;
  s.anchor = -1;
  s.chain_h = -1;
  s.focus_seen = -1;
  s.follow = 1;
  daw_arr_view_init(&s.view);
  s.view.grid = s.p->grid_arrange;
  s.roll.time.grid = s.p->grid_roll;
  daw_keys_init(&s.keys);
  s.keys_on = 1;
  daw_screen_keys_load(&s); /* the commands' keys, the help's lines */
  s.pad_note = -1;
  daw_browser_init(&s.br);
  daw_screen_browser_places(&s.br);
  char presets[2048];
  daw_browser_add_place(&s.br, "Library", DAW_BROWSER_LIBRARY);
  if (daw_preset_dir(presets, sizeof presets)) {
    daw_browser_add_place(&s.br, "Presets", presets); /* once there's one */
  }
  if (daw_preset_factory_dir(presets, sizeof presets)) {
    daw_browser_add_place(&s.br, "Factory", presets);
  }
  char err[256];
  /* impulse responses: the factory set written the first time (d12) */
  if (daw_impulses_dir(presets, sizeof presets)) {
    if (daw_impulses_make(presets, err, sizeof err) < 0) {
      snprintf(s.msg, sizeof s.msg, "Impulses: %s", err);
    }
    daw_browser_add_place(&s.br, "Impulses", presets);
  }
  s.e = daw_engine_new(p->rate);
  /* playing ahead (notes/daw-threads.md "a"): config.json's
   * "ahead" (ms; 0 off), DAW_ENGINE_AHEAD_MS without one -- before the
   * driver calls it */
  const double ahead_ms =
      daw_screen_config_number("ahead", DAW_ENGINE_AHEAD_MS);
  if (s.e && ahead_ms > 0) {
    daw_engine_set_thread_start(s.e, daw_driver_rt_thread);
    daw_engine_set_ahead(s.e, 1, (uint32_t)ahead_ms);
  }
  /* streaming: the slots, the reader's thread (samples past their heads) */
  s.streams = daw_streams_new();
  s.streamer = s.streams ? daw_streamer_new(s.streams) : NULL;
  s.recorder = daw_recorder_new();
  if (s.recorder && !daw_recorder_start(s.recorder)) {
    daw_recorder_free(s.recorder);
    s.recorder = NULL;
  }
  s.loader = daw_loader_new();
  if (projects) {
    /* no song asked for: the start screen, when there's a project to offer
     * (a recent one, or one in the projects folder) */
    daw_screen_projects_open(&s);
    const int any = s.pj.n > 0;
    s.pj_on = 0;
    s.msg[0] = '\0';
    daw_screen_start_open(&s);
    if (!any && !s.sv_recent.n) {
      s.sv_on = 0;
    }
  }
  daw_screen_recent_note(&s); /* a project named: first in the list */
  s.rec_offset_ms = daw_screen_config_number("record_offset_ms", 0.0);
  s.auto_ms = (long long)(daw_screen_config_number("autosave", 60.0) * 1000.0);
  const unsigned threads = daw_cpu_threads(
      daw_cpu_setting(daw_screen_config_number("threads", 0.0)));
  s.pool = threads > 1 ? daw_pool_new(threads) : NULL;
  if (s.streamer && daw_streamer_start(s.streamer)) {
    s.host.streams = s.streams;
  }
  daw_plugins_bridge(&s.host, 0); /* plugins live: within a block's time */
  if (s.e) {
    daw_engine_set_host(s.e, &s.host);
  }
  /* what's new or changed since the cache: scanned behind */
  daw_plugins_rescan();
  daw_screen_plugins(&s);
  if (!s.e || !daw_engine_install(s.e, p, err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s\n", s.e ? err : "out of memory");
    daw_engine_free(s.e);
    run_end(&s);
    daw_history_free(s.h);
    daw_project_free(p);
    return 1;
  }
  daw_engine_loop(s.e, p->looping, p->loop[0], p->loop[1]); /* as saved */
  s.lane_take = -1;
  if (p->n_tracks) {
    s.sel_id = p->tracks[0]->id;
    daw_screen_route(&s);
  }
  s.quantum = quantum;
  DAW_DRIVER_CONFIG cfg = {"ctui-daw", p->rate, quantum, on_cycle, s.e, 1};
  s.d = daw_driver_open(driver, &cfg, err, sizeof err);
  if (!s.d) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_engine_free(s.e);
    run_end(&s);
    daw_history_free(s.h);
    daw_project_free(p);
    return 1;
  }
  /* the songs' ops on threads from the next install (p3) */
  unsigned realtime = 0;
  s.live = daw_driver_pool(s.d, threads, &realtime);
  daw_engine_set_pool(s.e, s.live);
  daw_screen_live_start(&s);
  daw_screen_sources(&s);
  daw_screen_reinstall(&s); /* the tracks' inputs patched, on the pool */
  CTUI_GFX_MODE gfx = CTUI_GFX_KITTY;
  char log_why[512];
  log_file(log_why, sizeof log_why);
  /* drawn by a host when there's one (no terminal: the link is the
   * input, the screen and kitty's images at exactly the kitty tier,
   * kitty measured at 10-12.5 % of a core playing): a ctui-term pane's
   * link, else a window asked for -- one of our own (DAW_OWN_WINDOW: our
   * frame), else ctui-host's over the link; --ctui-host the other way
   * round -- else the terminal */
  int rows = 0, cols = 0;
  char host_why[256] = "", own_why[256] = "";
  CTUI_HOSTWIN *hw = NULL;
  const char *pane = getenv(CTUI_HOSTWIN_TERM_ENV);
  if ((pane && *pane) || window) {
    ctui_log_init(E_WRN | E_ERR);
    if (pane && *pane) {
      hw = ctui_hostwin_term(&rows, &cols, host_why, sizeof host_why);
    }
    if (!hw && window == DAW_SCREEN_WINDOW_HOST) {
      hw = host_window(&s, &rows, &cols, host_why, sizeof host_why);
    }
#ifdef DAW_OWN_WINDOW
    if (!hw && window) {
      char t[300];
      snprintf(t, sizeof t, "%s - ctui-daw", s.title);
#ifdef _WIN32
      if (!daw_os_has_library("vulkan-1.dll")) {
        snprintf(own_why, sizeof own_why,
                 "Windows has no Vulkan here (vulkan-1.dll): the graphics "
                 "card's driver brings it");
      } else
#endif
        s.window = ctui_host_open(t, "ctui-daw", 1600, 1000, &rows, &cols,
                                  own_why, sizeof own_why);
      if (s.window) {
        /* the menu bar its header bar: before the first frame, so the
         * compositor's never shows */
        ctui_host_frame(s.window, frame_caption, &s);
        ctui_host_ask_close(s.window, 1);
        if (!daw_screen_config_bool("desktop_scaling", 1)) {
          s.native_scale = 1; /* a resize on the loop's first round */
          ctui_host_glyph_scale(s.window, 120);
        }
        window_look(&s);
        ctui_gfx_set_mode(gfx);
        ctui_logf(E_INF, "[DAW:SCREEN] a window of its own: %dx%d\n", cols,
                  rows);
      } else {
        ctui_logf(E_WRN, "[DAW:SCREEN] no window of its own: %s\n", own_why);
      }
    }
#endif
    /* ctui-host's when there's no window of our own (not built, or none
     * could be had) */
    if (!hw && !s.window && window == DAW_SCREEN_WINDOW_OWN) {
      hw = host_window(&s, &rows, &cols, host_why, sizeof host_why);
    }
    if (hw) {
      ctui_logf(E_INF, "[DAW:SCREEN] drawn over a link: %dx%d\n", cols, rows);
    } else if (!s.window) {
      ctui_logf(E_INF, "[DAW:SCREEN] the terminal: %s\n", host_why);
      ctui_log_shutdown();
    }
  }
  int hosted = hw || s.window;
#ifdef _WIN32
  if (!hosted) { /* no terminal to fall back on */
    fprintf(stderr,
            "ctui-daw's window couldn't be opened: %s.\n\nIt needs Vulkan: "
            "README.txt beside the program says how to get it, in a virtual "
            "machine too.\n",
            own_why[0] ? own_why : "this build has none");
  }
#endif
  if (!hosted && ctui_init(E_WRN | E_ERR, &gfx) != 0) {
    daw_driver_close(s.d);
    daw_engine_free(s.e);
    run_end(&s);
    daw_history_free(s.h);
    daw_project_free(p);
    return 1;
  }
  if (!hosted) {
    ctui_get_termsize(&rows, &cols);
  }
  CTUI_SCREEN *screen = ctui_screen_create(rows, cols);
  s.w = ctui_widget_make(0, DAW_SCREEN_BAR_H, cols, rows - DAW_SCREEN_BAR_H, &s,
                         daw_screen_render, daw_screen_layout_full);
  s.bar_w = ctui_widget_make(0, 0, cols, DAW_SCREEN_BAR_H, &s,
                             daw_screen_bar_render, daw_screen_bar_layout);
  s.popup_w = ctui_widget_make(0, 0, cols, rows, &s, daw_screen_popup_render,
                               daw_screen_popup_layout);
  s.bar_open = -1;
  /* the lanes' images go out after the text: a widget of their own */
  s.lanes_w = ctui_widget_make(0, 0, 1, 1, &s, daw_screen_lanes_none, NULL);
  s.px.on = gfx == CTUI_GFX_KITTY;
  if (s.live && strcmp(driver, "null") && realtime + 1 < threads) {
    snprintf(s.msg, sizeof s.msg,
             "%u of %u worker threads realtime: the system's limits? Expect "
             "dropouts on big projects.",
             realtime, threads - 1);
    ctui_logf(E_WRN, "[DAW:LIVE] %s", s.msg);
  }
  if (log_why[0]) {
    snprintf(s.msg, sizeof s.msg, "%s", log_why);
    ctui_logf(E_WRN, "[DAW:LOG] %s\n", log_why);
  }
  daw_screen_load_warnings(&s, warn ? warn : "");
  if (s.px.on) {
    ctui_widget_set_gfx_renderer(&s.lanes_w, CTUI_GFX_KITTY,
                                 daw_screen_lanes_gfx);
  }
  CTUI_WIDGET *widgets[] = {&s.bar_w, &s.w, &s.popup_w, &s.lanes_w};
  if (!screen || ctui_app_init(&s.app, widgets, 4, rows, cols) != 0) {
    ctui_hostwin_close(hw);
    screen_host_close(&s);
    ctui_shutdown();
    daw_driver_close(s.d);
    daw_engine_free(s.e);
    run_end(&s);
    daw_history_free(s.h);
    daw_project_free(p);
    return 1;
  }
  s.app.quit_on_esc = 0;
  char look_why[600];
  if (!daw_screen_theme_load(look_why, sizeof look_why)) {
    snprintf(s.msg, sizeof s.msg, "%s", look_why);
  }
  s.look_on = daw_screen_find_look(&s.look, look_why, sizeof look_why);
  if (look_why[0]) {
    snprintf(s.msg, sizeof s.msg, "%s", look_why);
  }
  int kitty = hosted || (ctui_gfx_detect_caps() & CTUI_GFX_KITTY) != 0;
  ctui_icon_enable(s.look_on && kitty);
  ctui_drawn_set_look(s.look_on ? &s.look : NULL);
  styles(&s);
  ctui_event_register("input", CTUI_KEYPRESS_EVENT, &s.w, daw_screen_on_key);
  ctui_event_register("input", CTUI_KEYRELEASE_EVENT, &s.w,
                      daw_screen_on_release);
  ctui_event_register("input", CTUI_MOUSE_EVENT, &s.w, daw_screen_on_mouse);
  s.win_active = 1;
  ctui_event_register("input", CTUI_FOCUS_EVENT, &s.w, on_focus);
#ifdef DAW_OWN_WINDOW
  ctui_event_register("terminal", CTUI_CLOSE_EVENT, &s.w, on_close);
#endif
  ctui_timer_register(33, &s.w, on_tick);
  if (s.loader) {
    ctui_io_watch((int)daw_loader_waitable(s.loader), CTUI_IO_READ, &s.w,
                  on_loaded);
  }
  ctui_mouse_enable(CTUI_MOUSE_TRACK_DRAG);
  ctui_mouse_pixels_enable();
  /* a hi-res wheel's, a touchpad's and a tilt's amounts where the window
   * or the host has them (screen_mouse.c's fine_scroll) */
  ctui_mouse_scroll_fine();
  ctui_kitty_keys_enable_events();
  daw_screen_activity(&s);
  daw_screen_autosave_offer(&s);
  if (hw) {
    ctui_hostwin_attach(hw, screen);
  }
  s.hostwin = hw;
  snprintf(s.win_title, sizeof s.win_title, "%s - ctui-daw", s.title);
#ifdef DAW_OWN_WINDOW
  if (s.window) {
    ctui_host_attach(s.window, screen);
  }
#endif
  ctui_app_run(&s.app, screen, 0);

  daw_screen_live_end(&s);
  daw_screen_all_notes_off(&s);
  daw_clip_free(s.board);
  daw_screen_monitors_free(&s);
  daw_screen_bands_free(&s);
  daw_screen_curve_free(&s);
  daw_screen_transfer_free(&s);
  daw_screen_bars_free(&s);
  daw_screen_fbank_free(&s);
  daw_screen_shaper_free(&s);
  daw_screen_levels_free(&s);
  daw_screen_onset_free(&s);
  daw_screen_taps_free(&s);
  daw_screen_decay_free(&s);
  daw_screen_widths_free(&s);
  daw_screen_response_free(&s);
  daw_screen_steps_free(&s);
  daw_screen_lanes_free(&s);
  daw_screen_detail_free(&s);
  daw_ui_env_board_free(&s.env_board);
  free(s.mini);
  daw_screen_range_board_free(&s);
  daw_roll_sel_free(&s.rsel);
  daw_screen_roll_free(&s);
  ctui_app_free(&s.app);
  /* the link gives the screen its sink back: before it's freed */
  ctui_hostwin_close(hw);
  screen_host_close(&s);
  ctui_screen_free(screen);
  ctui_shutdown();
  daw_driver_close(s.d);
  daw_engine_free(s.e);
  daw_screen_sysex_free(&s);
  run_end(&s);
  daw_history_free(s.h);
  daw_project_free(s.p);
  for (size_t i = 0; i < s.n_retired; i++) {
    daw_project_free(s.retired[i]);
  }
  free(s.retired);
  return 0;
}
