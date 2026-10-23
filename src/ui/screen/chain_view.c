#define _POSIX_C_SOURCE 200809L

/* The selected track's device chain: its panels and knobs drawn, a
 * knob turned, typed, stepped; the edits on its devices (add, remove,
 * bypass, sidechains, grouping), macros, MIDI learn and presets. */

#include "screen_internal.h"

/* the bridge of a plugin device's instance in the plan playing, NULL */
static DAW_BRIDGE *bridge(const SCREEN *s, const DAW_DEVICE *d) {
  const DAW_PLAN *pl = d->type->plugin ? daw_engine_plan(s->e) : NULL;
  void *st = pl ? (void *)daw_plan_state(pl, d->id) : NULL;
  return st ? daw_bridge_of(st) : NULL;
}

void daw_screen_param_text(const SCREEN *s, const DAW_DEVICE *d, uint32_t i,
                           float v, char *buf, size_t cap) {
  DAW_BRIDGE *b = bridge(s, d);
  if (!b || !daw_vst3_bridge_text(b, d->type, i, v, buf, cap)) {
    daw_param_text(&d->type->params[i], v, buf, cap);
  }
}

int daw_screen_param_parse(const SCREEN *s, const DAW_DEVICE *d, uint32_t i,
                           const char *text, float *v) {
  DAW_BRIDGE *b = bridge(s, d);
  return (b && daw_vst3_bridge_parse(b, d->type, i, text, v)) ||
         daw_param_parse(&d->type->params[i], text, v);
}

