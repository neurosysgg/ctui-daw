#define _POSIX_C_SOURCE 200809L

/* The Mixer (d5a, Ableton's): in the Arrangement's place while Tab
 * shows it -- a strip per track (ui/mixer.h places them), the master's
 * at the right; their faders, pans, M / S / arm, meters with held peaks,
 * moved by keys and the mouse. */

#include "screen_internal.h"

#include "ui/palette.h"

static const DAW_PARAM_INFO *info(int what) {
  return what >= DAW_SCREEN_MIX_SEND ? &daw_ui_send_param
                                     : &daw_ui_mixer_params[what];
}

/* the mixer a strip's track has (-1: the master's) */
static DAW_MIXER *mixer_of(SCREEN *screen, int track) {
  return track < 0 ? &screen->p->master.mixer
                   : &screen->p->tracks[track]->chain.mixer;
}

static float value(const DAW_MIXER *mixer, int what) {
  return what >= DAW_SCREEN_MIX_SEND
             ? daw_ui_gain_db(mixer->send[what - DAW_SCREEN_MIX_SEND])
         : what == DAW_UI_MIXER_VOLUME ? daw_ui_gain_db(mixer->volume)
                                       : mixer->pan;
}

/* what strip i shows of control what: its lane's value at the playhead
 * while it has one on (d5c), else the mixer's */
static float shown(const SCREEN *screen, int i, const DAW_MIXER *mixer,
                   int what) {
  return daw_screen_auto_value(screen, i >= 0 ? screen->p->tracks[i] : NULL,
                               DAW_AUTO_MIXER, 0, (uint32_t)what,
                               value(mixer, what));
}

/* `mixer`'s control what to `level` (clamped), inside the edit begun; 0 if it
 * was that already */
static int change(SCREEN *screen, DAW_MIXER *mixer, int what, float level) {
  level = daw_param_clamp(info(what), level);
  if (level == value(mixer, what)) {
    return 0;
  }

  daw_edit_touch(screen->h, mixer, sizeof *mixer);
  const int idx = what - DAW_SCREEN_MIX_SEND;

  if (idx >= 0) {
    mixer->send[idx] = daw_ui_db_gain(level);
  }

  else if (what == DAW_UI_MIXER_VOLUME) {
    mixer->volume = daw_ui_db_gain(level);
  }

  else {
    mixer->pan = level;
  }

  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    if (mixer == &screen->p->tracks[i]->chain.mixer) {
      /* moved by hand (d5c): recorded into its lane, or it overridden */
      daw_screen_auto_moved(screen, screen->p->tracks[i], DAW_AUTO_MIXER, 0,
                            (uint32_t)what, level);
    }
  }

  return 1;
}

static void label_of(int what, char *label, size_t cap) {
  snprintf(label, cap, "Change %s", info(what)->name);
}

void daw_screen_mixer_set(SCREEN *screen, DAW_MIXER *mixer, int what,
                          float level) {
  if (daw_param_clamp(info(what), level) == value(mixer, what)) {
    return;
  }

  /* the same control moved in one gesture: one undo */
  const uint64_t key = ((uint64_t)(uintptr_t)mixer * 0x9e3779b97f4a7c15u) ^
                       ((uint64_t)what << 48) ^ (screen->gesture << 1);
  char label[96];

  label_of(what, label, sizeof label);
  daw_edit_begin(screen->h, label, key | 1);
  change(screen, mixer, what, level);
  daw_screen_done(screen);
  const int send_idx = what - DAW_SCREEN_MIX_SEND;

  daw_screen_mixer_live(screen, mixer,
                        send_idx >= 0 ? send_idx : DAW_SCREEN_LIVE_FADER);
}

void daw_screen_mixer_live(SCREEN *screen, DAW_MIXER *mixer, int idx) {
  uint32_t id = UINT32_MAX;
  if (mixer == &screen->p->master.mixer) {
    id = 0;
  }

  for (size_t i = 0; id == UINT32_MAX && i < screen->p->n_tracks; i++) {
    if (mixer == &screen->p->tracks[i]->chain.mixer) {
      id = screen->p->tracks[i]->id;
    }
  }

  size_t at;
  const DAW_DEVICE *rack =
      id == UINT32_MAX ? daw_project_chain_rack(screen->p, mixer, &at) : NULL;
  int ok;

  if (rack) {
    ok = idx >= 0 ? daw_engine_chain_send(screen->e, rack->id, (uint32_t)at,
                                          (uint32_t)idx, mixer->send[idx])
                  : daw_engine_chain(screen->e, rack->id, (uint32_t)at, mixer);
  }

  else if (id == UINT32_MAX || (id == 0 && idx == DAW_SCREEN_LIVE_HEARD)) {
    ok = 0; /* the master's mute: none to take */
  }

  else if (idx == DAW_SCREEN_LIVE_HEARD) {
    ok = daw_engine_track(screen->e, id, mixer->mute, mixer->solo);
  }

  else if (idx >= 0) {
    ok = daw_engine_send(screen->e, id, (uint32_t)idx, mixer->send[idx]);
  }

  else {
    ok = daw_engine_mixer(screen->e, id, mixer->volume, mixer->pan);
  }

  if (!ok) {
    daw_screen_reinstall(screen); /* a full ring: the model's way */
  }
}

