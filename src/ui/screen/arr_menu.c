#define _POSIX_C_SOURCE 200809L

/* The Arrangement's menus (refinements round 2): a right click on a clip,
 * an empty part of a lane, a track's header (a Mixer's strip), past the
 * last lane; the "+ MIDI  + Audio  + Return" row after the lanes. What
 * they do is arranger.c's (daw_screen_arranger_act); the grid's and the
 * ruler's are menus.c's. */

#include "screen_internal.h"

/* the items inserting tracks, from it */
static int track_items(const SCREEN *screen, CTUI_POPMENU_ITEM *items,
                       int count) {
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "Insert &MIDI track",
      .keys = daw_screen_act_keys(screen, DAW_ACT_MIDI_TRACK),
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_MIDI_TRACK};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "Insert &audio track",
      .keys = daw_screen_act_keys(screen, DAW_ACT_AUDIO_TRACK),
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_AUDIO_TRACK};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "Insert &return track",
      .keys = daw_screen_act_keys(screen, DAW_ACT_RETURN_TRACK),
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_RETURN};

  return count;
}

static int grid_item(SCREEN *screen, CTUI_POPMENU_ITEM *items, int count) {
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  const int idx = daw_screen_grid_items(screen, 0, screen->menu_sub[4]);

  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Grid", .sub = screen->menu_sub[4], .sub_count = idx};
  return count;
}

