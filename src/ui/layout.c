#include "layout.h"

#include <math.h>
#include <string.h>

#include "bands.h"
#include "bars.h"
#include "curve.h"
#include "decay.h"
#include "engine/edit.h"
#include "filterbank.h"
#include "levels.h"
#include "modmatrix.h"
#include "onset.h"
#include "rackmod.h"
#include "response.h"
#include "shaper.h"
#include "taps.h"
#include "transfer.h"
#include "widths.h"

/* a handle of one of d's pictures (drawn there, not a knob) */
static int handle(const DAW_DEVICE *d, uint32_t i) {
  for (uint32_t k = 0; k < d->type->n_pictures; k++) {
    const DAW_PICTURE *pic = &d->type->pictures[k];
    for (uint32_t j = 0; pic->handles && j < pic->n_handles; j++) {
      if (pic->handles[j] == i) {
        return 1;
      }
    }
  }
  return 0;
}

/* on the panel as a knob: not hidden, not an editor's, not a matrix's
 * row, not a picture's handle, not in a group its parameters leave
 * unused, nor a band's not selected */
static int knob(const DAW_DEVICE *d, uint32_t i) {
  const DAW_MOD_MATRIX *m = d->type->matrix;
  const uint32_t g = d->type->params[i].group;
  if ((d->type->unused && g < 32 && (d->type->unused(d->params) & (1u << g))) ||
      daw_ui_bands_hidden(d, g)) {
    return 0;
  }
  if (d->type->role == DAW_ROLE_RACK && daw_rack_split_param(i)) {
    /* an effect rack's split points: those between its bands (d10d) */
    return daw_rack_banded(d->split) &&
           i - DAW_RACK_SPLIT(0) + 1 < daw_rack_parts(d);
  }
  if (d->type->role == DAW_ROLE_RACK && daw_rack_mod_of(i) >= 0) {
    return daw_ui_rack_mod_knob(d, i); /* a modulator in use's (d13b) */
  }
  return !(d->type->params[i].flags & (DAW_PARAM_HIDDEN | DAW_PARAM_EDITOR)) &&
         !(m && d->type->params[i].group == m->group) && !handle(d, i);
}

int daw_ui_knobbable(const DAW_DEVICE *d, uint32_t i) {
  return i < d->type->n_params &&
         !(d->type->params[i].flags & (DAW_PARAM_HIDDEN | DAW_PARAM_EDITOR));
}

int daw_ui_plugin_knobs(const DAW_DEVICE *d, uint32_t *out, int cap) {
  int n = 0;
  if (d->configured) {
    for (size_t k = 0; k < d->n_shown && n < cap; k++) {
      if (daw_ui_knobbable(d, d->shown[k])) {
        out[n++] = d->shown[k];
      }
    }
    return n;
  }
  for (uint32_t i = 0; i < d->type->n_params; i++) {
    n += daw_ui_knobbable(d, i);
  }
  if (n > DAW_UI_CONFIGURE_ALL) {
    return 0;
  }
  n = 0;
  for (uint32_t i = 0; i < d->type->n_params && n < cap; i++) {
    if (daw_ui_knobbable(d, i)) {
      out[n++] = i;
    }
  }
  return n;
}

static int visible(const DAW_DEVICE *d) {
  if (d->type->plugin) {
    uint32_t k[DAW_UI_SLOTS];
    return daw_ui_plugin_knobs(d, k, DAW_UI_SLOTS);
  }
  int n = 0;
  for (uint32_t i = 0; i < d->type->n_params; i++) {
    n += knob(d, i);
  }
  return n;
}

/* the picture group g draws (its pictures[] index), -1 none */
static int picture_of(const DAW_DEVICE *d, uint32_t g) {
  for (uint32_t k = 0; k < d->type->n_pictures; k++) {
    if (d->type->pictures[k].group == g) {
      return (int)k;
    }
  }
  return -1;
}

/* the matrix source group g stands for (its sources[] index), -1 none */
static int source_of(const DAW_DEVICE *d, uint32_t g) {
  const DAW_MOD_MATRIX *m = d->type->matrix;
  for (uint32_t v = 0; m && v < m->n_sources; v++) {
    if (m->sources[v].group == g) {
      return (int)v;
    }
  }
  return -1;
}

static int title_w(const DAW_DEVICE *d) {
  /* "┌● Name ┐": the frame, the switch, the name with a space each side */
  char buf[300];
  int w = (int)strlen(daw_device_title(d, buf, sizeof buf)) + 6;
  if (d->type->sends_midi) {
    /* a MIDI Out's port on its bottom edge, "└ → TD-3 MIDI 1 ┘" (the
     * port's name past its device's, as the driver shows it), at most 30 */
    const char *c = d->port ? strchr(d->port, ':') : NULL;
    const char *port = d->port ? (c && c[1] ? c + 1 : d->port) : "No port";
    const int pw = (int)strlen(port) + 6;
    w = pw > w ? (pw < 30 ? pw : 30) : w;
    if (d->type->takes_audio) {
      w = w < 30 ? 30 : w; /* and its input after it (m4c), cut there */
    }
  }
  return w;
}

/* a matrix's table from (row, col), rows of knob rows high: its rows
 * shown, a line each under the heading, as many columns as they take
 * (named as a group); the cells across it takes */
static int table(DAW_UI_LAYOUT *lo, int panel, const DAW_DEVICE *d, int row,
                 int col, int rows) {
  DAW_UI_PANEL *p = &lo->panel[panel];
  const uint32_t g = d->type->matrix->group;
  if (g < 32 && (d->folded_groups & (1u << g))) {
    if (p->n_groups < DAW_UI_GROUPS) {
      p->groups[p->n_groups].group = g;
      p->groups[p->n_groups].col = col;
      p->groups[p->n_groups].folded = 1;
      p->groups[p->n_groups++].w = DAW_UI_FOLD_W;
    }
    return DAW_UI_FOLD_W;
  }
  int shown[32];
  const int n = daw_ui_mod_shown(d, shown, 32);
  const int fit = rows * DAW_UI_SLOT_H - 1 > 0 ? rows * DAW_UI_SLOT_H - 1 : 1;
  const int cols = n ? (n + fit - 1) / fit : 1;
  p->mod_row = row;
  p->mod_col = col;
  p->mod_cols = cols;
  for (int j = 0; j < n && lo->n_slots + 3 <= DAW_UI_SLOTS; j++) {
    static const int X[] = {DAW_UI_MOD_SRC_X, DAW_UI_MOD_DST_X,
                            DAW_UI_MOD_AMT_X};
    static const int W[] = {DAW_UI_MOD_SRC_W, DAW_UI_MOD_DST_W,
                            DAW_UI_MOD_AMT_W};
    const uint32_t b = daw_ui_mod_src(d, shown[j]);
    for (int k = 0; k < 3; k++) {
      DAW_UI_SLOT *s = &lo->slot[lo->n_slots++];
      *s = (DAW_UI_SLOT){.panel = panel,
                         .param = b + (uint32_t)k,
                         .row = row + 1 + j % fit,
                         .col = col + (j / fit) * DAW_UI_MOD_W + X[k],
                         .h = 1,
                         .kind = (DAW_UI_SLOT_KIND)(DAW_UI_SLOT_MOD_SRC + k),
                         .w = W[k],
                         .row_of = shown[j]};
    }
  }
  if (p->n_groups < DAW_UI_GROUPS) {
    p->groups[p->n_groups].group = d->type->matrix->group;
    p->groups[p->n_groups].col = col;
    p->groups[p->n_groups++].w = cols * DAW_UI_MOD_W;
  }
  return cols * DAW_UI_MOD_W;
}

