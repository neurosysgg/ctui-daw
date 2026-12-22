#define _POSIX_C_SOURCE 200809L

/* The selected track's device chain: its panels and knobs drawn, a
 * knob turned, typed, stepped; the edits on its devices (add, remove,
 * bypass, sidechains, grouping), macros, MIDI learn and presets. */

#include "screen_internal.h"

#include "ui/palette.h"

/* the bridge of a plugin device's instance in the plan playing, NULL */
static DAW_BRIDGE *bridge(const SCREEN *s, const DAW_DEVICE *d) {
  const DAW_PLAN *pl = d->type->plugin ? daw_engine_plan(s->e) : NULL;
  void *st = pl ? (void *)daw_plan_state(pl, d->id) : NULL;
  return st ? daw_bridge_of(st) : NULL;
}

void daw_screen_param_text(const SCREEN *s, const DAW_DEVICE *d, uint32_t i,
                           float v, char *buf, size_t cap) {
  DAW_BRIDGE *b = bridge(s, d);
  if (daw_ui_macro_note(s->p, d, i, v, buf, cap)) {
    return;
  }
  if (!b || !daw_vst3_bridge_text(b, d->type, i, v, buf, cap)) {
    daw_param_text(&d->type->params[i], v, buf, cap);
  }
}

int daw_screen_param_parse(const SCREEN *s, const DAW_DEVICE *d, uint32_t i,
                           const char *text, float *v) {
  DAW_BRIDGE *b = bridge(s, d);
  return daw_ui_macro_note_parse(s->p, d, i, text, v) ||
         (b && daw_vst3_bridge_parse(b, d->type, i, text, v)) ||
         daw_param_parse(&d->type->params[i], text, v);
}

void daw_screen_device_param(SCREEN *s, DAW_DEVICE *d, uint32_t param,
                             float v) {
  const DAW_PARAM_INFO *pi = &d->type->params[param];
  v = daw_ui_macro_snap(s->p, d, param, v);
  /* the same knob turned on in one gesture: one undo */
  const uint32_t kp = s->key_param ? s->key_param - 1 : param;
  const uint64_t key = ((uint64_t)d->id * 0x9e3779b97f4a7c15u) ^
                       ((uint64_t)kp << 48) ^ (s->gesture << 1);
  char label[96];
  snprintf(label, sizeof label, "Change %s", daw_ui_label(pi));
  daw_edit_begin(s->h, label, key | 1);
  daw_edit_touch_params(s->h, d);
  const int moved = daw_ui_param_move(s->p, d, param, v);
  /* moved by hand (d5c): recorded into its lane, or the lane overridden */
  if (moved > 0) {
    daw_screen_auto_moved(s, daw_screen_device_track(s, d->id), DAW_AUTO_DEVICE,
                          d->id, param, d->params[param]);
  }
  daw_screen_done(s);
  switch (moved) {
  case 1: /* a rack's macro fans out on the realtime side, its selector
           * moves its chains' gains (d9a) */
    if (pi->flags & DAW_PARAM_REBUILD) {
      /* a new instance (a convolver's response made again): once the
       * drag ends, not every step of it */
      if (s->drag) {
        s->rebuild = 1;
      } else {
        daw_screen_reinstall(s);
      }
      break;
    }
    daw_engine_param(s->e, d->id, param, d->params[param]);
    break;
  case -1: {
    int n = 0;
    char name[32];
    daw_ui_mapping(s->p, d, param, &n, name, sizeof name);
    snprintf(s->msg, sizeof s->msg, "Macro %d moves it (%d again frees it).", n,
             n);
    break;
  }
  default:
    break;
  }
}

void daw_screen_set_param(SCREEN *s, int slot, float v) {
  const DAW_UI_SLOT *sl = &s->lo.slot[slot];
  DAW_DEVICE *d = s->lo.panel[sl->panel].dev;
  if (!d) { /* the chain's mixer: a track's heard at once */
    daw_screen_mixer_set(s, s->lo.panel[sl->panel].mixer, (int)sl->param, v);
    return;
  }
  daw_screen_device_param(s, d, sl->param, v);
}

/* slot's parameter; its device in *dev (NULL: a mixer's) */
const DAW_PARAM_INFO *daw_screen_slot_info(const SCREEN *s, int slot,
                                           DAW_DEVICE **dev) {
  if (dev) {
    *dev = s->lo.panel[s->lo.slot[slot].panel].dev;
  }
  return daw_ui_slot_info(&s->lo, slot);
}

float daw_screen_slot_value(const SCREEN *s, int slot) {
  /* a knob with its lane on (d5c) shows the lane's value at the playhead */
  const float v = daw_ui_slot_value(&s->lo, slot);
  const DAW_UI_SLOT *sl = &s->lo.slot[slot];
  const DAW_UI_PANEL *p = &s->lo.panel[sl->panel];
  const DAW_TRACK *t = s->track >= 0 && s->track < (int)s->p->n_tracks
                           ? s->p->tracks[s->track]
                           : NULL;
  if (p->dev) {
    return daw_screen_auto_value(s, t, DAW_AUTO_DEVICE, p->dev->id, sl->param,
                                 v);
  }
  return t && p->mixer == &t->chain.mixer
             ? daw_screen_auto_value(s, t, DAW_AUTO_MIXER, 0, sl->param, v)
             : v;
}

/* chain-area cell (r, c) on the screen, clipped: 0 outside */
static int area_cell(const SCREEN *s, int r, int col, int *sr, int *sc) {
  *sr = s->area_row + r;
  *sc = s->area_col + col - s->scroll;
  return r >= 0 && r < s->area_h && col - s->scroll >= 0 &&
         col - s->scroll < s->area_w;
}

static void area_put(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                     const char *str, const CTUI_CELL *st) {
  int sr, sc;
  if (area_cell(s, r, col, &sr, &sc)) {
    daw_screen_put(s, c, sr, sc, str, st);
  }
}

/* a device drawn off: bypassed, or its track frozen (d9e: greyed, its
 * knobs locked) */
static int dev_off(SCREEN *s, const DAW_DEVICE *d) {
  const DAW_TRACK *t = daw_screen_track(s);
  return d->bypass || (t && t->frozen);
}

/* a string over width cells of the area, cut at its right edge */
static void area_text(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                      const char *str, int width, const CTUI_CELL *st,
                      int centre) {
  int sr, sc;
  if (!area_cell(s, r, col, &sr, &sc)) {
    return;
  }
  int room = s->area_col + s->area_w - sc;
  width = width < room ? width : room;
  if (centre) {
    daw_screen_put_mid(s, c, sr, sc, str, width, st);
  } else {
    daw_screen_put_cut(s, c, sr, sc, str, width, st);
  }
}

int daw_screen_area_cell(const SCREEN *s, int r, int col, int *sr, int *sc) {
  return area_cell(s, r, col, sr, sc);
}

int daw_screen_area_any(const SCREEN *s, int r, int col, int cols, int rows) {
  const int x = col - s->scroll;
  return cols > 0 && rows > 0 && r < s->area_h && r + rows > 0 &&
         x < s->area_w && x + cols > 0;
}

int daw_screen_area_pic(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                        unsigned id, int cols, int rows) {
  const int x = col - s->scroll;
  const int c0 = x < 0 ? -x : 0, r0 = r < 0 ? -r : 0;
  const int c1 = x + cols > s->area_w ? s->area_w - x : cols;
  const int r1 = r + rows > s->area_h ? s->area_h - r : rows;
  if (!id || c0 >= c1 || r0 >= r1) {
    return 0;
  }
  return ctui_drawn_put_part(&s->w, c, s->area_row + r + r0,
                             s->area_col + x + c0, id, rows, r0, c0, c1 - c0,
                             r1 - r0, CTUI_COLOR_DEFAULT);
}