void daw_screen_device_param(SCREEN *s, DAW_DEVICE *d, uint32_t param,
                             float v) {
  const DAW_PARAM_INFO *pi = &d->type->params[param];
  /* the same knob turned on in one gesture: one undo */
  const uint64_t key = ((uint64_t)d->id * 0x9e3779b97f4a7c15u) ^
                       ((uint64_t)param << 48) ^ (s->gesture << 1);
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

static void frame(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_PANEL *p) {
  const CTUI_CELL *f = &s->frame;
  int r0 = p->row, r1 = p->row + p->h - 1, c0 = p->col, c1 = p->col + p->w - 1;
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
  if (!p->dev) {
    area_text(s, c, r0, c0 + 1, " Mixer ", p->w - 2,
              p->mixer->mute ? &s->dim : &s->text, 0);
    return;
  }
  area_put(s, c, r0, c0 + 1, dev_off(s, p->dev) ? "○" : "●",
           dev_off(s, p->dev) ? &s->dim : &s->accent);
  char name[400], title[300];
  const char *dn = daw_device_title(p->dev, title, sizeof title);
  if (p->folded) { /* its name upright (d10a) */
    upright(s, c, r0 + 1, r1 - 1, c0 + 1, dn,
            dev_off(s, p->dev) ? &s->dim : &s->text);
    return;
  }
  const DAW_ROUTE *r = daw_ui_route(p->dev, NULL);
  const DAW_TRACK *from = r ? daw_ui_track_by_id(s->p, r->track) : NULL;
  if (from) {
    snprintf(name, sizeof name, " %s ← %s%s ", dn, from->name,
             r->tap == DAW_TAP_POST_MIXER ? " (mixer)" : "");
  } else {
    snprintf(name, sizeof name, " %s ", dn);
  }
  area_text(s, c, r0, c0 + 2, name, p->w - 3,
            dev_off(s, p->dev) ? &s->dim : &s->text, 0);
  const int name_w = ctui_utf8_width(name);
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
    if (lat && c0 + 2 + name_w <= c1 - w) { /* beside the name */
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
   * by its name ("LFO 1") */
  const int rack = p->dev->type->role == DAW_ROLE_RACK;
  for (int g = 0; g < p->n_groups && (!rack || p->n_groups > 1); g++) {
    uint32_t k = p->groups[g].group;
    char gname[32];
    const char *gn = k < p->dev->type->n_groups ? p->dev->type->groups[k] : "";
    if (rack && k >= 1) {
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
  static const char *const SPLITS[] = {NULL, "Bands", "Mid / Side",
                                       "Left / Right"};
  const size_t parts = daw_rack_parts(p->dev);
  const int effect = !strcmp(p->dev->type->id, DAW_EFFECT_RACK);
  const int foot = p->row + p->h - 2;
  if (effect && p->dev->split > 0 && p->dev->split <= DAW_RACK_LEFT_RIGHT &&
      foot > p->row + (int)p->dev->n_chains) {
    char what[32];
    snprintf(what, sizeof what, " ◧ %s", SPLITS[p->dev->split]);
    area_text(s, c, foot, p->col + 1, what, DAW_UI_LIST_W, &s->dim, 0);
  }
  for (size_t k = 0; k < p->dev->n_chains; k++) {
    const DAW_CHAIN *ch = p->dev->chains[k];
    int row = p->row + 1 + (int)k, col = p->col + 1, sel = (int)k == p->chain;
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
      int col = p->col + 1 + gx * DAW_UI_PAD_W;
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
      area_put(s, c, row, p->col + 1 + x, " ", st);
    }
    char name[96];
    snprintf(name, sizeof name, "%s%c %s", sel ? "▸" : " ", (char)('A' + r),
             ch->name ? ch->name : "Return");
    area_text(s, c, row, p->col + 1, name, w - 5, st, 0);
    area_text(s, c, row, p->col + w - 4, ch->pre ? "Pre" : "Pst", 3,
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
  int rows = sl->h - 2, fr, fc, fcol = sl->col + (DAW_UI_SLOT_W - 2) / 2;
  int fits = area_cell(s, sl->row + 1, fcol, &fr, &fc) &&
             fc + 2 <= s->area_col + s->area_w &&
             sl->row + 1 + rows <= s->area_h;
  CTUI_LOOK_CONTROL ctl = {.kind = CTUI_LOOK_CTL_SLIDER,
                           .value = (int)lround(norm * 1000),
                           .max = 1000,
                           .flags = off ? CTUI_LOOK_CTL_OFF : 0};
  if (!fits || !daw_screen_drawn_put(s, c, fr, fc, &ctl, 2, rows)) {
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
            send >= 0 ? label : daw_ui_label(pi),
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
  int kr, kc, kcol = sl->col + (DAW_UI_SLOT_W - KNOB_COLS) / 2;
  int fits = area_cell(s, sl->row + 1, kcol, &kr, &kc) &&
             kc + KNOB_COLS <= s->area_col + s->area_w &&
             sl->row + 1 + KNOB_ROWS <= s->area_h;
  int drawn = 0;
  if (fits) {
    CTUI_LOOK_CONTROL ctl = {0};
    unsigned flags =
        (off ? CTUI_LOOK_CTL_OFF : 0) | (focus ? CTUI_LOOK_CTL_FOCUSED : 0);
    if (pi->scale == DAW_SCALE_TOGGLE) {
      ctl.kind = CTUI_LOOK_CTL_TOGGLE;
      ctl.flags = flags | (norm >= 0.5 ? CTUI_LOOK_CTL_CHECKED : 0);
      drawn = daw_screen_drawn_put(s, c, kr, kc, &ctl, KNOB_COLS, 1);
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
      drawn = daw_screen_drawn_put(s, c, kr, kc, &ctl, KNOB_COLS, KNOB_ROWS);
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

void daw_screen_chain_view(SCREEN *s, CTUI_COMPOSITOR *c) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t) {
    daw_screen_put(s, c, s->area_row, s->area_col, "No tracks.", &s->dim);
    return;
  }
  for (int i = 0; i < s->lo.n_panels; i++) {
    frame(s, c, &s->lo.panel[i]);
    if (s->lo.panel[i].folded) {
      continue;
    }
    if (s->lo.panel[i].pad_rows) {
      pads(s, c, &s->lo.panel[i]);
    } else if (s->lo.panel[i].dev &&
               s->lo.panel[i].dev->type->role == DAW_ROLE_RACK) {
      rack_list(s, c, &s->lo.panel[i]);
    }
  }
  daw_screen_mod_views(s, c);
  for (int i = 0; i < s->lo.n_slots; i++) {
    slot(s, c, i);
  }
  if (s->lo.plus_col >= 0) {
    /* a device added there (a click: the picker; a right click: a menu) */
    const int r = s->lo.h > 2 ? s->lo.h / 2 : 1;
    area_text(s, c, r, s->lo.plus_col, "[+]", DAW_UI_PLUS_W, &s->dim, 0);
  }

  if (s->scroll > 0) {
    daw_screen_put(s, c, s->area_row + s->area_h / 2, s->area_col, "◀",
                   &s->accent);
  }
  if (s->lo.w - s->scroll > s->area_w) {
    daw_screen_put(s, c, s->area_row + s->area_h / 2,
                   s->area_col + s->area_w - 1, "▶", &s->accent);
  }
}

/* the effect picker: a box of the types, the cursor's lit */
/* the picker's rows of entries in a box h high, its first shown kept so
 * the cursor is among them */
static int pick_rows(SCREEN *s, int h) {
  const int vis = h - 3 > 1 ? h - 3 : 1;
  if (s->pick_sel < s->pick_top) {
    s->pick_top = s->pick_sel;
  } else if (s->pick_sel >= s->pick_top + vis) {
    s->pick_top = s->pick_sel - vis + 1;
  }
  if (s->pick_top > s->pick_n - vis) {
    s->pick_top = s->pick_n - vis > 0 ? s->pick_n - vis : 0;
  }
  return vis;
}

void daw_screen_picker_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  int w = 28, h = s->pick_n + 4;
  w = w > cols ? cols : w;
  h = h > rows ? rows : h;
  int y0 = (rows - h) / 2, x0 = (cols - w) / 2, y1 = y0 + h - 1;
  const int vis = pick_rows(s, h);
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
  daw_screen_put_cut(s, c, y0, x0 + 2,
                     s->pick_inst ? " ADD A DEVICE " : " ADD AN EFFECT ", w - 4,
                     &s->accent);
  for (int r = 0; r < vis && s->pick_top + r < s->pick_n; r++) {
    const int i = s->pick_top + r;
    const CTUI_CELL *st = i == s->pick_sel ? &s->sel : &s->text;
    daw_screen_fill(s, c, y0 + 1 + r, x0 + 1, w - 2, " ", st);
    daw_screen_put_cut(s, c, y0 + 1 + r, x0 + 2, s->pick[i]->name, w - 4,
                       i < s->pick_inst && i != s->pick_sel ? &s->accent : st);
  }
  /* more above or below: an arrow on the border */
  if (s->pick_top > 0) {
    daw_screen_put(s, c, y0, x0 + w - 3, "▲", &s->accent);
  }
  if (s->pick_top + vis < s->pick_n) {
    daw_screen_put(s, c, y1, x0 + w - 3, "▼", &s->accent);
  }
  daw_screen_put_cut(s, c, y1 - 1, x0 + 2, "Enter add  Esc close", w - 4,
                     &s->dim);
}

void daw_screen_move_focus(SCREEN *s, int dir) {
  int n = s->lo.n_slots;
  if (!n) {
    return;
  }
  s->typing = 0;
  s->gesture++;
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

void daw_screen_open_picker(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (daw_screen_frozen(s, t)) {
    s->picking = 0;
    s->pick_n = 0;
    return; /* its devices locked (d9e) */
  }
  s->pick_inst = 0;
  if (t && t->kind == DAW_TRACK_MIDI && !daw_ui_has_instrument(&t->chain)) {
    s->pick_inst = daw_ui_instruments(s->pick, DAW_UI_PICK_MAX);
  }
  s->pick_n = s->pick_inst;
  if (t && t->kind == DAW_TRACK_MIDI) { /* then its MIDI effects (d11) */
    s->pick_n +=
        daw_ui_midi_effects(s->pick + s->pick_n, DAW_UI_PICK_MAX - s->pick_n);
  }
  s->pick_n += daw_ui_effects(s->pick + s->pick_n, DAW_UI_PICK_MAX - s->pick_n);
  s->pick_sel = s->pick_inst ? 0 : (s->pick_sel < s->pick_n ? s->pick_sel : 0);
  s->pick_top = 0;
  s->picking = s->pick_n > 0;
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
  s->focus_dev = d->id;
  daw_screen_reinstall(s);
}

/* the picked type after the focused device, in its chain (a rack's
 * shown one too), else at the end of the track's; an instrument at the
 * head of the track's (it has none), naming a new track after it */
static void add_effect(SCREEN *s, const DAW_DEVICE_TYPE *type, int instrument) {
  daw_screen_add_device(s, type, instrument, daw_screen_focused(s));
}

/* --- the devices' menus ----------------------------------------------------
 */

/* the picker's types as a submenu into sub (the menu's device: after
 * it); how many */
static int add_items(SCREEN *s, CTUI_POPMENU_ITEM *sub) {
  const int was = s->picking;
  daw_screen_open_picker(s);
  s->picking = was;
  int k = 0;
  for (int i = 0; i < s->pick_n && k < 64; i++) {
    sub[k++] = (CTUI_POPMENU_ITEM){
        .label = s->pick[i]->name, .act = DAW_SCREEN_ACT_DEV_ADD, .arg = i};
  }
  return k;
}

/* d's groups as a submenu (checked: folded), each once, in their order
 * on the panel's layout -- those with knobs; how many */
static int section_items(const DAW_DEVICE *d, CTUI_POPMENU_ITEM *sub) {
  int n = 0;
  uint32_t seen = 0;
  for (uint32_t i = 0; d->type->groups && i < d->type->n_params && n < 32;
       i++) {
    const DAW_PARAM_INFO *pi = &d->type->params[i];
    const uint32_t g = pi->group;
    if (g >= d->type->n_groups || g >= 32 || (seen & (1u << g)) ||
        (pi->flags & (DAW_PARAM_HIDDEN | DAW_PARAM_EDITOR))) {
      continue;
    }
    seen |= 1u << g;
    sub[n++] = (CTUI_POPMENU_ITEM){
        .label = d->type->groups[g],
        .act = DAW_SCREEN_ACT_DEV,
        .arg = DAW_SCREEN_DEV_SECTION + (int)g,
        .flags = d->folded_groups & (1u << g) ? CTUI_POPMENU_CHECKED : 0};
  }
  return n > 1 ? n : 0;
}

void daw_screen_fold(SCREEN *s, DAW_DEVICE *d, int group) {
  if (group < 0) {
    d->folded = !d->folded; /* the view's: no undo step (Ableton's) */
  } else if (group < 32) {
    d->folded_groups ^= 1u << group;
  }
  /* the focus on its first knob left, none folded away */
  s->focus = -1;
  s->focus_dev = d->folded ? 0 : d->id;
}

/* a new chain's name: its part of the rack's split, else Chain n */
static void part_name(const DAW_DEVICE *rack, size_t k, char *buf, size_t n) {
  static const char *const PARTS[][2] = {
      [DAW_RACK_MID_SIDE] = {"Mid", "Side"},
      [DAW_RACK_LEFT_RIGHT] = {"Left", "Right"}};
  const int effect = !strcmp(rack->type->id, DAW_EFFECT_RACK);
  if (effect && rack->split == DAW_RACK_BANDS && k < DAW_RACK_BANDS_MAX) {
    snprintf(buf, n, "Band %zu", k + 1);
  } else if (effect && rack->split > DAW_RACK_BANDS && k < 2) {
    snprintf(buf, n, "%s", PARTS[rack->split][k]);
  } else {
    snprintf(buf, n, "Chain %zu", k + 1);
  }
}

static int add_chain(SCREEN *s, DAW_DEVICE *rack) {
  char name[32];
  part_name(rack, rack->n_chains, name, sizeof name);
  return daw_rack_add_chain(rack, name) &&
         daw_edit_chain_added(s->h, rack, rack->n_chains - 1);
}

void daw_screen_chain_add(SCREEN *s, DAW_DEVICE *rack) {
  daw_screen_edit(s, "Add a chain");
  const int ok = add_chain(s, rack);
  daw_screen_done(s);
  if (!ok) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  daw_screen_show_chain(s, rack, (int)rack->n_chains - 1);
  daw_screen_reinstall(s);
}

void daw_screen_chain_remove(SCREEN *s, DAW_DEVICE *rack) {
  const int k = daw_screen_shown_chain(s, rack);
  if (k < 0 || k >= (int)rack->n_chains || rack->n_chains < 2) {
    snprintf(s->msg, sizeof s->msg, "A rack keeps one chain at least.");
    return;
  }
  daw_screen_edit(s, "Delete a chain");
  daw_edit_chain_remove(s->h, rack, (size_t)k);
  daw_screen_done(s);
  daw_screen_show_chain(s, rack, k > 0 ? k - 1 : 0);
  daw_screen_reinstall(s);
}

void daw_screen_split(SCREEN *s, DAW_DEVICE *rack, int mode) {
  static const char *const LABELS[] = {
      "No split", "Split into bands", "Split mid / side", "Split left / right"};
  static const size_t WANT[] = {0, 3, 2, 2};
  if (mode < 0 || mode > DAW_RACK_LEFT_RIGHT || mode == rack->split) {
    return;
  }
  daw_screen_edit(s, LABELS[mode]);
  daw_edit_touch(s->h, &rack->split, sizeof rack->split);
  rack->split = mode;
  while (rack->n_chains < WANT[mode] && add_chain(s, rack)) {
  }
  daw_screen_done(s);
  daw_screen_reinstall(s);
}

/* an effect rack's splits as a submenu (checked: its own); how many */
static int split_items(const DAW_DEVICE *d, CTUI_POPMENU_ITEM *sub) {
  static const char *const NAMES[] = {"&Whole (no split)", "&Bands",
                                      "&Mid / Side", "&Left / Right"};
  for (int k = 0; k <= DAW_RACK_LEFT_RIGHT; k++) {
    sub[k] =
        (CTUI_POPMENU_ITEM){.label = NAMES[k],
                            .act = DAW_SCREEN_ACT_DEV,
                            .arg = DAW_SCREEN_DEV_SPLIT + k,
                            .flags = d->split == k ? CTUI_POPMENU_CHECKED : 0};
  }
  return DAW_RACK_LEFT_RIGHT + 1;
}

/* where an effect rack's modulators hear notes from (d13b): its track,
 * or a MIDI track's -- a submenu in menu_sub[5]; how many */
static int notes_items(SCREEN *s, const DAW_DEVICE *d) {
  CTUI_POPMENU_ITEM *sub = s->menu_sub[5];
  uint32_t ids[32];
  const int n = daw_ui_notes_sources(s->p, d, ids, 32);
  const DAW_TRACK *on =
      d->notes_from ? daw_ui_track_by_id(s->p, d->notes_from) : NULL;
  int k = 0;
  sub[k++] = (CTUI_POPMENU_ITEM){
      .label = "&Its own track",
      .act = DAW_SCREEN_ACT_DEV,
      .arg = DAW_SCREEN_DEV_NOTES,
      .flags = CTUI_POPMENU_RADIO | (on ? 0 : CTUI_POPMENU_CHECKED)};
  for (int i = 0; i < n && k < 33; i++) {
    const DAW_TRACK *t = daw_ui_track_by_id(s->p, ids[i]);
    sub[k++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(s, "%s", t->name),
        .act = DAW_SCREEN_ACT_DEV,
        .arg = DAW_SCREEN_DEV_NOTES + 1 + daw_track_index(s->p, t),
        .flags = CTUI_POPMENU_RADIO | (t == on ? CTUI_POPMENU_CHECKED : 0)};
  }
  return k;
}

void daw_screen_device_menu(SCREEN *s, DAW_DEVICE *dev, int row, int col) {
  s->n_menu_text = 0;
  s->mfor.dev = dev;
  s->mfor.mixer = NULL;
  CTUI_POPMENU_ITEM *it = s->menu_items, *sub = s->menu_sub[3];
  int n = 0;
  if (dev) {
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = dev->bypass ? "Turn &on" : "Turn &off",
                            .keys = "b",
                            .act = DAW_SCREEN_ACT_DEV,
                            .arg = DAW_SCREEN_DEV_BYPASS};
    if (dev->type->plugin) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Open its &editor",
                                    .keys = "e",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_EDIT};
      it[n++] = (CTUI_POPMENU_ITEM){.label = "&Configure its knobs...",
                                    .keys = "c",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_CONFIGURE};
    } else if (daw_ui_fm_is(dev)) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Open the FM &view",
                                    .keys = "e",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_EDIT};
    } else if (dev->type->matrix) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Open an LFO's &editor",
                                    .keys = "e",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_EDIT};
    }
    it[n++] =
        (CTUI_POPMENU_ITEM){.label = "&Fold",
                            .act = DAW_SCREEN_ACT_DEV,
                            .arg = DAW_SCREEN_DEV_FOLD,
                            .flags = dev->folded ? CTUI_POPMENU_CHECKED : 0};
    const int k = section_items(dev, s->menu_sub[2]);
    if (k && !dev->folded) {
      it[n++] = (CTUI_POPMENU_ITEM){
          .label = "Fold &sections", .sub = s->menu_sub[2], .sub_count = k};
    }
    if (dev->type->role == DAW_ROLE_RACK &&
        strcmp(dev->type->id, DAW_DRUM_RACK) != 0) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Add a c&hain",
                                    .act = DAW_SCREEN_ACT_DEV,
                                    .arg = DAW_SCREEN_DEV_CHAIN_ADD};
      if (dev->n_chains > 1) {
        it[n++] = (CTUI_POPMENU_ITEM){.label = "Delete the shown chai&n",
                                      .act = DAW_SCREEN_ACT_DEV,
                                      .arg = DAW_SCREEN_DEV_CHAIN_REMOVE};
      }
    }
    if (!strcmp(dev->type->id, DAW_EFFECT_RACK)) {
      it[n++] =
          (CTUI_POPMENU_ITEM){.label = "Spli&t",
                              .sub = s->menu_sub[4],
                              .sub_count = split_items(dev, s->menu_sub[4])};
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Modulators' &notes from",
                                    .sub = s->menu_sub[5],
                                    .sub_count = notes_items(s, dev)};
    }
    it[n++] = (CTUI_POPMENU_ITEM){.label = "&Group into a rack",
                                  .keys = "g",
                                  .act = DAW_SCREEN_ACT_DEV,
                                  .arg = DAW_SCREEN_DEV_GROUP};
    it[n++] = (CTUI_POPMENU_ITEM){.label = "Save a &preset...",
                                  .keys = "w",
                                  .act = DAW_SCREEN_ACT_DEV,
                                  .arg = DAW_SCREEN_DEV_PRESET};
    it[n++] = (CTUI_POPMENU_ITEM){.label = "&Delete",
                                  .keys = "x",
                                  .act = DAW_SCREEN_ACT_DEV,
                                  .arg = DAW_SCREEN_DEV_REMOVE};
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }
  const int k = add_items(s, sub);
  if (k) {
    it[n++] = (CTUI_POPMENU_ITEM){.label = dev ? "&Add after it"
                                           : s->pick_inst
                                               ? "&Add an instrument or effect"
                                               : "&Add an effect",
                                  .keys = "a",
                                  .sub = sub,
                                  .sub_count = k};
  }
  it[n++] = (CTUI_POPMENU_ITEM){.label = "&Browse presets, samples, plugins...",
                                .keys = "Ctrl+B",
                                .act = DAW_SCREEN_ACT_ARR,
                                .arg = DAW_SCREEN_ARR_BROWSE};
  daw_screen_menu_show(s, n, row, col);
}