/* --- drawing ------------------------------------------------------------ */

static double level(float x) {
  const double db = udsp_analyze_dbfs(x);
  return db <= -60.0 ? 0.0 : (db >= 0.0 ? 1.0 : (db + 60.0) / 60.0);
}

/* rows cells of eighths from the bottom, norm of them full */
static void column(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                   int rows, int cols, double norm, const CTUI_CELL *style) {
  static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄",
                                      "▅", "▆", "▇", "█"};
  const int eighths = (int)lround(norm * rows * 8);

  for (int r = 0; r < rows; r++) {
    const int e = eighths - (rows - 1 - r) * 8;
    daw_screen_fill(screen, comp, row + r, col, cols,
                    LOWER[e < 0 ? 0 : (e > 8 ? 8 : e)], style);
  }
}

/* a channel's meter: RMS lit, the held peak, clipped */
static void meter(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                  int rows, float rms, const DAW_MIX_HOLD *hold) {
  const int clip = daw_mix_clipped(hold);
  CTUI_LOOK_CONTROL control = {.kind = CTUI_LOOK_CTL_METER,
                               .value = (int)(level(rms) * 1000),
                               .max = 1000,
                               .span = (int)(level(hold->held) * 1000),
                               .flags = CTUI_LOOK_CTL_ZONED |
                                        (clip ? CTUI_LOOK_CTL_CHECKED : 0)};

  if (!daw_screen_drawn_put(screen, comp, row, col, &control, 1, rows)) {
    column(screen, comp, row, col, rows, 1, level(rms),
           clip ? &screen->warn : &screen->accent);
  }
}

/* track i's latency (-1 the master's: the song's), the plan's figure */
static int64_t strip_latency(SCREEN *screen, int i) {
  const DAW_PLAN *plan = daw_engine_plan(screen->e);
  if (!plan) {
    return 0;
  }

  return i < 0 ? daw_plan_latency(plan)
               : daw_plan_track_latency(plan, screen->p->tracks[i]->id);
}