/* a track's header: inserting, the track's own switches, its devices */
static void header_menu(SCREEN *screen, int row, int col) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track) {
    return;
  }

  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = track_items(screen, items, 0);

  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  items[count++] =
      (CTUI_POPMENU_ITEM){.label = "Re&name",
                          .keys = daw_screen_act_keys(screen, DAW_ACT_RENAME),
                          .act = DAW_SCREEN_ACT_ARR,
                          .arg = DAW_SCREEN_ARR_RENAME};
  int first;
  int last;
  daw_screen_arr_range(screen, &first, &last);
  items[count++] =
      (CTUI_POPMENU_ITEM){.label = last > first ? "Sa&ve the tracks as a preset"
                                                : "Sa&ve as a preset",
                          .act = DAW_SCREEN_ACT_ARR,
                          .arg = DAW_SCREEN_ARR_SAVE_PRESET};
  /* its colour (FL's): the palette's, the one it has dotted */
  CTUI_POPMENU_ITEM *colors = screen->menu_sub[7];

  colors[0] = (CTUI_POPMENU_ITEM){
      .label = "&None (by its place)",
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_COLOR,
      .flags = CTUI_POPMENU_RADIO |
               (track->color & DAW_COLOR_SET ? 0 : CTUI_POPMENU_CHECKED)};
  for (int k = 0; k < DAW_SCREEN_N_COLORS; k++) {
    const uint32_t rgb = DAW_SCREEN_COLORS[k].rgb;
    colors[1 + k] = (CTUI_POPMENU_ITEM){
        .label = DAW_SCREEN_COLORS[k].label,
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_COLOR + 1 + k,
        .flags =
            CTUI_POPMENU_RADIO |
            (track->color == (rgb | DAW_COLOR_SET) ? CTUI_POPMENU_CHECKED : 0),
        .swatch = CTUI_POPMENU_SWATCH | rgb};
  }

  items[count++] = (CTUI_POPMENU_ITEM){
      .label = last > first ? "C&olour the tracks" : "C&olour",
      .sub = colors,
      .sub_count = 1 + DAW_SCREEN_N_COLORS};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = last > first ? "&Group the tracks" : "&Group the track",
      .keys = daw_screen_act_keys(screen, DAW_ACT_GROUP),
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_GROUP,
      .flags = daw_screen_tracks_level(screen) ? 0 : CTUI_POPMENU_OFF};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = last > first ? "&Delete the tracks" : "&Delete the track",
      .keys = "Ctrl+Del",
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_DELETE_TRACKS};
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  const int plays =
      track->kind == DAW_TRACK_MIDI || track->kind == DAW_TRACK_AUDIO;

  if (plays) {
    items[count++] =
        (CTUI_POPMENU_ITEM){.label = "Ar&m for recording",
                            .keys = daw_screen_act_keys(screen, DAW_ACT_ARM),
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_ARM,
                            .flags = track->arm ? CTUI_POPMENU_CHECKED : 0};
  }

  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "M&ute",
      .keys = daw_screen_act_keys(screen, DAW_ACT_MUTE),
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_MUTE,
      .flags = track->chain.mixer.mute ? CTUI_POPMENU_CHECKED : 0};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Solo",
      .keys = daw_screen_act_keys(screen, DAW_ACT_SOLO),
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_SOLO,
      .flags = track->chain.mixer.solo ? CTUI_POPMENU_CHECKED : 0};

  if (track->kind == DAW_TRACK_RETURN) {
    /* where it goes: the master or a group (its tracks alone reach it) */
    CTUI_POPMENU_ITEM *outs = screen->menu_sub[6];
    const int up = daw_track_up(screen->p, daw_track_index(screen->p, track));
    int total = 0;

    outs[total++] = (CTUI_POPMENU_ITEM){
        .label = "&Master",
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_INTO,
        .flags = CTUI_POPMENU_RADIO | (up < 0 ? CTUI_POPMENU_CHECKED : 0)};
    for (size_t i = 0; i < screen->p->n_tracks && total < 64; i++) {
      if (screen->p->tracks[i]->kind == DAW_TRACK_GROUP) {
        outs[total++] = (CTUI_POPMENU_ITEM){
            .label =
                daw_screen_menu_text(screen, "%s", screen->p->tracks[i]->name),
            .act = DAW_SCREEN_ACT_ARR,
            .arg = DAW_SCREEN_ARR_INTO + 1 + (int)i,
            .flags =
                CTUI_POPMENU_RADIO | (up == (int)i ? CTUI_POPMENU_CHECKED : 0)};
      }
    }

    items[count++] = (CTUI_POPMENU_ITEM){
        .label = "Out&put", .sub = outs, .sub_count = total};
  }

  if (track->kind == DAW_TRACK_GROUP) {
    items[count++] =
        (CTUI_POPMENU_ITEM){.label = "&Fold",
                            .keys = "Enter",
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_FOLD,
                            .flags = track->folded ? CTUI_POPMENU_CHECKED : 0};
  }

  if (track->n_takes) {
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = "Show the ta&ke lanes",
        .keys = daw_screen_act_keys(screen, DAW_ACT_TAKES),
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_TAKES,
        .flags = track->takes_shown ? CTUI_POPMENU_CHECKED : 0};
  }

  if (plays) {
    items[count++] =
        (CTUI_POPMENU_ITEM){.label = "&Input...",
                            .keys = daw_screen_act_keys(screen, DAW_ACT_INPUTS),
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_INPUT};
  }

  if (plays) {
    /* d9e, Ableton's */
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = track->frozen ? "Un&freeze track" : "&Freeze track",
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_FREEZE};
    if (track->frozen) {
      /* d9f */
      items[count++] = (CTUI_POPMENU_ITEM){.label = "Fla&tten track",
                                           .act = DAW_SCREEN_ACT_ARR,
                                           .arg = DAW_SCREEN_ARR_FLATTEN};
    }
  }

  if (plays || track->kind == DAW_TRACK_GROUP) {
    items[count++] = (CTUI_POPMENU_ITEM){.label = "&Bounce to new track",
                                         .act = DAW_SCREEN_ACT_ARR,
                                         .arg = DAW_SCREEN_ARR_BOUNCE};
  }

  if (plays) {
    const int idx = daw_screen_freeze_tail_items(screen, screen->menu_sub[5]);
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = "Free&ze tail", .sub = screen->menu_sub[5], .sub_count = idx};
  }

  /* the project's (d9c), beside what monitoring is */
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "Reduced &latency when monitoring",
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_REDUCED,
      .flags = screen->p->reduced_latency ? CTUI_POPMENU_CHECKED : 0};
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  items[count++] =
      (CTUI_POPMENU_ITEM){.label = "&Choose its automation lane...",
                          .keys = "Alt+E",
                          .act = DAW_SCREEN_ACT_ARR,
                          .arg = DAW_SCREEN_ARR_LANES};
  items[count++] =
      (CTUI_POPMENU_ITEM){.label = "Show its de&vices",
                          .keys = daw_screen_act_keys(screen, DAW_ACT_PANE),
                          .act = DAW_SCREEN_ACT_ARR,
                          .arg = DAW_SCREEN_ARR_DEVICES};
  /* a device onto it, as the picker ('a') offers them */
  screen->mfor.dev = NULL;
  CTUI_POPMENU_ITEM *sub = screen->menu_sub[3];
  const int idx =
      track->frozen ? 0 : daw_screen_pick_menu(screen, sub); /* d9e */

  if (idx) {
    items[count++] =
        (CTUI_POPMENU_ITEM){.label = screen->pk.n && screen->pk.e[0].instrument
                                         ? "&Add an instrument or effect"
                                         : "&Add an effect",
                            .keys = "a",
                            .sub = sub,
                            .sub_count = idx};
  }

  daw_screen_menu_show(screen, count, row, col);
}