int daw_screen_area_drawn(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                          const CTUI_LOOK_CONTROL *ctl, int cols, int rows) {
  if (!ctui_drawn_on() || !daw_screen_area_any(s, r, col, cols, rows)) {
    return 0;
  }
  return daw_screen_area_pic(s, c, r, col,
                             ctui_drawn_id(ctl, ctui_drawn_look(), cols, rows),
                             cols, rows);
}

void daw_screen_area_text(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                          const char *str, int width, const CTUI_CELL *st,
                          int centre) {
  area_text(s, c, r, col, str, width, st, centre);
}

/* str upright from (r0, col) down to r1 (a codepoint a row: names are
 * narrow), a "▸" first -- what unfolds it */
static void upright(SCREEN *s, CTUI_COMPOSITOR *c, int r0, int r1, int col,
                    const char *str, const CTUI_CELL *st) {
  area_put(s, c, r0, col, "▸", &s->accent);
  for (int r = r0 + 1; r <= r1 && *str; r++) {
    uint32_t cp;
    char g[8];
    str += ctui_utf8_decode(str, &cp);
    g[ctui_utf8_encode(cp, g)] = '\0';
    area_put(s, c, r, col, g, st);
  }
}

/* p's outline as the look's group box (95's etched edge) under the text,
 * along its cells' outer sides -- its title and its groups' names inside
 * it -- the part in view, a side scrolled off left open: 0 when the look
 * isn't drawn here */
static int etched(SCREEN *s, const DAW_UI_PANEL *p) {
  const int c0 = p->col, c1 = p->col + p->w - 1;
  const int v0 = c0 > s->scroll ? c0 : s->scroll;
  const int v1 =
      c1 < s->scroll + s->area_w - 1 ? c1 : s->scroll + s->area_w - 1;
  if (!daw_screen_look_drawn(s)) {
    return 0;
  }
  for (int y = p->row; y < p->row + p->h && v0 <= v1; y++) {
    if (y < 0 || y >= s->area_h) {
      continue;
    }
    CTUI_LOOK_CONTROL ctl = ctui_look_box_row(CTUI_LOOK_BOX_GROOVE, v1 - v0 + 1,
                                              y - p->row, p->h, 0, 0);
    /* 2 px: both lines of the etch (1 px is its shadow alone on the lit
     * sides, lost on a dark background) */
    ctl.place |=
        CTUI_LOOK_BOX_FLUSH | CTUI_LOOK_BOX_FLUSH_X | CTUI_LOOK_BOX_THICK;
    ctl.sides &= (uint8_t)~((v0 > c0 ? 1 << 3 : 0) | (v1 < c1 ? 1 << 1 : 0));
    if (!daw_screen_under(s, s->area_row + y, s->area_col + v0 - s->scroll,
                          &ctl, v1 - v0 + 1, CTUI_DRAWN_UNDER_Z - 8)) {
      return 0;
    }
  }
  return 1;
}

/* what d is dragged by, at (r, col): lit while it's selected, none on a
 * frozen track */
static void handle(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                   const DAW_DEVICE *d) {
  const DAW_TRACK *t = daw_screen_track(s);
  if (!t || !t->frozen) {
    area_put(s, c, r, col, "⠿",
             d == daw_screen_selected(s) ? &s->accent : &s->dim);
  }
}

/* a rack's strip (layout.h's DAW_UI_STRIP_*: the bracket, its switch,
 * fold, list and knobs toggles, its name upright) and its closing bracket */
static void strip(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_PANEL *p) {
  const CTUI_CELL *f = &s->frame;
  const int r0 = p->row, r1 = p->row + p->h - 1, c0 = p->col,
            c1 = p->col + p->w - 1, off = dev_off(s, p->dev);
  for (int y = r0 + 1; y < r1; y++) {
    area_put(s, c, y, c0, "│", f);
    area_put(s, c, y, c1, "│", f);
  }
  area_put(s, c, r0, c0, "┌", f);
  area_put(s, c, r1, c0, "└", f);
  area_put(s, c, r0, c1, "┐", f);
  area_put(s, c, r1, c1, "┘", f);
  const int x = c0 + 1;
  area_put(s, c, r0 + DAW_UI_STRIP_POWER, x, off ? "○" : "●",
           off ? &s->dim : &s->accent);
  area_put(s, c, r0 + DAW_UI_STRIP_FOLD, x, "▾", &s->text);
  area_put(s, c, r0 + DAW_UI_STRIP_LIST, x, "≡",
           p->list ? &s->accent : &s->dim);
  area_put(s, c, r0 + DAW_UI_STRIP_KNOBS, x, "◎",
           p->knobs ? &s->accent : &s->dim);
  char title[300];
  const char *str = daw_device_title(p->dev, title, sizeof title);
  for (int r = r0 + DAW_UI_STRIP_NAME; r < r1 && *str; r++) {
    uint32_t cp;
    char g[8];
    str += ctui_utf8_decode(str, &cp);
    g[ctui_utf8_encode(cp, g)] = '\0';
    area_put(s, c, r, x, g, off ? &s->dim : &s->text);
  }
  handle(s, c, r1, x, p->dev);
}

/* where the device dragged would land: a line down the gap there */
static void drop_mark(SCREEN *s, CTUI_COMPOSITOR *c) {
  int col, row, h;
  if (!daw_screen_device_drop(s, &col, &row, &h)) {
    return;
  }
  for (int r = row; r < row + h; r++) {
    area_put(s, c, r, col, "┃", &s->accent);
  }
}