static void strip(SCREEN *screen, CTUI_COMPOSITOR *comp, int idx, int row0,
                  int col0) {
  const DAW_MIX_VIEW *view = &screen->mix;
  const DAW_MIX_STRIP *strip = &view->strip[idx];
  const int i = strip->track;
  const int x = col0 + strip->col;
  const int w = DAW_MIX_STRIP_W - 1;
  const DAW_TRACK *track = i >= 0 ? screen->p->tracks[i] : NULL;
  const DAW_MIXER *mixer = mixer_of(screen, i);
  const int sel =
      screen->pane == PANE_ARRANGE &&
      (track ? !screen->mix_master && i == screen->track : screen->mix_master);
  /* lit: the tracks selected (ctrl+click, alt+click: the Arrangement's) */
  const int picked =
      track ? daw_screen_track_selected(screen, i) : screen->mix_master;
  const CTUI_CELL *style = mixer->mute ? &screen->dim : &screen->text;

  for (int r = 0; r < view->h; r++) {
    daw_screen_put(screen, comp, row0 + r, x + w, "│", &screen->frame);
  }

  /* the name on the track's colour (the master's: the frame's) */
  if (view->name_row >= 0) {
    CTUI_CELL head = picked ? screen->sel : screen->frame;
    if (track && screen->look_on) {
      unsigned char BLACK[3];
      daw_ui_pal((const unsigned char[3]){0x10, 0x10, 0x14}, BLACK);
      unsigned char WHITE[3];
      daw_ui_pal((const unsigned char[3]){0xf4, 0xf4, 0xf4}, WHITE);
      unsigned char lit[3];

      daw_screen_mix(lit, daw_screen_track_rgb(screen, i), WHITE, 55);
      head =
          daw_screen_rgb(BLACK, picked ? lit : daw_screen_track_rgb(screen, i),
                         picked ? CTUI_ATTR_BOLD : 0);
    }

    else if (track) {
      head = (CTUI_CELL){.fg = CTUI_COLOR_BLACK,
                         .bg = picked ? CTUI_COLOR_WHITE
                                      : daw_screen_track_ansi(screen, i)};
    }

    char label[160];
    char name[176];

    daw_mix_label(screen->p, i, label, sizeof label);
    snprintf(name, sizeof name, "%s%s%s",
             track && track->kind == DAW_TRACK_GROUP
                 ? (track->folded ? "▸ " : "▾ ")
                 : "",
             track && track->frozen ? "❄ " : "", label);
    daw_screen_fill(screen, comp, row0 + view->name_row, x, w, " ", &head);
    daw_screen_put_cut(screen, comp, row0 + view->name_row, x, name, w, &head);
  }

  if (view->pan_row >= 0) {
    const float pv = shown(screen, i, mixer, DAW_UI_MIXER_PAN);
    const double norm = daw_param_to_norm(info(DAW_UI_MIXER_PAN), pv);
    CTUI_LOOK_CONTROL knob = {.kind = CTUI_LOOK_CTL_KNOB,
                              .value = (int)lround(norm * 1000),
                              .max = 1000,
                              .span = 500,
                              .flags = (mixer->mute ? CTUI_LOOK_CTL_OFF : 0) |
                                       (sel ? CTUI_LOOK_CTL_FOCUSED : 0)};

    if (!daw_screen_drawn_put(screen, comp, row0 + view->pan_row,
                              x + DAW_MIX_KNOB_COL, &knob, KNOB_COLS,
                              KNOB_ROWS)) {
      char bar[64];
      daw_ui_bar(bar, sizeof bar, norm, KNOB_COLS);
      daw_screen_put(screen, comp, row0 + view->pan_row + 1,
                     x + DAW_MIX_KNOB_COL, bar, &screen->accent);
    }

    char pan[16];
    daw_mix_pan_text(pv, pan, sizeof pan);
    daw_screen_put_mid(screen, comp, row0 + view->pan_text_row, x, pan, w,
                       sel && screen->mix_ctl == DAW_UI_MIXER_PAN ? &screen->sel
                                                                  : style);
  }

  /* the sends (d5b): the return's letter, a slider of its level; those
   * it can't reach left blank (a return's own and those before it, one
   * into a group it isn't inside) */
  for (int snd = 0; snd < view->n_sends; snd++) {
    const int row = row0 + view->send_row + snd;
    char out[160];

    if (snd == daw_return_order(screen->p, i) &&
        daw_mix_out_label(screen->p, i, out, sizeof out)) {
      /* a return's own row (no send to itself): where it goes */
      daw_screen_put_cut(screen, comp, row, x, out, w,
                         daw_track_up(screen->p, i) >= 0 ? style
                                                         : &screen->dim);
      continue;
    }

    if (!track || !daw_send_reaches(screen->p, i, snd)) {
      continue;
    }

    const int on = sel && screen->mix_ctl == DAW_SCREEN_MIX_SEND + snd;
    char letter[2] = {(char)('A' + snd), 0};
    daw_screen_put(screen, comp, row, x, letter,
                   on ? &screen->sel : &screen->dim);
    const double norm = daw_param_to_norm(
        &daw_ui_send_param, shown(screen, i, mixer, DAW_SCREEN_MIX_SEND + snd));
    CTUI_LOOK_CONTROL sl = {.kind = CTUI_LOOK_CTL_SLIDER,
                            .value = (int)lround(norm * 1000),
                            .max = 1000,
                            .flags = mixer->mute ? CTUI_LOOK_CTL_OFF : 0};

    if (!daw_screen_drawn_put(screen, comp, row, x + 1, &sl, w - 1, 1)) {
      char bar[64];
      daw_ui_bar(bar, sizeof bar, norm, w - 2);
      daw_screen_put(screen, comp, row, x + 2, bar,
                     mixer->send[snd] > 0 ? &screen->accent : &screen->dim);
    }
  }

  if (view->button_row >= 0 && track) {
    const int row = row0 + view->button_row;
    daw_screen_toggle(screen, comp, row, x + DAW_MIX_MUTE_COL, "M", mixer->mute,
                      mixer->mute ? &screen->accent : &screen->dim);
    daw_screen_toggle(screen, comp, row, x + DAW_MIX_SOLO_COL, "S", mixer->solo,
                      mixer->solo ? &screen->accent : &screen->dim);

    if (track->kind == DAW_TRACK_RETURN) {
      /* where its sends come from: before their faders, or after */
      daw_screen_put(screen, comp, row, x + DAW_MIX_ARM_COL,
                     track->chain.pre ? "Pre" : "Pst",
                     track->chain.pre ? &screen->accent : &screen->dim);
    }

    else if (track->kind != DAW_TRACK_GROUP) {
      daw_screen_toggle(screen, comp, row, x + DAW_MIX_ARM_COL, "●", track->arm,
                        track->arm ? &screen->warn : &screen->dim);
    }
  }

  /* what its fader's input is late by (d9c); the master's, the song's */
  if (view->lat_row >= 0) {
    const int64_t lat = strip_latency(screen, i);
    char ms[32];

    daw_screen_ms_text(screen, lat, ms, sizeof ms);
    if (lat > 0) {
      daw_screen_put_mid(screen, comp, row0 + view->lat_row, x, ms + 1, w,
                         &screen->dim);
    }
  }

  if (view->fader_h > 0) {
    const int row = row0 + view->fader_row;
    const int h = view->fader_h;
    const double norm =
        daw_param_to_norm(info(DAW_UI_MIXER_VOLUME),
                          shown(screen, i, mixer, DAW_UI_MIXER_VOLUME));
    CTUI_LOOK_CONTROL control = {.kind = CTUI_LOOK_CTL_SLIDER,
                                 .value = (int)lround(norm * 1000),
                                 .max = 1000,
                                 .flags = mixer->mute ? CTUI_LOOK_CTL_OFF : 0};

    if (!daw_screen_drawn_put(screen, comp, row, x + DAW_MIX_FADER_COL,
                              &control, 2, h)) {
      column(screen, comp, row, x + DAW_MIX_FADER_COL, h, 2, norm,
             mixer->mute ? &screen->dim : (sel ? &screen->sel : &screen->text));
    }

    /* armed, the meters show what comes in (Ableton's) */
    const DAW_METER the_meter =
        track && track->arm && track->input.source
            ? daw_engine_input_meter(screen->e, (size_t)i)
            : daw_engine_meter(screen->e, (size_t)i + 1);
    for (int ch = 0; ch < 2; ch++) {
      meter(screen, comp, row, x + DAW_MIX_METER_COL + ch, h, the_meter.rms[ch],
            &screen->holds[i + 1][ch]);
    }
  }

  const DAW_MIX_HOLD *hold = &screen->holds[i + 1][0];
  const DAW_MIX_HOLD *hr = &screen->holds[i + 1][1];

  if (view->peak_row >= 0) {
    const float top = hold->top > hr->top ? hold->top : hr->top;
    char peak_text[16];

    daw_mix_db_text((float)udsp_analyze_dbfs(top), peak_text, sizeof peak_text);
    daw_screen_put_mid(screen, comp, row0 + view->peak_row, x, peak_text, w,
                       top >= 1.0f ? &screen->warn : &screen->dim);
  }

  if (view->vol_row >= 0) {
    char vol[112];
    const int send = sel ? screen->mix_ctl - DAW_SCREEN_MIX_SEND : -1;

    if (sel && screen->typing && screen->typing_for == TYPE_MIXER) {
      snprintf(vol, sizeof vol, "%.96s▏", screen->text_in);
    }

    else if (send >= 0) {
      /* a send picked: its level here, after its letter */
      char db[16];
      daw_mix_db_text(shown(screen, i, mixer, DAW_SCREEN_MIX_SEND + send), db,
                      sizeof db);
      snprintf(vol, sizeof vol, "%c %s", 'A' + send, db);
    }

    else {
      daw_mix_db_text(shown(screen, i, mixer, DAW_UI_MIXER_VOLUME), vol,
                      sizeof vol);
    }

    daw_screen_put_mid(screen, comp, row0 + view->vol_row, x, vol, w,
                       sel ? &screen->sel : style);
  }
}

