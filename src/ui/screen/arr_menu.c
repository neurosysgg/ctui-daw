#define _POSIX_C_SOURCE 200809L

/* The Arrangement's menus (refinements round 2): a right click on a clip,
 * an empty part of a lane, a track's header (a Mixer's strip), past the
 * last lane; the "+ MIDI  + Audio  + Return" row after the lanes. What
 * they do is arranger.c's (daw_screen_arranger_act); the grid's and the
 * ruler's are menus.c's. */

#include "screen_internal.h"

/* the items inserting tracks, from it */
static int track_items(const SCREEN *s, CTUI_POPMENU_ITEM *it, int n) {
  it[n++] =
      (CTUI_POPMENU_ITEM){.label = "Insert &MIDI track",
                          .keys = daw_screen_act_keys(s, DAW_ACT_MIDI_TRACK),
                          .act = DAW_SCREEN_ACT_ARR,
                          .arg = DAW_SCREEN_ARR_MIDI_TRACK};
  it[n++] =
      (CTUI_POPMENU_ITEM){.label = "Insert &audio track",
                          .keys = daw_screen_act_keys(s, DAW_ACT_AUDIO_TRACK),
                          .act = DAW_SCREEN_ACT_ARR,
                          .arg = DAW_SCREEN_ARR_AUDIO_TRACK};
  it[n++] =
      (CTUI_POPMENU_ITEM){.label = "Insert &return track",
                          .keys = daw_screen_act_keys(s, DAW_ACT_RETURN_TRACK),
                          .act = DAW_SCREEN_ACT_ARR,
                          .arg = DAW_SCREEN_ARR_RETURN};
  return n;
}

static int grid_item(SCREEN *s, CTUI_POPMENU_ITEM *it, int n) {
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  const int k = daw_screen_grid_items(s, 0, s->menu_sub[4]);
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Grid", .sub = s->menu_sub[4], .sub_count = k};
  return n;
}

