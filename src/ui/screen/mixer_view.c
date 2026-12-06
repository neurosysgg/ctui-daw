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
static DAW_MIXER *mixer_of(SCREEN *s, int track) {
  return track < 0 ? &s->p->master.mixer : &s->p->tracks[track]->chain.mixer;
}

static float value(const DAW_MIXER *m, int what) {
  return what >= DAW_SCREEN_MIX_SEND
             ? daw_ui_gain_db(m->send[what - DAW_SCREEN_MIX_SEND])
         : what == DAW_UI_MIXER_VOLUME ? daw_ui_gain_db(m->volume)
                                       : m->pan;
}

/* what strip i shows of control what: its lane's value at the playhead
 * while it has one on (d5c), else the mixer's */
static float shown(const SCREEN *s, int i, const DAW_MIXER *m, int what) {
  return daw_screen_auto_value(s, i >= 0 ? s->p->tracks[i] : NULL,
                               DAW_AUTO_MIXER, 0, (uint32_t)what,
                               value(m, what));
}

/* m's control what to v (clamped), inside the edit begun; 0 if it was
 * that already */
static int change(SCREEN *s, DAW_MIXER *m, int what, float v) {
  v = daw_param_clamp(info(what), v);
  if (v == value(m, what)) {
    return 0;
  }
  daw_edit_touch(s->h, m, sizeof *m);
  const int k = what - DAW_SCREEN_MIX_SEND;
  if (k >= 0) {
    m->send[k] = daw_ui_db_gain(v);
  } else if (what == DAW_UI_MIXER_VOLUME) {
    m->volume = daw_ui_db_gain(v);
  } else {
    m->pan = v;
  }
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    if (m == &s->p->tracks[i]->chain.mixer) {
      /* moved by hand (d5c): recorded into its lane, or it overridden */
      daw_screen_auto_moved(s, s->p->tracks[i], DAW_AUTO_MIXER, 0,
                            (uint32_t)what, v);
    }
  }
  return 1;
}

static void label_of(int what, char *label, size_t cap) {
  snprintf(label, cap, "Change %s", info(what)->name);
}

void daw_screen_mixer_set(SCREEN *s, DAW_MIXER *m, int what, float v) {
  if (daw_param_clamp(info(what), v) == value(m, what)) {
    return;
  }
  /* the same control moved in one gesture: one undo */
  const uint64_t key = ((uint64_t)(uintptr_t)m * 0x9e3779b97f4a7c15u) ^
                       ((uint64_t)what << 48) ^ (s->gesture << 1);
  char label[96];
  label_of(what, label, sizeof label);
  daw_edit_begin(s->h, label, key | 1);
  change(s, m, what, v);
  daw_screen_done(s);
  const int k = what - DAW_SCREEN_MIX_SEND;
  daw_screen_mixer_live(s, m, k >= 0 ? k : DAW_SCREEN_LIVE_FADER);
}

void daw_screen_mixer_live(SCREEN *s, DAW_MIXER *m, int k) {
  uint32_t id = UINT32_MAX;
  if (m == &s->p->master.mixer) {
    id = 0;
  }
  for (size_t i = 0; id == UINT32_MAX && i < s->p->n_tracks; i++) {
    if (m == &s->p->tracks[i]->chain.mixer) {
      id = s->p->tracks[i]->id;
    }
  }
  size_t at;
  const DAW_DEVICE *rack =
      id == UINT32_MAX ? daw_project_chain_rack(s->p, m, &at) : NULL;
  int ok;
  if (rack) {
    ok = k >= 0 ? daw_engine_chain_send(s->e, rack->id, (uint32_t)at,
                                        (uint32_t)k, m->send[k])
                : daw_engine_chain(s->e, rack->id, (uint32_t)at, m);
  } else if (id == UINT32_MAX || (id == 0 && k == DAW_SCREEN_LIVE_HEARD)) {
    ok = 0; /* the master's mute: none to take */
  } else if (k == DAW_SCREEN_LIVE_HEARD) {
    ok = daw_engine_track(s->e, id, m->mute, m->solo);
  } else if (k >= 0) {
    ok = daw_engine_send(s->e, id, (uint32_t)k, m->send[k]);
  } else {
    ok = daw_engine_mixer(s->e, id, m->volume, m->pan);
  }
  if (!ok) {
    daw_screen_reinstall(s); /* a full ring: the model's way */
  }
}

/* --- drawing ------------------------------------------------------------ */