void daw_screen_add_menu(SCREEN *s, int row, int col) {
  s->n_menu_text = 0;
  s->mfor.dev = NULL; /* at the track's end */
  s->mfor.mixer = NULL;
  const int n = add_items(s, s->menu_items);
  if (!n) {
    snprintf(s->msg, sizeof s->msg, "No track to put a device on.");
  }
  daw_screen_menu_show(s, n, row, col);
}

/* the picker's box (picker_view's), the mouse: the wheel moves the cursor,
 * a click adds what's under it, one outside closes it */
void daw_screen_picker_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                             int rows, int cols) {
  int w = 28, h = s->pick_n + 4;
  w = w > cols ? cols : w;
  h = h > rows ? rows : h;
  const int y0 = (rows - h) / 2, x0 = (cols - w) / 2;
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int d = m->action == CTUI_MOUSE_SCROLL_UP ? -1 : 1;
    s->pick_sel = (s->pick_sel + d + s->pick_n) % s->pick_n;
    return;
  }
  if (m->action != CTUI_MOUSE_PRESS) {
    return;
  }
  const int r = m->row - y0 - 1, i = s->pick_top + r;
  if (m->col < x0 || m->col >= x0 + w || m->row < y0 || m->row >= y0 + h) {
    s->picking = 0;
  } else if (r >= 0 && r < pick_rows(s, h) && i < s->pick_n) {
    s->picking = 0;
    s->pick_sel = i;
    add_effect(s, s->pick[i], i < s->pick_inst);
  }
}