/* a handle's slot on a track w columns from col, rows h from row: the
 * plain values at its ends, by their logs or not */
static void track(DAW_UI_LAYOUT *lo, int panel, uint32_t param, int row,
                  int col, int w, int h, float lo_v, float hi_v, int log) {
  if (param == DAW_UI_BANDS_NONE || lo->n_slots >= DAW_UI_SLOTS) {
    return;
  }
  DAW_UI_SLOT *s = &lo->slot[lo->n_slots++];
  *s = (DAW_UI_SLOT){.panel = panel,
                     .param = param,
                     .row = row,
                     .col = col,
                     .h = h,
                     .kind = DAW_UI_SLOT_HANDLE,
                     .w = w,
                     .lo = lo_v,
                     .hi = hi_v,
                     .log = log};
}

/* a picture's handles (device.h's DAW_PICTURE.handles), w x h cells from
 * (row, col): a slot each of those shown (d's bands), on the track its
 * kind puts it on, in the picture's order -- the splits (the crossover's,
 * by log), low first; then a band's two, the high band's first */
static void curve_handles(DAW_UI_LAYOUT *lo, int panel, const DAW_DEVICE *d,
                          const DAW_UI_CURVE *c, int row, int col, int w,
                          int h);

static void handles(DAW_UI_LAYOUT *lo, int panel, const DAW_DEVICE *d,
                    const DAW_PICTURE *pic, int row, int col, int w, int h) {
  DAW_UI_CURVE c;
  if (daw_ui_curve(d, pic, &c)) {
    curve_handles(lo, panel, d, &c, row, col, w, h);
    return;
  }
  DAW_UI_FBANK fb;
  if (daw_ui_fbank(d, pic, &fb)) {
    /* a vocoder's: its low and high across the plot, its gate up it */
    DAW_UI_FBANK_GEO g;
    daw_ui_fbank_geo(w, h, &g);
    const int r = row + g.plot_row, x = col + g.plot_col;
    track(lo, panel, fb.low, r, x, g.plot_w, g.plot_h, DAW_UI_FBANK_LO_HZ,
          DAW_UI_FBANK_HI_HZ, 1);
    track(lo, panel, fb.high, r, x, g.plot_w, g.plot_h, DAW_UI_FBANK_LO_HZ,
          DAW_UI_FBANK_HI_HZ, 1);
    track(lo, panel, fb.gate, r, x, g.plot_w, g.plot_h, DAW_UI_FBANK_LO_DB,
          DAW_UI_FBANK_HI_DB, 0);
    lo->slot[lo->n_slots - 1].axis = 1;
    return;
  }
  DAW_UI_RESPONSE rs;
  if (daw_ui_response(d, pic, &rs)) {
    /* a response's: its filter's frequencies across their row, its
     * shelves' nodes on the plot (frequency across, gain up: a pair) */
    DAW_UI_RESPONSE_GEO g;
    daw_ui_response_geo(w, h, &g);
    const int x = col + g.plot_col;
    for (int j = 0; j < (rs.bank ? DAW_UI_RESPONSE_FORMANTS : 1); j++) {
      track(lo, panel, rs.bank ? rs.formant[j] : rs.comb, row + g.strip, x,
            g.plot_w, 1, DAW_UI_RESPONSE_LO_HZ, DAW_UI_RESPONSE_HI_HZ, 1);
    }
    for (int j = 0; j < 2 && lo->n_slots + 2 <= DAW_UI_SLOTS; j++) {
      track(lo, panel, rs.freq[j], row + g.plot_row, x, g.plot_w, g.plot_h,
            DAW_UI_RESPONSE_LO_HZ, DAW_UI_RESPONSE_HI_HZ, 1);
      lo->slot[lo->n_slots - 1].node = 1;
      lo->slot[lo->n_slots - 1].pair = 1;
      track(lo, panel, rs.gain[j], row + g.plot_row, x, g.plot_w, g.plot_h,
            -DAW_UI_RESPONSE_DB, DAW_UI_RESPONSE_DB, 0);
      lo->slot[lo->n_slots - 1].node = 1;
      lo->slot[lo->n_slots - 1].axis = 1;
      lo->slot[lo->n_slots - 1].pair = -1;
    }
    return;
  }
  DAW_UI_WIDTHS wd;
  if (daw_ui_widths(d, pic, &wd)) {
    /* a stereo imager's: its splits across their row (by log), each
     * band's width up its own stretch */
    DAW_UI_WIDTHS_GEO g;
    daw_ui_widths_geo(w, h, &g);
    const int x = col + g.plot_col;
    for (int k = 0; k < wd.n - 1; k++) {
      track(lo, panel, wd.split[k], row + g.xover, x, g.plot_w, 1,
            DAW_UI_WIDTHS_LO_HZ, DAW_UI_WIDTHS_HI_HZ, 1);
    }
    for (int b = 0; b < wd.n; b++) {
      int a0, a1;
      daw_ui_widths_band(d, &wd, b, g.plot_w, &a0, &a1);
      track(lo, panel, wd.width[b], row + g.plot_row, x + a0, a1 - a0 + 1,
            g.plot_h, -100.0f, 100.0f, 0);
      lo->slot[lo->n_slots - 1].axis = 1;
    }
    return;
  }
  DAW_UI_DECAY dc;
  if (daw_ui_decay(d, pic, &dc)) {
    /* a reverb's: its predelay across the upper half (ms), its decay
     * across the lower (s), both by log on the picture's time */
    DAW_UI_DECAY_GEO g;
    daw_ui_decay_geo(w, h, &g);
    const int r = row + g.plot_row, x = col + g.plot_col;
    track(lo, panel, dc.predelay, r, x, g.plot_w, g.lane_h, DAW_UI_DECAY_LO_MS,
          DAW_UI_DECAY_HI_MS, 1);
    track(lo, panel, dc.decay, r + g.lane_h, x, g.plot_w, g.plot_h - g.lane_h,
          DAW_UI_DECAY_LO_MS / 1000.0f, DAW_UI_DECAY_HI_MS / 1000.0f, 1);
    return;
  }
  DAW_UI_TAPS tp;
  if (daw_ui_taps(d, pic, &tp)) {
    /* a delay's: its times across their halves (one over both while
     * linked, none while synced), its feedback up the plot */
    DAW_UI_TAPS_GEO g;
    daw_ui_taps_geo(w, h, &g);
    const int r = row + g.plot_row, x = col + g.plot_col;
    if (!tp.synced) {
      track(lo, panel, tp.left, r, x, g.plot_w, tp.linked ? g.plot_h : g.lane_h,
            d->type->params[tp.left].min, DAW_UI_TAPS_SPAN_MS, 0);
      if (!tp.linked) {
        track(lo, panel, tp.right, r + g.lane_h, x, g.plot_w,
              g.plot_h - g.lane_h, d->type->params[tp.right].min,
              DAW_UI_TAPS_SPAN_MS, 0);
      }
    }
    track(lo, panel, tp.feedback, r, x, g.plot_w, g.plot_h, 0.0f, tp.fb_max, 0);
    lo->slot[lo->n_slots - 1].axis = 1;
    return;
  }
  DAW_UI_ONSET on;
  if (daw_ui_onset(d, pic, &on)) {
    /* a transient shaper's: its attack, pump and sustain up the shape,
     * each over its stretch (the pump's down as it deepens) */
    DAW_UI_ONSET_GEO g;
    daw_ui_onset_geo(w, h, &g);
    const int r = row + g.shape_row, x = col + g.col;
    const uint32_t param[3] = {on.attack, on.pump, on.sustain};
    const int from[3] = {0, g.pump_col, g.sustain_col},
              to[3] = {g.pump_col, g.sustain_col, g.w};
    for (int j = 0; j < 3; j++) {
      const DAW_PARAM_INFO *pi = &d->type->params[param[j]];
      track(lo, panel, param[j], r, x + from[j], to[j] - from[j], g.shape_h,
            j == 1 ? pi->max : pi->min, j == 1 ? pi->min : pi->max, 0);
      lo->slot[lo->n_slots - 1].axis = 1;
    }
    return;
  }
  DAW_UI_LEVELS lv;
  if (daw_ui_levels(d, pic, &lv)) {
    /* a gain tool's: its gain and balance, each across a track */
    DAW_UI_LEVELS_GEO g;
    daw_ui_levels_geo(w, h, &g);
    if (g.gain >= 0) {
      track(lo, panel, lv.gain, row + g.gain, col + g.col, g.w, 1, lv.gain_lo,
            lv.gain_hi, 0);
    }
    if (g.balance >= 0) {
      track(lo, panel, lv.balance, row + g.balance, col + g.col, g.w, 1, -1.0f,
            1.0f, 0);
    }
    return;
  }
  DAW_UI_SHAPER sh;
  if (daw_ui_shaper(d, pic, &sh)) {
    /* a saturator's: its drive up the plot, its bias across it */
    DAW_UI_SHAPER_GEO g;
    daw_ui_shaper_geo(w, h, &g);
    const int r = row + g.plot_row, x = col + g.plot_col;
    track(lo, panel, sh.drive, r, x, g.plot_w, g.plot_h, DAW_UI_SHAPER_LO_DB,
          DAW_UI_SHAPER_HI_DB, 0);
    lo->slot[lo->n_slots - 1].axis = 1;
    track(lo, panel, sh.bias, r, x, g.plot_w, g.plot_h, -1.0f, 1.0f, 0);
    return;
  }
  DAW_UI_BARS bars;
  if (daw_ui_bars(d, pic, &bars)) {
    /* a graphic EQ's: its shown curve's bands, each up its column */
    DAW_UI_BARS_GEO g;
    daw_ui_bars_geo(w, h, bars.n, &g);
    for (int k = 0; k < bars.n; k++) {
      track(lo, panel, bars.param[k], row + g.plot_row,
            col + g.plot_col + daw_ui_bars_col(&g, bars.n, k), 1, g.plot_h,
            -bars.range, bars.range, 0);
      lo->slot[lo->n_slots - 1].axis = 1;
      lo->slot[lo->n_slots - 1].draw = 1;
    }
    return;
  }
  DAW_UI_TRANSFER tr;
  if (daw_ui_transfer(d, pic, &tr)) {
    /* a transfer curve's: its thresholds across the plot, a ceiling up */
    DAW_UI_TRANSFER_GEO g;
    daw_ui_transfer_geo(w, h, &g);
    for (int k = 0; k < tr.n; k++) {
      track(lo, panel, tr.param[k], row + g.plot_row, col + g.plot_col,
            g.plot_w, g.plot_h, tr.lo_db, DAW_UI_TRANSFER_HI_DB, 0);
      lo->slot[lo->n_slots - 1].axis = tr.kind[k] == DAW_UI_TRANSFER_CEILING;
    }
    return;
  }
  DAW_UI_BANDS b;
  if (!daw_ui_bands(d, pic, &b)) {
    return;
  }
  DAW_UI_BANDS_GEO g;
  daw_ui_bands_geo(b.n, w, h, &g);
  const int x = col + g.track_col;
  for (int k = 0; k < b.n - 1; k++) {
    track(lo, panel, b.split[k], row + g.xover, x, g.track_w, 1 + g.labels,
          DAW_UI_BANDS_LO_HZ, DAW_UI_BANDS_HI_HZ, 1);
  }
  for (int band = b.n - 1; band >= 0; band--) {
    const int r = row + g.band[band];
    const uint32_t second =
        b.below[band] != DAW_UI_BANDS_NONE ? b.below[band] : b.lim[band];
    track(lo, panel, b.above[band], r, x, g.track_w, g.lines,
          DAW_UI_BANDS_LO_DB, DAW_UI_BANDS_HI_DB, 0);
    track(lo, panel, second, r, x, g.track_w, g.lines, DAW_UI_BANDS_LO_DB,
          DAW_UI_BANDS_HI_DB, 0);
  }
}