static double level(float x) {
  const double db = udsp_analyze_dbfs(x);
  return db <= -60.0 ? 0.0 : (db >= 0.0 ? 1.0 : (db + 60.0) / 60.0);
}

/* rows cells of eighths from the bottom, norm of them full */
static void column(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col, int rows,
                   int cols, double norm, const CTUI_CELL *st) {
  static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄",
                                      "▅", "▆", "▇", "█"};
  const int eighths = (int)lround(norm * rows * 8);
  for (int r = 0; r < rows; r++) {
    const int e = eighths - (rows - 1 - r) * 8;
    daw_screen_fill(s, c, row + r, col, cols,
                    LOWER[e < 0 ? 0 : (e > 8 ? 8 : e)], st);
  }
}

/* a channel's meter: RMS lit, the held peak, clipped */
static void meter(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col, int rows,
                  float rms, const DAW_MIX_HOLD *h) {
  const int clip = daw_mix_clipped(h);
  CTUI_LOOK_CONTROL ctl = {.kind = CTUI_LOOK_CTL_METER,
                           .value = (int)(level(rms) * 1000),
                           .max = 1000,
                           .span = (int)(level(h->held) * 1000),
                           .flags = CTUI_LOOK_CTL_ZONED |
                                    (clip ? CTUI_LOOK_CTL_CHECKED : 0)};
  if (!daw_screen_drawn_put(s, c, row, col, &ctl, 1, rows)) {
    column(s, c, row, col, rows, 1, level(rms), clip ? &s->warn : &s->accent);
  }
}

/* track i's latency (-1 the master's: the song's), the plan's figure */
static int64_t strip_latency(SCREEN *s, int i) {
  const DAW_PLAN *pl = daw_engine_plan(s->e);
  if (!pl) {
    return 0;
  }
  return i < 0 ? daw_plan_latency(pl)
               : daw_plan_track_latency(pl, s->p->tracks[i]->id);
}