/* the strips' held peaks from the meters, once a frame (a strip's
 * track gone or another there: started over) */
static void hold(SCREEN *screen) {
  const long long now = daw_screen_now_ms();
  for (int k = 0; k < screen->mix.n; k++) {
    const int i = screen->mix.strip[k].track;
    const DAW_TRACK *track = i >= 0 ? screen->p->tracks[i] : NULL;
    const uint32_t id = track ? track->id : 0;
    const DAW_METER meter = track && track->arm && track->input.source
                                ? daw_engine_input_meter(screen->e, (size_t)i)
                                : daw_engine_meter(screen->e, (size_t)i + 1);

    for (int ch = 0; ch < 2; ch++) {
      DAW_MIX_HOLD *hold = &screen->holds[i + 1][ch];
      if (hold->id != id) {
        *hold = (DAW_MIX_HOLD){.id = id};
      }

      daw_mix_hold(hold, meter.peak[ch], now);
      /* a meter up or a hold to fall: frames on, stopped too */
      screen->live_drawn |= meter.peak[ch] > 1e-4f || hold->held > 1e-4f;
    }
  }
}

void daw_screen_mixer_view(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  const int x = daw_screen_left(screen);
  const int w = screen->tl_col + screen->tl_w - x;
  const int row0 = screen->lane_row;
  const int h = screen->sep_row - row0;

  daw_screen_put(screen, comp, screen->ruler_row, x + 1, "Mixer",
                 screen->pane == PANE_ARRANGE ? &screen->accent : &screen->dim);
  daw_screen_put(screen, comp, screen->ruler_row, x + 8, "Tab: the Arrangement",
                 &screen->dim);
  /* the latency (d9c): the song's, and whether monitoring skips it */
  int64_t any = strip_latency(screen, -1);

  for (size_t i = 0; !any && i < screen->p->n_tracks; i++) {
    any = strip_latency(screen, (int)i);
  }

  if (any || screen->p->reduced_latency) {
    char ms[32];
    char line[96];

    daw_screen_ms_text(screen, strip_latency(screen, -1), ms, sizeof ms);
    snprintf(line, sizeof line, "Latency%s%s", ms,
             screen->p->reduced_latency ? "· monitored tracks early" : "");
    const int room = w - 31 - DAW_MIX_STRIP_W - 5; /* the ◀ ▶ after it */

    if (room > 0) {
      daw_screen_put_cut(screen, comp, screen->ruler_row, x + 31, line, room,
                         &screen->dim);
    }
  }

  screen->mix.lat_wanted = any != 0;
  daw_mix_layout(&screen->mix, screen->p, w, h, screen->track);
  hold(screen);

  for (int k = 0; k < screen->mix.n; k++) {
    strip(screen, comp, k, row0, x);
  }

  /* more strips left or right of those shown */
  const DAW_MIX_VIEW *view = &screen->mix;
  const int shown = view->n - (view->n && view->strip[view->n - 1].track < 0);

  if (view->first > 0) {
    daw_screen_put(screen, comp, screen->ruler_row, x + w - DAW_MIX_STRIP_W - 4,
                   "◀", &screen->accent);
  }

  if (view->first + shown < view->n_all) {
    daw_screen_put(screen, comp, screen->ruler_row, x + w - DAW_MIX_STRIP_W - 2,
                   "▶", &screen->accent);
  }
}