void daw_screen_device_act(SCREEN *s, DAW_DEVICE *dev, int act) {
  size_t at;
  int owner;
  if (dev && !daw_project_find(s->p, dev, &at, &owner)) {
    return; /* gone meanwhile */
  }
  /* the device's first knob focused: what the keys' versions act on */
  for (int i = 0; dev && i < s->lo.n_slots; i++) {
    if (s->lo.panel[s->lo.slot[i].panel].dev == dev) {
      s->focus = i;
      break;
    }
  }
  switch (act) {
  case DAW_SCREEN_DEV_BYPASS:
    if (dev) {
      daw_screen_bypass(s, dev);
    }
    return;
  case DAW_SCREEN_DEV_REMOVE:
    if (dev) {
      DAW_CHAIN *c = daw_project_find(s->p, dev, &at, &owner);
      char label[96];
      snprintf(label, sizeof label, "Remove %s", dev->type->name);
      daw_screen_edit(s, label);
      daw_edit_remove(s->h, c, at);
      daw_screen_done(s);
      daw_screen_reinstall(s);
    }
    return;
  case DAW_SCREEN_DEV_GROUP:
    daw_screen_group_focused(s);
    return;
  case DAW_SCREEN_DEV_PRESET:
    daw_screen_begin_preset(s);
    return;
  case DAW_SCREEN_DEV_CONFIGURE:
    daw_screen_params_open(s, dev);
    return;
  case DAW_SCREEN_DEV_EDIT:
    if (dev && dev->type->plugin) {
      daw_screen_plugin_editor(s, dev);
    } else if (daw_ui_fm_is(dev)) {
      daw_screen_fm_open(s, dev, -1, 0);
    } else {
      daw_screen_lfo_open_focused(s);
    }
    return;
  case DAW_SCREEN_DEV_PICKER:
    daw_screen_open_picker(s);
    return;
  case DAW_SCREEN_DEV_FOLD:
    if (dev) {
      daw_screen_fold(s, dev, -1);
    }
    return;
  case DAW_SCREEN_DEV_CHAIN_ADD:
    if (dev) {
      daw_screen_chain_add(s, dev);
    }
    return;
  case DAW_SCREEN_DEV_CHAIN_REMOVE:
    if (dev) {
      daw_screen_chain_remove(s, dev);
    }
    return;
  default:
    if (dev && act >= DAW_SCREEN_DEV_NOTES) {
      const int i = act - DAW_SCREEN_DEV_NOTES - 1;
      const uint32_t id =
          i >= 0 && i < (int)s->p->n_tracks ? s->p->tracks[i]->id : 0;
      if (id != dev->notes_from) {
        daw_screen_edit(s, "Modulators' notes");
        daw_edit_touch(s->h, &dev->notes_from, sizeof dev->notes_from);
        dev->notes_from = id;
        daw_screen_done(s);
        daw_screen_reinstall(s);
      }
    } else if (dev && act >= DAW_SCREEN_DEV_SPLIT) {
      daw_screen_split(s, dev, act - DAW_SCREEN_DEV_SPLIT);
    } else if (dev && act >= DAW_SCREEN_DEV_SECTION) {
      daw_screen_fold(s, dev, act - DAW_SCREEN_DEV_SECTION);
    }
    return;
  }
}

