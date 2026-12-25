#define _POSIX_C_SOURCE 200809L

/* The right-click menus' shared parts (refinements round 2): the grid --
 * each view's, adaptive or fixed, triplets, snapping, ctrl+1 .. 5 as
 * Ableton's -- the tempo and meter (the transport's: dragged, the wheel,
 * typed; changes from a bar on, from the ruler's menu), the song's key
 * (its root, scale, the roll locked to it). The Arrangement's, the roll's
 * and the devices' own menus are built where their actions are
 * (arranger.c, roll_view.c, chain_view.c) and land in
 * daw_screen_menus_do with the rest. */

#include <stdarg.h>

#include "import/autosave.h"
#include "screen_internal.h"

const char *daw_screen_menu_text(SCREEN *screen, const char *fmt, ...) {
  if (screen->n_menu_text >=
      (int)(sizeof screen->menu_text / sizeof *screen->menu_text)) {
    return "";
  }

  char *menu_text = screen->menu_text[screen->n_menu_text++];
  va_list args;

  va_start(args, fmt);
  vsnprintf(menu_text, sizeof screen->menu_text[0], fmt, args);
  va_end(args);

  return menu_text;
}

void daw_screen_menu_show(SCREEN *screen, int count, int row, int col) {
  if (count <= 0) {
    return;
  }

  screen->bar_open = -1;
  screen->menu.style = &screen->menu_style;
  ctui_popmenu_open(&screen->menu, screen->menu_items, count, row, col,
                    screen->popup_w.h, screen->popup_w.w);
}

/* --- the grid ----------------------------------------------------------- */

DAW_ARR_GRIDSET *daw_screen_gridset(SCREEN *screen, int view) {
  return view ? &screen->roll.time.grid : &screen->view.grid;
}

/* view's grid now (the roll's on the song's bars, from its clip) */
static DAW_ARR_GRID grid_of(SCREEN *screen, int view) {
  if (!view) {
    return daw_arr_grid(screen->p, &screen->view);
  }

  DAW_ARR_VIEW other_view = screen->roll.time;
  other_view.left += screen->roll_clip ? screen->roll_clip->start : 0;
  return daw_arr_grid(screen->p, &other_view);
}

int daw_screen_snaps(SCREEN *screen, int view, unsigned mods) {
  return daw_screen_gridset(screen, view)->snap != ((mods & CTUI_MOD_ALT) != 0);
}

/* kept with the project (as the folds are), said on the status line */
static void grid_changed(SCREEN *screen, int view) {
  const DAW_ARR_GRIDSET *grids = daw_screen_gridset(screen, view);
  *(view ? &screen->p->grid_roll : &screen->p->grid_arrange) = *grids;
  char name[32];

  daw_arr_grid_name(grid_of(screen, view), name, sizeof name);
  snprintf(screen->msg, sizeof screen->msg, "%s grid: %s (%s%s)%s",
           view ? "The roll's" : "The Arrangement's", name,
           grids->fixed ? "fixed" : daw_arr_width_name(grids->width),
           grids->triplet ? ", triplets" : "", grids->snap ? "" : "  snap off");
}