/* --- keys and the mouse ------------------------------------------------- */

/* the strip with the keys: the selected track's, or the master's */
static int keyed(const SCREEN *screen) {
  return screen->mix_master || screen->p->n_tracks == 0 ? -1 : screen->track;
}

/* the track strip k strips from the selected one; past the last, the
 * master's */
static void walk(SCREEN *screen, int dir) {
  int tracks[DAW_MIX_STRIPS];
  const int count = daw_mix_tracks(screen->p, tracks, DAW_MIX_STRIPS - 1);
  int at = count; /* the master */

  for (int k = 0; k < count && !screen->mix_master; k++) {
    if (tracks[k] == screen->track) {
      at = k;
    }
  }

  at += dir;
  at = at < 0 ? 0 : (at > count ? count : at);
  screen->mix_master = at == count;

  if (at < count) {
    daw_screen_tracks_one(screen);
    daw_screen_select_track(screen, tracks[at]);
    screen->reveal = 1;
  }
}

/* whether the strip with the keys has control what: the volume, the
 * pan, a send to a return it reaches (daw_send_reaches; the master's
 * none) */
static int track_has(const SCREEN *screen, int i, int what) {
  const int send_idx = what - DAW_SCREEN_MIX_SEND;
  return send_idx < 0 || (i >= 0 && daw_send_reaches(screen->p, i, send_idx));
}

static int has_ctl(const SCREEN *screen, int what) {
  return track_has(screen, keyed(screen), what);
}

/* whether track's strip moves the others selected with it: it's one of
 * several (the master's never) */
static int grouped(const SCREEN *screen, int track) {
  if (track < 0 || !daw_screen_track_selected(screen, track)) {
    return 0;
  }

  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    if ((int)i != track && daw_screen_track_selected(screen, (int)i)) {
      return 1;
    }
  }

  return 0;
}

/* track's control what to `level`, and with it every other track selected by as
 * much (Ableton's: the strips selected move together; each its own offset,
 * where it can), from its value in from[] (the gesture's start; NULL: as
 * they are). One undo for them all */
static void move(SCREEN *screen, int track, int what, float level,
                 const float *from) {
  if (!grouped(screen, track)) {
    daw_screen_mixer_set(screen, mixer_of(screen, track), what, level);
    return;
  }

  const float delta =
      daw_param_clamp(info(what), level) -
      (from ? from[track] : value(mixer_of(screen, track), what));
  const uint64_t key =
      0x6d6f766500000000ull ^ ((uint64_t)what << 40) ^ (screen->gesture << 1);
  char label[96];

  label_of(what, label, sizeof label);
  daw_edit_begin(screen->h, label, key | 1);
  const size_t n_tracks = screen->p->n_tracks;
  unsigned char *moved = calloc(n_tracks ? n_tracks : 1, 1);

  for (size_t i = 0; moved && i < n_tracks; i++) {
    if (daw_screen_track_selected(screen, (int)i) &&
        track_has(screen, (int)i, what)) {
      DAW_MIXER *mixer = mixer_of(screen, (int)i);
      const float base = from ? from[i] : value(mixer, what);

      moved[i] = (unsigned char)change(screen, mixer, what,
                                       (int)i == track ? level : base + delta);
    }
  }

  daw_screen_done(screen);
  const int send_idx = what - DAW_SCREEN_MIX_SEND;

  for (size_t i = 0; moved && i < n_tracks; i++) {
    if (moved[i]) {
      daw_screen_mixer_live(screen, mixer_of(screen, (int)i),
                            send_idx >= 0 ? send_idx : DAW_SCREEN_LIVE_FADER);
    }
  }

  free(moved);
}