static void strip(SCREEN *s, CTUI_COMPOSITOR *c, int k, int row0, int col0) {
  const DAW_MIX_VIEW *v = &s->mix;
  const DAW_MIX_STRIP *sp = &v->strip[k];
  const int i = sp->track, x = col0 + sp->col, w = DAW_MIX_STRIP_W - 1;
  const DAW_TRACK *t = i >= 0 ? s->p->tracks[i] : NULL;
  const DAW_MIXER *m = mixer_of(s, i);
  const int sel = s->pane == PANE_ARRANGE &&
                  (t ? !s->mix_master && i == s->track : s->mix_master);
  /* lit: the tracks selected (ctrl+click, alt+click: the Arrangement's) */
  const int picked = t ? daw_screen_track_selected(s, i) : s->mix_master;
  const CTUI_CELL *st = m->mute ? &s->dim : &s->text;
  for (int r = 0; r < v->h; r++) {
    daw_screen_put(s, c, row0 + r, x + w, "│", &s->frame);
  }
  /* the name on the track's colour (the master's: the frame's) */
  if (v->name_row >= 0) {
    CTUI_CELL head = picked ? s->sel : s->frame;
    if (t && s->look_on) {
      unsigned char BLACK[3];
      daw_ui_pal((const unsigned char[3]){0x10, 0x10, 0x14}, BLACK);
      unsigned char WHITE[3];
      daw_ui_pal((const unsigned char[3]){0xf4, 0xf4, 0xf4}, WHITE);
      unsigned char lit[3];
      daw_screen_mix(lit, daw_screen_track_rgb(s, i), WHITE, 55);
      head = daw_screen_rgb(BLACK, picked ? lit : daw_screen_track_rgb(s, i),
                            picked ? CTUI_ATTR_BOLD : 0);
    } else if (t) {
      head = (CTUI_CELL){.fg = CTUI_COLOR_BLACK,
                         .bg = picked ? CTUI_COLOR_WHITE
                                      : daw_screen_track_ansi(s, i)};
    }
    char label[160], name[176];
    daw_mix_label(s->p, i, label, sizeof label);
    snprintf(name, sizeof name, "%s%s%s",
             t && t->kind == DAW_TRACK_GROUP ? (t->folded ? "▸ " : "▾ ") : "",
             t && t->frozen ? "❄ " : "", label);
    daw_screen_fill(s, c, row0 + v->name_row, x, w, " ", &head);
    daw_screen_put_cut(s, c, row0 + v->name_row, x, name, w, &head);
  }
  if (v->pan_row >= 0) {
    const float pv = shown(s, i, m, DAW_UI_MIXER_PAN);
    const double norm = daw_param_to_norm(info(DAW_UI_MIXER_PAN), pv);
    CTUI_LOOK_CONTROL knob = {.kind = CTUI_LOOK_CTL_KNOB,
                              .value = (int)lround(norm * 1000),
                              .max = 1000,
                              .span = 500,
                              .flags = (m->mute ? CTUI_LOOK_CTL_OFF : 0) |
                                       (sel ? CTUI_LOOK_CTL_FOCUSED : 0)};
    if (!daw_screen_drawn_put(s, c, row0 + v->pan_row, x + DAW_MIX_KNOB_COL,
                              &knob, KNOB_COLS, KNOB_ROWS)) {
      char bar[64];
      daw_ui_bar(bar, sizeof bar, norm, KNOB_COLS);
      daw_screen_put(s, c, row0 + v->pan_row + 1, x + DAW_MIX_KNOB_COL, bar,
                     &s->accent);
    }
    char pan[16];
    daw_mix_pan_text(pv, pan, sizeof pan);
    daw_screen_put_mid(s, c, row0 + v->pan_text_row, x, pan, w,
                       sel && s->mix_ctl == DAW_UI_MIXER_PAN ? &s->sel : st);
  }
  /* the sends (d5b): the return's letter, a slider of its level; those
   * it can't reach left blank (a return's own and those before it, one
   * into a group it isn't inside) */
  for (int snd = 0; snd < v->n_sends; snd++) {
    const int r = row0 + v->send_row + snd;
    char out[160];
    if (snd == daw_return_order(s->p, i) &&
        daw_mix_out_label(s->p, i, out, sizeof out)) {
      /* a return's own row (no send to itself): where it goes */
      daw_screen_put_cut(s, c, r, x, out, w,
                         daw_track_up(s->p, i) >= 0 ? st : &s->dim);
      continue;
    }
    if (!t || !daw_send_reaches(s->p, i, snd)) {
      continue;
    }
    const int on = sel && s->mix_ctl == DAW_SCREEN_MIX_SEND + snd;
    char letter[2] = {(char)('A' + snd), 0};
    daw_screen_put(s, c, r, x, letter, on ? &s->sel : &s->dim);
    const double norm = daw_param_to_norm(
        &daw_ui_send_param, shown(s, i, m, DAW_SCREEN_MIX_SEND + snd));
    CTUI_LOOK_CONTROL sl = {.kind = CTUI_LOOK_CTL_SLIDER,
                            .value = (int)lround(norm * 1000),
                            .max = 1000,
                            .flags = m->mute ? CTUI_LOOK_CTL_OFF : 0};
    if (!daw_screen_drawn_put(s, c, r, x + 1, &sl, w - 1, 1)) {
      char bar[64];
      daw_ui_bar(bar, sizeof bar, norm, w - 2);
      daw_screen_put(s, c, r, x + 2, bar,
                     m->send[snd] > 0 ? &s->accent : &s->dim);
    }
  }
  if (v->button_row >= 0 && t) {
    const int r = row0 + v->button_row;
    daw_screen_toggle(s, c, r, x + DAW_MIX_MUTE_COL, "M", m->mute,
                      m->mute ? &s->accent : &s->dim);
    daw_screen_toggle(s, c, r, x + DAW_MIX_SOLO_COL, "S", m->solo,
                      m->solo ? &s->accent : &s->dim);
    if (t->kind == DAW_TRACK_RETURN) {
      /* where its sends come from: before their faders, or after */
      daw_screen_put(s, c, r, x + DAW_MIX_ARM_COL, t->chain.pre ? "Pre" : "Pst",
                     t->chain.pre ? &s->accent : &s->dim);
    } else if (t->kind != DAW_TRACK_GROUP) {
      daw_screen_toggle(s, c, r, x + DAW_MIX_ARM_COL, "●", t->arm,
                        t->arm ? &s->warn : &s->dim);
    }
  }
  /* what its fader's input is late by (d9c); the master's, the song's */
  if (v->lat_row >= 0) {
    const int64_t lat = strip_latency(s, i);
    char ms[32];
    daw_screen_ms_text(s, lat, ms, sizeof ms);
    if (lat > 0) {
      daw_screen_put_mid(s, c, row0 + v->lat_row, x, ms + 1, w, &s->dim);
    }
  }
  if (v->fader_h > 0) {
    const int r = row0 + v->fader_row, h = v->fader_h;
    const double norm = daw_param_to_norm(info(DAW_UI_MIXER_VOLUME),
                                          shown(s, i, m, DAW_UI_MIXER_VOLUME));
    CTUI_LOOK_CONTROL ctl = {.kind = CTUI_LOOK_CTL_SLIDER,
                             .value = (int)lround(norm * 1000),
                             .max = 1000,
                             .flags = m->mute ? CTUI_LOOK_CTL_OFF : 0};
    if (!daw_screen_drawn_put(s, c, r, x + DAW_MIX_FADER_COL, &ctl, 2, h)) {
      column(s, c, r, x + DAW_MIX_FADER_COL, h, 2, norm,
             m->mute ? &s->dim : (sel ? &s->sel : &s->text));
    }
    /* armed, the meters show what comes in (Ableton's) */
    const DAW_METER mt = t && t->arm && t->input.source
                             ? daw_engine_input_meter(s->e, (size_t)i)
                             : daw_engine_meter(s->e, (size_t)i + 1);
    for (int ch = 0; ch < 2; ch++) {
      meter(s, c, r, x + DAW_MIX_METER_COL + ch, h, mt.rms[ch],
            &s->holds[i + 1][ch]);
    }
  }
  const DAW_MIX_HOLD *hl = &s->holds[i + 1][0], *hr = &s->holds[i + 1][1];
  if (v->peak_row >= 0) {
    const float top = hl->top > hr->top ? hl->top : hr->top;
    char pk[16];
    daw_mix_db_text((float)udsp_analyze_dbfs(top), pk, sizeof pk);
    daw_screen_put_mid(s, c, row0 + v->peak_row, x, pk, w,
                       top >= 1.0f ? &s->warn : &s->dim);
  }
  if (v->vol_row >= 0) {
    char vol[112];
    const int send = sel ? s->mix_ctl - DAW_SCREEN_MIX_SEND : -1;
    if (sel && s->typing && s->typing_for == TYPE_MIXER) {
      snprintf(vol, sizeof vol, "%.96s▏", s->text_in);
    } else if (send >= 0) {
      /* a send picked: its level here, after its letter */
      char db[16];
      daw_mix_db_text(shown(s, i, m, DAW_SCREEN_MIX_SEND + send), db,
                      sizeof db);
      snprintf(vol, sizeof vol, "%c %s", 'A' + send, db);
    } else {
      daw_mix_db_text(shown(s, i, m, DAW_UI_MIXER_VOLUME), vol, sizeof vol);
    }
    daw_screen_put_mid(s, c, row0 + v->vol_row, x, vol, w, sel ? &s->sel : st);
  }
}

