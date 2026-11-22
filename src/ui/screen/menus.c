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

const char *daw_screen_menu_text(SCREEN *s, const char *fmt, ...) {
  if (s->n_menu_text >= (int)(sizeof s->menu_text / sizeof *s->menu_text)) {
    return "";
  }
  char *t = s->menu_text[s->n_menu_text++];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(t, sizeof s->menu_text[0], fmt, ap);
  va_end(ap);
  return t;
}

void daw_screen_menu_show(SCREEN *s, int n, int row, int col) {
  if (n <= 0) {
    return;
  }
  s->bar_open = -1;
  s->menu.style = &s->menu_style;
  ctui_popmenu_open(&s->menu, s->menu_items, n, row, col, s->popup_w.h,
                    s->popup_w.w);
}

/* --- the grid ----------------------------------------------------------- */

DAW_ARR_GRIDSET *daw_screen_gridset(SCREEN *s, int view) {
  return view ? &s->roll.time.grid : &s->view.grid;
}

/* view's grid now (the roll's on the song's bars, from its clip) */
static DAW_ARR_GRID grid_of(SCREEN *s, int view) {
  if (!view) {
    return daw_arr_grid(s->p, &s->view);
  }
  DAW_ARR_VIEW v = s->roll.time;
  v.left += s->roll_clip ? s->roll_clip->start : 0;
  return daw_arr_grid(s->p, &v);
}

int daw_screen_snaps(SCREEN *s, int view, unsigned mods) {
  return daw_screen_gridset(s, view)->snap != ((mods & CTUI_MOD_ALT) != 0);
}

/* kept with the project (as the folds are), said on the status line */
static void grid_changed(SCREEN *s, int view) {
  const DAW_ARR_GRIDSET *g = daw_screen_gridset(s, view);
  *(view ? &s->p->grid_roll : &s->p->grid_arrange) = *g;
  char name[32];
  daw_arr_grid_name(grid_of(s, view), name, sizeof name);
  snprintf(s->msg, sizeof s->msg, "%s grid: %s (%s%s)%s",
           view ? "The roll's" : "The Arrangement's", name,
           g->fixed ? "fixed" : daw_arr_width_name(g->width),
           g->triplet ? ", triplets" : "", g->snap ? "" : "  snap off");
}