int daw_screen_grid_items(SCREEN *screen, int view, CTUI_POPMENU_ITEM *sub) {
  static const char *const WIDTH[DAW_ARR_WIDTHS] = {
      "Narro&west", "&Narrow", "&Medium", "&Wide", "Wides&t"};
  static const char *const FIXED[DAW_ARR_FIXED_N] = {
      "&8 Bars", "&4 Bars", "&2 Bars", "&1 Bar", "1/2",
      "1/4",     "1/8",     "1/16",    "1/32"};
  const DAW_ARR_GRIDSET *grids = daw_screen_gridset(screen, view);
  int count = 0;

  for (int i = 0; i < DAW_ARR_WIDTHS; i++) {
    sub[count++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(screen, "Adaptive: %s", WIDTH[i]),
        .keys = i == 0 ? "Ctrl+1 Ctrl+2" : NULL,
        .act = DAW_SCREEN_ACT_GRID_WIDTH,
        .arg = view * 64 + i,
        .flags = !grids->fixed && grids->width == i
                     ? CTUI_POPMENU_CHECKED | CTUI_POPMENU_RADIO
                     : 0};
  }

  sub[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  for (int i = 0; i < DAW_ARR_FIXED_N; i++) {
    sub[count++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(screen, "Fixed: %s", FIXED[i]),
        .keys = i == 0 ? "Ctrl+5" : NULL,
        .act = DAW_SCREEN_ACT_GRID_FIXED,
        .arg = view * 64 + i,
        .flags = grids->fixed == daw_arr_fixed[i]
                     ? CTUI_POPMENU_CHECKED | CTUI_POPMENU_RADIO
                     : 0};
  }

  sub[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  sub[count++] =
      (CTUI_POPMENU_ITEM){.label = "T&riplet grid",
                          .keys = "Ctrl+3",
                          .act = DAW_SCREEN_ACT_GRID_TRIPLET,
                          .arg = view * 64,
                          .flags = grids->triplet ? CTUI_POPMENU_CHECKED : 0};
  sub[count++] =
      (CTUI_POPMENU_ITEM){.label = "&Snap to grid",
                          .keys = "Ctrl+4",
                          .act = DAW_SCREEN_ACT_GRID_SNAP,
                          .arg = view * 64,
                          .flags = grids->snap ? CTUI_POPMENU_CHECKED : 0};

  return count;
}

/* fixed at what the adaptive grid shows now (Ableton's ctrl+5) */
static int fixed_now(SCREEN *screen, int view) {
  DAW_ARR_GRID grid = grid_of(screen, view);
  if (grid.bars) {
    return grid.bars >= 8 ? -8 : -grid.bars;
  }

  const int64_t ticks = daw_screen_gridset(screen, view)->triplet
                            ? grid.ticks * 3 / 2
                            : grid.ticks;
  const int64_t delta = ticks > 0 ? DAW_PPQN * 4 / ticks : 16;
  return delta < 2 ? 2 : (delta > 32 ? 32 : (int)delta);
}

int daw_screen_grid_key(SCREEN *screen, int view,
                        const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (keypress->type != CTUI_KEY_CHAR || !(keypress->mods & CTUI_MOD_CTRL) ||
      keypress->ch < '1' || keypress->ch > '5') {
    return 0;
  }

  DAW_ARR_GRIDSET *grids = daw_screen_gridset(screen, view);
  switch (keypress->ch) {
  case '1':
  case '2':
    daw_arr_grid_narrow(grids, keypress->ch == '1' ? -1 : 1);
    break;
  case '3':
    grids->triplet = !grids->triplet;
    break;
  case '4':
    grids->snap = !grids->snap;
    break;
  default:
    grids->fixed = grids->fixed ? 0 : fixed_now(screen, view);
    break;
  }

  grid_changed(screen, view);
  return 1;
}

static void grid_act(SCREEN *screen, int act, int arg) {
  const int view = arg / 64;
  const int what = arg % 64;
  DAW_ARR_GRIDSET *grids = daw_screen_gridset(screen, view);

  switch (act) {
  case DAW_SCREEN_ACT_GRID_WIDTH:
    grids->fixed = 0;
    grids->width = what;
    break;
  case DAW_SCREEN_ACT_GRID_FIXED:
    grids->fixed = daw_arr_fixed[what < DAW_ARR_FIXED_N ? what : 0];
    break;
  case DAW_SCREEN_ACT_GRID_TRIPLET:
    grids->triplet = !grids->triplet;
    break;
  default:
    grids->snap = !grids->snap;
    break;
  }

  grid_changed(screen, view);
}

/* --- the tempo and meter ------------------------------------------------ */

/* the point the playhead is in (a ramp's own in its steps): what the
 * transport's edits change */
static const DAW_TEMPO_SEG *playing_seg(const SCREEN *screen) {
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  return daw_tempo_map_point(tempo_map,
                             daw_tempo_map_tick(tempo_map, screen->st.frame));
}

static int64_t bar_at(const SCREEN *screen, int64_t tick) {
  int64_t bar;
  int64_t beat;
  int64_t rest;
  daw_tempo_map_bbt(&screen->p->tempo, tick, &bar, &beat, &rest);

  return bar;
}

/* the bar's start at or before tick */
static int64_t bar_start(const SCREEN *screen, int64_t tick) {
  const DAW_ARR_GRID bar = {daw_arr_bar_ticks(screen->p, tick), 1};
  return daw_arr_snap(screen->p, bar, tick, -1);
}

int daw_screen_tempo_set(SCREEN *screen, int64_t tick, uint32_t bpm_milli,
                         uint32_t beats, uint32_t unit, uint64_t merge) {
  DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  const DAW_TEMPO_SEG was = *daw_tempo_map_point(tempo_map, tick);
  /* a point made inside a ramp ramps on, from the line's tempo there */
  const int split = was.tick != tick && was.ramp;
  const DAW_TEMPO rate =
      bpm_milli ? daw_tempo_bpm(bpm_milli, screen->p->rate)
      : split
          ? daw_tempo_bpm(daw_ui_tempo_bpm_at(screen->p, tick), screen->p->rate)
          : was.rate;
  const uint32_t beats_per_bar = beats ? beats : was.beats_per_bar;
  const uint32_t beat_unit = beats ? unit : was.beat_unit;

  if (was.tick == tick && was.rate.num == rate.num &&
      was.rate.den == rate.den && was.beats_per_bar == beats_per_bar &&
      was.beat_unit == beat_unit) {
    return 0;
  }

  daw_edit_begin(screen->h,
                 was.tick != tick ? "Insert tempo change"
                 : beats && (beats_per_bar != was.beats_per_bar ||
                             beat_unit != was.beat_unit)
                     ? "Set meter"
                     : "Set tempo",
                 merge);
  daw_edit_touch_array(screen->h, &tempo_map->segs, &tempo_map->n,
                       &tempo_map->cap, sizeof *tempo_map->segs);
  const int ok = daw_tempo_map_set_meter(tempo_map, tick, rate, beats_per_bar,
                                         beat_unit) &&
                 (!split || daw_tempo_map_set_ramp(tempo_map, tick, 1));

  daw_screen_done(screen);
  if (!ok) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return 0;
  }

  daw_screen_clips_changed(screen); /* the song in the new time, the loop too */
  return 1;
}

/* "128 4/4", the BPM without trailing zeros */
static void tempo_text(const SCREEN *screen, const DAW_TEMPO_SEG *seg,
                       char *buf, size_t len) {
  char bpm[32];
  snprintf(bpm, sizeof bpm, "%.2f",
           daw_tempo_bpm_milli(seg->rate, screen->p->rate) / 1000.0);
  char *end = bpm + strlen(bpm) - 1;

  while (*end == '0') {
    *end-- = '\0';
  }

  if (*end == '.') {
    *end = '\0';
  }

  snprintf(buf, len, "%s %u/%u", bpm, seg->beats_per_bar,
           seg->beat_unit ? seg->beat_unit : 4);
}

void daw_screen_tempo_prompt(SCREEN *screen, int64_t at) {
  const DAW_TEMPO_SEG *seg = at >= 0
                                 ? daw_tempo_map_point(&screen->p->tempo, at)
                                 : playing_seg(screen);
  tempo_text(screen, seg, screen->text_in, sizeof screen->text_in);
  screen->typing = 1;
  screen->typing_for = at >= 0 ? TYPE_TEMPO_AT : TYPE_TEMPO;
  screen->tempo_at = at;
}

void daw_screen_tempo_typed(SCREEN *screen) {
  uint32_t bpm = 0;
  uint32_t beats = 0;
  uint32_t unit = 4;
  const int got = daw_arr_tempo_parse(screen->text_in, &bpm, &beats, &unit);

  if (!got) {
    snprintf(screen->msg, sizeof screen->msg,
             "Not a tempo or meter: %.200s (120, 3/4, 97.5 6/8; 20 .. 999 BPM)",
             screen->text_in);
    return;
  }

  screen->typing = 0;
  const int64_t at = screen->typing_for == TYPE_TEMPO_AT
                         ? screen->tempo_at
                         : playing_seg(screen)->tick;
  daw_screen_tempo_set(screen, at, got & 1 ? bpm : 0, got & 2 ? beats : 0, unit,
                       0);
  char now[48];

  tempo_text(screen, daw_tempo_map_point(&screen->p->tempo, at), now,
             sizeof now);
  snprintf(screen->msg, sizeof screen->msg,
           "%s from bar %lld (ctrl+Z takes it back).", now,
           (long long)bar_at(screen, at));
}

/* the BPM the point from tick is, in thousandths */
static uint32_t bpm_of(const SCREEN *screen, int64_t tick) {
  return daw_tempo_bpm_milli(daw_tempo_map_point(&screen->p->tempo, tick)->rate,
                             screen->p->rate);
}

static uint32_t bpm_clamp(int64_t value) {
  return (uint32_t)(value < DAW_ARR_BPM_MIN   ? DAW_ARR_BPM_MIN
                    : value > DAW_ARR_BPM_MAX ? DAW_ARR_BPM_MAX
                                              : value);
}

void daw_screen_tempo_menu(SCREEN *screen, int row, int col) {
  screen->n_menu_text = 0;
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  const DAW_TEMPO_SEG *seg = playing_seg(screen);
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = 0;

  items[count++] = (CTUI_POPMENU_ITEM){.label = "&Tempo and meter...",
                                       .keys = "T",
                                       .act = DAW_SCREEN_ACT_TEMPO_TYPE};
  items[count++] = (CTUI_POPMENU_ITEM){.label = "&Double the tempo",
                                       .act = DAW_SCREEN_ACT_TEMPO_SCALE,
                                       .arg = 2};
  items[count++] = (CTUI_POPMENU_ITEM){.label = "&Halve the tempo",
                                       .act = DAW_SCREEN_ACT_TEMPO_SCALE,
                                       .arg = -2};
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  screen->menu_tick = bar_start(screen, screen->cursor);
  items[count++] =
      (CTUI_POPMENU_ITEM){.label = daw_screen_menu_text(
                              screen, "&Change from bar %lld (the cursor's)...",
                              (long long)bar_at(screen, screen->menu_tick)),
                          .act = DAW_SCREEN_ACT_TEMPO_AT};
  const size_t i = (size_t)(seg - tempo_map->segs);

  if (i > 0) {
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(screen, "&Remove the change at bar %lld",
                                      (long long)bar_at(screen, seg->tick)),
        .act = DAW_SCREEN_ACT_TEMPO_DROP,
        .arg = (int)i};
  }

  if (daw_tempo_map_next(tempo_map, seg)) {
    const int gi = (int)i;
    items[count++] =
        (CTUI_POPMENU_ITEM){.label = seg->ramp ? "&Step at the next change"
                                               : "&Ramp to the next change",
                            .act = DAW_SCREEN_ACT_TEMPO_RAMP,
                            .arg = gi * 2 + !seg->ramp};
  }

  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  items[count++] = (CTUI_POPMENU_ITEM){.label = screen->p->tempo_lane
                                                    ? "&Hide the tempo lane"
                                                    : "&Show the tempo lane",
                                       .keys = "Alt+T",
                                       .act = DAW_SCREEN_ACT_TEMPO_LANE};
  daw_screen_menu_show(screen, count, row, col);
}