void daw_screen_remove_focused(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_focused(s);
  size_t at;
  int owner;
  DAW_CHAIN *c = d ? daw_project_find(s->p, d, &at, &owner) : NULL;
  if (c) {
    char label[96];
    snprintf(label, sizeof label, "Remove %s", d->type->name);
    daw_screen_edit(s, label);
    daw_edit_remove(s->h, c, at); /* the mappings onto it pruned */
    daw_screen_done(s);
    daw_screen_reinstall(s);
  }
}

/* the focused device's sidechain from the next track that builds (none,
 * then each track but its own, in order); with tap, the same source
 * post FX <-> post mixer */
void daw_screen_route_next(SCREEN *s, int tap) {
  DAW_DEVICE *d = daw_screen_focused(s);
  uint32_t bus;
  DAW_ROUTE *r = d ? daw_ui_route(d, &bus) : NULL;
  if (!r) {
    snprintf(s->msg, sizeof s->msg, "%s",
             d ? "This device has no sidechain." : "Focus a device's knob.");
    return;
  }
  char err[256] = "";
  daw_screen_edit(s, "Change the sidechain");
  daw_edit_touch(s->h, r, sizeof *r);
  if (tap) {
    if (r->track) {
      r->tap = r->tap == DAW_TAP_POST_FX ? DAW_TAP_POST_MIXER : DAW_TAP_POST_FX;
      daw_screen_done(s);
      daw_screen_reinstall(s);
    }
    daw_screen_done(s);
    return;
  }
  size_t at;
  int owner;
  daw_project_find(s->p, d, &at, &owner);
  const DAW_ROUTE was = *r;
  /* a source that would loop doesn't build: on to the next */
  for (int tries = 0; tries <= (int)s->p->n_tracks; tries++) {
    r->track = daw_ui_route_next(s->p, r->track, owner);
    if (!r->track || daw_engine_install(s->e, s->p, err, sizeof err)) {
      daw_screen_done(s);
      if (!r->track) {
        daw_screen_reinstall(s);
      }
      return;
    }
  }
  *r = was;
  daw_screen_done(s); /* nothing changed: nothing to undo */
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%s", err);
}