/* a track's header: inserting, the track's own switches, its devices */
static void header_menu(SCREEN *s, int row, int col) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t) {
    return;
  }
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = track_items(s, it, 0);
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "Re&name",
                                .keys = daw_screen_act_keys(s, DAW_ACT_RENAME),
                                .act = DAW_SCREEN_ACT_ARR,
                                .arg = DAW_SCREEN_ARR_RENAME};
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  it[n++] =
      (CTUI_POPMENU_ITEM){.label = last > first ? "Sa&ve the tracks as a preset"
                                                : "Sa&ve as a preset",
                          .act = DAW_SCREEN_ACT_ARR,
                          .arg = DAW_SCREEN_ARR_SAVE_PRESET};
  /* its colour (FL's): the palette's, the one it has dotted */
  CTUI_POPMENU_ITEM *colors = s->menu_sub[7];
  colors[0] = (CTUI_POPMENU_ITEM){
      .label = "&None (by its place)",
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_COLOR,
      .flags = CTUI_POPMENU_RADIO |
               (t->color & DAW_COLOR_SET ? 0 : CTUI_POPMENU_CHECKED)};
  for (int k = 0; k < DAW_SCREEN_N_COLORS; k++) {
    const uint32_t rgb = DAW_SCREEN_COLORS[k].rgb;
    colors[1 + k] = (CTUI_POPMENU_ITEM){
        .label = DAW_SCREEN_COLORS[k].label,
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_COLOR + 1 + k,
        .flags = CTUI_POPMENU_RADIO |
                 (t->color == (rgb | DAW_COLOR_SET) ? CTUI_POPMENU_CHECKED : 0),
        .swatch = CTUI_POPMENU_SWATCH | rgb};
  }
  it[n++] = (CTUI_POPMENU_ITEM){.label = last > first ? "C&olour the tracks"
                                                      : "C&olour",
                                .sub = colors,
                                .sub_count = 1 + DAW_SCREEN_N_COLORS};
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = last > first ? "&Group the tracks" : "&Group the track",
      .keys = daw_screen_act_keys(s, DAW_ACT_GROUP),
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_GROUP,
      .flags = daw_screen_tracks_level(s) ? 0 : CTUI_POPMENU_OFF};
  it[n++] = (CTUI_POPMENU_ITEM){.label = last > first ? "&Delete the tracks"
                                                      : "&Delete the track",
                                .keys = "Ctrl+Del",
                                .act = DAW_SCREEN_ACT_ARR,
                                .arg = DAW_SCREEN_ARR_DELETE_TRACKS};
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  const int plays = t->kind == DAW_TRACK_MIDI || t->kind == DAW_TRACK_AUDIO;
  if (plays) {
    it[n++] = (CTUI_POPMENU_ITEM){.label = "Ar&m for recording",
                                  .keys = daw_screen_act_keys(s, DAW_ACT_ARM),
                                  .act = DAW_SCREEN_ACT_ARR,
                                  .arg = DAW_SCREEN_ARR_ARM,
                                  .flags = t->arm ? CTUI_POPMENU_CHECKED : 0};
  }
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "M&ute",
      .keys = daw_screen_act_keys(s, DAW_ACT_MUTE),
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_MUTE,
      .flags = t->chain.mixer.mute ? CTUI_POPMENU_CHECKED : 0};
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Solo",
      .keys = daw_screen_act_keys(s, DAW_ACT_SOLO),
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_SOLO,
      .flags = t->chain.mixer.solo ? CTUI_POPMENU_CHECKED : 0};
  if (t->kind == DAW_TRACK_RETURN) {
    /* where it goes: the master or a group (its tracks alone reach it) */
    CTUI_POPMENU_ITEM *outs = s->menu_sub[6];
    const int up = daw_track_up(s->p, daw_track_index(s->p, t));
    int k = 0;
    outs[k++] = (CTUI_POPMENU_ITEM){
        .label = "&Master",
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_INTO,
        .flags = CTUI_POPMENU_RADIO | (up < 0 ? CTUI_POPMENU_CHECKED : 0)};
    for (size_t i = 0; i < s->p->n_tracks && k < 64; i++) {
      if (s->p->tracks[i]->kind == DAW_TRACK_GROUP) {
        outs[k++] = (CTUI_POPMENU_ITEM){
            .label = daw_screen_menu_text(s, "%s", s->p->tracks[i]->name),
            .act = DAW_SCREEN_ACT_ARR,
            .arg = DAW_SCREEN_ARR_INTO + 1 + (int)i,
            .flags =
                CTUI_POPMENU_RADIO | (up == (int)i ? CTUI_POPMENU_CHECKED : 0)};
      }
    }
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = "Out&put", .sub = outs, .sub_count = k};
  }
  if (t->kind == DAW_TRACK_GROUP) {
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = "&Fold",
                            .keys = "Enter",
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_FOLD,
                            .flags = t->folded ? CTUI_POPMENU_CHECKED : 0};
  }
  if (t->n_takes) {
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = "Show the ta&ke lanes",
                            .keys = daw_screen_act_keys(s, DAW_ACT_TAKES),
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_TAKES,
                            .flags = t->takes_shown ? CTUI_POPMENU_CHECKED : 0};
  }
  if (plays) {
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = "&Input...",
                            .keys = daw_screen_act_keys(s, DAW_ACT_INPUTS),
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_INPUT};
  }
  if (plays) { /* d9e, Ableton's */
    it[n++] = (CTUI_POPMENU_ITEM){.label = t->frozen ? "Un&freeze track"
                                                     : "&Freeze track",
                                  .act = DAW_SCREEN_ACT_ARR,
                                  .arg = DAW_SCREEN_ARR_FREEZE};
    if (t->frozen) { /* d9f */
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Fla&tten track",
                                    .act = DAW_SCREEN_ACT_ARR,
                                    .arg = DAW_SCREEN_ARR_FLATTEN};
    }
  }
  if (plays || t->kind == DAW_TRACK_GROUP) {
    it[n++] = (CTUI_POPMENU_ITEM){.label = "&Bounce to new track",
                                  .act = DAW_SCREEN_ACT_ARR,
                                  .arg = DAW_SCREEN_ARR_BOUNCE};
  }
  if (plays) {
    const int k = daw_screen_freeze_tail_items(s, s->menu_sub[5]);
    it[n++] = (CTUI_POPMENU_ITEM){
        .label = "Free&ze tail", .sub = s->menu_sub[5], .sub_count = k};
  }
  /* the project's (d9c), beside what monitoring is */
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "Reduced &latency when monitoring",
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_REDUCED,
      .flags = s->p->reduced_latency ? CTUI_POPMENU_CHECKED : 0};
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "&Choose its automation lane...",
                                .keys = "Alt+E",
                                .act = DAW_SCREEN_ACT_ARR,
                                .arg = DAW_SCREEN_ARR_LANES};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "Show its de&vices",
                                .keys = daw_screen_act_keys(s, DAW_ACT_PANE),
                                .act = DAW_SCREEN_ACT_ARR,
                                .arg = DAW_SCREEN_ARR_DEVICES};
  /* a device onto it, as the picker ('a') offers them */
  s->mfor.dev = NULL;
  CTUI_POPMENU_ITEM *sub = s->menu_sub[3];
  const int k = t->frozen ? 0 : daw_screen_pick_menu(s, sub); /* d9e */
  if (k) {
    it[n++] = (CTUI_POPMENU_ITEM){.label = s->pk.n && s->pk.e[0].instrument
                                               ? "&Add an instrument or effect"
                                               : "&Add an effect",
                                  .keys = "a",
                                  .sub = sub,
                                  .sub_count = k};
  }
  daw_screen_menu_show(s, n, row, col);
}