int daw_screen_grid_items(SCREEN *s, int view, CTUI_POPMENU_ITEM *sub) {
  static const char *const WIDTH[DAW_ARR_WIDTHS] = {
      "Narro&west", "&Narrow", "&Medium", "&Wide", "Wides&t"};
  static const char *const FIXED[DAW_ARR_FIXED_N] = {
      "&8 Bars", "&4 Bars", "&2 Bars", "&1 Bar", "1/2",
      "1/4",     "1/8",     "1/16",    "1/32"};
  const DAW_ARR_GRIDSET *g = daw_screen_gridset(s, view);
  int n = 0;
  for (int i = 0; i < DAW_ARR_WIDTHS; i++) {
    sub[n++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(s, "Adaptive: %s", WIDTH[i]),
        .keys = i == 0 ? "Ctrl+1 Ctrl+2" : NULL,
        .act = DAW_SCREEN_ACT_GRID_WIDTH,
        .arg = view * 64 + i,
        .flags = !g->fixed && g->width == i
                     ? CTUI_POPMENU_CHECKED | CTUI_POPMENU_RADIO
                     : 0};
  }
  sub[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  for (int i = 0; i < DAW_ARR_FIXED_N; i++) {
    sub[n++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(s, "Fixed: %s", FIXED[i]),
        .keys = i == 0 ? "Ctrl+5" : NULL,
        .act = DAW_SCREEN_ACT_GRID_FIXED,
        .arg = view * 64 + i,
        .flags = g->fixed == daw_arr_fixed[i]
                     ? CTUI_POPMENU_CHECKED | CTUI_POPMENU_RADIO
                     : 0};
  }
  sub[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  sub[n++] =
      (CTUI_POPMENU_ITEM){.label = "T&riplet grid",
                          .keys = "Ctrl+3",
                          .act = DAW_SCREEN_ACT_GRID_TRIPLET,
                          .arg = view * 64,
                          .flags = g->triplet ? CTUI_POPMENU_CHECKED : 0};
  sub[n++] = (CTUI_POPMENU_ITEM){.label = "&Snap to grid",
                                 .keys = "Ctrl+4",
                                 .act = DAW_SCREEN_ACT_GRID_SNAP,
                                 .arg = view * 64,
                                 .flags = g->snap ? CTUI_POPMENU_CHECKED : 0};
  return n;
}

/* fixed at what the adaptive grid shows now (Ableton's ctrl+5) */
static int fixed_now(SCREEN *s, int view) {
  DAW_ARR_GRID g = grid_of(s, view);
  if (g.bars) {
    return g.bars >= 8 ? -8 : -g.bars;
  }
  const int64_t t =
      daw_screen_gridset(s, view)->triplet ? g.ticks * 3 / 2 : g.ticks;
  const int64_t d = t > 0 ? DAW_PPQN * 4 / t : 16;
  return d < 2 ? 2 : (d > 32 ? 32 : (int)d);
}

int daw_screen_grid_key(SCREEN *s, int view,
                        const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (k->type != CTUI_KEY_CHAR || !(k->mods & CTUI_MOD_CTRL) || k->ch < '1' ||
      k->ch > '5') {
    return 0;
  }
  DAW_ARR_GRIDSET *g = daw_screen_gridset(s, view);
  switch (k->ch) {
  case '1':
  case '2':
    daw_arr_grid_narrow(g, k->ch == '1' ? -1 : 1);
    break;
  case '3':
    g->triplet = !g->triplet;
    break;
  case '4':
    g->snap = !g->snap;
    break;
  default:
    g->fixed = g->fixed ? 0 : fixed_now(s, view);
    break;
  }
  grid_changed(s, view);
  return 1;
}

static void grid_act(SCREEN *s, int act, int arg) {
  const int view = arg / 64, what = arg % 64;
  DAW_ARR_GRIDSET *g = daw_screen_gridset(s, view);
  switch (act) {
  case DAW_SCREEN_ACT_GRID_WIDTH:
    g->fixed = 0;
    g->width = what;
    break;
  case DAW_SCREEN_ACT_GRID_FIXED:
    g->fixed = daw_arr_fixed[what < DAW_ARR_FIXED_N ? what : 0];
    break;
  case DAW_SCREEN_ACT_GRID_TRIPLET:
    g->triplet = !g->triplet;
    break;
  default:
    g->snap = !g->snap;
    break;
  }
  grid_changed(s, view);
}

/* --- the tempo and meter ------------------------------------------------ */

/* the point the playhead is in (a ramp's own in its steps): what the
 * transport's edits change */
static const DAW_TEMPO_SEG *playing_seg(const SCREEN *s) {
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  return daw_tempo_map_point(m, daw_tempo_map_tick(m, s->st.frame));
}

static int64_t bar_at(const SCREEN *s, int64_t tick) {
  int64_t bar, beat, rest;
  daw_tempo_map_bbt(&s->p->tempo, tick, &bar, &beat, &rest);
  return bar;
}

/* the bar's start at or before tick */
static int64_t bar_start(const SCREEN *s, int64_t tick) {
  const DAW_ARR_GRID bar = {daw_arr_bar_ticks(s->p, tick), 1};
  return daw_arr_snap(s->p, bar, tick, -1);
}

int daw_screen_tempo_set(SCREEN *s, int64_t tick, uint32_t bpm_milli,
                         uint32_t beats, uint32_t unit, uint64_t merge) {
  DAW_TEMPO_MAP *m = &s->p->tempo;
  const DAW_TEMPO_SEG was = *daw_tempo_map_point(m, tick);
  /* a point made inside a ramp ramps on, from the line's tempo there */
  const int split = was.tick != tick && was.ramp;
  const DAW_TEMPO rate =
      bpm_milli ? daw_tempo_bpm(bpm_milli, s->p->rate)
      : split   ? daw_tempo_bpm(daw_ui_tempo_bpm_at(s->p, tick), s->p->rate)
                : was.rate;
  const uint32_t b = beats ? beats : was.beats_per_bar;
  const uint32_t u = beats ? unit : was.beat_unit;
  if (was.tick == tick && was.rate.num == rate.num &&
      was.rate.den == rate.den && was.beats_per_bar == b &&
      was.beat_unit == u) {
    return 0;
  }
  daw_edit_begin(s->h,
                 was.tick != tick ? "Insert tempo change"
                 : beats && (b != was.beats_per_bar || u != was.beat_unit)
                     ? "Set meter"
                     : "Set tempo",
                 merge);
  daw_edit_touch_array(s->h, &m->segs, &m->n, &m->cap, sizeof *m->segs);
  const int ok = daw_tempo_map_set_meter(m, tick, rate, b, u) &&
                 (!split || daw_tempo_map_set_ramp(m, tick, 1));
  daw_screen_done(s);
  if (!ok) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return 0;
  }
  daw_screen_clips_changed(s); /* the song in the new time, the loop too */
  return 1;
}

/* "128 4/4", the BPM without trailing zeros */
static void tempo_text(const SCREEN *s, const DAW_TEMPO_SEG *g, char *buf,
                       size_t len) {
  char bpm[32];
  snprintf(bpm, sizeof bpm, "%.2f",
           daw_tempo_bpm_milli(g->rate, s->p->rate) / 1000.0);
  char *e = bpm + strlen(bpm) - 1;
  while (*e == '0') {
    *e-- = '\0';
  }
  if (*e == '.') {
    *e = '\0';
  }
  snprintf(buf, len, "%s %u/%u", bpm, g->beats_per_bar,
           g->beat_unit ? g->beat_unit : 4);
}

void daw_screen_tempo_prompt(SCREEN *s, int64_t at) {
  const DAW_TEMPO_SEG *g =
      at >= 0 ? daw_tempo_map_point(&s->p->tempo, at) : playing_seg(s);
  tempo_text(s, g, s->text_in, sizeof s->text_in);
  s->typing = 1;
  s->typing_for = at >= 0 ? TYPE_TEMPO_AT : TYPE_TEMPO;
  s->tempo_at = at;
}

void daw_screen_tempo_typed(SCREEN *s) {
  uint32_t bpm = 0, beats = 0, unit = 4;
  const int got = daw_arr_tempo_parse(s->text_in, &bpm, &beats, &unit);
  if (!got) {
    snprintf(s->msg, sizeof s->msg,
             "Not a tempo or meter: %.200s (120, 3/4, 97.5 6/8; 20 .. 999 BPM)",
             s->text_in);
    return;
  }
  s->typing = 0;
  const int64_t at =
      s->typing_for == TYPE_TEMPO_AT ? s->tempo_at : playing_seg(s)->tick;
  daw_screen_tempo_set(s, at, got & 1 ? bpm : 0, got & 2 ? beats : 0, unit, 0);
  char now[48];
  tempo_text(s, daw_tempo_map_point(&s->p->tempo, at), now, sizeof now);
  snprintf(s->msg, sizeof s->msg, "%s from bar %lld (ctrl+Z takes it back).",
           now, (long long)bar_at(s, at));
}

/* the BPM the point from tick is, in thousandths */
static uint32_t bpm_of(const SCREEN *s, int64_t tick) {
  return daw_tempo_bpm_milli(daw_tempo_map_point(&s->p->tempo, tick)->rate,
                             s->p->rate);
}

static uint32_t bpm_clamp(int64_t v) {
  return (uint32_t)(v < DAW_ARR_BPM_MIN   ? DAW_ARR_BPM_MIN
                    : v > DAW_ARR_BPM_MAX ? DAW_ARR_BPM_MAX
                                          : v);
}

void daw_screen_tempo_menu(SCREEN *s, int row, int col) {
  s->n_menu_text = 0;
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  const DAW_TEMPO_SEG *g = playing_seg(s);
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = 0;
  it[n++] = (CTUI_POPMENU_ITEM){.label = "&Tempo and meter...",
                                .keys = "T",
                                .act = DAW_SCREEN_ACT_TEMPO_TYPE};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "&Double the tempo",
                                .act = DAW_SCREEN_ACT_TEMPO_SCALE,
                                .arg = 2};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "&Halve the tempo",
                                .act = DAW_SCREEN_ACT_TEMPO_SCALE,
                                .arg = -2};
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  s->menu_tick = bar_start(s, s->cursor);
  it[n++] =
      (CTUI_POPMENU_ITEM){.label = daw_screen_menu_text(
                              s, "&Change from bar %lld (the cursor's)...",
                              (long long)bar_at(s, s->menu_tick)),
                          .act = DAW_SCREEN_ACT_TEMPO_AT};
  const size_t i = (size_t)(g - m->segs);
  if (i > 0) {
    it[n++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(s, "&Remove the change at bar %lld",
                                      (long long)bar_at(s, g->tick)),
        .act = DAW_SCREEN_ACT_TEMPO_DROP,
        .arg = (int)i};
  }
  if (daw_tempo_map_next(m, g)) {
    const int gi = (int)i;
    it[n++] = (CTUI_POPMENU_ITEM){.label = g->ramp ? "&Step at the next change"
                                                   : "&Ramp to the next change",
                                  .act = DAW_SCREEN_ACT_TEMPO_RAMP,
                                  .arg = gi * 2 + !g->ramp};
  }
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  it[n++] =
      (CTUI_POPMENU_ITEM){.label = s->p->tempo_lane ? "&Hide the tempo lane"
                                                    : "&Show the tempo lane",
                          .keys = "Alt+T",
                          .act = DAW_SCREEN_ACT_TEMPO_LANE};
  daw_screen_menu_show(s, n, row, col);
}