/* an EQ's curve's: each band's node, its frequency across the plot (by
 * log) and its gain up it -- a pair, the frequency's first; a band whose
 * shape has no gain its frequency's alone */
static void curve_handles(DAW_UI_LAYOUT *lo, int panel, const DAW_DEVICE *d,
                          const DAW_UI_CURVE *c, int row, int col, int w,
                          int h) {
  DAW_UI_CURVE_GEO g;
  daw_ui_curve_geo(w, h, &g);
  const int r = row + g.plot_row, x = col + g.plot_col;
  for (int b = 0; b < c->n && lo->n_slots + 2 <= DAW_UI_SLOTS; b++) {
    track(lo, panel, c->freq[b], r, x, g.plot_w, g.plot_h, DAW_UI_CURVE_LO_HZ,
          DAW_UI_CURVE_HI_HZ, 1);
    lo->slot[lo->n_slots - 1].node = 1;
    if (!daw_ui_curve_has_gain(d, c, b)) {
      continue;
    }
    track(lo, panel, c->gain[b], r, x, g.plot_w, g.plot_h, -DAW_UI_CURVE_DB,
          DAW_UI_CURVE_DB, 0);
    lo->slot[lo->n_slots - 1].node = 1;
    lo->slot[lo->n_slots - 1].axis = 1;
    lo->slot[lo->n_slots - 1].pair = -1;
    lo->slot[lo->n_slots - 2].pair = 1;
  }
}

double daw_ui_handle_x(const DAW_UI_SLOT *s, float v) {
  double t;
  if (s->log) {
    t = v > 0.0f && s->lo > 0.0f
            ? log((double)v / s->lo) / log((double)s->hi / s->lo)
            : 0.0;
  } else {
    t = ((double)v - s->lo) / ((double)s->hi - s->lo);
  }
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * ((s->axis ? s->h : daw_ui_slot_w(s)) - 1);
}