static void frame(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_PANEL *panel) {
  const CTUI_CELL *f = &s->frame;
  DAW_UI_PANEL own;
  const DAW_UI_PANEL *p = panel;
  /* a rack's own part framed as a device's is, its switch on its strip */
  const int rack = p->dev && p->dev->type->role == DAW_ROLE_RACK && !p->folded;
  if (rack) {
    strip(s, c, p);
    if (!p->own_w) {
      return;
    }
    own = *p;
    own.col = p->own_col;
    own.w = p->own_w;
    p = &own;
  }
  int r0 = p->row, r1 = p->row + p->h - 1, c0 = p->col, c1 = p->col + p->w - 1;
  if (!etched(s, p)) {
    for (int x = c0 + 1; x < c1; x++) {
      area_put(s, c, r0, x, "─", f);
      area_put(s, c, r1, x, "─", f);
    }
    for (int y = r0 + 1; y < r1; y++) {
      area_put(s, c, y, c0, "│", f);
      area_put(s, c, y, c1, "│", f);
    }
    area_put(s, c, r0, c0, "┌", f);
    area_put(s, c, r0, c1, "┐", f);
    area_put(s, c, r1, c0, "└", f);
    area_put(s, c, r1, c1, "┘", f);
  }
  /* a thin line between its groups, joining the edges (the look's etch
   * has no joins: the line alone); the title written over it after */
  const int drawn = daw_screen_look_drawn(s);
  for (int g = 1; p->dev && !p->folded && g < p->n_groups; g++) {
    const int x = p->groups[g].col - DAW_UI_GROUP_GAP;
    for (int y = r0 + 1; y < r1; y++) {
      area_put(s, c, y, x, "│", f);
    }
    if (!drawn) {
      area_put(s, c, r0, x, "┬", f);
      area_put(s, c, r1, x, "┴", f);
    }
  }
  if (!p->dev) {
    area_text(s, c, r0, c0 + 1, " Mixer ", p->w - 2,
              p->mixer->mute ? &s->dim : &s->text, 0);
    return;
  }
  if (!rack) {
    area_put(s, c, r0, c0 + 1, dev_off(s, p->dev) ? "○" : "●",
             dev_off(s, p->dev) ? &s->dim : &s->accent);
  }
  char name[400], title[300];
  const char *dn = daw_device_title(p->dev, title, sizeof title);
  if (p->folded) { /* its name upright (d10a) */
    upright(s, c, r0 + 1, r1 - 1, c0 + 1, dn,
            dev_off(s, p->dev) ? &s->dim : &s->text);
    handle(s, c, r1, c0 + 1, p->dev);
    return;
  }
  /* a rack's is on its strip: its own part's title starts after the corner */
  const int name_x = c0 + DAW_UI_HANDLE_X + (rack ? 0 : 1);
  if (!rack) {
    handle(s, c, r0, c0 + DAW_UI_HANDLE_X, p->dev);
  }
  const DAW_ROUTE *r = daw_ui_route(p->dev, NULL);
  const DAW_TRACK *from = r ? daw_ui_track_by_id(s->p, r->track) : NULL;
  snprintf(name, sizeof name, " %s ", dn);
  if (from) {
    char src[300];
    snprintf(src, sizeof src, "← %s%s", from->name,
             r->tap == DAW_TAP_POST_MIXER ? " (mixer)" : "");
    if (ctui_utf8_width(dn) + ctui_utf8_width(src) + 3 <= c1 - name_x) {
      snprintf(name, sizeof name, " %s %s ", dn, src);
    } else { /* too narrow: its source on the bottom edge */
      char edge[304];
      snprintf(edge, sizeof edge, " %s ", src);
      area_text(s, c, r1, c0 + 1, edge, p->w - 2,
                dev_off(s, p->dev) ? &s->dim : &s->text, 0);
    }
  }
  if (p->dev->type->sends_midi) {
    /* a MIDI Out's port on the bottom edge (m4a; k picks it) */
    char port[200], edge[420];
    daw_ui_port_label(p->dev, s->ui_ports, s->n_ports, port, sizeof port);
    snprintf(edge, sizeof edge, " → %s ", port);
    if (p->dev->type->takes_audio) {
      /* and an External Instrument's input (m4c; K picks it) */
      char input[192];
      daw_ui_input_label(&p->dev->audio_in, s->ui_srcs, s->n_srcs, input,
                         sizeof input);
      snprintf(edge, sizeof edge, " → %s ← %s ", port, input);
    }
    area_text(s, c, r1, c0 + 1, edge, p->w - 2,
              dev_off(s, p->dev) || !p->dev->port ? &s->dim : &s->text, 0);
  }
  area_text(s, c, r0, name_x, name, c1 - name_x,
            dev_off(s, p->dev) ? &s->dim : &s->text, 0);
  const int name_w = ctui_utf8_width(name);
  for (int g = 1; !drawn && g < p->n_groups; g++) { /* a join at its end */
    if (p->groups[g].col - DAW_UI_GROUP_GAP == name_x + name_w - 1) {
      area_put(s, c, r0, name_x + name_w - 1, "┬", f);
    }
  }
  /* a plugin's latency, or that it crashed, at the top edge's end */
  if (p->dev->type->plugin) {
    char st[96];
    const DAW_PLUGIN_STATUS ps =
        daw_screen_plugin_status(s, p->dev, st, sizeof st);
    /* running: " 5.3 ms ⧉ ┐" -- its own editor's mark, lit while shown
     * (a click there, or e, toggles it) */
    const int run = ps == DAW_PLUGIN_RUNNING && p->w > 10;
    const int w = ctui_utf8_width(st), end = run ? c1 - 3 : c1;
    if (w && w < p->w - 9) {
      area_text(s, c, r0, end - w, st, w, run ? &s->dim : &s->warn, 0);
    }
    if (run) {
      area_put(s, c, r0, c1 - 3, " ", &s->frame);
      area_put(s, c, r0, c1 - 2, "⧉",
               daw_plugins_editor_shown(p->dev, daw_engine_plan(s->e))
                   ? &s->accent
                   : &s->dim);
      area_put(s, c, r0, c1 - 1, " ", &s->frame);
    }
  } else if (p->w > 10) {
    /* a built-in's latency (d9c: a lookahead), there too */
    const uint32_t lat =
        daw_plan_device_latency(daw_engine_plan(s->e), p->dev->id);
    char st[32];
    daw_screen_ms_text(s, lat, st, sizeof st);
    const int w = ctui_utf8_width(st);
    if (lat && name_x + name_w <= c1 - w) { /* beside the name */
      area_text(s, c, r0, c1 - w, st, w, &s->dim, 0);
    } else if (lat && !p->n_groups && w <= p->w - 2) { /* or under it */
      area_text(s, c, r1, c1 - w, st, w, &s->dim, 0);
    }
  }
  /* a plugin with no knobs picked: where they come from */
  uint32_t knob;
  if (p->dev->type->plugin && !daw_ui_plugin_knobs(p->dev, &knob, 1) &&
      p->h > 3) {
    area_text(s, c, r0 + 2, c0 + 2, "c  parameters", p->w - 4, &s->dim, 0);
  }
  /* the groups' names in the bottom border, under their columns; a
   * folded one's upright in its column */
  /* a rack's (d13b): none while its macros are all it has, a modulator's
   * by its name ("LFO 1"); an effect rack's Mix (v4b) as it's called */
  const int any_rack = p->dev->type->role == DAW_ROLE_RACK;
  for (int g = 0; g < p->n_groups && (!any_rack || p->n_groups > 1); g++) {
    uint32_t k = p->groups[g].group;
    char gname[32];
    const char *gn = k < p->dev->type->n_groups ? p->dev->type->groups[k] : "";
    if (any_rack && k >= 1 && k <= DAW_RACK_MODS) {
      gn = daw_ui_rack_mod_name(p->dev, (int)k - 1, gname, sizeof gname);
    }
    if (k < p->dev->type->n_groups && p->groups[g].folded) {
      upright(s, c, r0 + 1, r1 - 1, p->groups[g].col + 1, gn,
              dev_off(s, p->dev) ? &s->dim : &s->text);
    } else if (k < p->dev->type->n_groups) {
      snprintf(name, sizeof name, " %s ", gn);
      area_text(s, c, r1, p->groups[g].col, name, p->groups[g].w - 1,
                dev_off(s, p->dev) ? &s->dim : &s->text, 0);
    }
  }
}

static void rack_list(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_PANEL *p) {
  /* an effect rack's split (d10d): the chains past its parts dim, the
   * split named at the list's foot */
  static const char *const SPLITS[] = {NULL,          "Bands",
                                       "Mid / Side",  "Left / Right",
                                       "Bands 12 dB", "Bands linear"};
  const size_t parts = daw_rack_parts(p->dev);
  const int effect = !strcmp(p->dev->type->id, DAW_EFFECT_RACK);
  const int foot = p->row + p->h - 2;
  if (effect && p->dev->split > 0 && p->dev->split <= DAW_RACK_BANDS_LINEAR &&
      foot > p->row + (int)p->dev->n_chains) {
    char what[32];
    snprintf(what, sizeof what, " ◧ %s", SPLITS[p->dev->split]);
    area_text(s, c, foot, p->own_col + 1, what, DAW_UI_LIST_W, &s->dim, 0);
  }
  for (size_t k = 0; k < p->dev->n_chains; k++) {
    const DAW_CHAIN *ch = p->dev->chains[k];
    int row = p->row + 1 + (int)k, col = p->own_col + 1,
        sel = (int)k == p->chain;
    const CTUI_CELL *st = sel ? &s->sel : (k >= parts ? &s->dim : &s->text);
    if (sel) {
      for (int x = 0; x < DAW_UI_LIST_W; x++) {
        area_put(s, c, row, col + x, " ", st);
      }
    }
    char name[96];
    snprintf(name, sizeof name, "%s%s", sel ? "▸" : " ",
             ch->name ? ch->name : "Chain");
    area_text(s, c, row, col, name, DAW_UI_LIST_W - 5, st, 0);
    area_put(s, c, row, col + DAW_UI_LIST_W - 4, "M",
             ch->mixer.mute ? &s->accent : (sel ? st : &s->dim));
    area_put(s, c, row, col + DAW_UI_LIST_W - 2, "S",
             ch->mixer.solo ? &s->accent : (sel ? st : &s->dim));
  }
}