void daw_screen_ruler_menu(SCREEN *screen, int64_t tick, int row, int col) {
  screen->n_menu_text = 0;
  const int64_t at = bar_start(screen, tick);
  const long long bar = (long long)bar_at(screen, at);

  screen->menu_tick = at;
  screen->menu_view = 0;
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = daw_screen_range_ruler_items(screen, items, tick);

  items[count++] = (CTUI_POPMENU_ITEM){
      .label = daw_screen_menu_text(screen, "&Loop bar %lld", bar),
      .act = DAW_SCREEN_ACT_LOOP_BAR};
  items[count++] =
      (CTUI_POPMENU_ITEM){.label = "Loop &off",
                          .keys = "Ctrl+L",
                          .act = DAW_SCREEN_ACT_LOOP_OFF,
                          .flags = screen->p->looping ? 0 : CTUI_POPMENU_OFF};
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  items[count++] =
      (CTUI_POPMENU_ITEM){.label = daw_screen_menu_text(
                              screen, "&Tempo / meter from bar %lld...", bar),
                          .act = DAW_SCREEN_ACT_TEMPO_AT};
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;

  for (size_t i = 1; i < tempo_map->n; i++) {
    if (!tempo_map->segs[i].step && tempo_map->segs[i].tick >= at &&
        tempo_map->segs[i].tick < at + daw_arr_bar_ticks(screen->p, at)) {
      char now[48];
      tempo_text(screen, &tempo_map->segs[i], now, sizeof now);
      items[count++] =
          (CTUI_POPMENU_ITEM){.label = daw_screen_menu_text(
                                  screen, "&Remove the change here (%s)", now),
                              .act = DAW_SCREEN_ACT_TEMPO_DROP,
                              .arg = (int)i};
    }
  }

  items[count++] =
      (CTUI_POPMENU_ITEM){.label = "Tempo &and meter (the playhead's)...",
                          .keys = "T",
                          .act = DAW_SCREEN_ACT_TEMPO_TYPE};
  items[count++] = (CTUI_POPMENU_ITEM){.label = screen->p->tempo_lane
                                                    ? "&Hide the tempo lane"
                                                    : "&Show the tempo lane",
                                       .keys = "Alt+T",
                                       .act = DAW_SCREEN_ACT_TEMPO_LANE};
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  const int idx = daw_screen_grid_items(screen, 0, screen->menu_sub[4]);

  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Grid", .sub = screen->menu_sub[4], .sub_count = idx};
  daw_screen_menu_show(screen, count, row, col);
}