float daw_ui_handle_value(const DAW_UI_SLOT *s, double x) {
  const int w = s->axis ? s->h : daw_ui_slot_w(s);
  double t = w > 1 ? x / (w - 1) : 0.0;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return s->log ? (float)(s->lo * pow((double)s->hi / s->lo, t))
                : (float)(s->lo + t * ((double)s->hi - s->lo));
}

/* the knob slots of d's own parameters from (row, col) in rows rows, as
 * many columns as they take, each group from a column of its own (named
 * in the panel's groups) -- a matrix's source group with its view first,
 * a matrix's table after them all; the cells across they take */
static int slots(DAW_UI_LAYOUT *lo, int panel, const DAW_DEVICE *d, int row,
                 int col, int rows) {
  DAW_UI_PANEL *p = &lo->panel[panel];
  if (d->type->plugin) {
    /* a plugin's: its knobs in the order picked, no sections; room for
     * the hint while there are none */
    uint32_t knobs[DAW_UI_SLOTS];
    const int n = daw_ui_plugin_knobs(d, knobs, DAW_UI_SLOTS);
    for (int k = 0; k < n && lo->n_slots < DAW_UI_SLOTS; k++) {
      DAW_UI_SLOT *s = &lo->slot[lo->n_slots++];
      *s = (DAW_UI_SLOT){.panel = panel};
      s->param = knobs[k];
      s->row = row + (k % rows) * DAW_UI_SLOT_H;
      s->col = col + (k / rows) * DAW_UI_SLOT_W;
      s->h = DAW_UI_SLOT_H;
    }
    const int cols = n ? (n + rows - 1) / rows : 3;
    return cols * DAW_UI_SLOT_W;
  }
  const int named = d->type->groups && d->type->n_groups;
  /* x: the cells the groups before the current one take; gw its width,
   * gi its entry (-1: no room for it); k its slots so far (a view counts
   * as one) */
  int x = 0, gw = 0, gi = -1, k = 0, fold = 0, started = 0, wide = 0;
  uint32_t group = 0;
  /* a picture naming its bands' groups: its own group's first (an EQ's
   * curve before its bands, though their parameters come first) */
  const uint32_t n = d->type->n_params;
  int lead = -1;
  for (uint32_t p2 = 0; named && p2 < d->type->n_pictures; p2++) {
    lead = d->type->pictures[p2].n_band_groups
               ? (int)d->type->pictures[p2].group
               : lead;
  }
  /* the order the knobs go in: a group's parameters together, at its
   * first's place (one appended to a group after another's joins it; the
   * leading group's first) */
  enum { ORDER_MAX = 2048 }; /* (a rack's 919: past it, as they come) */
  static uint32_t order[ORDER_MAX];
  const int direct = !named || n > ORDER_MAX;
  uint32_t n_order = direct ? n : 0;
  uint64_t seen = 0;
  for (int pass = lead >= 0 ? 0 : 1; !direct && pass < 2; pass++) {
    for (uint32_t i = 0; i < n; i++) {
      const uint32_t g = d->type->params[i].group;
      if (g >= 64 || (seen >> g & 1u) || (pass == 0) != (g == (uint32_t)lead)) {
        continue;
      }
      seen |= (uint64_t)1 << g;
      for (uint32_t j = i; j < n; j++) {
        if (d->type->params[j].group == g) {
          order[n_order++] = j;
        }
      }
    }
  }
  for (uint32_t i = 0; !direct && i < n; i++) { /* (groups past 64) */
    if (d->type->params[i].group >= 64) {
      order[n_order++] = i;
    }
  }
  for (uint32_t step = 0; step < n_order; step++) {
    const uint32_t i = direct ? step : order[step];
    const DAW_PARAM_INFO *pi = &d->type->params[i];
    if (!knob(d, i)) {
      continue;
    }
    if (named && (!started || pi->group != group)) {
      x += started ? gw + DAW_UI_GROUP_GAP : 0;
      k = 0;
      wide = 0;
      started = 1;
      group = pi->group;
      gi = p->n_groups < DAW_UI_GROUPS ? p->n_groups++ : -1;
      /* (no room to name it: never folded) */
      fold = gi >= 0 && group < 32 && (d->folded_groups & (1u << group));
      gw = fold ? DAW_UI_FOLD_W : DAW_UI_SLOT_W;
      if (gi >= 0) {
        p->groups[gi].group = group;
        p->groups[gi].col = col + x;
        p->groups[gi].folded = fold;
        p->groups[gi].w = gw;
      }
      const int v = source_of(d, group);
      int pic = v < 0 ? picture_of(d, group) : -1;
      /* a group whose parameters come again after another's: its picture
       * once, at its first */
      for (int j = 0; pic >= 0 && j < p->n_views; j++) {
        pic = p->views[j].pic == pic ? -1 : pic;
      }
      /* a rack's modulator's group (1 + its index) starts with its view */
      const int mod =
          d->type->role == DAW_ROLE_RACK && group >= 1 && group <= DAW_RACK_MODS
              ? (int)group
              : 0;
      if (!fold && (v >= 0 || pic >= 0 || mod) && p->n_views < DAW_UI_VIEWS) {
        p->views[p->n_views].v = v;
        p->views[p->n_views].pic = pic;
        p->views[p->n_views].mod = mod;
        p->views[p->n_views].row = row;
        p->views[p->n_views].col = col + x;
        const int cols = pic >= 0 ? d->type->pictures[pic].cols : 0;
        if (cols > 0) {
          /* the panel's height; its knobs after it */
          wide = (cols + rows - 1) * DAW_UI_SLOT_W;
          p->views[p->n_views].w = wide;
          p->views[p->n_views].h = rows * DAW_UI_SLOT_H;
          handles(lo, panel, d, &d->type->pictures[pic], row, col + x, wide,
                  rows * DAW_UI_SLOT_H);
        } else {
          p->views[p->n_views].w = p->views[p->n_views].h = 0;
          k++;
        }
        p->n_views++;
      }
    }
    if (fold) {
      continue;
    }
    if (lo->n_slots < DAW_UI_SLOTS) {
      DAW_UI_SLOT *s = &lo->slot[lo->n_slots++];
      *s = (DAW_UI_SLOT){.panel = panel};
      s->param = i;
      s->row = row + (k % rows) * DAW_UI_SLOT_H;
      s->col = col + x + wide + (k / rows) * DAW_UI_SLOT_W;
      s->h = DAW_UI_SLOT_H;
    }
    k++;
    gw = wide + (k + rows - 1) / rows * DAW_UI_SLOT_W;
    if (gi >= 0) {
      p->groups[gi].w = gw;
    }
  }
  int w = x + gw;
  if (d->type->matrix && d->type->matrix->rows) { /* (a Duck's has none) */
    w += w ? DAW_UI_GROUP_GAP : 0;
    w += table(lo, panel, d, row, col + w, rows);
  }
  /* a rack with a modulator to spare: the cell adding it (d13b) */
  const int free = daw_ui_rack_mod_free(d);
  if (free >= 0 && p->n_views < DAW_UI_VIEWS) {
    p->views[p->n_views].v = -1;
    p->views[p->n_views].pic = -1;
    p->views[p->n_views].row = row;
    p->views[p->n_views].col = col + w;
    p->views[p->n_views].mod = 1 + free;
    p->views[p->n_views++].add = 1;
    w += DAW_UI_SLOT_W;
  }
  return w;
}