/* a drum rack's pads: a pad's name and note, the one shown in the
 * selection's colour, those sounding lit, empty ones dim */
static void pads(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_PANEL *p) {
  const DAW_DEVICE *rack = p->dev;
  for (int gy = 0; gy < p->pad_rows; gy++) {
    for (int gx = 0; gx < DAW_UI_PADS_X; gx++) {
      int note = daw_ui_pad_note(p, gx, gy);
      int k = daw_ui_pad_chain(rack, note);
      int row = p->row + 1 + gy * DAW_UI_PAD_H;
      int col = p->own_col + 1 + gx * DAW_UI_PAD_W;
      int lit = note <= 127 && (s->held[note] > 0 || s->midi_held[note]);
      const CTUI_CELL *st = k >= 0 && k == p->chain ? &s->sel
                            : lit                   ? &s->accent
                            : k >= 0                ? &s->text
                                                    : &s->dim;
      char name[64], nn[8];
      snprintf(name, sizeof name, "%s",
               k >= 0 && rack->chains[k]->name ? rack->chains[k]->name : "·");
      daw_keys_name(note, nn, sizeof nn);
      for (int x = 0; x < DAW_UI_PAD_W - 1; x++) {
        area_put(s, c, row, col + x, " ", st);
        area_put(s, c, row + 1, col + x, " ", st);
      }
      area_text(s, c, row, col, name, DAW_UI_PAD_W - 1, st, 0);
      area_text(s, c, row + 1, col, nn, DAW_UI_PAD_W - 1,
                st == &s->text ? &s->dim : st, 0);
    }
  }
  /* its returns (d5b) a row each under the pads: A, B, ... */
  const int w = DAW_UI_PADS_X * DAW_UI_PAD_W - 1;
  for (size_t r = 0; r < rack->n_returns; r++) {
    const DAW_CHAIN *ch = rack->returns[r];
    const int row = p->row + 1 + p->pad_rows * DAW_UI_PAD_H + (int)r;
    const int sel = p->chain == (int)(rack->n_chains + r);
    const CTUI_CELL *st = sel ? &s->sel : ch->mixer.mute ? &s->dim : &s->text;
    for (int x = 0; x < w; x++) {
      area_put(s, c, row, p->own_col + 1 + x, " ", st);
    }
    char name[96];
    snprintf(name, sizeof name, "%s%c %s", sel ? "▸" : " ", (char)('A' + r),
             ch->name ? ch->name : "Return");
    area_text(s, c, row, p->own_col + 1, name, w - 5, st, 0);
    area_text(s, c, row, p->own_col + w - 4, ch->pre ? "Pre" : "Pst", 3,
              ch->pre ? &s->accent : (sel ? st : &s->dim), 0);
  }
}

/* the drum rack the devices' keys are about: the one around the focused
 * knob, else the first shown */
static DAW_DEVICE *drum_rack(SCREEN *s) {
  const DAW_UI_PANEL *in =
      s->focus >= 0 ? &s->lo.panel[s->lo.slot[s->focus].panel] : NULL;
  DAW_DEVICE *first = NULL, *around = NULL;
  for (int i = 0; i < s->lo.n_panels; i++) {
    const DAW_UI_PANEL *p = &s->lo.panel[i];
    if (!p->pad_rows) {
      continue;
    }
    first = first ? first : p->dev;
    if (in && in->row >= p->row && in->col >= p->col &&
        in->col < p->col + p->w) {
      around = p->dev; /* the innermost: later panels sit inside */
    }
  }
  return around ? around : first;
}

void daw_screen_rack_return_new(SCREEN *s) {
  DAW_DEVICE *rack = drum_rack(s);
  if (!rack) {
    snprintf(s->msg, sizeof s->msg,
             "ctrl+alt+T here makes a drum rack's return: none shown.");
    return;
  }
  daw_screen_edit(s, "Create return chain");
  DAW_CHAIN *c = daw_rack_add_return(rack, "Return");
  if (!c || !daw_edit_return_added(s->h, rack, rack->n_returns - 1)) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "%d returns at most.", DAW_SENDS);
    return;
  }
  daw_screen_done(s);
  daw_screen_show_chain(s, rack, (int)(rack->n_chains + rack->n_returns - 1));
  s->focus = -1;
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg,
           "%c Return: a adds an effect to it; the pads' sends %c feed it.",
           (char)('A' + rack->n_returns - 1),
           (char)('A' + rack->n_returns - 1));
}

void daw_screen_rack_return_delete(SCREEN *s) {
  DAW_DEVICE *rack = drum_rack(s);
  const int k = rack ? daw_screen_shown_chain(s, rack) : -1;
  const int r = k - (rack ? (int)rack->n_chains : 0);
  if (!rack || r < 0 || r >= (int)rack->n_returns) {
    snprintf(s->msg, sizeof s->msg, "Show a drum rack's return to delete it.");
    return;
  }
  daw_screen_edit(s, "Delete return chain");
  /* the pads' sends after it move down one */
  for (size_t i = 0; i < rack->n_chains; i++) {
    float *send = rack->chains[i]->mixer.send;
    daw_edit_touch(s->h, send, sizeof(float) * DAW_SENDS);
    memmove(&send[r], &send[r + 1],
            sizeof(float) * (size_t)(DAW_SENDS - 1 - r));
    send[DAW_SENDS - 1] = 0.0f;
  }
  daw_edit_touch_mappings(s->h);
  daw_edit_return_remove(s->h, rack, (size_t)r);
  daw_screen_done(s);
  daw_screen_show_chain(s, rack, 0);
  s->focus = -1;
  daw_screen_reinstall(s);
}

static int bipolar(const DAW_PARAM_INFO *pi) {
  return pi->scale == DAW_SCALE_LINEAR && pi->min < 0.0f && pi->max > 0.0f;
}

/* a mixer's volume: its name, a fader down the slot, the dB under it */
static void fader(SCREEN *s, CTUI_COMPOSITOR *c, int i, int focus, int off) {
  const DAW_UI_SLOT *sl = &s->lo.slot[i];
  const DAW_PARAM_INFO *pi = daw_ui_slot_info(&s->lo, i);
  double norm = daw_param_to_norm(pi, daw_screen_slot_value(s, i));
  area_text(s, c, sl->row, sl->col, pi->name, DAW_UI_SLOT_W,
            focus ? &s->sel : (off ? &s->dim : &s->text), 1);
  int rows = sl->h - 2, fcol = sl->col + (DAW_UI_SLOT_W - 2) / 2;
  CTUI_LOOK_CONTROL ctl = {.kind = CTUI_LOOK_CTL_SLIDER,
                           .value = (int)lround(norm * 1000),
                           .max = 1000,
                           .flags = off ? CTUI_LOOK_CTL_OFF : 0};
  if (!daw_screen_area_drawn(s, c, sl->row + 1, fcol, &ctl, 2, rows)) {
    static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄",
                                        "▅", "▆", "▇", "█"};
    int eighths = (int)lround(norm * rows * 8);
    for (int r = 0; r < rows; r++) {
      int e = eighths - (rows - 1 - r) * 8;
      const char *g = LOWER[e < 0 ? 0 : (e > 8 ? 8 : e)];
      area_put(s, c, sl->row + 1 + r, fcol, g, off ? &s->dim : &s->accent);
      area_put(s, c, sl->row + 1 + r, fcol + 1, g, off ? &s->dim : &s->accent);
    }
  }
  char val[112];
  if (focus && s->typing && s->typing_for == TYPE_VALUE) {
    snprintf(val, sizeof val, "%.96s▏", s->text_in);
  } else if (daw_screen_slot_value(s, i) <= pi->min) {
    snprintf(val, sizeof val, "-inf dB");
  } else {
    daw_param_text(pi, daw_screen_slot_value(s, i), val, sizeof val);
  }
  area_text(s, c, sl->row + sl->h - 1, sl->col, val, DAW_UI_SLOT_W,
            focus && s->typing ? &s->sel : (off ? &s->dim : &s->text), 1);
}

