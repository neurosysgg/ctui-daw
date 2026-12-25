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

/* a handle of one of `device`'s pictures (drawn there, not a knob) */
static int handle(const DAW_DEVICE *device, uint32_t i) {
  for (uint32_t k = 0; k < device->type->n_pictures; k++) {
    const DAW_PICTURE *picture = &device->type->pictures[k];
    for (uint32_t j = 0; picture->handles && j < picture->n_handles; j++) {
      if (picture->handles[j] == i) {
        return 1;
      }
    }
  }

  return 0;
}

/* on the panel as a knob: not hidden, not an editor's, not a matrix's
 * row, not a picture's handle, not in a group its parameters leave
 * unused, nor a band's not selected */
static int knob(const DAW_DEVICE *device, uint32_t i) {
  const DAW_MOD_MATRIX *matrix = device->type->matrix;
  const uint32_t group = device->type->params[i].group;

  if ((device->type->unused && group < 32 &&
       (device->type->unused(device->params) & (1u << group))) ||
      daw_ui_bands_hidden(device, group)) {
    return 0;
  }

  if (device->type->role == DAW_ROLE_RACK && daw_rack_split_param(i)) {
    /* an effect rack's split points: those between its bands (d10d) */
    return daw_rack_banded(device->split) &&
           i - DAW_RACK_SPLIT(0) + 1 < daw_rack_parts(device);
  }

  if (device->type->role == DAW_ROLE_RACK && daw_rack_mod_of(i) >= 0) {
    return daw_ui_rack_mod_knob(device, i); /* a modulator in use's (d13b) */
  }

  return !(device->type->params[i].flags &
           (DAW_PARAM_HIDDEN | DAW_PARAM_EDITOR)) &&
         !(matrix && device->type->params[i].group == matrix->group) &&
         !handle(device, i);
}

int daw_ui_knobbable(const DAW_DEVICE *device, uint32_t i) {
  return i < device->type->n_params && !(device->type->params[i].flags &
                                         (DAW_PARAM_HIDDEN | DAW_PARAM_EDITOR));
}

int daw_ui_plugin_knobs(const DAW_DEVICE *device, uint32_t *out, int cap) {
  int count = 0;
  if (device->configured) {
    for (size_t k = 0; k < device->n_shown && count < cap; k++) {
      if (daw_ui_knobbable(device, device->shown[k])) {
        out[count++] = device->shown[k];
      }
    }

    return count;
  }

  for (uint32_t i = 0; i < device->type->n_params; i++) {
    count += daw_ui_knobbable(device, i);
  }

  if (count > DAW_UI_CONFIGURE_ALL) {
    return 0;
  }

  count = 0;
  for (uint32_t i = 0; i < device->type->n_params && count < cap; i++) {
    if (daw_ui_knobbable(device, i)) {
      out[count++] = i;
    }
  }

  return count;
}

static int visible(const DAW_DEVICE *device) {
  if (device->type->plugin) {
    uint32_t idx[DAW_UI_SLOTS];
    return daw_ui_plugin_knobs(device, idx, DAW_UI_SLOTS);
  }

  int count = 0;
  for (uint32_t i = 0; i < device->type->n_params; i++) {
    count += knob(device, i);
  }

  return count;
}

/* the picture group g draws (its pictures[] index), -1 none */
static int picture_of(const DAW_DEVICE *device, uint32_t g) {
  for (uint32_t k = 0; k < device->type->n_pictures; k++) {
    if (device->type->pictures[k].group == g) {
      return (int)k;
    }
  }

  return -1;
}

/* the matrix source group g stands for (its sources[] index), -1 none */
static int source_of(const DAW_DEVICE *device, uint32_t g) {
  const DAW_MOD_MATRIX *matrix = device->type->matrix;
  for (uint32_t value = 0; matrix && value < matrix->n_sources; value++) {
    if (matrix->sources[value].group == g) {
      return (int)value;
    }
  }

  return -1;
}

static int title_w(const DAW_DEVICE *device) {
  /* "┌● Name ┐": the frame, the switch, the name with a space each side */
  char buf[300];
  int w = (int)strlen(daw_device_title(device, buf, sizeof buf)) + 6;

  if (device->type->sends_midi) {
    /* a MIDI Out's port on its bottom edge, "└ → TD-3 MIDI 1 ┘" (the
     * port's name past its device's, as the driver shows it), at most 30 */
    const char *colon = device->port ? strchr(device->port, ':') : NULL;
    const char *port = device->port
                           ? (colon && colon[1] ? colon + 1 : device->port)
                           : "No port";
    const int pw = (int)strlen(port) + 6;

    w = pw > w ? (pw < 30 ? pw : 30) : w;
    if (device->type->takes_audio) {
      w = w < 30 ? 30 : w; /* and its input after it (m4c), cut there */
    }
  }

  return w;
}

/* a matrix's table from (row, col), rows of knob rows high: its rows
 * shown, a line each under the heading, as many columns as they take
 * (named as a group); the cells across it takes */
static int table(DAW_UI_LAYOUT *layout, int panel, const DAW_DEVICE *device,
                 int row, int col, int rows) {
  DAW_UI_PANEL *ui_panel = &layout->panel[panel];
  const uint32_t group = device->type->matrix->group;

  if (group < 32 && (device->folded_groups & (1u << group))) {
    if (ui_panel->n_groups < DAW_UI_GROUPS) {
      ui_panel->groups[ui_panel->n_groups].group = group;
      ui_panel->groups[ui_panel->n_groups].col = col;
      ui_panel->groups[ui_panel->n_groups].folded = 1;
      ui_panel->groups[ui_panel->n_groups++].w = DAW_UI_FOLD_W;
    }

    return DAW_UI_FOLD_W;
  }

  int shown[32];
  const int count = daw_ui_mod_shown(device, shown, 32);
  const int fit = rows * DAW_UI_SLOT_H - 1 > 0 ? rows * DAW_UI_SLOT_H - 1 : 1;
  const int cols = count ? (count + fit - 1) / fit : 1;

  ui_panel->mod_row = row;
  ui_panel->mod_col = col;
  ui_panel->mod_cols = cols;

  for (int j = 0; j < count && layout->n_slots + 3 <= DAW_UI_SLOTS; j++) {
    static const int X[] = {DAW_UI_MOD_SRC_X, DAW_UI_MOD_DST_X,
                            DAW_UI_MOD_AMT_X};
    static const int W[] = {DAW_UI_MOD_SRC_W, DAW_UI_MOD_DST_W,
                            DAW_UI_MOD_AMT_W};
    const uint32_t b = daw_ui_mod_src(device, shown[j]);

    for (int k = 0; k < 3; k++) {
      DAW_UI_SLOT *slot = &layout->slot[layout->n_slots++];
      *slot = (DAW_UI_SLOT){.panel = panel,
                            .param = b + (uint32_t)k,
                            .row = row + 1 + j % fit,
                            .col = col + (j / fit) * DAW_UI_MOD_W + X[k],
                            .h = 1,
                            .kind = (DAW_UI_SLOT_KIND)(DAW_UI_SLOT_MOD_SRC + k),
                            .w = W[k],
                            .row_of = shown[j]};
    }
  }

  if (ui_panel->n_groups < DAW_UI_GROUPS) {
    ui_panel->groups[ui_panel->n_groups].group = device->type->matrix->group;
    ui_panel->groups[ui_panel->n_groups].col = col;
    ui_panel->groups[ui_panel->n_groups++].w = cols * DAW_UI_MOD_W;
  }

  return cols * DAW_UI_MOD_W;
}