static void tempo_act(SCREEN *screen, int act, int arg) {
  switch (act) {
  case DAW_SCREEN_ACT_TEMPO_TYPE:
    daw_screen_tempo_prompt(screen, -1);
    return;
  case DAW_SCREEN_ACT_TEMPO_SCALE: {
    const int64_t at = playing_seg(screen)->tick;
    const int64_t bpm = bpm_of(screen, at);

    daw_screen_tempo_set(screen, at, bpm_clamp(arg > 0 ? bpm * 2 : bpm / 2), 0,
                         0, 0);
    return;
  }

  case DAW_SCREEN_ACT_TEMPO_AT:
    daw_screen_tempo_prompt(screen, screen->menu_tick);
    return;
  case DAW_SCREEN_ACT_TEMPO_DROP: {
    DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
    if (arg <= 0 || (size_t)arg >= tempo_map->n) {
      return;
    }

    daw_screen_edit(screen, "Remove tempo change");
    daw_edit_touch_array(screen->h, &tempo_map->segs, &tempo_map->n,
                         &tempo_map->cap, sizeof *tempo_map->segs);
    daw_tempo_map_remove(tempo_map, (size_t)arg);
    daw_screen_done(screen);
    daw_screen_clips_changed(screen);

    return;
  }

  case DAW_SCREEN_ACT_TEMPO_RAMP: {
    const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
    const size_t i = (size_t)(arg / 2);

    if (arg >= 0 && i < tempo_map->n && !tempo_map->segs[i].step) {
      daw_screen_tempo_ramp(screen, tempo_map->segs[i].tick, arg & 1);
    }

    return;
  }

  case DAW_SCREEN_ACT_TEMPO_LANE:
    daw_screen_tempo_lane_toggle(screen);
    return;
  case DAW_SCREEN_ACT_LOOP_BAR:
    daw_screen_loop_set(screen, 1, screen->menu_tick,
                        screen->menu_tick +
                            daw_arr_bar_ticks(screen->p, screen->menu_tick));
    return;
  default: /* DAW_SCREEN_ACT_LOOP_OFF */
    daw_screen_loop_set(screen, 0, screen->p->loop[0], screen->p->loop[1]);
    return;
  }
}