static void slot(SCREEN *s, CTUI_COMPOSITOR *c, int i) {
  const DAW_UI_SLOT *sl = &s->lo.slot[i];
  DAW_DEVICE *d;
  const DAW_PARAM_INFO *pi = daw_screen_slot_info(s, i, &d);
  int focus = i == s->focus;
  int off = d ? dev_off(s, d) : s->lo.panel[sl->panel].mixer->mute;
  if (sl->kind == DAW_UI_SLOT_HANDLE) {
    return; /* its picture's to draw */
  }
  if (sl->kind != DAW_UI_SLOT_KNOB) {
    daw_screen_mod_part(s, c, i);
    return;
  }
  if (!d && sl->param == DAW_UI_MIXER_VOLUME) {
    fader(s, c, i, focus, off);
    return;
  }
  /* what moves it: a macro's number, a learned controller's mark */
  int mn = 0;
  char learned[32] = "";
  DAW_UI_MAP_KIND mk =
      d ? daw_ui_mapping(s->p, d, sl->param, &mn, learned, sizeof learned)
        : DAW_UI_MAP_NONE;
  const int tag_w = mk == DAW_UI_MAP_NONE ? 0 : 2;
  /* a mixer's send (d5b): by its return's letter */
  const int send = !d && sl->param >= DAW_UI_MIXER_SEND
                       ? (int)sl->param - DAW_UI_MIXER_SEND
                       : -1;
  char label[16];
  snprintf(label, sizeof label, "send %c", 'A' + (send < 0 ? 0 : send));
  /* its lane's dot (Ableton's: grey while overridden), else -- without
   * the look's ring -- a mark that the matrix moves it; while a source
   * is dragged, the knobs it can go onto lit */
  double norm = daw_param_to_norm(pi, daw_screen_slot_value(s, i));
  int mod_lo, mod_hi;
  daw_screen_knob_sweep(s, i, norm, &mod_lo, &mod_hi);
  const DAW_ENVELOPE *env = daw_screen_slot_env(s, i);
  const int mark_w = env || (mod_lo != mod_hi && !ctui_drawn_on()) ? 1 : 0;
  const int target = daw_screen_mod_target(s, i);
  if (env) {
    area_text(s, c, sl->row, sl->col, "●", 1, env->off ? &s->dim : &s->warn, 0);
  } else if (mark_w) {
    area_text(s, c, sl->row, sl->col, "~", 1, &s->accent, 0);
  }
  area_text(s, c, sl->row, sl->col + mark_w,
            send >= 0 ? label
            : d       ? daw_ui_param_label(d, sl->param)
                      : daw_ui_label(pi),
            DAW_UI_SLOT_W - tag_w - mark_w,
            focus || (target && s->mdrag.slot == i)
                ? &s->sel
                : (target ? &s->accent : (off ? &s->dim : &s->text)),
            1);
  if (mk != DAW_UI_MAP_NONE) {
    char tag[8];
    snprintf(tag, sizeof tag, mk == DAW_UI_MAP_MACRO ? "M%d" : " •", mn);
    area_text(s, c, sl->row, sl->col + DAW_UI_SLOT_W - 2, tag, 2, &s->accent,
              0);
  }
  const int kr = sl->row + 1, kc = sl->col + (DAW_UI_SLOT_W - KNOB_COLS) / 2;
  int drawn = 0;
  if (daw_screen_area_any(s, kr, kc, KNOB_COLS,
                          pi->scale == DAW_SCALE_TOGGLE ? 1 : KNOB_ROWS)) {
    CTUI_LOOK_CONTROL ctl = {0};
    unsigned flags =
        (off ? CTUI_LOOK_CTL_OFF : 0) | (focus ? CTUI_LOOK_CTL_FOCUSED : 0);
    if (pi->scale == DAW_SCALE_TOGGLE) {
      ctl.kind = CTUI_LOOK_CTL_TOGGLE;
      ctl.flags = flags | (norm >= 0.5 ? CTUI_LOOK_CTL_CHECKED : 0);
      drawn = daw_screen_area_drawn(s, c, kr, kc, &ctl, KNOB_COLS, 1);
    } else {
      ctl.kind = CTUI_LOOK_CTL_KNOB;
      ctl.value = (int)lround(norm * 1000);
      ctl.max = 1000;
      ctl.span =
          bipolar(pi) ? (int)lround(daw_param_to_norm(pi, 0.0f) * 1000) : 0;
      ctl.flags = flags;
      ctl.mod_lo = mod_lo;
      ctl.mod_hi = mod_hi;
      if (daw_screen_knob_now(s, i, &ctl.mod_at)) {
        ctl.flags |= CTUI_LOOK_CTL_MOD_AT;
      }
      drawn = daw_screen_area_drawn(s, c, kr, kc, &ctl, KNOB_COLS, KNOB_ROWS);
    }
  }
  if (!drawn) {
    char bar[64];
    if (pi->scale == DAW_SCALE_TOGGLE) {
      snprintf(bar, sizeof bar, "%s", norm >= 0.5 ? "[on]" : "[  ]");
    } else {
      daw_ui_bar(bar, sizeof bar, norm, DAW_UI_SLOT_W - 2);
    }
    area_text(s, c, sl->row + 1, sl->col + 1, bar, DAW_UI_SLOT_W - 2,
              off ? &s->dim : &s->accent, pi->scale == DAW_SCALE_TOGGLE);
  }
  char val[112];
  const int typing = focus && s->typing && s->typing_for == TYPE_VALUE;
  const CTUI_CELL *vs = typing ? &s->sel : (off ? &s->dim : &s->text);
  if (typing) {
    snprintf(val, sizeof val, "%.96s▏", s->text_in);
  } else if (s->learning && d) {
    /* learning: what each knob answers to */
    snprintf(val, sizeof val, "%s", learned[0] ? learned : "--");
    vs = focus ? &s->sel : learned[0] ? &s->accent : &s->dim;
  } else if (send >= 0 && daw_screen_slot_value(s, i) <= pi->min) {
    snprintf(val, sizeof val, "-inf dB");
  } else if (d) {
    daw_screen_param_text(s, d, sl->param, daw_screen_slot_value(s, i), val,
                          sizeof val);
  } else {
    daw_param_text(pi, daw_screen_slot_value(s, i), val, sizeof val);
  }
  area_text(s, c, sl->row + 3, sl->col, val, DAW_UI_SLOT_W, vs, 1);
}

/* the whole chain in miniature for its scrollbar (Ableton's overview):
 * a cell of the layout a colour -- each device's panel the track's
 * colour, darker outside its knobs (deeper in racks lighter, the focused
 * device's the accent, one switched off grey) */