void daw_screen_picker_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->picking = 0;
    return;
  case CTUI_KEY_UP:
    s->pick_sel = (s->pick_sel + s->pick_n - 1) % s->pick_n;
    return;
  case CTUI_KEY_DOWN:
    s->pick_sel = (s->pick_sel + 1) % s->pick_n;
    return;
  case CTUI_KEY_ENTER:
    s->picking = 0;
    add_effect(s, s->pick[s->pick_sel], s->pick_sel < s->pick_inst);
    return;
  case CTUI_KEY_CHAR:
    if (k->ch == 'a') {
      s->picking = 0;
    }
    return;
  default:
    return;
  }
}

/* the focused device in a rack of its own (ctrl+G's): its macros then */
void daw_screen_group_focused(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_focused(s);
  size_t at;
  int owner;
  DAW_CHAIN *c = d ? daw_project_find(s->p, d, &at, &owner) : NULL;
  char label[96];
  snprintf(label, sizeof label, "Group %s", d ? d->type->name : "");
  daw_screen_edit(s, label);
  DAW_DEVICE *r = c ? daw_edit_group(s->h, c, at) : NULL;
  daw_screen_done(s);
  if (!r) {
    snprintf(s->msg, sizeof s->msg, "%s",
             d ? "Out of memory." : "Focus a device's knob.");
    return;
  }
  s->focus_dev = r->id;
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg,
           "%s in an %s: 1-8 on a knob puts it on a macro.", d->type->name,
           r->type->name);
}