/* the strips' held peaks from the meters, once a frame (a strip's
 * track gone or another there: started over) */
static void hold(SCREEN *s) {
  const long long now = daw_screen_now_ms();
  for (int k = 0; k < s->mix.n; k++) {
    const int i = s->mix.strip[k].track;
    const DAW_TRACK *t = i >= 0 ? s->p->tracks[i] : NULL;
    const uint32_t id = t ? t->id : 0;
    const DAW_METER mt = t && t->arm && t->input.source
                             ? daw_engine_input_meter(s->e, (size_t)i)
                             : daw_engine_meter(s->e, (size_t)i + 1);
    for (int ch = 0; ch < 2; ch++) {
      DAW_MIX_HOLD *h = &s->holds[i + 1][ch];
      if (h->id != id) {
        *h = (DAW_MIX_HOLD){.id = id};
      }
      daw_mix_hold(h, mt.peak[ch], now);
      /* a meter up or a hold to fall: frames on, stopped too */
      s->live_drawn |= mt.peak[ch] > 1e-4f || h->held > 1e-4f;
    }
  }
}

void daw_screen_mixer_view(SCREEN *s, CTUI_COMPOSITOR *c) {
  const int x = daw_screen_left(s), w = s->tl_col + s->tl_w - x;
  const int row0 = s->lane_row, h = s->sep_row - row0;
  daw_screen_put(s, c, s->ruler_row, x + 1, "Mixer",
                 s->pane == PANE_ARRANGE ? &s->accent : &s->dim);
  daw_screen_put(s, c, s->ruler_row, x + 8, "Tab: the Arrangement", &s->dim);
  /* the latency (d9c): the song's, and whether monitoring skips it */
  int64_t any = strip_latency(s, -1);
  for (size_t i = 0; !any && i < s->p->n_tracks; i++) {
    any = strip_latency(s, (int)i);
  }
  if (any || s->p->reduced_latency) {
    char ms[32], line[96];
    daw_screen_ms_text(s, strip_latency(s, -1), ms, sizeof ms);
    snprintf(line, sizeof line, "Latency%s%s", ms,
             s->p->reduced_latency ? "· monitored tracks early" : "");
    const int room = w - 31 - DAW_MIX_STRIP_W - 5; /* the ◀ ▶ after it */
    if (room > 0) {
      daw_screen_put_cut(s, c, s->ruler_row, x + 31, line, room, &s->dim);
    }
  }
  s->mix.lat_wanted = any != 0;
  daw_mix_layout(&s->mix, s->p, w, h, s->track);
  hold(s);
  for (int k = 0; k < s->mix.n; k++) {
    strip(s, c, k, row0, x);
  }
  /* more strips left or right of those shown */
  const DAW_MIX_VIEW *v = &s->mix;
  const int shown = v->n - (v->n && v->strip[v->n - 1].track < 0);
  if (v->first > 0) {
    daw_screen_put(s, c, s->ruler_row, x + w - DAW_MIX_STRIP_W - 4, "◀",
                   &s->accent);
  }
  if (v->first + shown < v->n_all) {
    daw_screen_put(s, c, s->ruler_row, x + w - DAW_MIX_STRIP_W - 2, "▶",
                   &s->accent);
  }
}