/* --- the transport bar -------------------------------------------------- */

static int on(int col, int at, int w) { return col >= at && col < at + w; }

int daw_screen_transport_mouse(SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse, int col) {
  const int bpm = on(col, screen->bpm_col, screen->bpm_w);
  const int met = on(col, screen->meter_col, screen->meter_w);
  const int key = on(col, screen->key_col, screen->key_w);

  if (!bpm && !met && !key) {
    return 0;
  }

  const int fine = (mouse->mods & CTUI_MOD_SHIFT) != 0;
  const DAW_TEMPO_SEG *seg = playing_seg(screen);

  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int dir = mouse->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;
    const uint64_t merge =
        0x7e3b0ull ^ ((uint64_t)seg->tick << 8) ^ screen->gesture;

    if (bpm) {
      daw_screen_tempo_set(
          screen, seg->tick,
          bpm_clamp(bpm_of(screen, seg->tick) + dir * (fine ? 100 : 1000)), 0,
          0, merge);
    }

    else if (met) {
      const int64_t b = (int64_t)seg->beats_per_bar + dir;
      if (b >= 1 && b <= 64) {
        daw_screen_tempo_set(screen, seg->tick, 0, (uint32_t)b, seg->beat_unit,
                             merge);
      }
    }

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_PRESS) {
    return 1;
  }

  screen->gesture++;
  if (key) {
    daw_screen_key_menu(screen, mouse->row + 1, mouse->col);
  }

  else if (mouse->button == 2) {
    daw_screen_tempo_menu(screen, mouse->row + 1, mouse->col);
  }

  else if (mouse->button == 0 && met) {
    daw_screen_tempo_prompt(screen, -1);
  }

  else if (mouse->button == 0) {
    /* dragged across: a BPM a column (shift: a tenth); a click types */
    screen->td.on = 1;
    screen->td.moved = 0;
    screen->td.x0 = mouse->col;
    screen->td.tick = seg->tick;
    screen->td.bpm0 = bpm_of(screen, seg->tick);
    ctui_pointer_shape("ew-resize");
  }

  return 1;
}