void daw_screen_ruler_menu(SCREEN *s, int64_t tick, int row, int col) {
  s->n_menu_text = 0;
  const int64_t at = bar_start(s, tick);
  const long long bar = (long long)bar_at(s, at);
  s->menu_tick = at;
  s->menu_view = 0;
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = daw_screen_range_ruler_items(s, it, tick);
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = daw_screen_menu_text(s, "&Loop bar %lld", bar),
      .act = DAW_SCREEN_ACT_LOOP_BAR};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "Loop &off",
                                .keys = "Ctrl+L",
                                .act = DAW_SCREEN_ACT_LOOP_OFF,
                                .flags = s->p->looping ? 0 : CTUI_POPMENU_OFF};
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = daw_screen_menu_text(s, "&Tempo / meter from bar %lld...", bar),
      .act = DAW_SCREEN_ACT_TEMPO_AT};
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  for (size_t i = 1; i < m->n; i++) {
    if (!m->segs[i].step && m->segs[i].tick >= at &&
        m->segs[i].tick < at + daw_arr_bar_ticks(s->p, at)) {
      char now[48];
      tempo_text(s, &m->segs[i], now, sizeof now);
      it[n++] = (CTUI_POPMENU_ITEM){
          .label = daw_screen_menu_text(s, "&Remove the change here (%s)", now),
          .act = DAW_SCREEN_ACT_TEMPO_DROP,
          .arg = (int)i};
    }
  }
  it[n++] = (CTUI_POPMENU_ITEM){.label = "Tempo &and meter (the playhead's)...",
                                .keys = "T",
                                .act = DAW_SCREEN_ACT_TEMPO_TYPE};
  it[n++] =
      (CTUI_POPMENU_ITEM){.label = s->p->tempo_lane ? "&Hide the tempo lane"
                                                    : "&Show the tempo lane",
                          .keys = "Alt+T",
                          .act = DAW_SCREEN_ACT_TEMPO_LANE};
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  const int k = daw_screen_grid_items(s, 0, s->menu_sub[4]);
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Grid", .sub = s->menu_sub[4], .sub_count = k};
  daw_screen_menu_show(s, n, row, col);
}