/* --- keys and the mouse ------------------------------------------------- */

/* the strip with the keys: the selected track's, or the master's */
static int keyed(const SCREEN *s) {
  return s->mix_master || s->p->n_tracks == 0 ? -1 : s->track;
}

/* the track strip k strips from the selected one; past the last, the
 * master's */
static void walk(SCREEN *s, int dir) {
  int tracks[DAW_MIX_STRIPS];
  const int n = daw_mix_tracks(s->p, tracks, DAW_MIX_STRIPS - 1);
  int at = n; /* the master */
  for (int k = 0; k < n && !s->mix_master; k++) {
    if (tracks[k] == s->track) {
      at = k;
    }
  }
  at += dir;
  at = at < 0 ? 0 : (at > n ? n : at);
  s->mix_master = at == n;
  if (at < n) {
    daw_screen_tracks_one(s);
    daw_screen_select_track(s, tracks[at]);
    s->reveal = 1;
  }
}

/* whether the strip with the keys has control what: the volume, the
 * pan, a send to a return it reaches (daw_send_reaches; the master's
 * none) */
static int track_has(const SCREEN *s, int i, int what) {
  const int k = what - DAW_SCREEN_MIX_SEND;
  return k < 0 || (i >= 0 && daw_send_reaches(s->p, i, k));
}

static int has_ctl(const SCREEN *s, int what) {
  return track_has(s, keyed(s), what);
}

/* whether track's strip moves the others selected with it: it's one of
 * several (the master's never) */
static int grouped(const SCREEN *s, int track) {
  if (track < 0 || !daw_screen_track_selected(s, track)) {
    return 0;
  }
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    if ((int)i != track && daw_screen_track_selected(s, (int)i)) {
      return 1;
    }
  }
  return 0;
}

/* track's control what to v, and with it every other track selected by as
 * much (Ableton's: the strips selected move together; each its own offset,
 * where it can), from its value in from[] (the gesture's start; NULL: as
 * they are). One undo for them all */
static void move(SCREEN *s, int track, int what, float v, const float *from) {
  if (!grouped(s, track)) {
    daw_screen_mixer_set(s, mixer_of(s, track), what, v);
    return;
  }
  const float delta = daw_param_clamp(info(what), v) -
                      (from ? from[track] : value(mixer_of(s, track), what));
  const uint64_t key =
      0x6d6f766500000000ull ^ ((uint64_t)what << 40) ^ (s->gesture << 1);
  char label[96];
  label_of(what, label, sizeof label);
  daw_edit_begin(s->h, label, key | 1);
  const size_t n = s->p->n_tracks;
  unsigned char *moved = calloc(n ? n : 1, 1);
  for (size_t i = 0; moved && i < n; i++) {
    if (daw_screen_track_selected(s, (int)i) && track_has(s, (int)i, what)) {
      DAW_MIXER *m = mixer_of(s, (int)i);
      const float base = from ? from[i] : value(m, what);
      moved[i] =
          (unsigned char)change(s, m, what, (int)i == track ? v : base + delta);
    }
  }
  daw_screen_done(s);
  const int k = what - DAW_SCREEN_MIX_SEND;
  for (size_t i = 0; moved && i < n; i++) {
    if (moved[i]) {
      daw_screen_mixer_live(s, mixer_of(s, (int)i),
                            k >= 0 ? k : DAW_SCREEN_LIVE_FADER);
    }
  }
  free(moved);
}