static void chain_map(SCREEN *s, uint32_t *m, int mw, int mh) {
  const unsigned char *DARK = daw_ui_pal_get(DAW_PAL_DARK),
                      *WHITE = daw_ui_pal_get(DAW_PAL_WHITE),
                      *GREY = daw_ui_pal_get(DAW_PAL_GREY);
  unsigned char MIXER[3];
  daw_ui_pal((const unsigned char[3]){0x80, 0x88, 0x98}, MIXER);
  unsigned char base[3];
  memcpy(base, daw_screen_track_rgb(s, s->track), 3);
  DAW_DEVICE *focus = daw_screen_selected(s);
  for (int i = 0; i < s->lo.n_panels; i++) {
    const DAW_UI_PANEL *p = &s->lo.panel[i];
    unsigned char col[3], face[3], knob[3];
    memcpy(col,
           !p->dev              ? MIXER
           : dev_off(s, p->dev) ? GREY
           : p->dev == focus    ? s->look.color[CTUI_LOOK_ACCENT]
                                : base,
           3);
    daw_screen_mix(face, col, DARK, 62 - 12 * (p->depth < 3 ? p->depth : 3));
    daw_screen_mix(knob, col, WHITE, 20);
    const uint32_t f = CTUI_LOOK_CTL_TINT | (uint32_t)face[0] << 16 |
                       (uint32_t)face[1] << 8 | face[2],
                   k = CTUI_LOOK_CTL_TINT | (uint32_t)knob[0] << 16 |
                       (uint32_t)knob[1] << 8 | knob[2];
    for (int y = p->row; y < p->row + p->h && y < mh; y++) {
      for (int x = p->col; y >= 0 && x < p->col + p->w && x < mw; x++) {
        if (x >= 0) {
          m[(size_t)y * (size_t)mw + (size_t)x] = f;
        }
      }
    }
    for (int j = 0; j < s->lo.n_slots; j++) {
      const DAW_UI_SLOT *sl = &s->lo.slot[j];
      if (sl->panel != i) {
        continue;
      }
      const int w = daw_ui_slot_w(sl) - 1, h = sl->h - 1;
      for (int y = sl->row + 1; y < sl->row + h && y < mh; y++) {
        for (int x = sl->col; y >= 0 && x < sl->col + w && x < mw; x++) {
          if (x >= 0) {
            m[(size_t)y * (size_t)mw + (size_t)x] = k;
          }
        }
      }
    }
  }
}

void daw_screen_chain_view(SCREEN *s, CTUI_COMPOSITOR *c) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t) {
    daw_screen_put(s, c, s->area_row, s->area_col, "No tracks.", &s->dim);
    return;
  }
  daw_screen_chain_glide_step(s, c);
  daw_screen_chain_glide_begin(s); /* moving: the columns on its way, one
                                    * more (the layer's spill) */
  for (int i = 0; i < s->lo.n_panels; i++) {
    frame(s, c, &s->lo.panel[i]);
    if (s->lo.panel[i].folded) {
      continue;
    }
    if (s->lo.panel[i].pad_rows) {
      pads(s, c, &s->lo.panel[i]);
    } else if (s->lo.panel[i].dev &&
               s->lo.panel[i].dev->type->role == DAW_ROLE_RACK &&
               s->lo.panel[i].list) {
      rack_list(s, c, &s->lo.panel[i]);
    }
  }
  daw_screen_mod_views(s, c);
  for (int i = 0; i < s->lo.n_slots; i++) { /* those scrolled away skipped */
    const DAW_UI_SLOT *sl = &s->lo.slot[i];
    if (daw_screen_area_any(s, sl->row, sl->col - 2, daw_ui_slot_w(sl) + 4,
                            sl->h > 0 ? sl->h : 1)) {
      slot(s, c, i);
    }
  }
  for (int i = 0; i < s->lo.n_panels; i++) {
    const DAW_UI_PANEL *p = &s->lo.panel[i];
    if (p->plus_col >= 0 && !p->folded) { /* a rack's empty chain */
      area_text(s, c, p->row + (p->h > 2 ? p->h / 2 : 1), p->plus_col, "[+]",
                DAW_UI_PLUS_W, &s->dim, 0);
    }
  }
  if (s->lo.plus_col >= 0) {
    /* a device added there (a click: the picker; a right click: a menu) */
    const int r = s->lo.h > 2 ? s->lo.h / 2 : 1;
    area_text(s, c, r, s->lo.plus_col, "[+]", DAW_UI_PLUS_W, &s->dim, 0);
  }
  drop_mark(s, c);
  daw_screen_chain_glide_end(s);
  daw_screen_chain_glide_layer(
      s, c, s->area_h > 1 && s->lo.w > s->area_w ? s->area_h - 1 : s->area_h);

  /* more left or right: a scrollbar along the area's last row (a click
   * or a drag there scrolls), an arrow either side */
  if (s->area_h > 1 && s->lo.w > s->area_w) {
    uint32_t *m = daw_screen_mini(s, s->lo.w, s->lo.h);
    if (m) {
      chain_map(s, m, s->lo.w, s->lo.h);
    }
    daw_screen_overview(s, c, s->area_row + s->area_h - 1, s->area_col,
                        s->area_w, 0, s->scroll, s->lo.w, s->area_w, m,
                        m ? s->lo.w : 0, m ? s->lo.h : 0, 0);
  }
  if (s->scroll > 0) {
    daw_screen_put(s, c, s->area_row + s->area_h / 2, s->area_col - 1, "◀",
                   &s->accent);
  }
  if (s->lo.w - s->scroll > s->area_w) {
    daw_screen_put(s, c, s->area_row + s->area_h / 2, s->area_col + s->area_w,
                   "▶", &s->accent);
  }
}

/* the device picker's box (ui/picker.h's rows): its place on the screen
 * and the rows of entries it shows (the search above them, the keys'
 * line below), its first shown kept so the cursor is among them */
int daw_screen_pick_box(SCREEN *s, int rows, int cols, int *x0, int *y0, int *w,
                        int *h) {
  *w = cols < 46 ? cols : 46;
  *h = (int)s->pk.n_rows + 5;
  *h = *h < 9 ? 9 : *h;
  *h = *h > rows ? rows : *h;
  *x0 = (cols - *w) / 2;
  *y0 = (rows - *h) / 2;
  const int vis = *h - 5 > 1 ? *h - 5 : 1;
  daw_picker_scroll(&s->pk, vis);
  return vis;
}