/* a handle's slot on a track w columns from col, rows h from row: the
 * plain values at its ends, by their logs or not */
static void track(DAW_UI_LAYOUT *layout, int panel, uint32_t param, int row,
                  int col, int w, int h, float lo_v, float hi_v, int log) {
  if (param == DAW_UI_BANDS_NONE || layout->n_slots >= DAW_UI_SLOTS) {
    return;
  }

  DAW_UI_SLOT *slot = &layout->slot[layout->n_slots++];
  *slot = (DAW_UI_SLOT){.panel = panel,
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
 * (row, col): a slot each of those shown (`device`'s bands), on the track its
 * kind puts it on, in the picture's order -- the splits (the crossover's,
 * by log), low first; then a band's two, the high band's first */
static void curve_handles(DAW_UI_LAYOUT *layout, int panel,
                          const DAW_DEVICE *device, const DAW_UI_CURVE *curve,
                          int row, int col, int w, int h);

static void handles(DAW_UI_LAYOUT *layout, int panel, const DAW_DEVICE *device,
                    const DAW_PICTURE *picture, int row, int col, int w,
                    int h) {
  DAW_UI_CURVE curve;
  if (daw_ui_curve(device, picture, &curve)) {
    curve_handles(layout, panel, device, &curve, row, col, w, h);
    return;
  }

  DAW_UI_FBANK fbank;
  if (daw_ui_fbank(device, picture, &fbank)) {
    /* a vocoder's: its low and high across the plot, its gate up it */
    DAW_UI_FBANK_GEO fbank_geo;
    daw_ui_fbank_geo(w, h, &fbank_geo);

    const int r = row + fbank_geo.plot_row;
    const int x = col + fbank_geo.plot_col;

    track(layout, panel, fbank.low, r, x, fbank_geo.plot_w, fbank_geo.plot_h,
          DAW_UI_FBANK_LO_HZ, DAW_UI_FBANK_HI_HZ, 1);
    track(layout, panel, fbank.high, r, x, fbank_geo.plot_w, fbank_geo.plot_h,
          DAW_UI_FBANK_LO_HZ, DAW_UI_FBANK_HI_HZ, 1);
    track(layout, panel, fbank.gate, r, x, fbank_geo.plot_w, fbank_geo.plot_h,
          DAW_UI_FBANK_LO_DB, DAW_UI_FBANK_HI_DB, 0);
    layout->slot[layout->n_slots - 1].axis = 1;

    return;
  }

  DAW_UI_RESPONSE response;
  if (daw_ui_response(device, picture, &response)) {
    /* a response's: its filter's frequencies across their row, its
     * shelves' nodes on the plot (frequency across, gain up: a pair) */
    DAW_UI_RESPONSE_GEO response_geo;
    daw_ui_response_geo(w, h, &response_geo);

    const int x = col + response_geo.plot_col;
    for (int j = 0; j < (response.bank ? DAW_UI_RESPONSE_FORMANTS : 1); j++) {
      track(layout, panel, response.bank ? response.formant[j] : response.comb,
            row + response_geo.strip, x, response_geo.plot_w, 1,
            DAW_UI_RESPONSE_LO_HZ, DAW_UI_RESPONSE_HI_HZ, 1);
    }

    for (int j = 0; j < 2 && layout->n_slots + 2 <= DAW_UI_SLOTS; j++) {
      track(layout, panel, response.freq[j], row + response_geo.plot_row, x,
            response_geo.plot_w, response_geo.plot_h, DAW_UI_RESPONSE_LO_HZ,
            DAW_UI_RESPONSE_HI_HZ, 1);
      layout->slot[layout->n_slots - 1].node = 1;
      layout->slot[layout->n_slots - 1].pair = 1;
      track(layout, panel, response.gain[j], row + response_geo.plot_row, x,
            response_geo.plot_w, response_geo.plot_h, -DAW_UI_RESPONSE_DB,
            DAW_UI_RESPONSE_DB, 0);
      layout->slot[layout->n_slots - 1].node = 1;
      layout->slot[layout->n_slots - 1].axis = 1;
      layout->slot[layout->n_slots - 1].pair = -1;
    }

    return;
  }

  DAW_UI_WIDTHS widths;
  if (daw_ui_widths(device, picture, &widths)) {
    /* a stereo imager's: its splits across their row (by log), each
     * band's width up its own stretch */
    DAW_UI_WIDTHS_GEO widths_geo;
    daw_ui_widths_geo(w, h, &widths_geo);

    const int x = col + widths_geo.plot_col;
    for (int k = 0; k < widths.n - 1; k++) {
      track(layout, panel, widths.split[k], row + widths_geo.xover, x,
            widths_geo.plot_w, 1, DAW_UI_WIDTHS_LO_HZ, DAW_UI_WIDTHS_HI_HZ, 1);
    }

    for (int band = 0; band < widths.n; band++) {
      int a0;
      int a1;
      daw_ui_widths_band(device, &widths, band, widths_geo.plot_w, &a0, &a1);
      track(layout, panel, widths.width[band], row + widths_geo.plot_row,
            x + a0, a1 - a0 + 1, widths_geo.plot_h, -100.0f, 100.0f, 0);
      layout->slot[layout->n_slots - 1].axis = 1;
    }

    return;
  }

  DAW_UI_DECAY decay;
  if (daw_ui_decay(device, picture, &decay)) {
    /* a reverb's: its predelay across the upper half (ms), its decay
     * across the lower (s), both by log on the picture's time */
    DAW_UI_DECAY_GEO decay_geo;
    daw_ui_decay_geo(w, h, &decay_geo);

    const int r = row + decay_geo.plot_row;
    const int x = col + decay_geo.plot_col;

    track(layout, panel, decay.predelay, r, x, decay_geo.plot_w,
          decay_geo.lane_h, DAW_UI_DECAY_LO_MS, DAW_UI_DECAY_HI_MS, 1);
    track(layout, panel, decay.decay, r + decay_geo.lane_h, x, decay_geo.plot_w,
          decay_geo.plot_h - decay_geo.lane_h, DAW_UI_DECAY_LO_MS / 1000.0f,
          DAW_UI_DECAY_HI_MS / 1000.0f, 1);
    return;
  }

  DAW_UI_TAPS taps;
  if (daw_ui_taps(device, picture, &taps)) {
    /* a delay's: its times across their halves (one over both while
     * linked, none while synced), its feedback up the plot */
    DAW_UI_TAPS_GEO taps_geo;
    daw_ui_taps_geo(w, h, &taps_geo);

    const int r = row + taps_geo.plot_row;
    const int x = col + taps_geo.plot_col;

    if (!taps.synced) {
      track(layout, panel, taps.left, r, x, taps_geo.plot_w,
            taps.linked ? taps_geo.plot_h : taps_geo.lane_h,
            device->type->params[taps.left].min, DAW_UI_TAPS_SPAN_MS, 0);
      if (!taps.linked) {
        track(layout, panel, taps.right, r + taps_geo.lane_h, x,
              taps_geo.plot_w, taps_geo.plot_h - taps_geo.lane_h,
              device->type->params[taps.right].min, DAW_UI_TAPS_SPAN_MS, 0);
      }
    }

    track(layout, panel, taps.feedback, r, x, taps_geo.plot_w, taps_geo.plot_h,
          0.0f, taps.fb_max, 0);
    layout->slot[layout->n_slots - 1].axis = 1;
    return;
  }

  DAW_UI_ONSET onset;
  if (daw_ui_onset(device, picture, &onset)) {
    /* a transient shaper's: its attack, pump and sustain up the shape,
     * each over its stretch (the pump's down as it deepens) */
    DAW_UI_ONSET_GEO onset_geo;
    daw_ui_onset_geo(w, h, &onset_geo);

    const int r = row + onset_geo.shape_row;
    const int x = col + onset_geo.col;
    const uint32_t param[3] = {onset.attack, onset.pump, onset.sustain};
    const int from[3] = {0, onset_geo.pump_col, onset_geo.sustain_col};
    const int to[3] = {onset_geo.pump_col, onset_geo.sustain_col, onset_geo.w};

    for (int j = 0; j < 3; j++) {
      const DAW_PARAM_INFO *info = &device->type->params[param[j]];
      track(layout, panel, param[j], r, x + from[j], to[j] - from[j],
            onset_geo.shape_h, j == 1 ? info->max : info->min,
            j == 1 ? info->min : info->max, 0);
      layout->slot[layout->n_slots - 1].axis = 1;
    }

    return;
  }

  DAW_UI_LEVELS levels;
  if (daw_ui_levels(device, picture, &levels)) {
    /* a gain tool's: its gain and balance, each across a track */
    DAW_UI_LEVELS_GEO levels_geo;
    daw_ui_levels_geo(w, h, &levels_geo);

    if (levels_geo.gain >= 0) {
      track(layout, panel, levels.gain, row + levels_geo.gain,
            col + levels_geo.col, levels_geo.w, 1, levels.gain_lo,
            levels.gain_hi, 0);
    }

    if (levels_geo.balance >= 0) {
      track(layout, panel, levels.balance, row + levels_geo.balance,
            col + levels_geo.col, levels_geo.w, 1, -1.0f, 1.0f, 0);
    }

    return;
  }

  DAW_UI_SHAPER shaper;
  if (daw_ui_shaper(device, picture, &shaper)) {
    /* a saturator's: its drive up the plot, its bias across it */
    DAW_UI_SHAPER_GEO shaper_geo;
    daw_ui_shaper_geo(w, h, &shaper_geo);

    const int r = row + shaper_geo.plot_row;
    const int x = col + shaper_geo.plot_col;

    track(layout, panel, shaper.drive, r, x, shaper_geo.plot_w,
          shaper_geo.plot_h, DAW_UI_SHAPER_LO_DB, DAW_UI_SHAPER_HI_DB, 0);
    layout->slot[layout->n_slots - 1].axis = 1;
    track(layout, panel, shaper.bias, r, x, shaper_geo.plot_w,
          shaper_geo.plot_h, -1.0f, 1.0f, 0);

    return;
  }

  DAW_UI_BARS bars;
  if (daw_ui_bars(device, picture, &bars)) {
    /* a graphic EQ's: its shown curve's bands, each up its column */
    DAW_UI_BARS_GEO bars_geo;
    daw_ui_bars_geo(w, h, bars.n, &bars_geo);

    for (int k = 0; k < bars.n; k++) {
      track(layout, panel, bars.param[k], row + bars_geo.plot_row,
            col + bars_geo.plot_col + daw_ui_bars_col(&bars_geo, bars.n, k), 1,
            bars_geo.plot_h, -bars.range, bars.range, 0);
      layout->slot[layout->n_slots - 1].axis = 1;
      layout->slot[layout->n_slots - 1].draw = 1;
    }

    return;
  }

  DAW_UI_TRANSFER transfer;
  if (daw_ui_transfer(device, picture, &transfer)) {
    /* a transfer curve's: its thresholds across the plot, a ceiling up */
    DAW_UI_TRANSFER_GEO transfer_geo;
    daw_ui_transfer_geo(w, h, &transfer_geo);

    for (int k = 0; k < transfer.n; k++) {
      track(layout, panel, transfer.param[k], row + transfer_geo.plot_row,
            col + transfer_geo.plot_col, transfer_geo.plot_w,
            transfer_geo.plot_h, transfer.lo_db, DAW_UI_TRANSFER_HI_DB, 0);
      layout->slot[layout->n_slots - 1].axis =
          transfer.kind[k] == DAW_UI_TRANSFER_CEILING;
    }

    return;
  }

  DAW_UI_BANDS bands;
  if (!daw_ui_bands(device, picture, &bands)) {
    return;
  }

  DAW_UI_BANDS_GEO bands_geo;
  daw_ui_bands_geo(bands.n, w, h, &bands_geo);

  const int x = col + bands_geo.track_col;
  for (int k = 0; k < bands.n - 1; k++) {
    track(layout, panel, bands.split[k], row + bands_geo.xover, x,
          bands_geo.track_w, 1 + bands_geo.labels, DAW_UI_BANDS_LO_HZ,
          DAW_UI_BANDS_HI_HZ, 1);
  }

  for (int band = bands.n - 1; band >= 0; band--) {
    const int r = row + bands_geo.band[band];
    const uint32_t second = bands.below[band] != DAW_UI_BANDS_NONE
                                ? bands.below[band]
                                : bands.lim[band];

    track(layout, panel, bands.above[band], r, x, bands_geo.track_w,
          bands_geo.lines, DAW_UI_BANDS_LO_DB, DAW_UI_BANDS_HI_DB, 0);
    track(layout, panel, second, r, x, bands_geo.track_w, bands_geo.lines,
          DAW_UI_BANDS_LO_DB, DAW_UI_BANDS_HI_DB, 0);
  }
}

/* an EQ's curve's: each band's node, its frequency across the plot (by
 * log) and its gain up it -- a pair, the frequency's first; a band whose
 * shape has no gain its frequency's alone */
static void curve_handles(DAW_UI_LAYOUT *layout, int panel,
                          const DAW_DEVICE *device, const DAW_UI_CURVE *curve,
                          int row, int col, int w, int h) {
  DAW_UI_CURVE_GEO curve_geo;
  daw_ui_curve_geo(w, h, &curve_geo);

  const int r = row + curve_geo.plot_row;
  const int x = col + curve_geo.plot_col;

  for (int b = 0; b < curve->n && layout->n_slots + 2 <= DAW_UI_SLOTS; b++) {
    track(layout, panel, curve->freq[b], r, x, curve_geo.plot_w,
          curve_geo.plot_h, DAW_UI_CURVE_LO_HZ, DAW_UI_CURVE_HI_HZ, 1);
    layout->slot[layout->n_slots - 1].node = 1;

    if (!daw_ui_curve_has_gain(device, curve, b)) {
      continue;
    }

    track(layout, panel, curve->gain[b], r, x, curve_geo.plot_w,
          curve_geo.plot_h, -DAW_UI_CURVE_DB, DAW_UI_CURVE_DB, 0);
    layout->slot[layout->n_slots - 1].node = 1;
    layout->slot[layout->n_slots - 1].axis = 1;
    layout->slot[layout->n_slots - 1].pair = -1;
    layout->slot[layout->n_slots - 2].pair = 1;
  }
}

double daw_ui_handle_x(const DAW_UI_SLOT *slot, float value) {
  double t;
  if (slot->log) {
    t = value > 0.0f && slot->lo > 0.0f
            ? log((double)value / slot->lo) / log((double)slot->hi / slot->lo)
            : 0.0;
  }

  else {
    t = ((double)value - slot->lo) / ((double)slot->hi - slot->lo);
  }

  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * ((slot->axis ? slot->h : daw_ui_slot_w(slot)) - 1);
}

float daw_ui_handle_value(const DAW_UI_SLOT *slot, double x) {
  const int w = slot->axis ? slot->h : daw_ui_slot_w(slot);
  double t = w > 1 ? x / (w - 1) : 0.0;

  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return slot->log ? (float)(slot->lo * pow((double)slot->hi / slot->lo, t))
                   : (float)(slot->lo + t * ((double)slot->hi - slot->lo));
}

/* the knob slots of `device`'s own parameters from (row, col) in rows rows, as
 * many columns as they take, each group from a column of its own (named
 * in the panel's groups) -- a matrix's source group with its view first,
 * a matrix's table after them all; the cells across they take */
static int slots(DAW_UI_LAYOUT *layout, int panel, const DAW_DEVICE *device,
                 int row, int col, int rows) {
  DAW_UI_PANEL *ui_panel = &layout->panel[panel];
  if (device->type->plugin) {
    /* a plugin's: its knobs in the order picked, no sections; room for
     * the hint while there are none */
    uint32_t knobs[DAW_UI_SLOTS];
    const int count = daw_ui_plugin_knobs(device, knobs, DAW_UI_SLOTS);

    for (int k = 0; k < count && layout->n_slots < DAW_UI_SLOTS; k++) {
      DAW_UI_SLOT *slot = &layout->slot[layout->n_slots++];
      *slot = (DAW_UI_SLOT){.panel = panel};
      slot->param = knobs[k];
      slot->row = row + (k % rows) * DAW_UI_SLOT_H;
      slot->col = col + (k / rows) * DAW_UI_SLOT_W;
      slot->h = DAW_UI_SLOT_H;
    }

    const int cols = count ? (count + rows - 1) / rows : 3;
    return cols * DAW_UI_SLOT_W;
  }

  const int named = device->type->groups && device->type->n_groups;
  /* x: the cells the groups before the current one take; gw its width,
   * gi its entry (-1: no room for it); `count` its slots so far (a view counts
   * as one) */
  int x = 0;
  int gw = 0;
  int gi = -1;
  int count = 0;
  int fold = 0;
  int started = 0;
  int wide = 0;
  uint32_t group = 0;
  /* a picture naming its bands' groups: its own group's first (an EQ's
   * curve before its bands, though their parameters come first) */
  const uint32_t n_params = device->type->n_params;
  int lead = -1;

  for (uint32_t p2 = 0; named && p2 < device->type->n_pictures; p2++) {
    lead = device->type->pictures[p2].n_band_groups
               ? (int)device->type->pictures[p2].group
               : lead;
  }

  /* the order the knobs go in: a group's parameters together, at its
   * first's place (one appended to a group after another's joins it; the
   * leading group's first) */
  enum { ORDER_MAX = 2048 }; /* (a rack's 919: past it, as they come) */
  static uint32_t order[ORDER_MAX];
  const int direct = !named || n_params > ORDER_MAX;
  uint32_t n_order = direct ? n_params : 0;
  uint64_t seen = 0;

  for (int pass = lead >= 0 ? 0 : 1; !direct && pass < 2; pass++) {
    for (uint32_t i = 0; i < n_params; i++) {
      const uint32_t g = device->type->params[i].group;
      if (g >= 64 || (seen >> g & 1u) || (pass == 0) != (g == (uint32_t)lead)) {
        continue;
      }

      seen |= (uint64_t)1 << g;
      for (uint32_t j = i; j < n_params; j++) {
        if (device->type->params[j].group == g) {
          order[n_order++] = j;
        }
      }
    }
  }

  for (uint32_t i = 0; !direct && i < n_params; i++) {
    /* (groups past 64) */
    if (device->type->params[i].group >= 64) {
      order[n_order++] = i;
    }
  }

  for (uint32_t step = 0; step < n_order; step++) {
    const uint32_t i = direct ? step : order[step];
    const DAW_PARAM_INFO *info = &device->type->params[i];

    if (!knob(device, i)) {
      continue;
    }

    if (named && (!started || info->group != group)) {
      x += started ? gw + DAW_UI_GROUP_GAP : 0;
      count = 0;
      wide = 0;
      started = 1;
      group = info->group;
      gi = ui_panel->n_groups < DAW_UI_GROUPS ? ui_panel->n_groups++ : -1;
      /* (no room to name it: never folded) */
      fold = gi >= 0 && group < 32 && (device->folded_groups & (1u << group));
      gw = fold ? DAW_UI_FOLD_W : DAW_UI_SLOT_W;

      if (gi >= 0) {
        ui_panel->groups[gi].group = group;
        ui_panel->groups[gi].col = col + x;
        ui_panel->groups[gi].folded = fold;
        ui_panel->groups[gi].w = gw;
      }

      const int value = source_of(device, group);
      int pic = value < 0 ? picture_of(device, group) : -1;

      /* a group whose parameters come again after another's: its picture
       * once, at its first */
      for (int j = 0; pic >= 0 && j < ui_panel->n_views; j++) {
        pic = ui_panel->views[j].pic == pic ? -1 : pic;
      }

      /* a rack's modulator's group (1 + its index) starts with its view */
      const int mod = device->type->role == DAW_ROLE_RACK && group >= 1 &&
                              group <= DAW_RACK_MODS
                          ? (int)group
                          : 0;
      if (!fold && (value >= 0 || pic >= 0 || mod) &&
          ui_panel->n_views < DAW_UI_VIEWS) {
        ui_panel->views[ui_panel->n_views].v = value;
        ui_panel->views[ui_panel->n_views].pic = pic;
        ui_panel->views[ui_panel->n_views].mod = mod;
        ui_panel->views[ui_panel->n_views].row = row;
        ui_panel->views[ui_panel->n_views].col = col + x;
        const int cols = pic >= 0 ? device->type->pictures[pic].cols : 0;

        if (cols > 0) {
          /* the panel's height; its knobs after it */
          wide = (cols + rows - 1) * DAW_UI_SLOT_W;
          ui_panel->views[ui_panel->n_views].w = wide;
          ui_panel->views[ui_panel->n_views].h = rows * DAW_UI_SLOT_H;
          handles(layout, panel, device, &device->type->pictures[pic], row,
                  col + x, wide, rows * DAW_UI_SLOT_H);
        }

        else {
          ui_panel->views[ui_panel->n_views].w =
              ui_panel->views[ui_panel->n_views].h = 0;
          count++;
        }

        ui_panel->n_views++;
      }
    }

    if (fold) {
      continue;
    }

    if (layout->n_slots < DAW_UI_SLOTS) {
      DAW_UI_SLOT *slot = &layout->slot[layout->n_slots++];
      *slot = (DAW_UI_SLOT){.panel = panel};
      slot->param = i;
      slot->row = row + (count % rows) * DAW_UI_SLOT_H;
      slot->col = col + x + wide + (count / rows) * DAW_UI_SLOT_W;
      slot->h = DAW_UI_SLOT_H;
    }

    count++;
    gw = wide + (count + rows - 1) / rows * DAW_UI_SLOT_W;

    if (gi >= 0) {
      ui_panel->groups[gi].w = gw;
    }
  }

  int w = x + gw;
  if (device->type->matrix && device->type->matrix->rows) {
    /* (a Duck's has none) */
    w += w ? DAW_UI_GROUP_GAP : 0;
    w += table(layout, panel, device, row, col + w, rows);
  }

  /* a rack with a modulator to spare: the cell adding it (d13b) */
  const int free = daw_ui_rack_mod_free(device);
  if (free >= 0 && ui_panel->n_views < DAW_UI_VIEWS) {
    ui_panel->views[ui_panel->n_views].v = -1;
    ui_panel->views[ui_panel->n_views].pic = -1;
    ui_panel->views[ui_panel->n_views].row = row;
    ui_panel->views[ui_panel->n_views].col = col + w;
    ui_panel->views[ui_panel->n_views].mod = 1 + free;
    ui_panel->views[ui_panel->n_views++].add = 1;
    w += DAW_UI_SLOT_W;
  }

  return w;
}

const char *daw_ui_label(const DAW_PARAM_INFO *info) {
  return info->short_name ? info->short_name : info->name;
}

static int mixer(DAW_UI_LAYOUT *layout, DAW_MIXER *mixer, int row, int col,
                 int depth, int rows, uint32_t sends);

/* the panels of `chain` from (row, col); the columns they take */
static int chain(DAW_UI_LAYOUT *layout, DAW_CHAIN *chain, int row, int col,
                 int depth, int rows, DAW_UI_SHOWN shown, void *user, int *h);

/* one device's panel at (row, col): its width; *h its height */
static int panel(DAW_UI_LAYOUT *layout, DAW_DEVICE *device, int row, int col,
                 int depth, int rows, DAW_UI_SHOWN shown, void *user, int *h) {
  if (layout->n_panels == DAW_UI_PANELS) {
    *h = 0;
    return 0;
  }

  int at = layout->n_panels++;
  DAW_UI_PANEL *panel = &layout->panel[at];

  memset(panel, 0, sizeof *panel);
  panel->dev = device;
  panel->depth = depth;
  panel->row = row;
  panel->col = col;
  panel->chain = -1;
  panel->plus_col = -1;

  if (device->folded) {
    /* its title upright: no knobs, a rack's list and chain not shown */
    panel->folded = 1;
    panel->w = panel->own_w = DAW_UI_FOLD_W;
    panel->own_col = col;
    panel->h = 2 + rows * DAW_UI_SLOT_H;
    *h = panel->h;

    return panel->w;
  }

  int count = visible(device);
  int knob_rows = count < rows ? (count ? count : 1) : rows;

  if (device->type->monitor) {
    /* its picture takes all the height there is */
    knob_rows = rows;
  }

  if (device->type->role != DAW_ROLE_RACK) {
    panel->w = 2 + slots(layout, at, device, row + 1, col + 1, knob_rows);
    panel->w = panel->w < title_w(device) ? title_w(device) : panel->w;
    panel->h = 2 + knob_rows * DAW_UI_SLOT_H;
    panel->own_col = col;
    panel->own_w = panel->w;
    *h = panel->h;

    return panel->w;
  }

  /* a rack: its strip, its own part (the list -- a drum rack's pads --
   * and its knobs) framed if either's shown, the chain shown beside it on
   * the same rows, its bracket */
  int list_rows = (int)device->n_chains > 0 ? (int)device->n_chains : 1;
  int list_w = DAW_UI_LIST_W;

  if (!strcmp(device->type->id, DAW_DRUM_RACK)) {
    int lo_note = 36;
    int hi_note = 36 + 4 * 4 - 1;

    for (size_t k = 0; k < device->n_chains; k++) {
      int note = device->chains[k]->key_lo;
      lo_note = k == 0 || note < lo_note ? note : lo_note;
      hi_note = k == 0 || note > hi_note ? note : hi_note;
    }

    panel->pad_lo = lo_note / DAW_UI_PADS_X * DAW_UI_PADS_X;
    panel->pad_rows = (hi_note - panel->pad_lo) / DAW_UI_PADS_X + 1;
    panel->pad_rows = panel->pad_rows < 4 ? 4 : panel->pad_rows;
    panel->pad_rows =
        panel->pad_rows > DAW_UI_PAD_ROWS ? DAW_UI_PAD_ROWS : panel->pad_rows;
    /* its returns a row each under the pads */
    list_rows = panel->pad_rows * DAW_UI_PAD_H + (int)device->n_returns;
    list_w = DAW_UI_PADS_X * DAW_UI_PAD_W;
  }

  panel->list = daw_ui_rack_list(device);
  panel->knobs = daw_ui_rack_knobs(device);

  if (!panel->list) {
    panel->pad_rows = 0; /* (its pads not drawn: none hit) */
    list_w = 0;
    list_rows = 0;
  }

  int x = col + DAW_UI_STRIP_W + 1;
  int own_h = 0;

  panel->own_col = x;
  panel->own_w = 0;

  if (panel->list || panel->knobs) {
    const int kw = panel->knobs ? slots(layout, at, device, row + 1,
                                        x + 1 + list_w, knob_rows)
                                : 0;
    panel = &layout->panel[at]; /* (the array doesn't move; kept for clarity) */
    panel->own_w = 2 + list_w + kw;
    panel->own_w =
        panel->own_w < title_w(device) - 1 ? title_w(device) - 1 : panel->own_w;
    own_h = panel->knobs ? knob_rows * DAW_UI_SLOT_H : 0;
    own_h = own_h < list_rows ? list_rows : own_h;
    x += panel->own_w + 1;
  }

  int inner_w = 0;
  int inner_h = 0;
  const int n_inner = (int)daw_rack_inner_n(device);

  if (n_inner) {
    /* a chain, or (past them) a drum rack's return */
    int idx = shown ? shown(user, device) : 0;
    idx = idx < 0 ? 0 : (idx >= n_inner ? n_inner - 1 : idx);
    panel->chain = idx;
    panel->shown = daw_rack_inner(device, (size_t)idx);
    inner_w = chain(layout, panel->shown, row, x, depth + 1, rows, shown, user,
                    &inner_h);
    panel = &layout->panel[at];

    if (!panel->shown->n_devices) {
      panel->plus_col = x + inner_w + (inner_w ? 1 : 0);
      inner_w += (inner_w ? 1 : 0) + DAW_UI_PLUS_W;
    }

    if (!strcmp(device->type->id, DAW_DRUM_RACK)) {
      /* the pad's (or return's) mixer after its devices: a pad's sends to
       * the rack's returns */
      const int mcol = x + (inner_w ? inner_w + 1 : 0);
      const uint32_t sends =
          idx < (int)device->n_chains ? (1u << device->n_returns) - 1u : 0;
      const int map_w = mixer(layout, &panel->shown->mixer, row, mcol,
                              depth + 1, rows, sends);
      inner_w = map_w ? mcol + map_w - x : inner_w;
      const int map_h = 2 + rows * DAW_UI_SLOT_H;

      inner_h = inner_h > map_h ? inner_h : map_h;
    }
  }

  panel = &layout->panel[at];
  /* the bracket a column past what's inside */
  panel->w = x + (inner_w ? inner_w + 1 : 0) + 1 - col;
  panel->h = 2 + rows * DAW_UI_SLOT_H;
  panel->h = panel->h < 2 + own_h ? 2 + own_h : panel->h;
  panel->h = panel->h < inner_h ? inner_h : panel->h;
  *h = panel->h;

  return panel->w;
}

/* a knob of a rack's own away from its default, or a macro mapped, or a
 * modulator in use */
static int rack_says(const DAW_DEVICE *device) {
  if (device->n_maps || device->split) {
    return 1;
  }

  for (int k = 0; k < DAW_RACK_MODS; k++) {
    if (daw_ui_rack_mod_kind(device, k) != DAW_MOD_OFF) {
      return 1;
    }
  }

  for (uint32_t i = 0; i < device->type->n_params; i++) {
    if (knob(device, i) && device->params[i] != device->type->params[i].def) {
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

static int chain(DAW_UI_LAYOUT *layout, DAW_CHAIN *chain, int row, int col,
                 int depth, int rows, DAW_UI_SHOWN shown, void *user, int *h) {
  int x = col;
  *h = 0;

  for (size_t i = 0; i < chain->n_devices; i++) {
    int ph;
    int w =
        panel(layout, chain->devices[i], row, x, depth, rows, shown, user, &ph);

    x += w + (i + 1 < chain->n_devices ? 1 : 0);
    *h = ph > *h ? ph : *h;
  }

  return x - col;
}

float daw_ui_gain_db(float gain) { return daw_mixer_gain_db(gain); }

float daw_ui_db_gain(float db) { return daw_mixer_db_gain(db); }

/* a mixer's panel at (row, col): a fader slot as tall as the knobs, the
 * pan's knob beside it, its sends (bit k: send k) after the pan down the
 * knobs' rows, as many columns as they take; its width */
static int mixer(DAW_UI_LAYOUT *layout, DAW_MIXER *mixer, int row, int col,
                 int depth, int rows, uint32_t sends) {
  int send[DAW_SENDS];
  int n_send = 0;

  for (int k = 0; k < DAW_SENDS; k++) {
    if (sends >> k & 1u) {
      send[n_send++] = k;
    }
  }

  const int n_knobs = 1 + n_send;
  if (layout->n_panels == DAW_UI_PANELS ||
      layout->n_slots + 1 + n_knobs > DAW_UI_SLOTS) {
    return 0;
  }

  int at = layout->n_panels++;
  DAW_UI_PANEL *panel = &layout->panel[at];

  memset(panel, 0, sizeof *panel);
  panel->mixer = mixer;
  panel->depth = depth;
  panel->row = row;
  panel->col = col;
  panel->chain = -1;
  panel->plus_col = -1;
  const int cols = (n_knobs + rows - 1) / rows;

  panel->w = panel->own_w = 2 + (1 + cols) * DAW_UI_SLOT_W;
  panel->own_col = col;
  panel->h = 2 + rows * DAW_UI_SLOT_H;
  DAW_UI_SLOT *slot = &layout->slot[layout->n_slots++];

  *slot = (DAW_UI_SLOT){.panel = at,
                        .param = DAW_UI_MIXER_VOLUME,
                        .row = row + 1,
                        .col = col + 1,
                        .h = rows * DAW_UI_SLOT_H};
  for (int j = 0; j < n_knobs; j++) {
    DAW_UI_SLOT *ui_slot = &layout->slot[layout->n_slots++];
    *ui_slot = (DAW_UI_SLOT){.panel = at};
    ui_slot->param =
        j == 0 ? DAW_UI_MIXER_PAN : (uint32_t)(DAW_UI_MIXER_SEND + send[j - 1]);
    ui_slot->row = row + 1 + (j % rows) * DAW_UI_SLOT_H;
    ui_slot->col = col + 1 + (1 + j / rows) * DAW_UI_SLOT_W;
    ui_slot->h = DAW_UI_SLOT_H;
  }

  return panel->w;
}

void daw_ui_layout(DAW_UI_LAYOUT *layout, DAW_CHAIN *the_chain, int knob_rows,
                   DAW_UI_SHOWN shown, void *user, int with_mixer,
                   uint32_t sends) {
  layout->n_panels = layout->n_slots = 0;
  knob_rows = knob_rows < 1 ? 1 : knob_rows;
  layout->w =
      chain(layout, the_chain, 0, 0, 0, knob_rows, shown, user, &layout->h);
  layout->plus_col = -1;

  if (with_mixer) {
    layout->plus_col = layout->w ? layout->w + 1 : 0;
    int col = layout->plus_col + DAW_UI_PLUS_W + 1;

    mixer(layout, &the_chain->mixer, 0, col, 0, knob_rows, sends);
    layout->w = col + layout->panel[layout->n_panels - 1].w;
    layout->h = layout->h > layout->panel[layout->n_panels - 1].h
                    ? layout->h
                    : layout->panel[layout->n_panels - 1].h;
  }
}

const DAW_PARAM_INFO *daw_ui_slot_info(const DAW_UI_LAYOUT *layout, int i) {
  const DAW_UI_SLOT *slot = &layout->slot[i];
  const DAW_UI_PANEL *panel = &layout->panel[slot->panel];
  return panel->dev ? &panel->dev->type->params[slot->param]
         : slot->param >= DAW_UI_MIXER_SEND ? &daw_ui_send_param
                                            : &daw_ui_mixer_params[slot->param];
}

float daw_ui_slot_value(const DAW_UI_LAYOUT *layout, int i) {
  const DAW_UI_SLOT *slot = &layout->slot[i];
  const DAW_UI_PANEL *panel = &layout->panel[slot->panel];

  if (panel->dev) {
    return panel->dev->params[slot->param];
  }

  if (slot->param >= DAW_UI_MIXER_SEND) {
    return daw_ui_gain_db(panel->mixer->send[slot->param - DAW_UI_MIXER_SEND]);
  }

  return slot->param == DAW_UI_MIXER_VOLUME
             ? daw_ui_gain_db(panel->mixer->volume)
             : panel->mixer->pan;
}

int daw_ui_slot_set(const DAW_UI_LAYOUT *layout, int i, float value) {
  const DAW_UI_SLOT *slot = &layout->slot[i];
  const DAW_UI_PANEL *panel = &layout->panel[slot->panel];

  value = daw_param_clamp(daw_ui_slot_info(layout, i), value);
  if (value == daw_ui_slot_value(layout, i)) {
    return 0;
  }

  if (panel->dev) {
    panel->dev->params[slot->param] = value;
    return panel->dev->type->role == DAW_ROLE_RACK ? 2 : 1;
  }

  if (slot->param >= DAW_UI_MIXER_SEND) {
    panel->mixer->send[slot->param - DAW_UI_MIXER_SEND] = daw_ui_db_gain(value);
  }

  else if (slot->param == DAW_UI_MIXER_VOLUME) {
    panel->mixer->volume = daw_ui_db_gain(value);
  }

  else {
    panel->mixer->pan = value;
  }

  return 2;
}

static int inside(const DAW_UI_PANEL *panel, int row, int col) {
  return row >= panel->row && row < panel->row + panel->h &&
         col >= panel->col && col < panel->col + panel->w;
}

int daw_ui_panel_of(const DAW_UI_LAYOUT *layout, const DAW_DEVICE *device) {
  for (int i = 0; device && i < layout->n_panels; i++) {
    if (layout->panel[i].dev == device) {
      return i;
    }
  }

  return -1;
}

size_t daw_ui_drop(const DAW_UI_LAYOUT *layout, const DAW_CHAIN *chain,
                   size_t from, int col, int *mark) {
  *mark = 0;
  if (from >= chain->n_devices) {
    return from;
  }

  size_t first;
  size_t last;
  daw_edit_device_range(chain, from, &first, &last);

  size_t to = first;
  while (to < last) {
    /* the column after a panel is its own */
    const int p = daw_ui_panel_of(layout, chain->devices[to]);
    if (p < 0 || col <= layout->panel[p].col + layout->panel[p].w) {
      break;
    }

    to++;
  }

  const int p = daw_ui_panel_of(layout, chain->devices[to]);
  if (p < 0) {
    return from;
  }

  const DAW_UI_PANEL *on = &layout->panel[p];
  *mark = to > from ? on->col + on->w : on->col > 0 ? on->col - 1 : 0;
  return to;
}

DAW_UI_HIT daw_ui_hit(const DAW_UI_LAYOUT *layout, int row, int col) {
  DAW_UI_HIT hit = {DAW_UI_HIT_NONE, -1, -1};
  if (layout->plus_col >= 0 && col >= layout->plus_col &&
      col < layout->plus_col + DAW_UI_PLUS_W && row >= 0 && row < layout->h) {
    return (DAW_UI_HIT){DAW_UI_HIT_PLUS, -1, -1};
  }

  int near = -1;
  double best = 0.0;

  for (int i = 0; i < layout->n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout->slot[i];
    if (row >= slot->row && row < slot->row + slot->h && col >= slot->col &&
        col < slot->col + daw_ui_slot_w(slot)) {
      if (slot->kind != DAW_UI_SLOT_HANDLE) {
        return (DAW_UI_HIT){DAW_UI_HIT_SLOT, slot->panel, i};
      }

      /* a node's: by its frequency's slot, both ways (a row two columns);
       * the first of those level with it: the one the keys reach first.
       * One up its track alone (a ceiling): by the rows, two columns a row */
      if (slot->axis && slot->pair) {
        continue;
      }

      double far =
          slot->axis
              ? 2.0 * fabs(daw_ui_handle_x(slot, daw_ui_slot_value(layout, i)) -
                           (slot->row + slot->h - 1 - row))
              : fabs(daw_ui_handle_x(slot, daw_ui_slot_value(layout, i)) -
                     (col - slot->col));
      if (slot->pair) {
        const DAW_UI_SLOT *ui_slot = &layout->slot[i + slot->pair];
        const double dy =
            2.0 * (daw_ui_handle_x(ui_slot,
                                   daw_ui_slot_value(layout, i + slot->pair)) -
                   (ui_slot->row + ui_slot->h - 1 - row));

        far = sqrt(far * far + dy * dy);
      }

      if (near < 0 || far < best) {
        near = i;
        best = far;
      }
    }
  }

  if (near >= 0) {
    return (DAW_UI_HIT){DAW_UI_HIT_SLOT, layout->slot[near].panel, near};
  }

  for (int i = layout->n_panels - 1; i >= 0; i--) {
    const DAW_UI_PANEL *panel = &layout->panel[i];
    for (int value = 0; value < panel->n_views; value++) {
      const int value_w =
          panel->views[value].w ? panel->views[value].w : DAW_UI_SLOT_W;
      const int vh =
          panel->views[value].h ? panel->views[value].h : DAW_UI_SLOT_H;

      if (row >= panel->views[value].row &&
          row < panel->views[value].row + vh &&
          col >= panel->views[value].col &&
          col < panel->views[value].col + value_w) {
        if (panel->views[value].mod) {
          return (DAW_UI_HIT){panel->views[value].add ? DAW_UI_HIT_MOD_ADD
                                                      : DAW_UI_HIT_MODULATOR,
                              i, panel->views[value].mod - 1};
        }

        return panel->views[value].pic >= 0
                   ? (DAW_UI_HIT){DAW_UI_HIT_PICTURE, i,
                                  panel->views[value].pic}
                   : (DAW_UI_HIT){DAW_UI_HIT_SOURCE, i, panel->views[value].v};
      }
    }
  }

  /* the innermost: later panels sit inside earlier racks */
  for (int i = layout->n_panels - 1; i >= 0; i--) {
    const DAW_UI_PANEL *panel = &layout->panel[i];
    if (!inside(panel, row, col)) {
      continue;
    }

    if (!panel->dev) {
      return (DAW_UI_HIT){DAW_UI_HIT_PANEL, i, -1};
    }

    const int rack = panel->dev->type->role == DAW_ROLE_RACK && !panel->folded;
    if (rack && col < panel->col + DAW_UI_STRIP_W) {
      /* its strip: the icons in its second column, its name the title */
      static const DAW_UI_HIT_KIND STRIP[] = {
          [DAW_UI_STRIP_POWER] = DAW_UI_HIT_POWER,
          [DAW_UI_STRIP_FOLD] = DAW_UI_HIT_FOLD,
          [DAW_UI_STRIP_LIST] = DAW_UI_HIT_RACK_LIST,
          [DAW_UI_STRIP_KNOBS] = DAW_UI_HIT_RACK_KNOBS};
      const int idx = row - panel->row;
      return (DAW_UI_HIT){col == panel->col + 1 && idx < DAW_UI_STRIP_NAME
                              ? STRIP[idx]
                              : DAW_UI_HIT_TITLE,
                          i, -1};
    }

    if (rack && panel->plus_col >= 0 && col >= panel->plus_col &&
        col < panel->plus_col + DAW_UI_PLUS_W) {
      return (DAW_UI_HIT){DAW_UI_HIT_PLUS, i, -1};
    }

    if (rack && (!panel->own_w || col >= panel->own_col + panel->own_w)) {
      return (DAW_UI_HIT){DAW_UI_HIT_PANEL, i, -1}; /* past its own part */
    }

    if (rack && col < panel->own_col) {
      return (DAW_UI_HIT){DAW_UI_HIT_PANEL, i, -1};
    }

    if (!rack && row == panel->row && col >= panel->col &&
        col < panel->col + DAW_UI_HANDLE_X) {
      return (DAW_UI_HIT){DAW_UI_HIT_POWER, i, -1};
    }

    if (row == panel->row || panel->folded) {
      return (DAW_UI_HIT){DAW_UI_HIT_TITLE, i, -1};
    }

    for (int g = 0; g < panel->n_groups; g++) {
      const int at = col - panel->groups[g].col;
      if (at >= 0 && at < panel->groups[g].w &&
          (row == panel->row + panel->h - 1 ||
           (panel->groups[g].folded && row > panel->row))) {
        return (DAW_UI_HIT){DAW_UI_HIT_GROUP, i, (int)panel->groups[g].group};
      }
    }

    int idx = row - panel->row - 1;
    int x = col - panel->own_col - 1;

    if (panel->pad_rows && idx >= 0 && idx < panel->pad_rows * DAW_UI_PAD_H &&
        x >= 0 && x < DAW_UI_PADS_X * DAW_UI_PAD_W) {
      return (DAW_UI_HIT){
          DAW_UI_HIT_PAD, i,
          daw_ui_pad_note(panel, x / DAW_UI_PAD_W, idx / DAW_UI_PAD_H)};
    }

    const int r = idx - panel->pad_rows * DAW_UI_PAD_H;
    if (panel->pad_rows && r >= 0 && r < (int)panel->dev->n_returns && x >= 0 &&
        x < DAW_UI_PADS_X * DAW_UI_PAD_W) {
      const int pre = x >= DAW_UI_PADS_X * DAW_UI_PAD_W - 6; /* "Pst" */
      return (DAW_UI_HIT){pre ? DAW_UI_HIT_RETURN_PRE : DAW_UI_HIT_RETURN, i,
                          r};
    }

    if (rack && panel->list && !panel->pad_rows && idx >= 0 &&
        idx < (int)panel->dev->n_chains && x >= 0 && x < DAW_UI_LIST_W) {
      DAW_UI_HIT_KIND kind = x == DAW_UI_LIST_W - 4   ? DAW_UI_HIT_MUTE
                             : x == DAW_UI_LIST_W - 2 ? DAW_UI_HIT_SOLO
                                                      : DAW_UI_HIT_CHAIN;
      return (DAW_UI_HIT){kind, i, idx};
    }

    return (DAW_UI_HIT){DAW_UI_HIT_PANEL, i, -1};
  }

  return hit;
}

static int discrete(const DAW_PARAM_INFO *info) {
  return info->scale == DAW_SCALE_INT || info->scale == DAW_SCALE_TOGGLE ||
         info->scale == DAW_SCALE_LIST;
}

float daw_ui_drag(const DAW_PARAM_INFO *info, double norm0, int dy, int range,
                  int fine) {
  double span = (double)(range > 0 ? range : 1) * (fine ? 10.0 : 1.0);
  return daw_param_from_norm(info, norm0 - dy / span);
}

float daw_ui_step(const DAW_PARAM_INFO *info, float value, int dir, int fine) {
  if (discrete(info)) {
    return daw_param_clamp(info, daw_param_clamp(info, value) + (float)dir);
  }

  double n = daw_param_to_norm(info, value) + dir * (fine ? 0.001 : 0.01);
  return daw_param_from_norm(info, n);
}

void daw_ui_bar(char *buf, size_t cap, double norm, int cols) {
  static const char *const EIGHTHS[] = {" ", "▏", "▎", "▍", "▌",
                                        "▋", "▊", "▉", "█"};
  norm = norm < 0.0 ? 0.0 : (norm > 1.0 ? 1.0 : norm);
  int eighths = (int)lround(norm * cols * 8);
  size_t at = 0;

  for (int i = 0; i < cols; i++) {
    int e = eighths - i * 8;
    const char *group_name = EIGHTHS[e < 0 ? 0 : (e > 8 ? 8 : e)];
    size_t len = strlen(group_name);

    if (at + len + 1 > cap) {
      break;
    }

    memcpy(buf + at, group_name, len);
    at += len;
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

int daw_ui_pad_note(const DAW_UI_PANEL *panel, int gx, int gy) {
  return panel->pad_lo + (panel->pad_rows - 1 - gy) * DAW_UI_PADS_X + gx;
}

/* --- editing ------------------------------------------------------------ */

int daw_ui_effects(const DAW_DEVICE_TYPE **out, int cap) {
  int count = 0;
  for (size_t i = 0; daw_device_type_at(i) && count < cap; i++) {
    const DAW_DEVICE_TYPE *type = daw_device_type_at(i);
    /* not a placeholder: those only come in with a project (d3e) */
    if ((type->role == DAW_ROLE_EFFECT &&
         strcmp(type->id, "daw.missing") != 0) ||
        strcmp(type->id, DAW_EFFECT_RACK) == 0) {
      out[count++] = type;
    }
  }

  return count;
}

int daw_ui_instruments(const DAW_DEVICE_TYPE **out, int cap) {
  static const char *const IDS[] = {"daw.synth",         "daw.fm",
                                    "daw.granular",      "daw.external",
                                    DAW_INSTRUMENT_RACK, DAW_DRUM_RACK};
  int count = 0;

  for (size_t i = 0; i < sizeof IDS / sizeof *IDS && count < cap; i++) {
    const DAW_DEVICE_TYPE *type = daw_device_type(IDS[i]);
    if (type) {
      out[count++] = type;
    }
  }

  return count;
}

int daw_ui_midi_effects(const DAW_DEVICE_TYPE **out, int cap) {
  int count = 0;
  for (size_t i = 0; daw_device_type_at(i) && count < cap; i++) {
    if (daw_device_type_at(i)->role == DAW_ROLE_MIDI) {
      out[count++] = daw_device_type_at(i);
    }
  }

  if (count < cap) {
    out[count++] = daw_device_type(DAW_MIDI_RACK);
  }

  return count;
}

size_t daw_ui_midi_end(const DAW_CHAIN *chain) {
  size_t i = 0;
  while (i < chain->n_devices && daw_type_midi(chain->devices[i]->type)) {
    i++;
  }

  return i;
}

int daw_ui_takes_notes(DAW_PROJECT *project, DAW_CHAIN *chain) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    if (&project->tracks[i]->chain == chain) {
      return project->tracks[i]->kind == DAW_TRACK_MIDI;
    }
  }

  size_t idx;
  const DAW_DEVICE *rack = daw_project_chain_rack(project, &chain->mixer, &idx);
  return rack && idx < rack->n_chains &&
         strcmp(rack->type->id, DAW_EFFECT_RACK);
}

int daw_ui_midi_chain(DAW_PROJECT *project, DAW_CHAIN *chain) {
  size_t idx;
  const DAW_DEVICE *rack = daw_project_chain_rack(project, &chain->mixer, &idx);
  return rack && !strcmp(rack->type->id, DAW_MIDI_RACK);
}

int daw_ui_has_instrument(const DAW_CHAIN *chain) {
  const size_t at = daw_ui_midi_end(chain);
  if (at >= chain->n_devices) {
    return 0;
  }

  const DAW_DEVICE_TYPE *type = chain->devices[at]->type;
  return type->role == DAW_ROLE_INSTRUMENT ||
         !strcmp(type->id, DAW_INSTRUMENT_RACK) ||
         !strcmp(type->id, DAW_DRUM_RACK);
}

DAW_ROUTE *daw_ui_route(DAW_DEVICE *device, uint32_t *bus) {
  uint32_t count;
  const DAW_BUS_INFO *bus_info = daw_device_inputs(device->type, &count);

  for (uint32_t i = 0; i < count && i < DAW_MAX_BUSES; i++) {
    if (bus_info[i].type == DAW_BUS_AUX) {
      if (bus) {
        *bus = i;
      }

      return &device->input[i];
    }
  }

  return NULL;
}

const DAW_TRACK *daw_ui_track_by_id(const DAW_PROJECT *project, uint32_t id) {
  for (size_t i = 0; id && i < project->n_tracks; i++) {
    if (project->tracks[i]->id == id) {
      return project->tracks[i];
    }
  }

  return NULL;
}

uint32_t daw_ui_route_next(const DAW_PROJECT *project, uint32_t from, int own) {
  size_t i = 0;
  if (from) {
    for (; i < project->n_tracks && project->tracks[i]->id != from; i++) {
    }

    i++; /* past it (or past the end: none) */
  }

  for (; i < project->n_tracks; i++) {
    if ((int)i != own && project->tracks[i]->kind != DAW_TRACK_RETURN) {
      return project->tracks[i]->id;
    }
  }

  return 0;
}