int daw_screen_tempo_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse) {
  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
    const int delta = mouse->col - screen->td.x0;
    if (delta) {
      screen->td.moved = 1;
    }

    const int step = (mouse->mods & CTUI_MOD_SHIFT) ? 100 : 1000;
    daw_screen_tempo_set(
        screen, screen->td.tick,
        bpm_clamp((int64_t)screen->td.bpm0 + (int64_t)delta * step), 0, 0,
        0x7e3d0ull ^ screen->gesture);
    return 1;
  }

  if (mouse->action != CTUI_MOUSE_RELEASE && mouse->button >= 0) {
    return 1;
  }

  screen->td.on = 0;
  screen->gesture++;
  ctui_pointer_shape("default");

  if (!screen->td.moved) {
    daw_screen_tempo_prompt(screen, -1);
  }

  return 1;
}

/* --- the song's key ----------------------------------------------------- */

int daw_screen_key_items(SCREEN *screen, CTUI_POPMENU_ITEM *sub, int fit) {
  CTUI_POPMENU_ITEM *roots = screen->menu_sub[6];
  CTUI_POPMENU_ITEM *scales = screen->menu_sub[7];

  for (int i = 0; i < 12; i++) {
    roots[i] = (CTUI_POPMENU_ITEM){.label = daw_key_name(i),
                                   .act = DAW_SCREEN_ACT_KEY_ROOT,
                                   .arg = i,
                                   .flags = screen->p->key_root == i
                                                ? CTUI_POPMENU_CHECKED |
                                                      CTUI_POPMENU_RADIO
                                                : 0};
  }

  for (int i = 0; i < DAW_SCALES; i++) {
    scales[i] = (CTUI_POPMENU_ITEM){
        .label = i ? daw_scales[i].name : "None (every pitch)",
        .act = DAW_SCREEN_ACT_KEY_SCALE,
        .arg = i,
        .flags = screen->p->key_scale == i
                     ? CTUI_POPMENU_CHECKED | CTUI_POPMENU_RADIO
                     : 0};
  }

  const int none = !screen->p->key_scale;
  int count = 0;

  sub[count++] = (CTUI_POPMENU_ITEM){
      .label = daw_screen_menu_text(screen, "&Root: %s",
                                    daw_key_name(screen->p->key_root)),
      .sub = roots,
      .sub_count = 12};
  sub[count++] = (CTUI_POPMENU_ITEM){
      .label = daw_screen_menu_text(
          screen, "&Scale: %s",
          none ? "none" : daw_scales[screen->p->key_scale].name),
      .sub = scales,
      .sub_count = DAW_SCALES};
  sub[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Lock the notes to the key",
      .act = DAW_SCREEN_ACT_KEY_LOCK,
      .flags = (screen->p->key_lock ? CTUI_POPMENU_CHECKED : 0) |
               (none ? CTUI_POPMENU_OFF : 0)};

  if (fit) {
    sub[count++] = (CTUI_POPMENU_ITEM){
        .label = "&Fit notes to the key",
        .act = DAW_SCREEN_ACT_KEY_FIT,
        .flags = none || !screen->roll_clip ? CTUI_POPMENU_OFF : 0};
  }

  return count;
}

void daw_screen_key_menu(SCREEN *screen, int row, int col) {
  screen->n_menu_text = 0;
  const int count = daw_screen_key_items(screen, screen->menu_items, 0);

  daw_screen_menu_show(screen, count, row, col);
}