/* the focused knob onto macro m of its rack, or off it */
void daw_screen_macro_key(SCREEN *s, uint32_t m) {
  DAW_DEVICE *d = daw_screen_focused(s);
  if (!d) {
    snprintf(s->msg, sizeof s->msg, "Focus a device's knob.");
    return;
  }
  char label[32];
  snprintf(label, sizeof label, "Macro %u", m + 1);
  daw_screen_edit(s, label);
  daw_edit_touch_mappings(s->h);
  int changed = daw_ui_macro_key(s->p, d, s->lo.slot[s->focus].param, m, s->msg,
                                 sizeof s->msg);
  daw_screen_done(s);
  if (changed) {
    daw_screen_reinstall(s);
  }
}

void daw_screen_learn_toggle(SCREEN *s) {
  s->learning = !s->learning;
  s->typing = 0;
  if (s->learning && s->focus < 0) {
    daw_screen_move_focus(s, 1);
  }
}

/* a seen event while learning: the focused knob takes it, unless it has
 * it already (a CC turning sends many) */
void daw_screen_learn_event(SCREEN *s, const DAW_MIDI_EVENT *ev) {
  DAW_DEVICE *d = daw_screen_focused(s);
  const int cc = ev->kind == DAW_MIDI_CC && ev->data1 < 120;
  if (!d || (!cc && ev->kind != DAW_MIDI_NOTE_ON)) {
    return;
  }
  const uint32_t param = s->lo.slot[s->focus].param;
  const DAW_LEARN *l = daw_learn_of(s->p, d->id, param);
  if (l && l->channel == ev->channel &&
      (l->kind == DAW_LEARN_NOTE) == (ev->kind == DAW_MIDI_NOTE_ON) &&
      (l->number == ev->data1 ||
       (l->kind == DAW_LEARN_CC14 && l->number + 32 == ev->data1))) {
    return;
  }
  int pair;
  daw_screen_edit(s, "MIDI learn");
  daw_edit_touch_mappings(s->h);
  l = daw_learn_set(s->p, d, param, ev, &pair);
  daw_screen_done(s);
  const char *name = daw_ui_label(&d->type->params[param]);
  if (!l) {
    snprintf(s->msg, sizeof s->msg, "%s",
             daw_macro_of(s->p, d->id, param, NULL)
                 ? "A macro moves it: learn the macro instead."
                 : "This knob can't be learned.");
    return;
  }
  char what[32];
  daw_learn_name(l, what, sizeof what);
  snprintf(s->msg, sizeof s->msg, "%s: %s%s", name, what,
           pair ? " (a 14-bit pair)" : "");
  daw_screen_reinstall(s);
}