const char *daw_ui_label(const DAW_PARAM_INFO *p) {
  return p->short_name ? p->short_name : p->name;
}

static int mixer(DAW_UI_LAYOUT *lo, DAW_MIXER *m, int row, int col, int depth,
                 int rows, uint32_t sends);

/* the panels of chain c from (row, col); the columns they take */
static int chain(DAW_UI_LAYOUT *lo, DAW_CHAIN *c, int row, int col, int depth,
                 int rows, DAW_UI_SHOWN shown, void *user, int *h);

/* one device's panel at (row, col): its width; *h its height */
static int panel(DAW_UI_LAYOUT *lo, DAW_DEVICE *d, int row, int col, int depth,
                 int rows, DAW_UI_SHOWN shown, void *user, int *h) {
  if (lo->n_panels == DAW_UI_PANELS) {
    *h = 0;
    return 0;
  }
  int at = lo->n_panels++;
  DAW_UI_PANEL *p = &lo->panel[at];
  memset(p, 0, sizeof *p);
  p->dev = d;
  p->depth = depth;
  p->row = row;
  p->col = col;
  p->chain = -1;
  p->plus_col = -1;
  if (d->folded) {
    /* its title upright: no knobs, a rack's list and chain not shown */
    p->folded = 1;
    p->w = p->own_w = DAW_UI_FOLD_W;
    p->own_col = col;
    p->h = 2 + rows * DAW_UI_SLOT_H;
    *h = p->h;
    return p->w;
  }
  int n = visible(d), knob_rows = n < rows ? (n ? n : 1) : rows;
  if (d->type->monitor) { /* its picture takes all the height there is */
    knob_rows = rows;
  }
  if (d->type->role != DAW_ROLE_RACK) {
    p->w = 2 + slots(lo, at, d, row + 1, col + 1, knob_rows);
    p->w = p->w < title_w(d) ? title_w(d) : p->w;
    p->h = 2 + knob_rows * DAW_UI_SLOT_H;
    p->own_col = col;
    p->own_w = p->w;
    *h = p->h;
    return p->w;
  }
  /* a rack: its strip, its own part (the list -- a drum rack's pads --
   * and its knobs) framed if either's shown, the chain shown beside it on
   * the same rows, its bracket */
  int list_rows = (int)d->n_chains > 0 ? (int)d->n_chains : 1,
      list_w = DAW_UI_LIST_W;
  if (!strcmp(d->type->id, DAW_DRUM_RACK)) {
    int lo_note = 36, hi_note = 36 + 4 * 4 - 1;
    for (size_t k = 0; k < d->n_chains; k++) {
      int note = d->chains[k]->key_lo;
      lo_note = k == 0 || note < lo_note ? note : lo_note;
      hi_note = k == 0 || note > hi_note ? note : hi_note;
    }
    p->pad_lo = lo_note / DAW_UI_PADS_X * DAW_UI_PADS_X;
    p->pad_rows = (hi_note - p->pad_lo) / DAW_UI_PADS_X + 1;
    p->pad_rows = p->pad_rows < 4 ? 4 : p->pad_rows;
    p->pad_rows = p->pad_rows > DAW_UI_PAD_ROWS ? DAW_UI_PAD_ROWS : p->pad_rows;
    /* its returns a row each under the pads */
    list_rows = p->pad_rows * DAW_UI_PAD_H + (int)d->n_returns;
    list_w = DAW_UI_PADS_X * DAW_UI_PAD_W;
  }
  p->list = daw_ui_rack_list(d);
  p->knobs = daw_ui_rack_knobs(d);
  if (!p->list) {
    p->pad_rows = 0; /* (its pads not drawn: none hit) */
    list_w = 0;
    list_rows = 0;
  }
  int x = col + DAW_UI_STRIP_W + 1;
  int own_h = 0;
  p->own_col = x;
  p->own_w = 0;
  if (p->list || p->knobs) {
    const int kw =
        p->knobs ? slots(lo, at, d, row + 1, x + 1 + list_w, knob_rows) : 0;
    p = &lo->panel[at]; /* (the array doesn't move; kept for clarity) */
    p->own_w = 2 + list_w + kw;
    p->own_w = p->own_w < title_w(d) - 1 ? title_w(d) - 1 : p->own_w;
    own_h = p->knobs ? knob_rows * DAW_UI_SLOT_H : 0;
    own_h = own_h < list_rows ? list_rows : own_h;
    x += p->own_w + 1;
  }
  int inner_w = 0, inner_h = 0;
  const int n_inner = (int)daw_rack_inner_n(d);
  if (n_inner) {
    /* a chain, or (past them) a drum rack's return */
    int k = shown ? shown(user, d) : 0;
    k = k < 0 ? 0 : (k >= n_inner ? n_inner - 1 : k);
    p->chain = k;
    p->shown = daw_rack_inner(d, (size_t)k);
    inner_w =
        chain(lo, p->shown, row, x, depth + 1, rows, shown, user, &inner_h);
    p = &lo->panel[at];
    if (!p->shown->n_devices) {
      p->plus_col = x + inner_w + (inner_w ? 1 : 0);
      inner_w += (inner_w ? 1 : 0) + DAW_UI_PLUS_W;
    }
    if (!strcmp(d->type->id, DAW_DRUM_RACK)) {
      /* the pad's (or return's) mixer after its devices: a pad's sends to
       * the rack's returns */
      const int mcol = x + (inner_w ? inner_w + 1 : 0);
      const uint32_t sends =
          k < (int)d->n_chains ? (1u << d->n_returns) - 1u : 0;
      const int mw =
          mixer(lo, &p->shown->mixer, row, mcol, depth + 1, rows, sends);
      inner_w = mw ? mcol + mw - x : inner_w;
      const int mh = 2 + rows * DAW_UI_SLOT_H;
      inner_h = inner_h > mh ? inner_h : mh;
    }
  }
  p = &lo->panel[at];
  /* the bracket a column past what's inside */
  p->w = x + (inner_w ? inner_w + 1 : 0) + 1 - col;
  p->h = 2 + rows * DAW_UI_SLOT_H;
  p->h = p->h < 2 + own_h ? 2 + own_h : p->h;
  p->h = p->h < inner_h ? inner_h : p->h;
  *h = p->h;
  return p->w;
}

/* a knob of a rack's own away from its default, or a macro mapped, or a
 * modulator in use */
static int rack_says(const DAW_DEVICE *d) {
  if (d->n_maps || d->split) {
    return 1;
  }
  for (int k = 0; k < DAW_RACK_MODS; k++) {
    if (daw_ui_rack_mod_kind(d, k) != DAW_MOD_OFF) {
      return 1;
    }
  }
  for (uint32_t i = 0; i < d->type->n_params; i++) {
    if (knob(d, i) && d->params[i] != d->type->params[i].def) {
      return 1;
    }
  }
  return 0;
}