void daw_screen_picker_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  int x0, y0, w, h;
  const int vis = daw_screen_pick_box(s, rows, cols, &x0, &y0, &w, &h);
  const int y1 = y0 + h - 1;
  for (int y = y0; y <= y1; y++) {
    daw_screen_fill(s, c, y, x0, w, " ", &s->text);
  }
  daw_screen_fill(s, c, y0, x0 + 1, w - 2, "─", &s->accent);
  daw_screen_fill(s, c, y1, x0 + 1, w - 2, "─", &s->accent);
  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(s, c, y, x0, "│", &s->accent);
    daw_screen_put(s, c, y, x0 + w - 1, "│", &s->accent);
  }
  daw_screen_put(s, c, y0, x0, "┌", &s->accent);
  daw_screen_put(s, c, y0, x0 + w - 1, "┐", &s->accent);
  daw_screen_put(s, c, y1, x0, "└", &s->accent);
  daw_screen_put(s, c, y1, x0 + w - 1, "┘", &s->accent);
  int inst = 0;
  for (size_t i = 0; i < s->pk.n && !inst; i++) {
    inst = s->pk.e[i].instrument;
  }
  daw_screen_put_cut(s, c, y0, x0 + 2,
                     inst ? " ADD A DEVICE " : " ADD AN EFFECT ", w - 4,
                     &s->accent);
  /* the search */
  if (s->pk.search[0]) {
    char line[96];
    snprintf(line, sizeof line, "/ %s▏", s->pk.search);
    daw_screen_put_cut(s, c, y0 + 1, x0 + 2, line, w - 4, &s->text);
  } else {
    daw_screen_put_cut(s, c, y0 + 1, x0 + 2, "/ type to search", w - 4,
                       &s->dim);
  }
  if (!s->pk.n_rows) {
    daw_screen_put_cut(s, c, y0 + 2, x0 + 4, "Nothing matches.", w - 6,
                       &s->dim);
  }
  for (int r = 0; r < vis && s->pk.top + r < (int)s->pk.n_rows; r++) {
    const int i = s->pk.top + r, y = y0 + 2 + r;
    const DAW_PICK_ROW *row = &s->pk.rows[i];
    const int on = i == s->pk.sel;
    const CTUI_CELL *st = on ? &s->sel : &s->text;
    daw_screen_fill(s, c, y, x0 + 1, w - 2, " ", st);
    if (row->kind == DAW_PICK_ROW_HEAD) {
      char label[64], n[16];
      const int open = s->pk.search[0] || s->pk.open & 1u << row->cat;
      snprintf(label, sizeof label, "%s %s", open ? "▾" : "▸",
               daw_pick_cat_name(row->cat));
      snprintf(n, sizeof n, "%d", row->entry);
      daw_screen_put_cut(s, c, y, x0 + 2, label, w - 9, on ? st : &s->accent);
      daw_screen_put_cut(s, c, y, x0 + w - 2 - (int)strlen(n), n, 4,
                         on ? st : &s->dim);
    } else if (row->kind == DAW_PICK_ROW_SEP) {
      daw_screen_put_cut(s, c, y, x0 + 4, "── plugins ──", w - 6, &s->dim);
    } else {
      const DAW_PICK_ENTRY *e = &s->pk.e[row->entry];
      int vw = e->vendor ? ctui_utf8_width(e->vendor) : 0;
      vw = vw > (w - 8) / 2 ? (w - 8) / 2 : vw;
      daw_screen_put_cut(s, c, y, x0 + 4, e->type->name,
                         w - 6 - (vw ? vw + 1 : 0), st);
      if (vw) {
        daw_screen_put_cut(s, c, y, x0 + w - 2 - vw, e->vendor, vw,
                           on ? st : &s->dim);
      }
    }
  }
  /* more above or below: an arrow on the border */
  if (s->pk.top > 0) {
    daw_screen_put(s, c, y0, x0 + w - 3, "▲", &s->accent);
  }
  if (s->pk.top + vis < (int)s->pk.n_rows) {
    daw_screen_put(s, c, y1, x0 + w - 3, "▼", &s->accent);
  }
  daw_screen_put_cut(s, c, y1 - 1, x0 + 2, "Enter add  ←→ fold  Esc close",
                     w - 4, &s->dim);
}

void daw_screen_move_focus(SCREEN *s, int dir) {
  int n = s->lo.n_slots;
  if (!n) {
    return;
  }
  s->typing = 0;
  s->gesture++;
  if (s->focus < 0 && s->dev_sel && dir > 0) { /* the selected one's first */
    const DAW_DEVICE *d = daw_screen_selected(s);
    for (int i = 0; d && i < n; i++) {
      if (s->lo.panel[s->lo.slot[i].panel].dev == d) {
        s->focus = i;
        return;
      }
    }
  }
  s->focus = s->focus < 0 ? (dir > 0 ? 0 : n - 1) : (s->focus + dir + n) % n;
}

void daw_screen_step_focus(SCREEN *s, int dir, int fine, int big) {
  if (s->focus < 0) {
    daw_screen_move_focus(s, 1);
    return;
  }
  DAW_DEVICE *d;
  const DAW_PARAM_INFO *pi = daw_screen_slot_info(s, s->focus, &d);
  float v = daw_screen_slot_value(s, s->focus);
  for (int i = 0; i < (big ? 10 : 1); i++) {
    v = daw_ui_step(pi, v, dir, fine);
  }
  daw_screen_set_param(s, s->focus, v);
}

void daw_screen_begin_typing(SCREEN *s) {
  if (s->focus < 0) {
    return;
  }
  DAW_DEVICE *d;
  const DAW_PARAM_INFO *pi = daw_screen_slot_info(s, s->focus, &d);
  if (d) {
    daw_screen_param_text(s, d, s->lo.slot[s->focus].param,
                          daw_screen_slot_value(s, s->focus), s->text_in,
                          sizeof s->text_in);
  } else {
    daw_param_text(pi, daw_screen_slot_value(s, s->focus), s->text_in,
                   sizeof s->text_in);
  }
  s->typing = 1;
  s->typing_for = TYPE_VALUE;
}

void daw_screen_bypass(SCREEN *s, DAW_DEVICE *d) {
  char label[96];
  snprintf(label, sizeof label, "%s %s", d->bypass ? "Turn on" : "Turn off",
           d->type->name);
  daw_screen_edit(s, label);
  daw_edit_touch(s->h, &d->bypass, sizeof d->bypass);
  d->bypass = !d->bypass;
  daw_screen_done(s);
  daw_screen_reinstall(s);
}

/* the focused knob's device, NULL for none or a mixer's */
DAW_DEVICE *daw_screen_focused(SCREEN *s) {
  DAW_DEVICE *d = NULL;
  if (s->focus >= 0) {
    daw_screen_slot_info(s, s->focus, &d);
  }
  return d;
}

DAW_DEVICE *daw_screen_selected(SCREEN *s) {
  if (s->focus >= 0) {
    return daw_screen_focused(s);
  }
  return s->dev_sel ? daw_project_device(s->p, s->dev_sel) : NULL;
}

void daw_screen_select_device(SCREEN *s, const DAW_DEVICE *d) {
  if (d && daw_screen_focused(s) == d) {
    return;
  }
  s->focus = -1;
  s->dev_sel = d ? d->id : 0;
  const int p = daw_ui_panel_of(&s->lo, d);
  s->dev_sel_col = p >= 0 ? s->lo.panel[p].col : -1; /* seen where it is */
}

int daw_screen_default_name(const DAW_TRACK *t) {
  int n = 0, used = 0;
  if (sscanf(t->name, "%d Audio%n", &n, &used) == 1 && used > 0 &&
      !t->name[used]) {
    return 1;
  }
  used = 0;
  return sscanf(t->name, "%d MIDI%n", &n, &used) == 1 && used > 0 &&
         t->name[used] == '\0';
}

/* the picker's entries for the selected track: instruments when it's a
 * MIDI track without one, its MIDI effects, the effects, the racks that
 * fit -- ours and the plugins found (the Plugins place's list) */
static int pick_fill(SCREEN *s, const DAW_TRACK *t) {
  DAW_PICKER *pk = &s->pk;
  const DAW_DEVICE_TYPE *types[DAW_UI_PICK_MAX];
  const int inst =
      t && t->kind == DAW_TRACK_MIDI && !daw_ui_has_instrument(&t->chain);
  int ok = 1, n;
  if (inst) {
    n = daw_ui_instruments(types, DAW_UI_PICK_MAX);
    for (int i = 0; i < n; i++) {
      ok &= daw_picker_add(pk, types[i], NULL, daw_pick_cat_of(types[i]), 1);
    }
  }
  if (t && t->kind == DAW_TRACK_MIDI) { /* then its MIDI effects (d11) */
    n = daw_ui_midi_effects(types, DAW_UI_PICK_MAX);
    for (int i = 0; i < n; i++) {
      ok &= daw_picker_add(pk, types[i], NULL, daw_pick_cat_of(types[i]), 0);
    }
  }
  n = daw_ui_effects(types, DAW_UI_PICK_MAX);
  for (int i = 0; i < n; i++) {
    ok &= daw_picker_add(pk, types[i], NULL, daw_pick_cat_of(types[i]), 0);
  }
  for (size_t i = 0; i < s->n_plugin_info; i++) {
    const DAW_BROWSER_PLUGIN_INFO *pi = &s->plugin_info[i];
    char id[64];
    snprintf(id, sizeof id, "%s%s", DAW_VST3_TYPE_PREFIX, pi->id);
    const DAW_DEVICE_TYPE *pt = daw_device_type(id);
    const int role_ok =
        pt && (pt->role == DAW_ROLE_EFFECT ||
               (inst && pt->role == DAW_ROLE_INSTRUMENT) ||
               (t && t->kind == DAW_TRACK_MIDI && pt->role == DAW_ROLE_MIDI));
    if (role_ok) {
      ok &= daw_picker_add(pk, pt, pi->vendor ? pi->vendor : "",
                           pt->role == DAW_ROLE_MIDI
                               ? DAW_PICK_MIDI
                               : daw_pick_cat_of_sub(pi->sub, pi->instrument),
                           pt->role == DAW_ROLE_INSTRUMENT);
    }
  }
  return ok;
}