/* the picked control, back to the volume where the strip has no such */
static int ctl(SCREEN *screen) {
  if (!has_ctl(screen, screen->mix_ctl)) {
    screen->mix_ctl = DAW_UI_MIXER_VOLUME;
  }

  return screen->mix_ctl;
}

/* the picked control's lane the one its track shows (d5c), while the
 * automation's on */
static void show_ctl(SCREEN *screen) {
  const int i = keyed(screen);
  if (screen->auto_mode && i >= 0) {
    DAW_TRACK *track = screen->p->tracks[i];
    DAW_ENVELOPE *env =
        daw_env_get(track, DAW_AUTO_MIXER, 0, (uint32_t)ctl(screen));

    if (env) {
      daw_ui_env_show(track, env);
    }
  }
}

/* alt+↑ ↓: the control before / after (volume, pan, the sends) */
static void pick_ctl(SCREEN *screen, int dir) {
  const int last = DAW_SCREEN_MIX_SEND + DAW_SENDS - 1;
  int what = ctl(screen);

  do {
    what += dir;
  } while (what >= 0 && what <= last && !has_ctl(screen, what));

  if (what >= 0 && what <= last) {
    screen->mix_ctl = what;
  }

  screen->mix_held = 1;
  show_ctl(screen);
}

static void step(SCREEN *screen, int what, int dir, int fine, int big) {
  DAW_MIXER *mixer = mixer_of(screen, keyed(screen));
  float level = value(mixer, what);

  for (int count = 0; count < (big ? 10 : 1); count++) {
    level = daw_ui_step(info(what), level, dir, fine);
  }

  move(screen, keyed(screen), what, level, NULL);
  screen->gesture++; /* each press an undo of its own */
}

int daw_screen_mixer_key(SCREEN *screen,
                         const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  const int fine = (keypress->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (keypress->mods & CTUI_MOD_ALT) != 0;

  switch (keypress->type) {
  case CTUI_KEY_TAB:
    screen->mixer = 0;
    return 1;
  case CTUI_KEY_ESC:
    if (!screen->mix_held) {
      return 0;
    }

    screen->mix_held = 0; /* the control let go */
    return 1;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int dir = keypress->type == CTUI_KEY_LEFT ? -1 : 1;
    if (alt) {
      step(screen, DAW_UI_MIXER_PAN, dir, fine, 0);
    }

    else {
      walk(screen, dir);
    }

    return 1;
  }

  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    if (alt) {
      pick_ctl(screen, keypress->type == CTUI_KEY_UP
                           ? -1
                           : 1); /* up: towards the pan */
    }

    else {
      step(screen, ctl(screen), keypress->type == CTUI_KEY_UP ? 1 : -1, fine,
           0);
    }

    return 1;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    step(screen, ctl(screen), keypress->type == CTUI_KEY_PGUP ? 1 : -1, 0, 1);
    return 1;
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    walk(screen,
         keypress->type == CTUI_KEY_HOME ? -DAW_MIX_STRIPS : DAW_MIX_STRIPS);
    return 1;
  case CTUI_KEY_DELETE: {
    if (keypress->mods & CTUI_MOD_CTRL) {
      return 0; /* the Arrangement's: the tracks deleted */
    }

    /* back to its default: 0 dB, a send off (shift: the pan centred) */
    const int what = fine ? DAW_UI_MIXER_PAN : ctl(screen);
    daw_screen_mixer_set(screen, mixer_of(screen, keyed(screen)), what,
                         info(what)->def);
    screen->gesture++;

    return 1;
  }

  case CTUI_KEY_ENTER:
    /* type the picked control's value (Enter sets it: screen.c's typed) */
    ctl(screen);
    screen->typing = 1;
    screen->typing_for = TYPE_MIXER;
    screen->text_in[0] = '\0';
    return 1;
  default:
    break;
  }

  if (keypress->type == CTUI_KEY_CHAR && keypress->ch == 0x12 &&
      !(keypress->mods & CTUI_MOD_SHIFT) && screen->mix_master) {
    return 1; /* ctrl+R: the master isn't renamed */
  }

  if (screen->mix_master && keypress->type == CTUI_KEY_CHAR &&
      !keypress->mods && (keypress->ch == 'm' || keypress->ch == 's')) {
    return 1; /* the master has no mute or solo */
  }

  if (keypress->type == CTUI_KEY_CHAR && keypress->ch == 'P' &&
      !screen->keys_on) {
    daw_screen_mixer_pre(screen, keyed(screen));
    return 1;
  }

  return 0;
}