/* the picked control, back to the volume where the strip has no such */
static int ctl(SCREEN *s) {
  if (!has_ctl(s, s->mix_ctl)) {
    s->mix_ctl = DAW_UI_MIXER_VOLUME;
  }
  return s->mix_ctl;
}

/* the picked control's lane the one its track shows (d5c), while the
 * automation's on */
static void show_ctl(SCREEN *s) {
  const int i = keyed(s);
  if (s->auto_mode && i >= 0) {
    DAW_TRACK *t = s->p->tracks[i];
    DAW_ENVELOPE *e = daw_env_get(t, DAW_AUTO_MIXER, 0, (uint32_t)ctl(s));
    if (e) {
      daw_ui_env_show(t, e);
    }
  }
}

/* alt+↑ ↓: the control before / after (volume, pan, the sends) */
static void pick_ctl(SCREEN *s, int dir) {
  const int last = DAW_SCREEN_MIX_SEND + DAW_SENDS - 1;
  int what = ctl(s);
  do {
    what += dir;
  } while (what >= 0 && what <= last && !has_ctl(s, what));
  if (what >= 0 && what <= last) {
    s->mix_ctl = what;
  }
  s->mix_held = 1;
  show_ctl(s);
}

static void step(SCREEN *s, int what, int dir, int fine, int big) {
  DAW_MIXER *m = mixer_of(s, keyed(s));
  float v = value(m, what);
  for (int n = 0; n < (big ? 10 : 1); n++) {
    v = daw_ui_step(info(what), v, dir, fine);
  }
  move(s, keyed(s), what, v, NULL);
  s->gesture++; /* each press an undo of its own */
}

int daw_screen_mixer_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  const int fine = (k->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (k->mods & CTUI_MOD_ALT) != 0;
  switch (k->type) {
  case CTUI_KEY_TAB:
    s->mixer = 0;
    return 1;
  case CTUI_KEY_ESC:
    if (!s->mix_held) {
      return 0;
    }
    s->mix_held = 0; /* the control let go */
    return 1;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int dir = k->type == CTUI_KEY_LEFT ? -1 : 1;
    if (alt) {
      step(s, DAW_UI_MIXER_PAN, dir, fine, 0);
    } else {
      walk(s, dir);
    }
    return 1;
  }
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    if (alt) {
      pick_ctl(s, k->type == CTUI_KEY_UP ? -1 : 1); /* up: towards the pan */
    } else {
      step(s, ctl(s), k->type == CTUI_KEY_UP ? 1 : -1, fine, 0);
    }
    return 1;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    step(s, ctl(s), k->type == CTUI_KEY_PGUP ? 1 : -1, 0, 1);
    return 1;
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    walk(s, k->type == CTUI_KEY_HOME ? -DAW_MIX_STRIPS : DAW_MIX_STRIPS);
    return 1;
  case CTUI_KEY_DELETE: {
    if (k->mods & CTUI_MOD_CTRL) {
      return 0; /* the Arrangement's: the tracks deleted */
    }
    /* back to its default: 0 dB, a send off (shift: the pan centred) */
    const int what = fine ? DAW_UI_MIXER_PAN : ctl(s);
    daw_screen_mixer_set(s, mixer_of(s, keyed(s)), what, info(what)->def);
    s->gesture++;
    return 1;
  }
  case CTUI_KEY_ENTER:
    /* type the picked control's value (Enter sets it: screen.c's typed) */
    ctl(s);
    s->typing = 1;
    s->typing_for = TYPE_MIXER;
    s->text_in[0] = '\0';
    return 1;
  default:
    break;
  }
  if (k->type == CTUI_KEY_CHAR && k->ch == 0x12 &&
      !(k->mods & CTUI_MOD_SHIFT) && s->mix_master) {
    return 1; /* ctrl+R: the master isn't renamed */
  }
  if (s->mix_master && k->type == CTUI_KEY_CHAR && !k->mods &&
      (k->ch == 'm' || k->ch == 's')) {
    return 1; /* the master has no mute or solo */
  }
  if (k->type == CTUI_KEY_CHAR && k->ch == 'P' && !s->keys_on) {
    daw_screen_mixer_pre(s, keyed(s));
    return 1;
  }
  return 0;
}