void daw_screen_open_picker(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  const DAW_PICK_ENTRY *was = daw_picker_current(&s->pk);
  const DAW_DEVICE_TYPE *last = was ? was->type : NULL;
  daw_picker_clear(&s->pk);
  s->picking = 0;
  s->pick_after = 0;
  if (daw_screen_frozen(s, t)) {
    return; /* its devices locked (d9e) */
  }
  if (!pick_fill(s, t)) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
  }
  int inst = 0;
  for (size_t i = 0; i < s->pk.n && !inst; i++) {
    inst = s->pk.e[i].instrument;
  }
  if (inst) { /* an empty MIDI track: its instrument first */
    s->pk.open |= 1u << DAW_PICK_INSTRUMENTS;
    last = NULL;
  }
  daw_picker_done(&s->pk, last);
  if (inst) {
    daw_picker_move(&s->pk, 1); /* past the heading, onto the first */
  }
  s->picking = s->pk.n > 0;
}

/* the picker's entry k added: after the focused device, an instrument at
 * the head of the track's chain */
void daw_screen_pick_add(SCREEN *s, size_t k) {
  /* after the focused device, or into the rack whose [+] opened it */
  DAW_DEVICE *after =
      s->pick_after ? daw_project_device(s->p, s->pick_after) : NULL;
  s->pick_after = 0;
  if (k < s->pk.n) {
    const DAW_PICK_ENTRY *e = &s->pk.e[k];
    daw_screen_add_device(s, e->type, e->instrument,
                          after ? after : daw_screen_selected(s));
  }
}

/* the picker's entries in a menu: a submenu per category (into top, a
 * menu's 64), ours in each (in s->pick_menu), then the picker itself for
 * the plugins too; how many in top */
int daw_screen_pick_menu(SCREEN *s, CTUI_POPMENU_ITEM *top) {
  const int was = s->picking;
  daw_screen_open_picker(s);
  s->picking = was;
  int n = 0, used = 0, plugins = 0;
  for (size_t i = 0; i < s->pk.n;) {
    const DAW_PICK_CAT c = s->pk.e[i].cat;
    const int first = used;
    for (; i < s->pk.n && s->pk.e[i].cat == c; i++) {
      if (s->pk.e[i].vendor) {
        plugins++;
      } else if (used < DAW_UI_PICK_MAX) {
        s->pick_menu[used++] =
            (CTUI_POPMENU_ITEM){.label = s->pk.e[i].type->name,
                                .act = DAW_SCREEN_ACT_DEV_ADD,
                                .arg = (int)i};
      }
    }
    if (used > first && n < 62) {
      top[n++] = (CTUI_POPMENU_ITEM){.label = daw_pick_cat_menu(c),
                                     .sub = s->pick_menu + first,
                                     .sub_count = used - first};
    }
  }
  if (n) {
    top[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    top[n++] = (CTUI_POPMENU_ITEM){.label = plugins ? "A&ll, plugins too..."
                                                    : "Searc&h...",
                                   .keys = "a",
                                   .act = DAW_SCREEN_ACT_PICKER};
  }
  return n;
}

DAW_CHAIN *daw_screen_midi_place(SCREEN *s, DAW_TRACK *t, DAW_DEVICE *f,
                                 size_t *at) {
  int owner;
  DAW_CHAIN *c = f ? daw_project_find(s->p, f, at, &owner) : NULL;
  if (c && daw_type_midi(f->type)) {
    ++*at;
    return c;
  }
  if (!c || !daw_ui_takes_notes(s->p, c)) {
    c = t && t->kind == DAW_TRACK_MIDI ? &t->chain : NULL;
  }
  *at = c ? daw_ui_midi_end(c) : 0;
  return c;
}

/* rack's shown chain when it's empty (where `a` on the rack adds), NULL */
static DAW_CHAIN *shown_empty(SCREEN *s, const DAW_DEVICE *rack) {
  if (!rack || rack->type->role != DAW_ROLE_RACK) {
    return NULL;
  }
  const int k = daw_screen_shown_chain(s, rack);
  DAW_CHAIN *c = k >= 0 && (size_t)k < daw_rack_inner_n(rack)
                     ? daw_rack_inner(rack, (size_t)k)
                     : NULL;
  return c && !c->n_devices ? c : NULL;
}

void daw_screen_add_device(SCREEN *s, const DAW_DEVICE_TYPE *type,
                           int instrument, DAW_DEVICE *after) {
  DAW_TRACK *t = daw_screen_track(s);
  const int midi = daw_type_midi(type);
  DAW_DEVICE *f = instrument || midi ? NULL : after;
  DAW_CHAIN *c = t ? &t->chain : NULL;
  /* an instrument after the MIDI effects at the head */
  size_t at = !c ? 0 : instrument ? daw_ui_midi_end(c) : c->n_devices;
  int owner;
  if (f) {
    c = daw_project_find(s->p, f, &at, &owner);
    at++;
    if (c && daw_ui_midi_chain(s->p, c)) { /* MIDI effects only there */
      c = t ? &t->chain : NULL;
      at = c ? c->n_devices : 0;
    }
  }
  DAW_CHAIN *empty = instrument ? NULL : shown_empty(s, after);
  if (midi) {
    c = daw_screen_midi_place(s, t, after, &at);
    if (empty && daw_ui_takes_notes(s->p, empty)) {
      c = empty;
      at = 0;
    }
    if (!c) {
      snprintf(s->msg, sizeof s->msg, "MIDI effects go on a MIDI track.");
      return;
    }
  } else if (empty && !daw_ui_midi_chain(s->p, empty)) {
    c = empty; /* the rack's shown chain, empty: into it */
    at = 0;
  }
  char label[96];
  snprintf(label, sizeof label, "Add %s", type->name);
  daw_screen_edit(s, label);
  DAW_DEVICE *d = c ? daw_edit_insert(s->h, c, at, type->id) : NULL;
  if (d && instrument && daw_screen_default_name(t)) {
    daw_edit_name(s->h, &t->name, type->name);
  }
  daw_screen_done(s);
  if (!d) {
    snprintf(s->msg, sizeof s->msg, "No track to put it on.");
    return;
  }
  /* a plugin's: its state from the plugin itself, read back once the
   * plan has made it (the browser's load_plugin) */
  const int plugin =
      !strncmp(type->id, DAW_VST3_TYPE_PREFIX, strlen(DAW_VST3_TYPE_PREFIX));
  if (plugin && !(d->data = daw_bridge_data_add(s->p, NULL, 0))) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
  }
  s->focus_dev = d->id;
  daw_screen_reinstall(s);
  if (plugin) {
    const DAW_PLUGIN_STATUS ps =
        daw_plugins_status(d, daw_engine_plan(s->e), NULL);
    snprintf(s->msg, sizeof s->msg, "%s: %s", type->name,
             ps == DAW_PLUGIN_LOADING   ? "loading"
             : ps == DAW_PLUGIN_RUNNING ? "running"
             : daw_plugins_error(0)[0]  ? daw_plugins_error(0)
                                        : "it didn't load");
  }
}