static void tempo_act(SCREEN *s, int act, int arg) {
  switch (act) {
  case DAW_SCREEN_ACT_TEMPO_TYPE:
    daw_screen_tempo_prompt(s, -1);
    return;
  case DAW_SCREEN_ACT_TEMPO_SCALE: {
    const int64_t at = playing_seg(s)->tick;
    const int64_t bpm = bpm_of(s, at);
    daw_screen_tempo_set(s, at, bpm_clamp(arg > 0 ? bpm * 2 : bpm / 2), 0, 0,
                         0);
    return;
  }
  case DAW_SCREEN_ACT_TEMPO_AT:
    daw_screen_tempo_prompt(s, s->menu_tick);
    return;
  case DAW_SCREEN_ACT_TEMPO_DROP: {
    DAW_TEMPO_MAP *m = &s->p->tempo;
    if (arg <= 0 || (size_t)arg >= m->n) {
      return;
    }
    daw_screen_edit(s, "Remove tempo change");
    daw_edit_touch_array(s->h, &m->segs, &m->n, &m->cap, sizeof *m->segs);
    daw_tempo_map_remove(m, (size_t)arg);
    daw_screen_done(s);
    daw_screen_clips_changed(s);
    return;
  }
  case DAW_SCREEN_ACT_TEMPO_RAMP: {
    const DAW_TEMPO_MAP *m = &s->p->tempo;
    const size_t i = (size_t)(arg / 2);
    if (arg >= 0 && i < m->n && !m->segs[i].step) {
      daw_screen_tempo_ramp(s, m->segs[i].tick, arg & 1);
    }
    return;
  }
  case DAW_SCREEN_ACT_TEMPO_LANE:
    daw_screen_tempo_lane_toggle(s);
    return;
  case DAW_SCREEN_ACT_LOOP_BAR:
    daw_screen_loop_set(s, 1, s->menu_tick,
                        s->menu_tick + daw_arr_bar_ticks(s->p, s->menu_tick));
    return;
  default: /* DAW_SCREEN_ACT_LOOP_OFF */
    daw_screen_loop_set(s, 0, s->p->loop[0], s->p->loop[1]);
    return;
  }
}