static void key_act(SCREEN *screen, int act, int arg) {
  DAW_PROJECT *project = screen->p;
  if (act == DAW_SCREEN_ACT_KEY_FIT) {
    daw_screen_roll_act(screen, DAW_SCREEN_ROLL_FIT); /* the roll's */
    return;
  }

  int *field = act == DAW_SCREEN_ACT_KEY_ROOT    ? &project->key_root
               : act == DAW_SCREEN_ACT_KEY_SCALE ? &project->key_scale
                                                 : &project->key_lock;
  const int to = act == DAW_SCREEN_ACT_KEY_LOCK ? !project->key_lock : arg;

  if (*field == to) {
    return;
  }

  daw_screen_edit(screen,
                  act == DAW_SCREEN_ACT_KEY_LOCK ? "Key lock" : "Set key");
  daw_edit_touch(screen->h, field, sizeof *field);
  *field = to;

  if (act == DAW_SCREEN_ACT_KEY_SCALE && !to && project->key_lock) {
    daw_edit_touch(screen->h, &project->key_lock, sizeof project->key_lock);
    project->key_lock = 0; /* no key: nothing to lock to */
  }

  daw_screen_done(screen);
  if (act != DAW_SCREEN_ACT_KEY_LOCK) {
    daw_screen_reinstall(screen); /* the MIDI effects read it (d11) */
  }

  if (!project->key_scale) {
    snprintf(screen->msg, sizeof screen->msg, "No key: every pitch alike.");
  }

  else {
    snprintf(screen->msg, sizeof screen->msg, "Key %s %s%s",
             daw_key_name(project->key_root),
             daw_scales[project->key_scale].name,
             project->key_lock ? ": the roll keeps notes in it"
                               : " (lock it to keep notes in it)");
  }
}

/* --- the dispatch ------------------------------------------------------- */

int daw_screen_menus_do(SCREEN *screen, const CTUI_POPMENU_ITEM *items) {
  const int act = items->act;
  if (act == DAW_SCREEN_ACT_BAR) {
    daw_screen_bar_do(screen, items->arg);
    return 1;
  }

  if (act == DAW_SCREEN_ACT_RECOVER) {
    if (items->arg) {
      daw_screen_recover(screen, screen->auto_old);
    }

    else {
      daw_autosave_answered(screen->auto_old);
      snprintf(screen->msg, sizeof screen->msg,
               "Dropped (a copy stays beside it).");
    }
  }

  else if (act >= DAW_SCREEN_ACT_GRID_WIDTH &&
           act <= DAW_SCREEN_ACT_GRID_SNAP) {
    grid_act(screen, act, items->arg);
  }

  else if (act >= DAW_SCREEN_ACT_TEMPO_TYPE && act <= DAW_SCREEN_ACT_LOOP_OFF) {
    tempo_act(screen, act, items->arg);
  }

  else if (act >= DAW_SCREEN_ACT_KEY_ROOT && act <= DAW_SCREEN_ACT_KEY_FIT) {
    key_act(screen, act, items->arg);
  }

  else if (act == DAW_SCREEN_ACT_ARR) {
    daw_screen_arranger_act(screen, items->arg);
  }

  else if (act == DAW_SCREEN_ACT_ROLL) {
    daw_screen_roll_act(screen, items->arg);
  }

  else if (act == DAW_SCREEN_ACT_DEV) {
    daw_screen_device_act(screen, screen->mfor.dev, items->arg);
  }

  else if (act == DAW_SCREEN_ACT_FREEZE_TAIL) {
    screen->p->freeze_tail_ms = items->arg > 0 ? (uint32_t)items->arg : 0;
    snprintf(screen->msg, sizeof screen->msg,
             items->arg > 0 ? "Freezing renders %.0f s of tail."
                            : "Freezing renders the tail until "
                              "it's quiet (or as long as its "
                              "devices say).",
             items->arg / 1000.0);
  }

  else if (act == DAW_SCREEN_ACT_DEV_ADD) {
    if (items->arg >= 0 && (size_t)items->arg < screen->pk.n) {
      const DAW_PICK_ENTRY *entry = &screen->pk.e[items->arg];
      daw_screen_add_device(screen, entry->type, entry->instrument,
                            screen->mfor.dev);
    }
  }

  else if (act == DAW_SCREEN_ACT_PICKER) {
    daw_screen_open_picker(screen);
    screen->pick_after =
        screen->mfor.into && screen->mfor.dev ? screen->mfor.dev->id : 0;
  }

  else {
    return 0;
  }

  return 1;
}