int daw_ui_rack_list(const DAW_DEVICE *rack) {
  return rack->show_list
             ? rack->show_list > 0
             : rack->n_chains > 1 || !strcmp(rack->type->id, DAW_DRUM_RACK);
}

int daw_ui_rack_knobs(const DAW_DEVICE *rack) {
  return rack->show_knobs ? rack->show_knobs > 0 : rack_says(rack);
}

static int chain(DAW_UI_LAYOUT *lo, DAW_CHAIN *c, int row, int col, int depth,
                 int rows, DAW_UI_SHOWN shown, void *user, int *h) {
  int x = col;
  *h = 0;
  for (size_t i = 0; i < c->n_devices; i++) {
    int ph;
    int w = panel(lo, c->devices[i], row, x, depth, rows, shown, user, &ph);
    x += w + (i + 1 < c->n_devices ? 1 : 0);
    *h = ph > *h ? ph : *h;
  }
  return x - col;
}

float daw_ui_gain_db(float gain) { return daw_mixer_gain_db(gain); }

float daw_ui_db_gain(float db) { return daw_mixer_db_gain(db); }

/* a mixer's panel at (row, col): a fader slot as tall as the knobs, the
 * pan's knob beside it, its sends (bit k: send k) after the pan down the
 * knobs' rows, as many columns as they take; its width */
static int mixer(DAW_UI_LAYOUT *lo, DAW_MIXER *m, int row, int col, int depth,
                 int rows, uint32_t sends) {
  int send[DAW_SENDS], n_send = 0;
  for (int k = 0; k < DAW_SENDS; k++) {
    if (sends >> k & 1u) {
      send[n_send++] = k;
    }
  }
  const int n_knobs = 1 + n_send;
  if (lo->n_panels == DAW_UI_PANELS ||
      lo->n_slots + 1 + n_knobs > DAW_UI_SLOTS) {
    return 0;
  }
  int at = lo->n_panels++;
  DAW_UI_PANEL *p = &lo->panel[at];
  memset(p, 0, sizeof *p);
  p->mixer = m;
  p->depth = depth;
  p->row = row;
  p->col = col;
  p->chain = -1;
  p->plus_col = -1;
  const int cols = (n_knobs + rows - 1) / rows;
  p->w = p->own_w = 2 + (1 + cols) * DAW_UI_SLOT_W;
  p->own_col = col;
  p->h = 2 + rows * DAW_UI_SLOT_H;
  DAW_UI_SLOT *f = &lo->slot[lo->n_slots++];
  *f = (DAW_UI_SLOT){.panel = at,
                     .param = DAW_UI_MIXER_VOLUME,
                     .row = row + 1,
                     .col = col + 1,
                     .h = rows * DAW_UI_SLOT_H};
  for (int j = 0; j < n_knobs; j++) {
    DAW_UI_SLOT *s = &lo->slot[lo->n_slots++];
    *s = (DAW_UI_SLOT){.panel = at};
    s->param =
        j == 0 ? DAW_UI_MIXER_PAN : (uint32_t)(DAW_UI_MIXER_SEND + send[j - 1]);
    s->row = row + 1 + (j % rows) * DAW_UI_SLOT_H;
    s->col = col + 1 + (1 + j / rows) * DAW_UI_SLOT_W;
    s->h = DAW_UI_SLOT_H;
  }
  return p->w;
}

void daw_ui_layout(DAW_UI_LAYOUT *lo, DAW_CHAIN *c, int knob_rows,
                   DAW_UI_SHOWN shown, void *user, int with_mixer,
                   uint32_t sends) {
  lo->n_panels = lo->n_slots = 0;
  knob_rows = knob_rows < 1 ? 1 : knob_rows;
  lo->w = chain(lo, c, 0, 0, 0, knob_rows, shown, user, &lo->h);
  lo->plus_col = -1;
  if (with_mixer) {
    lo->plus_col = lo->w ? lo->w + 1 : 0;
    int col = lo->plus_col + DAW_UI_PLUS_W + 1;
    mixer(lo, &c->mixer, 0, col, 0, knob_rows, sends);
    lo->w = col + lo->panel[lo->n_panels - 1].w;
    lo->h = lo->h > lo->panel[lo->n_panels - 1].h
                ? lo->h
                : lo->panel[lo->n_panels - 1].h;
  }
}

const DAW_PARAM_INFO *daw_ui_slot_info(const DAW_UI_LAYOUT *lo, int i) {
  const DAW_UI_SLOT *s = &lo->slot[i];
  const DAW_UI_PANEL *p = &lo->panel[s->panel];
  return p->dev                          ? &p->dev->type->params[s->param]
         : s->param >= DAW_UI_MIXER_SEND ? &daw_ui_send_param
                                         : &daw_ui_mixer_params[s->param];
}

float daw_ui_slot_value(const DAW_UI_LAYOUT *lo, int i) {
  const DAW_UI_SLOT *s = &lo->slot[i];
  const DAW_UI_PANEL *p = &lo->panel[s->panel];
  if (p->dev) {
    return p->dev->params[s->param];
  }
  if (s->param >= DAW_UI_MIXER_SEND) {
    return daw_ui_gain_db(p->mixer->send[s->param - DAW_UI_MIXER_SEND]);
  }
  return s->param == DAW_UI_MIXER_VOLUME ? daw_ui_gain_db(p->mixer->volume)
                                         : p->mixer->pan;
}

int daw_ui_slot_set(const DAW_UI_LAYOUT *lo, int i, float v) {
  const DAW_UI_SLOT *s = &lo->slot[i];
  const DAW_UI_PANEL *p = &lo->panel[s->panel];
  v = daw_param_clamp(daw_ui_slot_info(lo, i), v);
  if (v == daw_ui_slot_value(lo, i)) {
    return 0;
  }
  if (p->dev) {
    p->dev->params[s->param] = v;
    return p->dev->type->role == DAW_ROLE_RACK ? 2 : 1;
  }
  if (s->param >= DAW_UI_MIXER_SEND) {
    p->mixer->send[s->param - DAW_UI_MIXER_SEND] = daw_ui_db_gain(v);
  } else if (s->param == DAW_UI_MIXER_VOLUME) {
    p->mixer->volume = daw_ui_db_gain(v);
  } else {
    p->mixer->pan = v;
  }
  return 2;
}

static int inside(const DAW_UI_PANEL *p, int row, int col) {
  return row >= p->row && row < p->row + p->h && col >= p->col &&
         col < p->col + p->w;
}

int daw_ui_panel_of(const DAW_UI_LAYOUT *lo, const DAW_DEVICE *d) {
  for (int i = 0; d && i < lo->n_panels; i++) {
    if (lo->panel[i].dev == d) {
      return i;
    }
  }
  return -1;
}