/* --- the transport bar -------------------------------------------------- */

static int on(int col, int at, int w) { return col >= at && col < at + w; }

int daw_screen_transport_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                               int col) {
  const int bpm = on(col, s->bpm_col, s->bpm_w);
  const int met = on(col, s->meter_col, s->meter_w);
  const int key = on(col, s->key_col, s->key_w);
  if (!bpm && !met && !key) {
    return 0;
  }
  const int fine = (m->mods & CTUI_MOD_SHIFT) != 0;
  const DAW_TEMPO_SEG *g = playing_seg(s);
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int dir = m->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;
    const uint64_t merge = 0x7e3b0ull ^ ((uint64_t)g->tick << 8) ^ s->gesture;
    if (bpm) {
      daw_screen_tempo_set(
          s, g->tick, bpm_clamp(bpm_of(s, g->tick) + dir * (fine ? 100 : 1000)),
          0, 0, merge);
    } else if (met) {
      const int64_t b = (int64_t)g->beats_per_bar + dir;
      if (b >= 1 && b <= 64) {
        daw_screen_tempo_set(s, g->tick, 0, (uint32_t)b, g->beat_unit, merge);
      }
    }
    return 1;
  }
  if (m->action != CTUI_MOUSE_PRESS) {
    return 1;
  }
  s->gesture++;
  if (key) {
    daw_screen_key_menu(s, m->row + 1, m->col);
  } else if (m->button == 2) {
    daw_screen_tempo_menu(s, m->row + 1, m->col);
  } else if (m->button == 0 && met) {
    daw_screen_tempo_prompt(s, -1);
  } else if (m->button == 0) {
    /* dragged across: a BPM a column (shift: a tenth); a click types */
    s->td.on = 1;
    s->td.moved = 0;
    s->td.x0 = m->col;
    s->td.tick = g->tick;
    s->td.bpm0 = bpm_of(s, g->tick);
    ctui_pointer_shape("ew-resize");
  }
  return 1;
}