/* a clip's, or a lane's empty part's (the cursor already there) */
static void lane_menu(SCREEN *screen, int row, int col) {
  DAW_TRACK *track = daw_screen_track(screen);
  DAW_CLIP *clip = daw_screen_clip(screen);
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = 0;
  const unsigned none = clip ? 0 : CTUI_POPMENU_OFF;

  if (clip) {
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = clip->sample ? "&Open the clip" : "&Open the notes",
        .keys = "Enter",
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_OPEN};
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    items[count++] =
        (CTUI_POPMENU_ITEM){.label = "Cu&t",
                            .keys = daw_screen_act_keys(screen, DAW_ACT_CUT),
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_CUT};
    items[count++] =
        (CTUI_POPMENU_ITEM){.label = "&Copy",
                            .keys = daw_screen_act_keys(screen, DAW_ACT_COPY),
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_COPY};
  }

  else if (track && track->kind == DAW_TRACK_MIDI) {
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = "Insert a MIDI &clip",
        .keys = daw_screen_act_keys(screen, DAW_ACT_NEW_CLIP),
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_NEW_CLIP};
  }

  else if (track && track->kind == DAW_TRACK_AUDIO) {
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = "&Load an audio file here...",
        .keys = daw_screen_act_keys(screen, DAW_ACT_BROWSER),
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_BROWSE};
  }

  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Paste",
      .keys = daw_screen_act_keys(screen, DAW_ACT_PASTE),
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_PASTE,
      .flags = screen->board && track && daw_screen_fits(track, screen->board)
                   ? 0
                   : CTUI_POPMENU_OFF};
  if (clip) {
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = "&Duplicate",
        .keys = daw_screen_act_keys(screen, DAW_ACT_DUPLICATE),
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_DUPLICATE};
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = "&Split here",
        .keys = daw_screen_act_keys(screen, DAW_ACT_SPLIT),
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_SPLIT,
        .flags = screen->cursor > clip->start ? 0 : CTUI_POPMENU_OFF};
    items[count++] = (CTUI_POPMENU_ITEM){.label = "D&elete",
                                         .keys = "Del",
                                         .act = DAW_SCREEN_ACT_ARR,
                                         .arg = DAW_SCREEN_ARR_DELETE,
                                         .flags = none};
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = clip->muted ? "&Unmute" : "&Mute",
        .keys = daw_screen_act_keys(screen, DAW_ACT_MUTE_CLIP),
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_CLIP_MUTE,
        .flags = none};
    items[count++] = (CTUI_POPMENU_ITEM){.label = "Re&name",
                                         .act = DAW_SCREEN_ACT_ARR,
                                         .arg = DAW_SCREEN_ARR_CLIP_RENAME};
    CTUI_POPMENU_ITEM *colors = screen->menu_sub[7];

    colors[0] = (CTUI_POPMENU_ITEM){
        .label = "&None (its track's)",
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_CLIP_COLOR,
        .flags = CTUI_POPMENU_RADIO | (clip->color ? 0 : CTUI_POPMENU_CHECKED)};
    for (int k = 0; k < DAW_SCREEN_N_COLORS; k++) {
      const uint32_t rgb = DAW_SCREEN_COLORS[k].rgb;
      colors[1 + k] = (CTUI_POPMENU_ITEM){
          .label = DAW_SCREEN_COLORS[k].label,
          .act = DAW_SCREEN_ACT_ARR,
          .arg = DAW_SCREEN_ARR_CLIP_COLOR + 1 + k,
          .flags =
              CTUI_POPMENU_RADIO |
              (clip->color == (rgb | DAW_COLOR_SET) ? CTUI_POPMENU_CHECKED : 0),
          .swatch = CTUI_POPMENU_SWATCH | rgb};
    }

    items[count++] = (CTUI_POPMENU_ITEM){.label = "Colou&r",
                                         .sub = colors,
                                         .sub_count = 1 + DAW_SCREEN_N_COLORS};
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    items[count++] =
        (CTUI_POPMENU_ITEM){.label = "&Loop the clip",
                            .keys = daw_screen_act_keys(screen, DAW_ACT_LOOP),
                            .act = DAW_SCREEN_ACT_ARR,
                            .arg = DAW_SCREEN_ARR_LOOP};

    if (!clip->sample) {
      items[count++] = (CTUI_POPMENU_ITEM){.label = "E&xport MIDI...",
                                           .act = DAW_SCREEN_ACT_ARR,
                                           .arg = DAW_SCREEN_ARR_CLIP_MIDI};
    }

    else {
      items[count++] = (CTUI_POPMENU_ITEM){.label = "Crop to &what it plays",
                                           .act = DAW_SCREEN_ACT_ARR,
                                           .arg = DAW_SCREEN_ARR_CLIP_CROP};
    }
  }

  else {
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    count = track_items(screen, items, count);
  }

  count = grid_item(screen, items, count);
  daw_screen_menu_show(screen, count, row, col);
}

/* past the last lane: tracks to insert */
static void empty_menu(SCREEN *screen, int row, int col) {
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = track_items(screen, items, 0);

  count = grid_item(screen, items, count);
  daw_screen_menu_show(screen, count, row, col);
}