size_t daw_ui_drop(const DAW_UI_LAYOUT *lo, const DAW_CHAIN *c, size_t from,
                   int col, int *mark) {
  *mark = 0;
  if (from >= c->n_devices) {
    return from;
  }
  size_t first, last;
  daw_edit_device_range(c, from, &first, &last);
  size_t to = first;
  while (to < last) { /* the column after a panel is its own */
    const int p = daw_ui_panel_of(lo, c->devices[to]);
    if (p < 0 || col <= lo->panel[p].col + lo->panel[p].w) {
      break;
    }
    to++;
  }
  const int p = daw_ui_panel_of(lo, c->devices[to]);
  if (p < 0) {
    return from;
  }
  const DAW_UI_PANEL *on = &lo->panel[p];
  *mark = to > from ? on->col + on->w : on->col > 0 ? on->col - 1 : 0;
  return to;
}

DAW_UI_HIT daw_ui_hit(const DAW_UI_LAYOUT *lo, int row, int col) {
  DAW_UI_HIT hit = {DAW_UI_HIT_NONE, -1, -1};
  if (lo->plus_col >= 0 && col >= lo->plus_col &&
      col < lo->plus_col + DAW_UI_PLUS_W && row >= 0 && row < lo->h) {
    return (DAW_UI_HIT){DAW_UI_HIT_PLUS, -1, -1};
  }
  int near = -1;
  double best = 0.0;
  for (int i = 0; i < lo->n_slots; i++) {
    const DAW_UI_SLOT *s = &lo->slot[i];
    if (row >= s->row && row < s->row + s->h && col >= s->col &&
        col < s->col + daw_ui_slot_w(s)) {
      if (s->kind != DAW_UI_SLOT_HANDLE) {
        return (DAW_UI_HIT){DAW_UI_HIT_SLOT, s->panel, i};
      }
      /* a node's: by its frequency's slot, both ways (a row two columns);
       * the first of those level with it: the one the keys reach first.
       * One up its track alone (a ceiling): by the rows, two columns a row */
      if (s->axis && s->pair) {
        continue;
      }
      double far =
          s->axis ? 2.0 * fabs(daw_ui_handle_x(s, daw_ui_slot_value(lo, i)) -
                               (s->row + s->h - 1 - row))
                  : fabs(daw_ui_handle_x(s, daw_ui_slot_value(lo, i)) -
                         (col - s->col));
      if (s->pair) {
        const DAW_UI_SLOT *y = &lo->slot[i + s->pair];
        const double dy =
            2.0 * (daw_ui_handle_x(y, daw_ui_slot_value(lo, i + s->pair)) -
                   (y->row + y->h - 1 - row));
        far = sqrt(far * far + dy * dy);
      }
      if (near < 0 || far < best) {
        near = i;
        best = far;
      }
    }
  }
  if (near >= 0) {
    return (DAW_UI_HIT){DAW_UI_HIT_SLOT, lo->slot[near].panel, near};
  }
  for (int i = lo->n_panels - 1; i >= 0; i--) {
    const DAW_UI_PANEL *p = &lo->panel[i];
    for (int v = 0; v < p->n_views; v++) {
      const int vw = p->views[v].w ? p->views[v].w : DAW_UI_SLOT_W,
                vh = p->views[v].h ? p->views[v].h : DAW_UI_SLOT_H;
      if (row >= p->views[v].row && row < p->views[v].row + vh &&
          col >= p->views[v].col && col < p->views[v].col + vw) {
        if (p->views[v].mod) {
          return (DAW_UI_HIT){p->views[v].add ? DAW_UI_HIT_MOD_ADD
                                              : DAW_UI_HIT_MODULATOR,
                              i, p->views[v].mod - 1};
        }
        return p->views[v].pic >= 0
                   ? (DAW_UI_HIT){DAW_UI_HIT_PICTURE, i, p->views[v].pic}
                   : (DAW_UI_HIT){DAW_UI_HIT_SOURCE, i, p->views[v].v};
      }
    }
  }
  /* the innermost: later panels sit inside earlier racks */
  for (int i = lo->n_panels - 1; i >= 0; i--) {
    const DAW_UI_PANEL *p = &lo->panel[i];
    if (!inside(p, row, col)) {
      continue;
    }
    if (!p->dev) {
      return (DAW_UI_HIT){DAW_UI_HIT_PANEL, i, -1};
    }
    const int rack = p->dev->type->role == DAW_ROLE_RACK && !p->folded;
    if (rack && col < p->col + DAW_UI_STRIP_W) {
      /* its strip: the icons in its second column, its name the title */
      static const DAW_UI_HIT_KIND STRIP[] = {
          [DAW_UI_STRIP_POWER] = DAW_UI_HIT_POWER,
          [DAW_UI_STRIP_FOLD] = DAW_UI_HIT_FOLD,
          [DAW_UI_STRIP_LIST] = DAW_UI_HIT_RACK_LIST,
          [DAW_UI_STRIP_KNOBS] = DAW_UI_HIT_RACK_KNOBS};
      const int k = row - p->row;
      return (DAW_UI_HIT){col == p->col + 1 && k < DAW_UI_STRIP_NAME
                              ? STRIP[k]
                              : DAW_UI_HIT_TITLE,
                          i, -1};
    }
    if (rack && p->plus_col >= 0 && col >= p->plus_col &&
        col < p->plus_col + DAW_UI_PLUS_W) {
      return (DAW_UI_HIT){DAW_UI_HIT_PLUS, i, -1};
    }
    if (rack && (!p->own_w || col >= p->own_col + p->own_w)) {
      return (DAW_UI_HIT){DAW_UI_HIT_PANEL, i, -1}; /* past its own part */
    }
    if (rack && col < p->own_col) {
      return (DAW_UI_HIT){DAW_UI_HIT_PANEL, i, -1};
    }
    if (!rack && row == p->row && col >= p->col &&
        col < p->col + DAW_UI_HANDLE_X) {
      return (DAW_UI_HIT){DAW_UI_HIT_POWER, i, -1};
    }
    if (row == p->row || p->folded) {
      return (DAW_UI_HIT){DAW_UI_HIT_TITLE, i, -1};
    }
    for (int g = 0; g < p->n_groups; g++) {
      const int at = col - p->groups[g].col;
      if (at >= 0 && at < p->groups[g].w &&
          (row == p->row + p->h - 1 || (p->groups[g].folded && row > p->row))) {
        return (DAW_UI_HIT){DAW_UI_HIT_GROUP, i, (int)p->groups[g].group};
      }
    }
    int k = row - p->row - 1, x = col - p->own_col - 1;
    if (p->pad_rows && k >= 0 && k < p->pad_rows * DAW_UI_PAD_H && x >= 0 &&
        x < DAW_UI_PADS_X * DAW_UI_PAD_W) {
      return (DAW_UI_HIT){
          DAW_UI_HIT_PAD, i,
          daw_ui_pad_note(p, x / DAW_UI_PAD_W, k / DAW_UI_PAD_H)};
    }
    const int r = k - p->pad_rows * DAW_UI_PAD_H;
    if (p->pad_rows && r >= 0 && r < (int)p->dev->n_returns && x >= 0 &&
        x < DAW_UI_PADS_X * DAW_UI_PAD_W) {
      const int pre = x >= DAW_UI_PADS_X * DAW_UI_PAD_W - 6; /* "Pst" */
      return (DAW_UI_HIT){pre ? DAW_UI_HIT_RETURN_PRE : DAW_UI_HIT_RETURN, i,
                          r};
    }
    if (rack && p->list && !p->pad_rows && k >= 0 &&
        k < (int)p->dev->n_chains && x >= 0 && x < DAW_UI_LIST_W) {
      DAW_UI_HIT_KIND kind = x == DAW_UI_LIST_W - 4   ? DAW_UI_HIT_MUTE
                             : x == DAW_UI_LIST_W - 2 ? DAW_UI_HIT_SOLO
                                                      : DAW_UI_HIT_CHAIN;
      return (DAW_UI_HIT){kind, i, k};
    }
    return (DAW_UI_HIT){DAW_UI_HIT_PANEL, i, -1};
  }
  return hit;
}