void daw_screen_mixer_pre(SCREEN *s, int i) {
  if (daw_return_order(s->p, i) < 0) {
    snprintf(s->msg, sizeof s->msg, "Pre / Post is a return track's.");
    return;
  }
  DAW_TRACK *t = s->p->tracks[i];
  daw_screen_edit(s, t->chain.pre ? "Sends post fader" : "Sends pre fader");
  daw_edit_touch(s->h, &t->chain.pre, sizeof t->chain.pre);
  t->chain.pre = !t->chain.pre;
  daw_screen_done(s);
  daw_screen_reinstall(s);
}

void daw_screen_mixer_typed(SCREEN *s) {
  float v;
  const int what = ctl(s);
  const DAW_PARAM_INFO *pi = info(what);
  if (daw_param_parse(pi, s->text_in, &v)) {
    daw_screen_mixer_set(s, mixer_of(s, keyed(s)), what, v);
    s->gesture++;
    s->typing = 0;
  } else {
    snprintf(s->msg, sizeof s->msg, "Not a %s: %.96s", pi->name, s->text_in);
  }
}

static void drag_begin(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int track,
                       int what, int range_rows) {
  int cw = 0, ch = 0; /* none when the terminal gives no pixel size */
  ctui_cell_px(&cw, &ch);
  s->md.on = 1;
  s->md.track = track;
  s->md.what = what;
  s->md.px = m->py >= 0;
  s->md.y0 = s->md.px ? m->py : m->row;
  s->md.range = range_rows * (ch > 0 ? ch : 10);
  s->md.range =
      what != DAW_UI_MIXER_VOLUME || s->md.range < 40 ? DRAG_PX : s->md.range;
  s->md.fine = (m->mods & CTUI_MOD_SHIFT) != 0;
  s->md.norm0 = daw_param_to_norm(info(what), value(mixer_of(s, track), what));
  /* the others selected: where each started, its offset kept */
  free(s->md.from);
  s->md.from = NULL;
  if (grouped(s, track)) {
    s->md.from = malloc(s->p->n_tracks * sizeof *s->md.from);
    for (size_t i = 0; s->md.from && i < s->p->n_tracks; i++) {
      s->md.from[i] = value(mixer_of(s, (int)i), what);
    }
  }
  s->gesture++;
  ctui_pointer_shape("ns-resize");
}

int daw_screen_mixer_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
    int cw = 0, ch = 0;
    ctui_cell_px(&cw, &ch);
    const int dy = s->md.px && m->py >= 0
                       ? m->py - s->md.y0
                       : (m->row - s->md.y0) * (ch > 0 ? ch : 10);
    if (s->md.track < (int)s->p->n_tracks) {
      move(s, s->md.track, s->md.what,
           daw_ui_drag(info(s->md.what), s->md.norm0, dy, s->md.range,
                       s->md.fine),
           s->md.from);
    }
    return 1;
  }
  if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
    s->md.on = 0;
    free(s->md.from);
    s->md.from = NULL;
    s->gesture++;
    ctui_pointer_shape("default");
  }
  return 1;
}

/* a strip's track the selected one; keep: what's selected stays if it's
 * among it (a right click's menu acts on them all) */
static void pick(SCREEN *s, int track, int keep) {
  s->mix_master = track < 0;
  if (track >= 0 && keep) {
    daw_screen_track_cursor(s, track);
  } else if (track >= 0) {
    daw_screen_tracks_one(s);
    daw_screen_select_track(s, track);
  }
  s->pane = PANE_ARRANGE;
}