void daw_screen_track_menu(SCREEN *screen, int row, int col) {
  screen->n_menu_text = 0;
  if (screen->p->n_tracks) {
    header_menu(screen, row, col);
  }

  else {
    empty_menu(screen, row, col);
  }
}

void daw_screen_tracks_menu(SCREEN *screen, int row, int col) {
  screen->n_menu_text = 0;
  empty_menu(screen, row, col);
}

/* the row after the last lane, when it's in view: "+ MIDI  + Audio  +
 * Return" in the headers' column (-1 none) */
static int plus_row(const SCREEN *screen) {
  const int row = screen->lane_row +
                  daw_arr_lanes_rows(screen->lanes, screen->n_lanes) -
                  screen->view.top;
  return row >= screen->lane_row && row < screen->lane_row + screen->lane_rows
             ? row
             : -1;
}

static const struct {
  const char *text;
  int act;
} PLUS[] = {{"+ MIDI", DAW_SCREEN_ARR_MIDI_TRACK},
            {"+ Audio", DAW_SCREEN_ARR_AUDIO_TRACK},
            {"+ Return", DAW_SCREEN_ARR_RETURN}};

void daw_screen_arranger_plus(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  const int row = plus_row(screen);
  if (row < 0) {
    return;
  }

  int x = daw_screen_left(screen) + 1;
  for (size_t i = 0; i < sizeof PLUS / sizeof *PLUS; i++) {
    daw_screen_put(screen, comp, row, x, PLUS[i].text, &screen->dim);
    x += ctui_utf8_width(PLUS[i].text) + 1;
  }
}

int daw_screen_arranger_plus_click(SCREEN *screen, int row, int col) {
  if (row != plus_row(screen)) {
    return 0;
  }

  int x = col - daw_screen_left(screen) - 1;
  for (size_t i = 0; i < sizeof PLUS / sizeof *PLUS; i++) {
    const int w = ctui_utf8_width(PLUS[i].text);
    if (x >= 0 && x < w) {
      daw_screen_arranger_act(screen, PLUS[i].act);
      return 1;
    }

    x -= w + 1;
  }

  return 1;
}

void daw_screen_arranger_menu(SCREEN *screen,
                              const CTUI_MOUSE_EVENT_DATA *mouse, int row,
                              int col) {
  const DAW_ARR_VIEW *view = &screen->view;
  const int tc = col - screen->tl_col;

  screen->n_menu_text = 0;
  screen->menu_view = 0;

  if (row == screen->ruler_row) {
    daw_screen_ruler_menu(screen,
                          tc >= 0 ? daw_arr_col_tick(view, tc) : screen->cursor,
                          mouse->row, mouse->col);
    return;
  }

  const int found_at = daw_screen_arr_lane_at(screen, row);
  if (found_at < 0) {
    empty_menu(screen, mouse->row, mouse->col);
    return;
  }

  const int i = screen->lanes[found_at].track;
  if (screen->lanes[found_at].take >= 0) {
    return; /* a take lane: its keys (Enter comps, Del) */
  }

  /* a modifier on a header: the selection, as the left button's */
  if (tc < 0 &&
      (mouse->mods & (CTUI_MOD_CTRL | CTUI_MOD_SHIFT | CTUI_MOD_ALT))) {
    if ((mouse->mods & CTUI_MOD_CTRL) && !(mouse->mods & CTUI_MOD_SHIFT)) {
      daw_screen_track_pick(screen, i);
    }

    else {
      daw_screen_track_extend(screen, i);
    }

    return;
  }

  daw_screen_track_cursor(screen, i);
  screen->lane_take = -1;

  if (tc < 0) {
    header_menu(screen, mouse->row, mouse->col);
    return;
  }

  const DAW_ARR_HIT hit = daw_screen_arr_hit(screen, mouse, row, tc);
  const int64_t at =
      daw_screen_snaps(screen, 0, mouse->mods)
          ? daw_arr_snap(screen->p, daw_arr_grid(screen->p, &screen->view),
                         hit.tick, 0)
          : hit.tick;

  if (daw_screen_range_has(screen, hit.track, hit.tick)) {
    daw_screen_range_lane_menu(screen, mouse->row,
                               mouse->col); /* the selection's */
    return;
  }

  daw_screen_range_clear(screen);
  if (hit.clip >= 0) {
    const DAW_CLIP *clip = screen->p->tracks[hit.track]->clips[hit.clip];
    screen->cursor = at < clip->start ? clip->start
                     : at >= daw_clip_end(clip)
                         ? hit.tick
                         : at; /* inside it: Split there */
  }

  else {
    screen->cursor = daw_arr_snap(
        screen->p, daw_arr_grid(screen->p, &screen->view), hit.tick, -1);
  }

  lane_menu(screen, mouse->row, mouse->col);
}