void daw_screen_mixer_pre(SCREEN *screen, int i) {
  if (daw_return_order(screen->p, i) < 0) {
    snprintf(screen->msg, sizeof screen->msg,
             "Pre / Post is a return track's.");
    return;
  }

  DAW_TRACK *track = screen->p->tracks[i];
  daw_screen_edit(screen,
                  track->chain.pre ? "Sends post fader" : "Sends pre fader");
  daw_edit_touch(screen->h, &track->chain.pre, sizeof track->chain.pre);
  track->chain.pre = !track->chain.pre;
  daw_screen_done(screen);
  daw_screen_reinstall(screen);
}

void daw_screen_mixer_typed(SCREEN *screen) {
  float value;
  const int what = ctl(screen);
  const DAW_PARAM_INFO *param_info = info(what);

  if (daw_param_parse(param_info, screen->text_in, &value)) {
    daw_screen_mixer_set(screen, mixer_of(screen, keyed(screen)), what, value);
    screen->gesture++;
    screen->typing = 0;
  }

  else {
    snprintf(screen->msg, sizeof screen->msg, "Not a %s: %.96s",
             param_info->name, screen->text_in);
  }
}

static void drag_begin(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                       int track, int what, int range_rows) {
  /* none when the terminal gives no pixel size */
  int cell_w = 0;
  int ch = 0;

  ctui_cell_px(&cell_w, &ch);
  screen->md.on = 1;
  screen->md.track = track;
  screen->md.what = what;
  screen->md.px = mouse->py >= 0;
  screen->md.y0 = screen->md.px ? mouse->py : mouse->row;
  screen->md.range = range_rows * (ch > 0 ? ch : 10);
  screen->md.range = what != DAW_UI_MIXER_VOLUME || screen->md.range < 40
                         ? DRAG_PX
                         : screen->md.range;
  screen->md.fine = (mouse->mods & CTUI_MOD_SHIFT) != 0;
  screen->md.norm0 =
      daw_param_to_norm(info(what), value(mixer_of(screen, track), what));
  /* the others selected: where each started, its offset kept */
  free(screen->md.from);
  screen->md.from = NULL;

  if (grouped(screen, track)) {
    screen->md.from = malloc(screen->p->n_tracks * sizeof *screen->md.from);
    for (size_t i = 0; screen->md.from && i < screen->p->n_tracks; i++) {
      screen->md.from[i] = value(mixer_of(screen, (int)i), what);
    }
  }

  screen->gesture++;
  ctui_pointer_shape("ns-resize");
}

int daw_screen_mixer_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse) {
  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
    int cell_w = 0;
    int ch = 0;
    ctui_cell_px(&cell_w, &ch);
    const int dy = screen->md.px && mouse->py >= 0
                       ? mouse->py - screen->md.y0
                       : (mouse->row - screen->md.y0) * (ch > 0 ? ch : 10);

    if (screen->md.track < (int)screen->p->n_tracks) {
      move(screen, screen->md.track, screen->md.what,
           daw_ui_drag(info(screen->md.what), screen->md.norm0, dy,
                       screen->md.range, screen->md.fine),
           screen->md.from);
    }

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
    screen->md.on = 0;
    free(screen->md.from);
    screen->md.from = NULL;
    screen->gesture++;
    ctui_pointer_shape("default");
  }

  return 1;
}

/* a strip's track the selected one; keep: what's selected stays if it's
 * among it (a right click's menu acts on them all) */
static void pick(SCREEN *screen, int track, int keep) {
  screen->mix_master = track < 0;
  if (track >= 0 && keep) {
    daw_screen_track_cursor(screen, track);
  }

  else if (track >= 0) {
    daw_screen_tracks_one(screen);
    daw_screen_select_track(screen, track);
  }

  screen->pane = PANE_ARRANGE;
}