/* a clip's, or a lane's empty part's (the cursor already there) */
static void lane_menu(SCREEN *s, int row, int col) {
  DAW_TRACK *t = daw_screen_track(s);
  DAW_CLIP *c = daw_screen_clip(s);
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = 0;
  const unsigned none = c ? 0 : CTUI_POPMENU_OFF;
  if (c) {
    it[n++] = (CTUI_POPMENU_ITEM){.label = c->sample ? "&Open the clip"
                                                     : "&Open the notes",
                                  .keys = "Enter",
                                  .act = DAW_SCREEN_ACT_ARR,
                                  .arg = DAW_SCREEN_ARR_OPEN};
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    it[n++] = (CTUI_POPMENU_ITEM){.label = "Cu&t",
                                  .keys = daw_screen_act_keys(s, DAW_ACT_CUT),
                                  .act = DAW_SCREEN_ACT_ARR,
                                  .arg = DAW_SCREEN_ARR_CUT};
    it[n++] = (CTUI_POPMENU_ITEM){.label = "&Copy",
                                  .keys = daw_screen_act_keys(s, DAW_ACT_COPY),
                                  .act = DAW_SCREEN_ACT_ARR,
                                  .arg = DAW_SCREEN_ARR_COPY};
  } else if (t && t->kind == DAW_TRACK_MIDI) {
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = "Insert a MIDI &clip",
                            .keys = daw_screen_act_keys(s, DAW_ACT_NEW_CLIP),
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_NEW_CLIP};
  } else if (t && t->kind == DAW_TRACK_AUDIO) {
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = "&Load an audio file here...",
                            .keys = daw_screen_act_keys(s, DAW_ACT_BROWSER),
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_BROWSE};
  }
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Paste",
      .keys = daw_screen_act_keys(s, DAW_ACT_PASTE),
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_PASTE,
      .flags =
          s->board && t && daw_screen_fits(t, s->board) ? 0 : CTUI_POPMENU_OFF};
  if (c) {
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = "&Duplicate",
                            .keys = daw_screen_act_keys(s, DAW_ACT_DUPLICATE),
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_DUPLICATE};
    it[n++] = (CTUI_POPMENU_ITEM){
        .label = "&Split here",
        .keys = daw_screen_act_keys(s, DAW_ACT_SPLIT),
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_SPLIT,
        .flags = s->cursor > c->start ? 0 : CTUI_POPMENU_OFF};
    it[n++] = (CTUI_POPMENU_ITEM){.label = "D&elete",
                                  .keys = "Del",
                                  .act = DAW_SCREEN_ACT_ARR,
                                  .arg = DAW_SCREEN_ARR_DELETE,
                                  .flags = none};
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = c->muted ? "&Unmute" : "&Mute",
                            .keys = daw_screen_act_keys(s, DAW_ACT_MUTE_CLIP),
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_CLIP_MUTE,
                            .flags = none};
    it[n++] = (CTUI_POPMENU_ITEM){.label = "Re&name",
                                  .act = DAW_SCREEN_ACT_ARR,
                                  .arg = DAW_SCREEN_ARR_CLIP_RENAME};
    CTUI_POPMENU_ITEM *colors = s->menu_sub[7];
    colors[0] = (CTUI_POPMENU_ITEM){
        .label = "&None (its track's)",
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_CLIP_COLOR,
        .flags = CTUI_POPMENU_RADIO | (c->color ? 0 : CTUI_POPMENU_CHECKED)};
    for (int k = 0; k < DAW_SCREEN_N_COLORS; k++) {
      const uint32_t rgb = DAW_SCREEN_COLORS[k].rgb;
      colors[1 + k] = (CTUI_POPMENU_ITEM){
          .label = DAW_SCREEN_COLORS[k].label,
          .act = DAW_SCREEN_ACT_ARR,
          .arg = DAW_SCREEN_ARR_CLIP_COLOR + 1 + k,
          .flags =
              CTUI_POPMENU_RADIO |
              (c->color == (rgb | DAW_COLOR_SET) ? CTUI_POPMENU_CHECKED : 0),
          .swatch = CTUI_POPMENU_SWATCH | rgb};
    }
    it[n++] = (CTUI_POPMENU_ITEM){.label = "Colou&r",
                                  .sub = colors,
                                  .sub_count = 1 + DAW_SCREEN_N_COLORS};
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    it[n++] = (CTUI_POPMENU_ITEM){.label = "&Loop the clip",
                                  .keys = daw_screen_act_keys(s, DAW_ACT_LOOP),
                                  .act = DAW_SCREEN_ACT_ARR,
                                  .arg = DAW_SCREEN_ARR_LOOP};
    if (!c->sample) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "E&xport MIDI...",
                                    .act = DAW_SCREEN_ACT_ARR,
                                    .arg = DAW_SCREEN_ARR_CLIP_MIDI};
    } else {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Crop to &what it plays",
                                    .act = DAW_SCREEN_ACT_ARR,
                                    .arg = DAW_SCREEN_ARR_CLIP_CROP};
    }
  } else {
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    n = track_items(s, it, n);
  }
  n = grid_item(s, it, n);
  daw_screen_menu_show(s, n, row, col);
}