void daw_screen_learn_forget(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_focused(s);
  if (!d) {
    return;
  }
  daw_screen_edit(s, "Forget the controller");
  daw_edit_touch_mappings(s->h);
  int gone = daw_learn_remove(s->p, d->id, s->lo.slot[s->focus].param);
  daw_screen_done(s);
  if (gone) {
    daw_screen_reinstall(s);
  }
}

void daw_screen_begin_range(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_focused(s);
  if (!d || !daw_ui_range_text(s->p, d, s->lo.slot[s->focus].param, s->text_in,
                               sizeof s->text_in)) {
    snprintf(s->msg, sizeof s->msg,
             "Neither a macro nor a controller moves this knob.");
    return;
  }
  s->typing = 1;
  s->typing_for = TYPE_RANGE;
}

void daw_screen_range_set(SCREEN *s, const char *text) {
  DAW_DEVICE *d = daw_screen_focused(s);
  daw_screen_edit(s, "Change the range");
  daw_edit_touch_mappings(s->h);
  int set = d && daw_ui_range_set(s->p, d, s->lo.slot[s->focus].param, text);
  daw_screen_done(s);
  if (!set) {
    snprintf(s->msg, sizeof s->msg, "Not a range: %s (min .. max)", text);
    return;
  }
  s->typing = 0;
  daw_screen_reinstall(s); /* the plan's mappings */
}

void daw_screen_begin_preset(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_focused(s);
  if (!d) {
    snprintf(s->msg, sizeof s->msg,
             "Focus a device's knob (a rack's own: the whole rack).");
    return;
  }
  snprintf(s->text_in, sizeof s->text_in, "%s", d->type->name);
  s->typing = 1;
  s->typing_for = TYPE_PRESET;
}

void daw_screen_save_preset(SCREEN *s, const char *name) {
  DAW_DEVICE *d = daw_screen_focused(s);
  char dir[2048], path[4096], err[512];
  if (!d) {
    return;
  }
  /* a plugin's state as it is now, a rack's plugins' too */
  daw_plugins_keep(s->p, daw_engine_plan(s->e), 1);
  if (!daw_preset_dir(dir, sizeof dir)) {
    snprintf(s->msg, sizeof s->msg, "No home to save presets in.");
  } else if (!daw_preset_save(d, dir, name, path, sizeof path, err,
                              sizeof err)) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
  } else {
    daw_browser_add_place(&s->br, "Presets", dir);
    /* the browser's Presets place shows it from there */
    snprintf(s->msg, sizeof s->msg, "Saved as Presets/%.512s",
             path + strlen(dir) + 1);
  }
}

void daw_screen_drag_to(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  if (s->drag_depth) {
    daw_screen_depth_drag(s, m);
    return;
  }
  const DAW_PARAM_INFO *pi = daw_screen_slot_info(s, s->drag_slot, NULL);
  int dy;
  int cw = 0, ch = 0;   /* none when the terminal gives no pixel size */
  if (s->drag_across) { /* right is up */
    ctui_cell_px(&cw, &ch);
    dy = s->drag_px && m->px >= 0 ? s->drag_x0 - m->px
                                  : (s->drag_x0 - m->col) * (cw > 0 ? cw : 8);
  } else if (s->drag_px && m->py >= 0) {
    dy = m->py - s->drag_y0;
  } else {
    ctui_cell_px(&cw, &ch);
    dy = (m->row - s->drag_y0) * (ch > 0 ? ch : 10);
  }
  daw_screen_set_param(
      s, s->drag_slot,
      daw_ui_drag(pi, s->drag_norm0, dy, DRAG_PX, s->drag_fine));
}