int daw_screen_tempo_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
    const int d = m->col - s->td.x0;
    if (d) {
      s->td.moved = 1;
    }
    const int step = (m->mods & CTUI_MOD_SHIFT) ? 100 : 1000;
    daw_screen_tempo_set(s, s->td.tick,
                         bpm_clamp((int64_t)s->td.bpm0 + (int64_t)d * step), 0,
                         0, 0x7e3d0ull ^ s->gesture);
    return 1;
  }
  if (m->action != CTUI_MOUSE_RELEASE && m->button >= 0) {
    return 1;
  }
  s->td.on = 0;
  s->gesture++;
  ctui_pointer_shape("default");
  if (!s->td.moved) {
    daw_screen_tempo_prompt(s, -1);
  }
  return 1;
}

/* --- the song's key ----------------------------------------------------- */

int daw_screen_key_items(SCREEN *s, CTUI_POPMENU_ITEM *sub, int fit) {
  CTUI_POPMENU_ITEM *roots = s->menu_sub[6], *scales = s->menu_sub[7];
  for (int i = 0; i < 12; i++) {
    roots[i] = (CTUI_POPMENU_ITEM){
        .label = daw_key_name(i),
        .act = DAW_SCREEN_ACT_KEY_ROOT,
        .arg = i,
        .flags = s->p->key_root == i ? CTUI_POPMENU_CHECKED | CTUI_POPMENU_RADIO
                                     : 0};
  }
  for (int i = 0; i < DAW_SCALES; i++) {
    scales[i] = (CTUI_POPMENU_ITEM){
        .label = i ? daw_scales[i].name : "None (every pitch)",
        .act = DAW_SCREEN_ACT_KEY_SCALE,
        .arg = i,
        .flags = s->p->key_scale == i
                     ? CTUI_POPMENU_CHECKED | CTUI_POPMENU_RADIO
                     : 0};
  }
  const int none = !s->p->key_scale;
  int n = 0;
  sub[n++] =
      (CTUI_POPMENU_ITEM){.label = daw_screen_menu_text(
                              s, "&Root: %s", daw_key_name(s->p->key_root)),
                          .sub = roots,
                          .sub_count = 12};
  sub[n++] = (CTUI_POPMENU_ITEM){
      .label = daw_screen_menu_text(
          s, "&Scale: %s", none ? "none" : daw_scales[s->p->key_scale].name),
      .sub = scales,
      .sub_count = DAW_SCALES};
  sub[n++] =
      (CTUI_POPMENU_ITEM){.label = "&Lock the notes to the key",
                          .act = DAW_SCREEN_ACT_KEY_LOCK,
                          .flags = (s->p->key_lock ? CTUI_POPMENU_CHECKED : 0) |
                                   (none ? CTUI_POPMENU_OFF : 0)};
  if (fit) {
    sub[n++] = (CTUI_POPMENU_ITEM){
        .label = "&Fit notes to the key",
        .act = DAW_SCREEN_ACT_KEY_FIT,
        .flags = none || !s->roll_clip ? CTUI_POPMENU_OFF : 0};
  }
  return n;
}

void daw_screen_key_menu(SCREEN *s, int row, int col) {
  s->n_menu_text = 0;
  const int n = daw_screen_key_items(s, s->menu_items, 0);
  daw_screen_menu_show(s, n, row, col);
}