/* past the last lane: tracks to insert */
static void empty_menu(SCREEN *s, int row, int col) {
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = track_items(s, it, 0);
  n = grid_item(s, it, n);
  daw_screen_menu_show(s, n, row, col);
}

void daw_screen_track_menu(SCREEN *s, int row, int col) {
  s->n_menu_text = 0;
  if (s->p->n_tracks) {
    header_menu(s, row, col);
  } else {
    empty_menu(s, row, col);
  }
}

void daw_screen_tracks_menu(SCREEN *s, int row, int col) {
  s->n_menu_text = 0;
  empty_menu(s, row, col);
}

/* the row after the last lane, when it's in view: "+ MIDI  + Audio  +
 * Return" in the headers' column (-1 none) */
static int plus_row(const SCREEN *s) {
  const int r =
      s->lane_row + daw_arr_lanes_rows(s->lanes, s->n_lanes) - s->view.top;
  return r >= s->lane_row && r < s->lane_row + s->lane_rows ? r : -1;
}

static const struct {
  const char *text;
  int act;
} PLUS[] = {{"+ MIDI", DAW_SCREEN_ARR_MIDI_TRACK},
            {"+ Audio", DAW_SCREEN_ARR_AUDIO_TRACK},
            {"+ Return", DAW_SCREEN_ARR_RETURN}};