int daw_screen_mixer_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                           int row, int col) {
  const DAW_MIX_HIT hit =
      daw_mix_hit(&screen->mix, screen->p, row - screen->lane_row,
                  col - daw_screen_left(screen));
  const int wheel = mouse->action == CTUI_MOUSE_SCROLL_UP ||
                    mouse->action == CTUI_MOUSE_SCROLL_DOWN;

  if (mouse->action == CTUI_MOUSE_SCROLL) {
    /* sideways (a tilt): the strips along, as the wheel off a control */
    screen->mix.first += daw_screen_wheel_x(screen, mouse, 1);
    screen->mix.first = screen->mix.first < 0 ? 0 : screen->mix.first;
    return 1;
  }

  if (wheel) {
    const int dir = mouse->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;
    const int what = hit.kind == DAW_MIX_HIT_PAN ? DAW_UI_MIXER_PAN
                     : hit.kind == DAW_MIX_HIT_SEND
                         ? DAW_SCREEN_MIX_SEND + hit.send
                         : DAW_UI_MIXER_VOLUME;

    if ((hit.kind == DAW_MIX_HIT_FADER || hit.kind == DAW_MIX_HIT_PAN ||
         hit.kind == DAW_MIX_HIT_SEND) &&
        screen->mix_held && hit.track == keyed(screen) && what == ctl(screen)) {
      /* only the control held (a click): passing over the others the
       * strips scroll on */
      DAW_MIXER *mixer = mixer_of(screen, hit.track);
      move(screen, hit.track, what,
           daw_ui_step(info(what), value(mixer, what), dir,
                       (mouse->mods & CTUI_MOD_SHIFT) != 0),
           NULL);
      screen->gesture++;
    }

    else {
      /* elsewhere the strips scroll */
      screen->mix.first -= dir;
      screen->mix.first = screen->mix.first < 0 ? 0 : screen->mix.first;
    }

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_PRESS && mouse->button == 2) {
    /* a strip's track's menu (the Arrangement's header's), else tracks */
    if (hit.kind != DAW_MIX_HIT_NONE && hit.track >= 0) {
      pick(screen, hit.track, 1);
      daw_screen_track_menu(screen, mouse->row, mouse->col);
    }

    else {
      daw_screen_tracks_menu(screen, mouse->row, mouse->col);
    }

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_PRESS && mouse->button == 0) {
    /* held while pressed on one, else let go */
    screen->mix_held = hit.kind == DAW_MIX_HIT_FADER ||
                       hit.kind == DAW_MIX_HIT_PAN ||
                       hit.kind == DAW_MIX_HIT_SEND;
  }

  if (mouse->action != CTUI_MOUSE_PRESS || mouse->button != 0 ||
      hit.kind == DAW_MIX_HIT_NONE) {
    return mouse->action == CTUI_MOUSE_PRESS;
  }

  if (hit.track >= 0 &&
      (hit.kind == DAW_MIX_HIT_NAME || hit.kind == DAW_MIX_HIT_STRIP) &&
      (mouse->mods & (CTUI_MOD_CTRL | CTUI_MOD_SHIFT | CTUI_MOD_ALT))) {
    /* ctrl one by one, alt (shift) the run: the Arrangement's headers' */
    screen->mix_master = 0;
    screen->pane = PANE_ARRANGE;

    if (mouse->mods & CTUI_MOD_CTRL) {
      daw_screen_track_pick(screen, hit.track);
    }

    else {
      daw_screen_track_extend(screen, hit.track);
    }

    return 1;
  }

  /* a fader, pan or send of one of several selected: they all move */
  const int control = hit.kind == DAW_MIX_HIT_FADER ||
                      hit.kind == DAW_MIX_HIT_PAN ||
                      hit.kind == DAW_MIX_HIT_SEND;
  pick(screen, hit.track, control && grouped(screen, hit.track));
  DAW_TRACK *track = hit.track >= 0 ? screen->p->tracks[hit.track] : NULL;

  switch (hit.kind) {
  case DAW_MIX_HIT_FOLD:
    track->folded = !track->folded; /* the view's: no undo step */
    break;
  case DAW_MIX_HIT_MUTE:
    daw_screen_mute(screen, &track->chain.mixer, 0);
    break;
  case DAW_MIX_HIT_SOLO:
    daw_screen_mute(screen, &track->chain.mixer, 1);
    break;
  case DAW_MIX_HIT_ARM:
    daw_screen_arm(screen, hit.track, (mouse->mods & CTUI_MOD_CTRL) != 0);
    break;
  case DAW_MIX_HIT_FADER:
    screen->mix_ctl = DAW_UI_MIXER_VOLUME;
    drag_begin(screen, mouse, hit.track, DAW_UI_MIXER_VOLUME,
               screen->mix.fader_h);
    break;
  case DAW_MIX_HIT_PAN:
    screen->mix_ctl = DAW_UI_MIXER_PAN;
    drag_begin(screen, mouse, hit.track, DAW_UI_MIXER_PAN, 0);
    break;
  case DAW_MIX_HIT_SEND:
    screen->mix_ctl = DAW_SCREEN_MIX_SEND + hit.send;
    drag_begin(screen, mouse, hit.track, screen->mix_ctl, 0);
    break;
  case DAW_MIX_HIT_PRE:
    daw_screen_mixer_pre(screen, hit.track);
    break;
  case DAW_MIX_HIT_PEAK:
  case DAW_MIX_HIT_METER:
    for (int ch = 0; ch < 2; ch++) {
      screen->holds[hit.track + 1][ch].top =
          0.0f; /* Ableton's: a click resets */
    }

    break;
  default:
    break;
  }

  show_ctl(screen);
  return 1;
}