static void key_act(SCREEN *s, int act, int arg) {
  DAW_PROJECT *p = s->p;
  if (act == DAW_SCREEN_ACT_KEY_FIT) {
    daw_screen_roll_act(s, DAW_SCREEN_ROLL_FIT); /* the roll's */
    return;
  }
  int *field = act == DAW_SCREEN_ACT_KEY_ROOT    ? &p->key_root
               : act == DAW_SCREEN_ACT_KEY_SCALE ? &p->key_scale
                                                 : &p->key_lock;
  const int to = act == DAW_SCREEN_ACT_KEY_LOCK ? !p->key_lock : arg;
  if (*field == to) {
    return;
  }
  daw_screen_edit(s, act == DAW_SCREEN_ACT_KEY_LOCK ? "Key lock" : "Set key");
  daw_edit_touch(s->h, field, sizeof *field);
  *field = to;
  if (act == DAW_SCREEN_ACT_KEY_SCALE && !to && p->key_lock) {
    daw_edit_touch(s->h, &p->key_lock, sizeof p->key_lock);
    p->key_lock = 0; /* no key: nothing to lock to */
  }
  daw_screen_done(s);
  if (act != DAW_SCREEN_ACT_KEY_LOCK) {
    daw_screen_reinstall(s); /* the MIDI effects read it (d11) */
  }
  if (!p->key_scale) {
    snprintf(s->msg, sizeof s->msg, "No key: every pitch alike.");
  } else {
    snprintf(s->msg, sizeof s->msg, "Key %s %s%s", daw_key_name(p->key_root),
             daw_scales[p->key_scale].name,
             p->key_lock ? ": the roll keeps notes in it"
                         : " (lock it to keep notes in it)");
  }
}

/* --- the dispatch ------------------------------------------------------- */

int daw_screen_menus_do(SCREEN *s, const CTUI_POPMENU_ITEM *it) {
  const int act = it->act;
  if (act == DAW_SCREEN_ACT_BAR) {
    daw_screen_bar_do(s, it->arg);
    return 1;
  }
  if (act == DAW_SCREEN_ACT_RECOVER) {
    if (it->arg) {
      daw_screen_recover(s, s->auto_old);
    } else {
      daw_autosave_answered(s->auto_old);
      snprintf(s->msg, sizeof s->msg, "Dropped (a copy stays beside it).");
    }
  } else if (act >= DAW_SCREEN_ACT_GRID_WIDTH &&
             act <= DAW_SCREEN_ACT_GRID_SNAP) {
    grid_act(s, act, it->arg);
  } else if (act >= DAW_SCREEN_ACT_TEMPO_TYPE &&
             act <= DAW_SCREEN_ACT_LOOP_OFF) {
    tempo_act(s, act, it->arg);
  } else if (act >= DAW_SCREEN_ACT_KEY_ROOT && act <= DAW_SCREEN_ACT_KEY_FIT) {
    key_act(s, act, it->arg);
  } else if (act == DAW_SCREEN_ACT_ARR) {
    daw_screen_arranger_act(s, it->arg);
  } else if (act == DAW_SCREEN_ACT_ROLL) {
    daw_screen_roll_act(s, it->arg);
  } else if (act == DAW_SCREEN_ACT_DEV) {
    daw_screen_device_act(s, s->mfor.dev, it->arg);
  } else if (act == DAW_SCREEN_ACT_FREEZE_TAIL) {
    s->p->freeze_tail_ms = it->arg > 0 ? (uint32_t)it->arg : 0;
    snprintf(s->msg, sizeof s->msg,
             it->arg > 0 ? "Freezing renders %.0f s of tail."
                         : "Freezing renders the tail until "
                           "it's quiet (or as long as its "
                           "devices say).",
             it->arg / 1000.0);
  } else if (act == DAW_SCREEN_ACT_DEV_ADD) {
    if (it->arg >= 0 && (size_t)it->arg < s->pk.n) {
      const DAW_PICK_ENTRY *e = &s->pk.e[it->arg];
      daw_screen_add_device(s, e->type, e->instrument, s->mfor.dev);
    }
  } else if (act == DAW_SCREEN_ACT_PICKER) {
    daw_screen_open_picker(s);
    s->pick_after = s->mfor.into && s->mfor.dev ? s->mfor.dev->id : 0;
  } else {
    return 0;
  }
  return 1;
}