static int discrete(const DAW_PARAM_INFO *p) {
  return p->scale == DAW_SCALE_INT || p->scale == DAW_SCALE_TOGGLE ||
         p->scale == DAW_SCALE_LIST;
}

float daw_ui_drag(const DAW_PARAM_INFO *p, double norm0, int dy, int range,
                  int fine) {
  double span = (double)(range > 0 ? range : 1) * (fine ? 10.0 : 1.0);
  return daw_param_from_norm(p, norm0 - dy / span);
}

float daw_ui_step(const DAW_PARAM_INFO *p, float value, int dir, int fine) {
  if (discrete(p)) {
    return daw_param_clamp(p, daw_param_clamp(p, value) + (float)dir);
  }
  double n = daw_param_to_norm(p, value) + dir * (fine ? 0.001 : 0.01);
  return daw_param_from_norm(p, n);
}

void daw_ui_bar(char *buf, size_t cap, double norm, int cols) {
  static const char *const EIGHTHS[] = {" ", "▏", "▎", "▍", "▌",
                                        "▋", "▊", "▉", "█"};
  norm = norm < 0.0 ? 0.0 : (norm > 1.0 ? 1.0 : norm);
  int eighths = (int)lround(norm * cols * 8);
  size_t at = 0;
  for (int i = 0; i < cols; i++) {
    int e = eighths - i * 8;
    const char *g = EIGHTHS[e < 0 ? 0 : (e > 8 ? 8 : e)];
    size_t n = strlen(g);
    if (at + n + 1 > cap) {
      break;
    }
    memcpy(buf + at, g, n);
    at += n;
  }
  if (cap) {
    buf[at] = '\0';
  }
}

int daw_ui_pad_chain(const DAW_DEVICE *rack, int note) {
  for (size_t k = 0; k < rack->n_chains; k++) {
    if (rack->chains[k]->key_lo == note && rack->chains[k]->key_hi == note) {
      return (int)k;
    }
  }
  return -1;
}

int daw_ui_pad_note(const DAW_UI_PANEL *p, int gx, int gy) {
  return p->pad_lo + (p->pad_rows - 1 - gy) * DAW_UI_PADS_X + gx;
}

/* --- editing ------------------------------------------------------------ */

int daw_ui_effects(const DAW_DEVICE_TYPE **out, int cap) {
  int n = 0;
  for (size_t i = 0; daw_device_type_at(i) && n < cap; i++) {
    const DAW_DEVICE_TYPE *t = daw_device_type_at(i);
    /* not a placeholder: those only come in with a project (d3e) */
    if ((t->role == DAW_ROLE_EFFECT && strcmp(t->id, "daw.missing") != 0) ||
        strcmp(t->id, DAW_EFFECT_RACK) == 0) {
      out[n++] = t;
    }
  }
  return n;
}

int daw_ui_instruments(const DAW_DEVICE_TYPE **out, int cap) {
  static const char *const IDS[] = {"daw.synth",         "daw.fm",
                                    "daw.granular",      "daw.external",
                                    DAW_INSTRUMENT_RACK, DAW_DRUM_RACK};
  int n = 0;
  for (size_t i = 0; i < sizeof IDS / sizeof *IDS && n < cap; i++) {
    const DAW_DEVICE_TYPE *t = daw_device_type(IDS[i]);
    if (t) {
      out[n++] = t;
    }
  }
  return n;
}

int daw_ui_midi_effects(const DAW_DEVICE_TYPE **out, int cap) {
  int n = 0;
  for (size_t i = 0; daw_device_type_at(i) && n < cap; i++) {
    if (daw_device_type_at(i)->role == DAW_ROLE_MIDI) {
      out[n++] = daw_device_type_at(i);
    }
  }
  if (n < cap) {
    out[n++] = daw_device_type(DAW_MIDI_RACK);
  }
  return n;
}

size_t daw_ui_midi_end(const DAW_CHAIN *c) {
  size_t i = 0;
  while (i < c->n_devices && daw_type_midi(c->devices[i]->type)) {
    i++;
  }
  return i;
}

int daw_ui_takes_notes(DAW_PROJECT *p, DAW_CHAIN *c) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    if (&p->tracks[i]->chain == c) {
      return p->tracks[i]->kind == DAW_TRACK_MIDI;
    }
  }
  size_t k;
  const DAW_DEVICE *rack = daw_project_chain_rack(p, &c->mixer, &k);
  return rack && k < rack->n_chains && strcmp(rack->type->id, DAW_EFFECT_RACK);
}

int daw_ui_midi_chain(DAW_PROJECT *p, DAW_CHAIN *c) {
  size_t k;
  const DAW_DEVICE *rack = daw_project_chain_rack(p, &c->mixer, &k);
  return rack && !strcmp(rack->type->id, DAW_MIDI_RACK);
}

int daw_ui_has_instrument(const DAW_CHAIN *c) {
  const size_t at = daw_ui_midi_end(c);
  if (at >= c->n_devices) {
    return 0;
  }
  const DAW_DEVICE_TYPE *t = c->devices[at]->type;
  return t->role == DAW_ROLE_INSTRUMENT ||
         !strcmp(t->id, DAW_INSTRUMENT_RACK) || !strcmp(t->id, DAW_DRUM_RACK);
}

DAW_ROUTE *daw_ui_route(DAW_DEVICE *d, uint32_t *bus) {
  uint32_t n;
  const DAW_BUS_INFO *in = daw_device_inputs(d->type, &n);
  for (uint32_t i = 0; i < n && i < DAW_MAX_BUSES; i++) {
    if (in[i].type == DAW_BUS_AUX) {
      if (bus) {
        *bus = i;
      }
      return &d->input[i];
    }
  }
  return NULL;
}

const DAW_TRACK *daw_ui_track_by_id(const DAW_PROJECT *p, uint32_t id) {
  for (size_t i = 0; id && i < p->n_tracks; i++) {
    if (p->tracks[i]->id == id) {
      return p->tracks[i];
    }
  }
  return NULL;
}

uint32_t daw_ui_route_next(const DAW_PROJECT *p, uint32_t from, int own) {
  size_t i = 0;
  if (from) {
    for (; i < p->n_tracks && p->tracks[i]->id != from; i++) {
    }
    i++; /* past it (or past the end: none) */
  }
  for (; i < p->n_tracks; i++) {
    if ((int)i != own && p->tracks[i]->kind != DAW_TRACK_RETURN) {
      return p->tracks[i]->id;
    }
  }
  return 0;
}