int daw_screen_mixer_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                           int col) {
  const DAW_MIX_HIT h =
      daw_mix_hit(&s->mix, s->p, r - s->lane_row, col - daw_screen_left(s));
  const int wheel =
      m->action == CTUI_MOUSE_SCROLL_UP || m->action == CTUI_MOUSE_SCROLL_DOWN;
  if (m->action == CTUI_MOUSE_SCROLL) {
    /* sideways (a tilt): the strips along, as the wheel off a control */
    s->mix.first += daw_screen_wheel_x(s, m, 1);
    s->mix.first = s->mix.first < 0 ? 0 : s->mix.first;
    return 1;
  }
  if (wheel) {
    const int dir = m->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;
    const int what = h.kind == DAW_MIX_HIT_PAN    ? DAW_UI_MIXER_PAN
                     : h.kind == DAW_MIX_HIT_SEND ? DAW_SCREEN_MIX_SEND + h.send
                                                  : DAW_UI_MIXER_VOLUME;
    if ((h.kind == DAW_MIX_HIT_FADER || h.kind == DAW_MIX_HIT_PAN ||
         h.kind == DAW_MIX_HIT_SEND) &&
        s->mix_held && h.track == keyed(s) && what == ctl(s)) {
      /* only the control held (a click): passing over the others the
       * strips scroll on */
      DAW_MIXER *mx = mixer_of(s, h.track);
      move(s, h.track, what,
           daw_ui_step(info(what), value(mx, what), dir,
                       (m->mods & CTUI_MOD_SHIFT) != 0),
           NULL);
      s->gesture++;
    } else {
      /* elsewhere the strips scroll */
      s->mix.first -= dir;
      s->mix.first = s->mix.first < 0 ? 0 : s->mix.first;
    }
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS && m->button == 2) {
    /* a strip's track's menu (the Arrangement's header's), else tracks */
    if (h.kind != DAW_MIX_HIT_NONE && h.track >= 0) {
      pick(s, h.track, 1);
      daw_screen_track_menu(s, m->row, m->col);
    } else {
      daw_screen_tracks_menu(s, m->row, m->col);
    }
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS && m->button == 0) {
    /* held while pressed on one, else let go */
    s->mix_held = h.kind == DAW_MIX_HIT_FADER || h.kind == DAW_MIX_HIT_PAN ||
                  h.kind == DAW_MIX_HIT_SEND;
  }
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0 ||
      h.kind == DAW_MIX_HIT_NONE) {
    return m->action == CTUI_MOUSE_PRESS;
  }
  if (h.track >= 0 &&
      (h.kind == DAW_MIX_HIT_NAME || h.kind == DAW_MIX_HIT_STRIP) &&
      (m->mods & (CTUI_MOD_CTRL | CTUI_MOD_SHIFT | CTUI_MOD_ALT))) {
    /* ctrl one by one, alt (shift) the run: the Arrangement's headers' */
    s->mix_master = 0;
    s->pane = PANE_ARRANGE;
    if (m->mods & CTUI_MOD_CTRL) {
      daw_screen_track_pick(s, h.track);
    } else {
      daw_screen_track_extend(s, h.track);
    }
    return 1;
  }
  /* a fader, pan or send of one of several selected: they all move */
  const int control = h.kind == DAW_MIX_HIT_FADER ||
                      h.kind == DAW_MIX_HIT_PAN || h.kind == DAW_MIX_HIT_SEND;
  pick(s, h.track, control && grouped(s, h.track));
  DAW_TRACK *t = h.track >= 0 ? s->p->tracks[h.track] : NULL;
  switch (h.kind) {
  case DAW_MIX_HIT_FOLD:
    t->folded = !t->folded; /* the view's: no undo step */
    break;
  case DAW_MIX_HIT_MUTE:
    daw_screen_mute(s, &t->chain.mixer, 0);
    break;
  case DAW_MIX_HIT_SOLO:
    daw_screen_mute(s, &t->chain.mixer, 1);
    break;
  case DAW_MIX_HIT_ARM:
    daw_screen_arm(s, h.track, (m->mods & CTUI_MOD_CTRL) != 0);
    break;
  case DAW_MIX_HIT_FADER:
    s->mix_ctl = DAW_UI_MIXER_VOLUME;
    drag_begin(s, m, h.track, DAW_UI_MIXER_VOLUME, s->mix.fader_h);
    break;
  case DAW_MIX_HIT_PAN:
    s->mix_ctl = DAW_UI_MIXER_PAN;
    drag_begin(s, m, h.track, DAW_UI_MIXER_PAN, 0);
    break;
  case DAW_MIX_HIT_SEND:
    s->mix_ctl = DAW_SCREEN_MIX_SEND + h.send;
    drag_begin(s, m, h.track, s->mix_ctl, 0);
    break;
  case DAW_MIX_HIT_PRE:
    daw_screen_mixer_pre(s, h.track);
    break;
  case DAW_MIX_HIT_PEAK:
  case DAW_MIX_HIT_METER:
    for (int ch = 0; ch < 2; ch++) {
      s->holds[h.track + 1][ch].top = 0.0f; /* Ableton's: a click resets */
    }
    break;
  default:
    break;
  }
  show_ctl(s);
  return 1;
}