void daw_screen_arranger_plus(SCREEN *s, CTUI_COMPOSITOR *c) {
  const int r = plus_row(s);
  if (r < 0) {
    return;
  }
  int x = daw_screen_left(s) + 1;
  for (size_t i = 0; i < sizeof PLUS / sizeof *PLUS; i++) {
    daw_screen_put(s, c, r, x, PLUS[i].text, &s->dim);
    x += ctui_utf8_width(PLUS[i].text) + 1;
  }
}

int daw_screen_arranger_plus_click(SCREEN *s, int r, int col) {
  if (r != plus_row(s)) {
    return 0;
  }
  int x = col - daw_screen_left(s) - 1;
  for (size_t i = 0; i < sizeof PLUS / sizeof *PLUS; i++) {
    const int w = ctui_utf8_width(PLUS[i].text);
    if (x >= 0 && x < w) {
      daw_screen_arranger_act(s, PLUS[i].act);
      return 1;
    }
    x -= w + 1;
  }
  return 1;
}

void daw_screen_arranger_menu(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                              int col) {
  const DAW_ARR_VIEW *v = &s->view;
  const int tc = col - s->tl_col;
  s->n_menu_text = 0;
  s->menu_view = 0;
  if (r == s->ruler_row) {
    daw_screen_ruler_menu(s, tc >= 0 ? daw_arr_col_tick(v, tc) : s->cursor,
                          m->row, m->col);
    return;
  }
  const int k = daw_screen_arr_lane_at(s, r);
  if (k < 0) {
    empty_menu(s, m->row, m->col);
    return;
  }
  const int i = s->lanes[k].track;
  if (s->lanes[k].take >= 0) {
    return; /* a take lane: its keys (Enter comps, Del) */
  }
  /* a modifier on a header: the selection, as the left button's */
  if (tc < 0 && (m->mods & (CTUI_MOD_CTRL | CTUI_MOD_SHIFT | CTUI_MOD_ALT))) {
    if ((m->mods & CTUI_MOD_CTRL) && !(m->mods & CTUI_MOD_SHIFT)) {
      daw_screen_track_pick(s, i);
    } else {
      daw_screen_track_extend(s, i);
    }
    return;
  }
  daw_screen_track_cursor(s, i);
  s->lane_take = -1;
  if (tc < 0) {
    header_menu(s, m->row, m->col);
    return;
  }
  const DAW_ARR_HIT h = daw_screen_arr_hit(s, m, r, tc);
  const int64_t at =
      daw_screen_snaps(s, 0, m->mods)
          ? daw_arr_snap(s->p, daw_arr_grid(s->p, &s->view), h.tick, 0)
          : h.tick;
  if (daw_screen_range_has(s, h.track, h.tick)) {
    daw_screen_range_lane_menu(s, m->row, m->col); /* the selection's */
    return;
  }
  daw_screen_range_clear(s);
  if (h.clip >= 0) {
    const DAW_CLIP *c = s->p->tracks[h.track]->clips[h.clip];
    s->cursor = at < c->start           ? c->start
                : at >= daw_clip_end(c) ? h.tick
                                        : at; /* inside it: Split there */
  } else {
    s->cursor = daw_arr_snap(s->p, daw_arr_grid(s->p, &s->view), h.tick, -1);
  }
  lane_menu(s, m->row, m->col);
}
