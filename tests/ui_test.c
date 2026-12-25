#define _DEFAULT_SOURCE

/* the screen's logic without a screen (src/ui/keys.c, layout.c): the
 * computer keyboard's notes, where a chain's panels and knobs go, what a
 * click hits, knob drags and steps, the window's own frame on the menu
 * bar's row */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/control.h"
#include "engine/effects/dynamics.h"
#include "engine/effects/effects.h"
#include "engine/effects/eq8.h"
#include "engine/effects/graphiceq.h"
#include "engine/effects/mbdynamics.h"
#include "engine/effects/multiband.h"
#include "engine/effects/multifx.h"
#include "engine/effects/reverb.h"
#include "engine/effects/transient.h"
#include "engine/effects/updown.h"
#include "engine/effects/utility.h"
#include "engine/effects/vocoder.h"
#include "engine/instruments/fm.h"
#include "engine/instruments/synth.h"
#include "engine/model.h"
#include "engine/modulator.h"
#include "import/project.h"
#include "io/kitty.h"
#include "ui/bands.h"
#include "ui/bars.h"
#include "ui/browser.h"
#include "ui/curve.h"
#include "ui/decay.h"
#include "ui/envelope.h"
#include "ui/filterbank.h"
#include "ui/fmedit.h"
#include "ui/help.h"
#include "ui/inputs.h"
#include "ui/keys.h"
#include "ui/layout.h"
#include "ui/levels.h"
#include "ui/lfoedit.h"
#include "ui/mapping.h"
#include "ui/mixer.h"
#include "ui/modmatrix.h"
#include "ui/monitor.h"
#include "ui/onset.h"
#include "ui/paramlist.h"
#include "ui/pen.h"
#include "ui/picker.h"
#include "ui/projinfo.h"
#include "ui/rackmod.h"
#include "ui/response.h"
#include "ui/shaper.h"
#include "ui/steps.h"
#include "ui/sysex.h"
#include "ui/taps.h"
#include "ui/tempolane.h"
#include "ui/transfer.h"
#include "ui/widths.h"
#include "ui/winframe.h"

static void test_keys(void) {
  DAW_KEYS keys;
  daw_keys_init(&keys);

  uint8_t p = 0;
  DAW_TEST_ASSERT(daw_keys_press(&keys, 'a', &p) && p == 60,
                  "A plays C3 (60) at octave 3");
  DAW_TEST_ASSERT(!daw_keys_press(&keys, 'a', &p),
                  "held: a second press (a repeat) starts nothing");
  DAW_TEST_ASSERT(daw_keys_press(&keys, 'w', &p) && p == 61 &&
                      daw_keys_press(&keys, 'k', &p) && p == 72 &&
                      daw_keys_press(&keys, '\'', &p) && p == 77,
                  "W C#, K the next C, ' its F");
  DAW_TEST_ASSERT(!daw_keys_press(&keys, 'q', &p) &&
                      !daw_keys_press(&keys, 'A', &p),
                  "Q and shift+A: no notes");
  daw_keys_command(&keys, 'x');
  DAW_TEST_ASSERT(daw_keys_release(&keys, 'a', &p) && p == 60,
                  "the octave moved: A's release still ends its C3");
  DAW_TEST_ASSERT(daw_keys_press(&keys, 'a', &p) && p == 72,
                  "... and its next press plays C4");
  DAW_TEST_ASSERT(!daw_keys_release(&keys, 'g', &p), "G wasn't held: nothing");

  for (int i = 0; i < 12; i++) {
    daw_keys_command(&keys, 'z');
  }

  DAW_TEST_ASSERT(keys.octave == -2 && daw_keys_press(&keys, 'd', &p) && p == 4,
                  "octave -2 at the bottom: D plays E-2 (4)");
  daw_keys_init(&keys); /* nothing held */

  for (int i = 0; i < 12; i++) {
    daw_keys_command(&keys, 'x');
  }

  DAW_TEST_ASSERT(keys.octave == 8 && daw_keys_press(&keys, 'a', &p) &&
                      p == 120 && daw_keys_press(&keys, 'g', &p) && p == 127 &&
                      !daw_keys_press(&keys, 'h', &p),
                  "octave 8: C8 (120) to G8 (127), A8 is past MIDI's top");
  for (int i = 0; i < 9; i++) {
    daw_keys_command(&keys, 'c');
  }

  DAW_TEST_ASSERT(keys.velocity == 1, "velocity down to 1");
  daw_keys_command(&keys, 'v');
  DAW_TEST_ASSERT(keys.velocity == 20, "... then up by 20s from 20");

  for (int i = 0; i < 9; i++) {
    daw_keys_command(&keys, 'v');
  }

  DAW_TEST_ASSERT(keys.velocity == 127, "up to 127");
  char name[8];

  daw_keys_name(60, name, sizeof name);
  DAW_TEST_ASSERT(strcmp(name, "C3") == 0, "60 is C3");
  daw_keys_name(1, name, sizeof name);
  DAW_TEST_ASSERT(strcmp(name, "C#-2") == 0, "1 is C#-2");
}

static int shown_second(void *user, const DAW_DEVICE *rack) {
  (void)user;
  (void)rack;
  return 1;
}

static void test_layout(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *lead_track = daw_track_add(project, "Lead", DAW_TRACK_MIDI, -1);

  daw_chain_add(&lead_track->chain, "utrk.voice");
  daw_chain_add(&lead_track->chain, "udsp.svf");
  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &lead_track->chain, 1, NULL, NULL, 0, 0);

  const DAW_DEVICE_TYPE *voice = lead_track->chain.devices[0]->type;
  DAW_TEST_ASSERT(layout.n_panels == 2 &&
                      layout.n_slots == (int)voice->n_params + 3,
                  "two panels, a slot per parameter (%d)", layout.n_slots);
  int value_w = 2 + (int)voice->n_params * DAW_UI_SLOT_W;

  DAW_TEST_ASSERT(layout.panel[0].col == 0 && layout.panel[0].w == value_w &&
                      layout.panel[0].h == 2 + DAW_UI_SLOT_H &&
                      layout.panel[1].col == value_w + 1 &&
                      layout.panel[1].w == 2 + 3 * DAW_UI_SLOT_W &&
                      layout.w == value_w + 1 + layout.panel[1].w,
                  "side by side, a column apart, one row of knobs");
  DAW_TEST_ASSERT(layout.slot[0].row == 1 && layout.slot[0].col == 1 &&
                      layout.slot[1].col == 1 + DAW_UI_SLOT_W,
                  "slots inside the frame, left to right");
  daw_ui_layout(&layout, &lead_track->chain, 2, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(layout.panel[1].h == 2 + 2 * DAW_UI_SLOT_H &&
                      layout.panel[1].w == 2 + 2 * DAW_UI_SLOT_W &&
                      layout.slot[voice->n_params + 1].row == 1 + DAW_UI_SLOT_H,
                  "two knob rows: the SVF's three in two columns, down first");
  daw_ui_layout(&layout, &lead_track->chain, 1, NULL, NULL, 0, 0);
  int n_params = (int)voice->n_params;
  DAW_UI_HIT hit = daw_ui_hit(&layout, layout.slot[n_params].row + 2,
                              layout.slot[n_params].col + 3);

  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_SLOT && hit.index == n_params &&
                      hit.panel == 1,
                  "a click on the SVF's first knob");
  hit = daw_ui_hit(&layout, 0, value_w + 2);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_POWER && hit.panel == 1,
                  "its title's start: on/off");
  hit = daw_ui_hit(&layout, 0, value_w);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_NONE, "the gap between: nothing");

  /* a rack of two chains, the second shown: its devices inside it */
  DAW_TRACK *layers_track =
      daw_track_add(project, "Layers", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&layers_track->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *sine_chain = daw_rack_add_chain(rack, "Sine");
  DAW_CHAIN *saw_chain = daw_rack_add_chain(rack, "Saw");

  daw_chain_add(sine_chain, "utrk.voice");
  daw_chain_add(saw_chain, "utrk.voice");
  daw_chain_add(saw_chain, "udsp.svf");
  daw_chain_add(&layers_track->chain, "udsp.delay");
  daw_ui_layout(&layout, &layers_track->chain, 1, shown_second, NULL, 0, 0);
  const DAW_UI_PANEL *rp = &layout.panel[0];
  DAW_TEST_ASSERT(layout.n_panels == 4 && rp->shown == saw_chain &&
                      rp->chain == 1 &&
                      layout.panel[1].dev == saw_chain->devices[0] &&
                      layout.panel[2].dev == saw_chain->devices[1] &&
                      layout.panel[3].dev == layers_track->chain.devices[1],
                  "the rack, the shown chain's two, then the delay after");
  const int in_col = rp->own_col + rp->own_w + 1;

  DAW_TEST_ASSERT(
      rp->list && !rp->knobs && rp->own_col == DAW_UI_STRIP_W + 1 &&
          rp->own_w == 2 + DAW_UI_LIST_W && layout.panel[1].row == 0 &&
          layout.panel[1].col == in_col && layout.panel[1].depth == 1 &&
          layout.panel[2].col + layout.panel[2].w + 2 == rp->w &&
          rp->h == 2 + DAW_UI_SLOT_H && rp->h >= layout.panel[2].h &&
          layout.panel[3].col == rp->w + 1,
      "its strip, its list framed (two chains; no knobs: nothing "
      "to say), the shown chain's on the rack's rows, its bracket "
      "after them; the delay past it");
  DAW_TEST_ASSERT(layout.n_slots && layout.slot[0].panel == 1,
                  "the rack's own knobs hidden: the first slot the voice's");
  hit = daw_ui_hit(&layout, 0, 1);
  DAW_UI_HIT h2 = daw_ui_hit(&layout, DAW_UI_STRIP_FOLD, 1);
  DAW_UI_HIT h3 = daw_ui_hit(&layout, DAW_UI_STRIP_LIST, 1);
  DAW_UI_HIT h4 = daw_ui_hit(&layout, DAW_UI_STRIP_KNOBS, 1);
  DAW_UI_HIT h5 = daw_ui_hit(&layout, DAW_UI_STRIP_NAME, 1);
  DAW_UI_HIT h6 = daw_ui_hit(&layout, 2, rp->w - 1);
  DAW_TEST_ASSERT(
      hit.kind == DAW_UI_HIT_POWER && hit.panel == 0 &&
          h2.kind == DAW_UI_HIT_FOLD && h3.kind == DAW_UI_HIT_RACK_LIST &&
          h4.kind == DAW_UI_HIT_RACK_KNOBS && h5.kind == DAW_UI_HIT_TITLE &&
          h6.kind == DAW_UI_HIT_PANEL && h6.panel == 0,
      "the strip: on/off, fold, list, knobs, then its name (the "
      "title); the bracket the rack's");
  const int lx = rp->own_col + 1;

  hit = daw_ui_hit(&layout, 2, lx + 2);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_CHAIN && hit.panel == 0 &&
                      hit.index == 1,
                  "the list's second row: Saw");
  hit = daw_ui_hit(&layout, 1, lx + DAW_UI_LIST_W - 4);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_MUTE && hit.index == 0, "Sine's M");
  hit = daw_ui_hit(&layout, 1, lx + DAW_UI_LIST_W - 2);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_SOLO && hit.index == 0, "Sine's S");
  hit = daw_ui_hit(&layout, 0, layout.panel[2].col + 1);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_POWER && hit.panel == 2,
                  "the inner SVF's on/off, not the rack's");
  rack->show_knobs = 1;
  rack->show_list = -1;
  daw_ui_layout(&layout, &layers_track->chain, 1, shown_second, NULL, 0, 0);
  DAW_TEST_ASSERT(!rp->list && rp->knobs && layout.slot[0].panel == 0 &&
                      layout.slot[0].col == rp->own_col + 1,
                  "the list hidden, the knobs shown: the selector first in "
                  "its frame");
  rack->show_knobs = -1;
  daw_ui_layout(&layout, &layers_track->chain, 1, shown_second, NULL, 0, 0);
  DAW_TEST_ASSERT(!rp->own_w && layout.panel[1].col == DAW_UI_STRIP_W + 1,
                  "both hidden: no frame, the chain right after the strip");
  /* deep: four racks in each other, the innermost device on row 0 */
  DAW_TRACK *deep_track = daw_track_add(project, "Deep", DAW_TRACK_AUDIO, -1);
  DAW_CHAIN *chain = &deep_track->chain;

  for (int k = 0; k < 4; k++) {
    chain = daw_rack_add_chain(daw_chain_add(chain, DAW_EFFECT_RACK), "c");
  }

  daw_chain_add(chain, "udsp.svf");
  daw_ui_layout(&layout, &deep_track->chain, 3, NULL, NULL, 0, 0);
  const DAW_UI_PANEL *last = &layout.panel[layout.n_panels - 1];

  DAW_TEST_ASSERT(layout.n_panels == 5 && last->depth == 4 && last->row == 0 &&
                      layout.h == 2 + 3 * DAW_UI_SLOT_H &&
                      last->col == 4 * (DAW_UI_STRIP_W + 1),
                  "four racks deep: the device on the top row, the chain as "
                  "tall as one knob panel, three columns a rack");
  daw_project_free(project);
}

static void test_mixer(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *lead_track = daw_track_add(project, "Lead", DAW_TRACK_MIDI, -1);
  daw_chain_add(&lead_track->chain, "udsp.svf");
  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &lead_track->chain, 2, NULL, NULL, 1, 0);

  const DAW_UI_PANEL *panel = &layout.panel[1];
  DAW_TEST_ASSERT(layout.n_panels == 2 && !panel->dev &&
                      panel->mixer == &lead_track->chain.mixer &&
                      layout.plus_col == layout.panel[0].w + 1 &&
                      panel->col == layout.plus_col + DAW_UI_PLUS_W + 1 &&
                      layout.w == panel->col + panel->w,
                  "a + after the devices, then the mixer");
  DAW_TEST_ASSERT(
      daw_ui_hit(&layout, 1, layout.plus_col + 1).kind == DAW_UI_HIT_PLUS &&
          daw_ui_hit(&layout, 1, panel->col - 1).kind != DAW_UI_HIT_PLUS,
      "the + hit");
  DAW_TEST_ASSERT(layout.n_slots == 5 &&
                      layout.slot[3].h == 2 * DAW_UI_SLOT_H &&
                      layout.slot[4].h == DAW_UI_SLOT_H &&
                      daw_ui_slot_info(&layout, 3) ==
                          &daw_ui_mixer_params[DAW_UI_MIXER_VOLUME],
                  "a fader as tall as the knobs, the pan's knob beside it");
  DAW_UI_HIT hit = daw_ui_hit(&layout, 1 + 6, layout.slot[3].col);

  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_SLOT && hit.index == 3,
                  "the fader's lower half is the fader too");
  hit = daw_ui_hit(&layout, 0, panel->col + 1);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_PANEL, "a mixer has no on/off");
  DAW_TEST_ASSERT(daw_ui_slot_value(&layout, 3) == 0.0f &&
                      daw_ui_slot_set(&layout, 3, -6.0f) == 2 &&
                      lead_track->chain.mixer.volume > 0.50f &&
                      lead_track->chain.mixer.volume < 0.51f &&
                      daw_ui_slot_set(&layout, 3, -6.0f) == 0,
                  "-6 dB: a gain of 0.501, the song built again; the same: "
                  "nothing");
  DAW_TEST_ASSERT(daw_ui_slot_set(&layout, 3, -80.0f) == 2 &&
                      lead_track->chain.mixer.volume == 0.0f &&
                      daw_ui_slot_value(&layout, 3) == -60.0f,
                  "at the bottom: silence, -60 shown");
  DAW_TEST_ASSERT(daw_ui_slot_set(&layout, 4, 0.5f) == 2 &&
                      lead_track->chain.mixer.pan == 0.5f,
                  "the pan");
  DAW_TEST_ASSERT(daw_ui_slot_set(&layout, 0, 500.0f) == 1 &&
                      lead_track->chain.devices[0]->params[0] == 500.0f,
                  "a device's knob: taken live");
  daw_project_free(project);
}

static void test_knob_moves(void) {
  const DAW_DEVICE_TYPE *svf = daw_device_type("udsp.svf");
  const DAW_PARAM_INFO *cut = &svf->params[0];
  const DAW_PARAM_INFO *mode = &svf->params[2];
  float value = daw_ui_drag(cut, 0.5, -100, 200, 0);

  DAW_TEST_ASSERT(value == daw_param_from_norm(cut, 1.0),
                  "100 px up of 200: half way more, the top");
  value = daw_ui_drag(cut, 0.5, -100, 200, 1);
  DAW_TEST_ASSERT(value == daw_param_from_norm(cut, 0.55),
                  "fine: a tenth of it");
  value = daw_ui_drag(cut, 0.5, 400, 200, 0);
  DAW_TEST_ASSERT(value == cut->min, "past the bottom: clamped");
  value = daw_ui_step(cut, 1000.0f, 1, 0);
  DAW_TEST_ASSERT(
      value == daw_param_from_norm(cut, daw_param_to_norm(cut, 1000.0f) + 0.01),
      "a step: 1 %% of the travel");
  DAW_TEST_ASSERT(daw_ui_step(mode, 0.0f, 1, 0) == 1.0f &&
                      daw_ui_step(mode, 2.0f, 1, 0) == 2.0f &&
                      daw_ui_step(mode, 0.0f, -1, 1) == 0.0f,
                  "a list: whole steps, clamped");
  char bar[64];

  daw_ui_bar(bar, sizeof bar, 0.5, 4);
  DAW_TEST_ASSERT(strcmp(bar, "██  ") == 0, "half of 4: two blocks");
  daw_ui_bar(bar, sizeof bar, 0.3, 4);
  DAW_TEST_ASSERT(strcmp(bar, "█▎  ") == 0,
                  "0.3 of 32 eighths: 10, a block and two");
  daw_ui_bar(bar, 4, 1.0, 4);
  DAW_TEST_ASSERT(strcmp(bar, "█") == 0, "room for one glyph: one");
  daw_ui_bar(bar, 3, 1.0, 4);
  DAW_TEST_ASSERT(strcmp(bar, "") == 0, "no room for a glyph: empty");
}

/* the matrix the screen's way (modmatrix.h): a source dropped on a knob
 * makes a row (once), the rows shown, a knob's sweep, a row cleared, the
 * sources' shapes */
static void test_mod_matrix(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *lead_track = daw_track_add(project, "Lead", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *synth = daw_chain_add(&lead_track->chain, "daw.synth");
  int shown[16];
  /* the defaults: lfo 1 -> pitch, wheel -> cutoff (at 0), rows 3.. off */
  DAW_TEST_ASSERT(daw_ui_mod_shown(synth, shown, 16) == 3 && shown[0] == 0 &&
                      shown[1] == 1 && shown[2] == 2,
                  "shown: the rows in use, then the first spare");
  int added;
  const int rc = daw_ui_mod_add(synth, SYN_SRC_LFO2, SYN_RES, 0.25f, &added);

  DAW_TEST_ASSERT(rc == 2 && added &&
                      synth->params[daw_synth_mod_src(2)] == SYN_SRC_LFO2 &&
                      synth->params[daw_synth_mod_src(2) + 1] == SYN_DST_RES &&
                      synth->params[daw_synth_mod_src(2) + 2] == 0.25f,
                  "LFO 2 onto res: the spare row, at 25 %%");
  DAW_TEST_ASSERT(
      daw_ui_mod_add(synth, SYN_SRC_LFO2, SYN_RES, 0.9f, &added) == 2 &&
          !added && synth->params[daw_synth_mod_src(2) + 2] == 0.25f,
      "again: the same row, its amount kept");
  DAW_TEST_ASSERT(
      daw_ui_mod_add(synth, SYN_SRC_LFO1, SYN_OSC1_WAVE, 0.5f, &added) < 0 &&
          daw_ui_mod_find(synth, SYN_SRC_LFO2, SYN_RES) == 2,
      "a list knob takes none");
  double lo;
  double hi;
  DAW_TEST_ASSERT(daw_ui_mod_range(synth, SYN_RES, 0.5, &lo, &hi) &&
                      fabs(lo - 0.25) < 1e-6 && fabs(hi - 0.75) < 1e-6,
                  "an LFO swings both ways: 0.25 .. 0.75");
  daw_ui_mod_add(synth, SYN_SRC_VELOCITY, SYN_RES, -0.5f, &added);
  DAW_TEST_ASSERT(daw_ui_mod_range(synth, SYN_RES, 0.5, &lo, &hi) &&
                      lo == 0.0 && fabs(hi - 0.75) < 1e-6,
                  "velocity at -50 %% down only: clamped at 0");
  synth->params[daw_synth_mod_src(1) + 2] = 1.0f; /* the wheel onto cutoff */
  DAW_TEST_ASSERT(daw_ui_mod_range(synth, SYN_CUTOFF, 0.2, &lo, &hi) &&
                      lo == 0.2 &&
                      fabs(hi - (0.2 + 5.0 / 9.965784284662087)) < 1e-6 &&
                      !daw_ui_mod_range(synth, SYN_FM_AMOUNT, 0.2, &lo, &hi),
                  "cutoff's +-60 st in its travel; FM moved by none");
  int rows[16];

  DAW_TEST_ASSERT(daw_ui_mod_rows_on(synth, SYN_RES, rows, 16) == 2 &&
                      rows[0] == 2 && rows[1] == 3,
                  "the rows onto res");
  daw_ui_mod_clear(synth, 2);
  DAW_TEST_ASSERT(daw_ui_mod_shown(synth, shown, 16) == 4 && shown[3] == 2 &&
                      daw_ui_mod_rows_on(synth, SYN_RES, rows, 16) == 1,
                  "a row cleared: the spare one now");
  float y[16];

  synth->params[SYN_LFO1_SHAPE] = 4; /* square */
  daw_ui_mod_shape(synth, 1, y, 16);
  DAW_TEST_ASSERT(y[0] == 1.0f && y[7] == 1.0f && y[8] == -1.0f &&
                      y[15] == -1.0f &&
                      !strcmp(daw_ui_mod_view_name(synth, 1), "LFO 1"),
                  "LFO 1's square: up the first half");
  daw_ui_mod_shape(synth, 0, y, 16);
  DAW_TEST_ASSERT(y[0] > 0.0f && y[15] < 0.05f && y[8] == 0.0f &&
                      !strcmp(daw_ui_mod_view_name(synth, 0), "Env 2"),
                  "Env 2's shape: up, down to its sustain (0), released");
  daw_project_free(project);
}

/* a rack's modulator drawn by points (d13): an LFO only, made "drawn"
 * from its list shape on the first edit, as the synth's */
static void test_lfo_edit_rack(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *rack = daw_chain_add(&bus_track->chain, DAW_EFFECT_RACK);

  daw_ui_rack_mod_add(rack, 1, DAW_MOD_RANDOM);
  DAW_TEST_ASSERT(!daw_ui_lfo_has(rack, 0) && !daw_ui_lfo_has(rack, 1) &&
                      daw_ui_lfo_max(rack) == DAW_MOD_MAX_POINTS,
                  "a rack: none drawn while no LFO (off, random)");
  daw_ui_rack_mod_add(rack, 1, DAW_MOD_LFO);
  rack->params[DAW_RACK_MOD(1, DAW_MOD_SHAPE)] = 2; /* saw up */
  DAW_TEST_ASSERT(daw_ui_lfo_has(rack, 1) && !daw_ui_lfo_custom(rack, 1) &&
                      daw_ui_lfo_shape(rack, 1) ==
                          DAW_RACK_MOD(1, DAW_MOD_SHAPE) &&
                      daw_ui_lfo_at(rack, 1, 0.5) == 0.0f,
                  "an LFO: its list shape (a saw: 0 halfway)");
  float x;
  float y;
  float c;

  DAW_TEST_ASSERT(daw_ui_lfo_make_custom(rack, 1) &&
                      rack->params[DAW_RACK_MOD(1, DAW_MOD_SHAPE)] ==
                          DAW_MOD_DRAWN &&
                      daw_ui_lfo_n(rack, 1) == 2 &&
                      daw_ui_lfo_insert(rack, 1, 0.25f, 1.0f) == 1,
                  "made drawn: the saw's two points, one more inserted");
  daw_ui_lfo_point(rack, 1, 1, &x, &y, &c);
  float shape[8];

  daw_ui_rack_mod_shape(rack, 1, shape, 8);
  DAW_TEST_ASSERT(x == 0.25f && y == 1.0f &&
                      rack->params[DAW_RACK_MOD(1, DAW_MOD_POINTS)] == 3.0f &&
                      daw_ui_lfo_at(rack, 1, 0.25) == 1.0f && shape[2] == 1.0f,
                  "its points the rack's parameters; the view draws them");
  daw_project_free(project);
}

/* an LFO's drawn shape (lfoedit.h): made from its list shape on the first
 * edit, points kept sorted and between their neighbours, the cursor's
 * point and segment, the list shapes as points */
static void test_lfo_edit(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *lead_track = daw_track_add(project, "Lead", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *synth = daw_chain_add(&lead_track->chain, "daw.synth");
  const int value = 1; /* LFO 1 */

  DAW_TEST_ASSERT(daw_ui_lfo_has(synth, value) && !daw_ui_lfo_has(synth, 0) &&
                      !daw_ui_lfo_custom(synth, value) &&
                      daw_ui_lfo_n(synth, value) == 0 &&
                      daw_ui_lfo_max(synth) == SYN_LFO_POINTS,
                  "the LFOs have points, Env 2 none; a sine at first");
  DAW_TEST_ASSERT(fabsf(daw_ui_lfo_at(synth, value, 0.25) - 1.0f) < 1e-3f,
                  "drawn as its list shape: the sine's peak at 1/4");
  DAW_TEST_ASSERT(daw_ui_lfo_make_custom(synth, value) &&
                      daw_ui_lfo_custom(synth, value) &&
                      daw_ui_lfo_n(synth, value) == 4 &&
                      !daw_ui_lfo_make_custom(synth, value),
                  "made custom: the sine as four points, once");
  int close = 1;

  for (int k = 0; k < 32; k++) {
    const double x = (k + 0.5) / 32;
    close &= fabs(daw_ui_lfo_at(synth, value, x) -
                  sin(2 * 3.14159265358979 * x)) < 0.05;
  }

  DAW_TEST_ASSERT(close, "its points within 0.05 of the sine");
  const int i = daw_ui_lfo_insert(synth, value, 0.375f, 0.5f);
  float x;
  float y;
  float c;
  daw_ui_lfo_point(synth, value, i, &x, &y, &c);
  DAW_TEST_ASSERT(i == 2 && daw_ui_lfo_n(synth, value) == 5 && x == 0.375f &&
                      y == 0.5f && c == 0.0f,
                  "inserted by x: between 1/4 and 1/2");
  daw_ui_lfo_move(synth, value, i, 0.9f, 2.0f);
  daw_ui_lfo_point(synth, value, i, &x, &y, &c);
  DAW_TEST_ASSERT(x == 0.5f && y == 1.0f,
                  "moved: kept at its neighbour (1/2) and in range");
  DAW_TEST_ASSERT(daw_ui_lfo_near(synth, value, 0.26, 1.0 / 32) == 1 &&
                      daw_ui_lfo_near(synth, value, 0.15, 1.0 / 32) < 0 &&
                      daw_ui_lfo_segment(synth, value, 0.3) == 1 &&
                      daw_ui_lfo_segment(synth, value, 0.0) == 0,
                  "the point near the cursor, the segment it's in");
  daw_ui_lfo_curve(synth, value, 1, 3.0f);
  daw_ui_lfo_point(synth, value, 1, &x, &y, &c);
  DAW_TEST_ASSERT(c == 1.0f, "a curve clamped to 1");
  daw_ui_lfo_remove(synth, value, 2);
  DAW_TEST_ASSERT(daw_ui_lfo_n(synth, value) == 4, "removed: four again");
  daw_ui_lfo_from_shape(synth, value, 4); /* square */
  DAW_TEST_ASSERT(daw_ui_lfo_n(synth, value) == 4 &&
                      daw_ui_lfo_at(synth, value, 0.2) == 1.0f &&
                      daw_ui_lfo_at(synth, value, 0.7) == -1.0f,
                  "a square's points: up, then down");
  daw_ui_lfo_from_shape(synth, value, 5); /* random */
  DAW_TEST_ASSERT(daw_ui_lfo_n(synth, value) == 16 &&
                      daw_ui_lfo_at(synth, value, 0.01) ==
                          daw_ui_lfo_at(synth, value, 0.12),
                  "random: eight held steps");

  for (int k = 0; k < SYN_LFO_POINTS + 2; k++) {
    daw_ui_lfo_insert(synth, value, 0.5f, 0.0f);
  }

  DAW_TEST_ASSERT(daw_ui_lfo_n(synth, value) == SYN_LFO_POINTS &&
                      daw_ui_lfo_insert(synth, value, 0.1f, 0.0f) < 0,
                  "32 at most");
  daw_ui_lfo_clear(synth, value);
  DAW_TEST_ASSERT(daw_ui_lfo_n(synth, value) == 0 &&
                      daw_ui_lfo_at(synth, value, 0.3) == 0.0f,
                  "cleared: flat");
  DAW_TEST_ASSERT(daw_ui_lfo_snap(0.27, 16) == 0.25 &&
                      daw_ui_lfo_snap(1.2, 16) == 1.0,
                  "snapped to sixteenths, kept in the cycle");
  daw_project_free(project);
}

/* FM's view (d8d, fmedit.c): the algorithms drawn, boxes hit; an
 * envelope's corners on its log scale, dragged; partials from a wave's
 * recipe, painted; its panel's pictures in their groups */
static void test_fm_view(void) {
  DAW_UI_FM_ALGO algo;
  char row[128];
  daw_ui_fm_algo(2, &algo); /* B + (D > C) > A */
  static const char *const A3[] = {"        [D]    ", "         │     ",
                                   "    [B] [C]    ", "     └─┬─┘     ",
                                   "      [A]      ", "       │       ",
                                   "      out      "};
  int ok = algo.h == 7;

  for (int r = 0; ok && r < algo.h; r++) {
    daw_ui_fm_algo_row(&algo, r, row, sizeof row);
    ok &= !strcmp(row, A3[r]);
  }

  DAW_TEST_ASSERT(ok, "algorithm 3 drawn: D over C, B and C into A, out");
  DAW_TEST_ASSERT(daw_ui_fm_algo_at(&algo, 2, 4) == 1 &&
                      daw_ui_fm_algo_at(&algo, 0, 10) == 3 &&
                      daw_ui_fm_algo_at(&algo, 1, 9) == -1 &&
                      daw_ui_fm_algo_at(&algo, 9, 0) == -1,
                  "a box hit across its brackets, a line not");
  daw_ui_fm_algo(5, &algo); /* D > A, B and C */
  daw_ui_fm_algo_row(&algo, 1, row, sizeof row);
  DAW_TEST_ASSERT(!strcmp(row, "   ┌───┼───┐   "), "D into three: %s", row);
  /* every modulator a level over what it modulates, the carriers last */
  int levels_ok = 1;

  for (int algorithm = 0; algorithm < FM_ALGORITHMS; algorithm++) {
    uint32_t mods[FM_OPS];
    const uint32_t out = daw_fm_algorithm(algorithm, mods);

    daw_ui_fm_algo(algorithm, &algo);
    for (int c = 0; c < FM_OPS; c++) {
      for (int count = 0; count < FM_OPS; count++) {
        levels_ok &= !(mods[c] & (1u << count)) ||
                     (algo.box_row[count] == algo.box_row[c] - 2 &&
                      abs(algo.box_col[count] - algo.box_col[c]) <= 6);
      }

      levels_ok &= !(out & (1u << c)) || algo.box_row[c] == algo.h - 3;
    }
  }

  DAW_TEST_ASSERT(levels_ok, "every algorithm's lines a level each");

  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bell_track = daw_track_add(project, "Bell", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *fm = daw_chain_add(&bell_track->chain, "daw.fm");

  DAW_TEST_ASSERT(
      daw_ui_fm_is(fm) && daw_ui_fm_target_of(fm, FM_ALGORITHM) < 0 &&
          daw_ui_fm_target_of(fm, daw_fm_param(2, FM_P_DECAY)) == 2 &&
          daw_ui_fm_target_of(fm, daw_fm_partial(3, 9)) == 3 &&
          daw_ui_fm_target_of(fm, FM_CUTOFF) == DAW_UI_FM_FENV &&
          daw_ui_fm_target_of(fm, FM_PENV_A + 1) == DAW_UI_FM_PENV,
      "a knob's target: its operator's, the envelopes'");
  DAW_TEST_ASSERT(daw_ui_fm_source_target(fm, 0) < 0 &&
                      daw_ui_fm_source_target(fm, 1) == DAW_UI_FM_FENV &&
                      daw_ui_fm_source_target(fm, 2) == DAW_UI_FM_PENV,
                  "the matrix's envelopes stand for theirs, the LFO not");

  /* A's envelope across 61 columns: 12 held, 16 a segment at most */
  const uint32_t at = daw_fm_param(0, FM_P_ATTACK);
  const uint32_t param = daw_fm_param(0, FM_P_DECAY);

  fm->params[at] = 0.1f;
  fm->params[param] = 20000.0f;
  DAW_UI_FM_SHAPE shape;
  daw_ui_fm_shape(fm, 0, 61, &shape);
  DAW_TEST_ASSERT(shape.seg == 16.0 && shape.x[DAW_UI_FM_PEAK] < 1e-6 &&
                      fabs(shape.x[DAW_UI_FM_SUSTAIN] - 16.0) < 1e-6 &&
                      fabs(shape.x[DAW_UI_FM_HELD] - 28.0) < 1e-6 &&
                      shape.level[DAW_UI_FM_PEAK] == 1.0 &&
                      shape.level[DAW_UI_FM_END] == 0.0,
                  "the shortest attack none wide, the longest decay a whole "
                  "segment, the hold after");
  fm->params[daw_fm_param(0, FM_P_SUSTAIN)] = 50.0f;
  daw_ui_fm_shape(fm, 0, 61, &shape);
  DAW_TEST_ASSERT(fabs(daw_ui_fm_shape_at(fm, 0, &shape, 8.0) - 0.75) < 1e-6 &&
                      daw_ui_fm_shape_at(fm, 0, &shape, 20.0) == 0.5,
                  "a line halfway down the decay, then held");
  fm->params[daw_fm_param(0, FM_P_D_SLOPE)] = 1.0f;
  DAW_TEST_ASSERT(daw_ui_fm_shape_at(fm, 0, &shape, 8.0) > 0.94,
                  "a late slope: still near the peak halfway");
  DAW_TEST_ASSERT(
      daw_ui_fm_corner_near(&shape, 15.4, 1.5) == DAW_UI_FM_SUSTAIN &&
          daw_ui_fm_corner_near(&shape, 0.2, 1.5) == DAW_UI_FM_PEAK &&
          daw_ui_fm_corner_near(&shape, 22.0, 1.5) < 0,
      "the corner near a column (of two at one, the later)");
  DAW_TEST_ASSERT(daw_ui_fm_slope_at(0, &shape, 3.0) ==
                          (int)daw_fm_param(0, FM_P_D_SLOPE) &&
                      daw_ui_fm_slope_at(0, &shape, 20.0) < 0,
                  "a segment's slope under a column, the hold none");
  daw_ui_fm_corner_set(fm, 0, &shape, DAW_UI_FM_SUSTAIN, 8.0, 0.25);
  DAW_TEST_ASSERT(fabsf(fm->params[param] - 44.72136f) < 0.01f &&
                      fm->params[daw_fm_param(0, FM_P_SUSTAIN)] == 25.0f,
                  "dragged halfway: the decay the scale's middle, 44.7 ms; the "
                  "sustain a quarter (%g)",
                  (double)fm->params[param]);
  daw_ui_fm_corner_set(fm, 0, &shape, DAW_UI_FM_PEAK, -3.0, 2.0);
  DAW_TEST_ASSERT(fm->params[at] == 0.1f &&
                      fm->params[daw_fm_param(0, FM_P_PEAK)] == 100.0f,
                  "dragged past the edges: clamped");
  DAW_TEST_ASSERT(daw_ui_fm_corner_level(0, DAW_UI_FM_END) < 0 &&
                      daw_ui_fm_corner_level(DAW_UI_FM_PENV, DAW_UI_FM_END) ==
                          FM_PENV + FM_E_END,
                  "an operator ends at 0, the pitch envelope at its end");
  daw_ui_fm_shape(fm, DAW_UI_FM_PENV, 61, &shape);
  DAW_TEST_ASSERT(shape.level[DAW_UI_FM_START] == 0.5 &&
                      shape.level[DAW_UI_FM_PEAK] == 1.0,
                  "the pitch envelope's 0 the middle");
  fm->params[daw_fm_param(0, FM_P_LOOP)] = FM_LOOP_TRIGGER;
  daw_ui_fm_shape(fm, 0, 61, &shape);
  DAW_TEST_ASSERT(shape.x[DAW_UI_FM_HELD] == shape.x[DAW_UI_FM_SUSTAIN],
                  "trigger: nothing held");

  /* B's partials: a saw of 16's recipe, made the user wave, painted */
  fm->params[daw_fm_param(1, FM_P_WAVE)] = FM_WAVE_SAW3 + 4;
  DAW_TEST_ASSERT(!daw_ui_fm_user(fm, 1) &&
                      daw_ui_fm_partial(fm, 1, 4) == 0.25f &&
                      daw_ui_fm_partial(fm, 1, 17) == 0.0f,
                  "saw 16's partials: 1/h to the 16th");
  DAW_TEST_ASSERT(daw_ui_fm_make_user(fm, 1) && daw_ui_fm_user(fm, 1) &&
                      fm->params[daw_fm_partial(1, 4)] == 0.25f &&
                      !daw_ui_fm_make_user(fm, 1),
                  "made the user wave: the recipe its partials, once");
  daw_ui_fm_partial_line(fm, 1, 40, 1.0f, 20, 0.0f);
  DAW_TEST_ASSERT(fm->params[daw_fm_partial(1, 20)] == 0.0f &&
                      fm->params[daw_fm_partial(1, 30)] == 0.5f &&
                      fm->params[daw_fm_partial(1, 40)] == 1.0f,
                  "a drag's line, either way");
  daw_ui_fm_partial_set(fm, 1, 64, 3.0f);
  daw_ui_fm_partial_set(fm, 1, 65, 1.0f);
  DAW_TEST_ASSERT(fm->params[daw_fm_partial(1, 64)] == 1.0f,
                  "clamped; past the 64th nothing");
  daw_ui_fm_partials_clear(fm, 1);
  float w[32];
  float peak = 0.0f;

  daw_ui_fm_wave(fm, 1, w, 32);
  for (int i = 0; i < 32; i++) {
    peak = fabsf(w[i]) > peak ? fabsf(w[i]) : peak;
  }

  DAW_TEST_ASSERT(daw_ui_fm_partial(fm, 1, 1) == 1.0f &&
                      daw_ui_fm_partial(fm, 1, 2) == 0.0f &&
                      fabsf(w[8] - 1.0f) < 1e-3f && fabsf(peak - 1.0f) < 1e-3f,
                  "cleared: a sine, its picture's peak at a quarter");
  fm->params[daw_fm_param(2, FM_P_WAVE)] = FM_WAVE_NOISE;
  daw_ui_fm_partial_set(fm, 2, 3, 0.5f);
  DAW_TEST_ASSERT(daw_ui_fm_partial(fm, 2, 3) == 0.5f &&
                      daw_ui_fm_make_user(fm, 2) &&
                      fm->params[daw_fm_partial(2, 3)] == 0.5f,
                  "noise: the user wave's own partials, kept");

  /* the panel: the algorithm in Voice, waves and envelopes in theirs,
   * the matrix's envelopes as sources (every section open) */
  fm->folded_groups = 0;
  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bell_track->chain, 3, NULL, NULL, 0, 0);

  const DAW_UI_PANEL *panel = &layout.panel[0];
  int pics = 0;
  int srcs = 0;
  int voice = -1;

  for (int k = 0; k < panel->n_views; k++) {
    pics += panel->views[k].pic >= 0;
    srcs += panel->views[k].pic < 0 && panel->views[k].v >= 0;
    voice = panel->views[k].pic == 0 ? k : voice;
  }

  DAW_TEST_ASSERT(pics == 9 && srcs == 3 && voice >= 0 &&
                      fm->type->pictures[0].kind == DAW_PICTURE_ALGORITHM,
                  "nine pictures and the three sources (%d, %d)", pics, srcs);
  const int vi = voice < 0 ? 0 : voice; /* a failed count: still in bounds */
  const DAW_UI_HIT hit =
      daw_ui_hit(&layout, panel->views[vi].row + 1, panel->views[vi].col + 2);

  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_PICTURE && hit.index == 0,
                  "a picture hit as one");
  daw_project_free(project);
}

/* folding (d10a): FM starts with its unused sections folded; a folded
 * group a narrow column without its knobs, hit by its name; a folded
 * device a column of its title, a rack's chain not laid out */
static void test_folding(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *lead_track = daw_track_add(project, "Lead", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *fm = daw_chain_add(&lead_track->chain, "daw.fm");
  const char *const *G = fm->type->groups;
  uint32_t want = 0;

  for (uint32_t g = 0; g < fm->type->n_groups; g++) {
    static const char *const FOLDED[] = {"B",     "C",     "D",      "B env",
                                         "C env", "D env", "Filter", "F env",
                                         "P env", "LFO"};
    for (size_t k = 0; k < sizeof FOLDED / sizeof *FOLDED; k++) {
      want |= !strcmp(G[g], FOLDED[k]) ? 1u << g : 0;
    }
  }

  DAW_TEST_ASSERT(
      fm->folded_groups == want && !fm->folded,
      "a new FM: B, C, D, their envelopes, the filter, F env, P env "
      "and the LFO folded (%#x, %#x)",
      fm->folded_groups, want);

  DAW_UI_LAYOUT layout;
  fm->folded_groups = 0;
  daw_ui_layout(&layout, &lead_track->chain, 3, NULL, NULL, 0, 0);
  const int open_w = layout.panel[0].w;
  const int open_slots = layout.n_slots;
  int bw = 0;

  for (int g = 0; g < layout.panel[0].n_groups; g++) {
    bw =
        layout.panel[0].groups[g].group == 1 ? layout.panel[0].groups[g].w : bw;
  }

  fm->folded_groups = 1u << 1; /* B */
  daw_ui_layout(&layout, &lead_track->chain, 3, NULL, NULL, 0, 0);
  const DAW_UI_PANEL *panel = &layout.panel[0];
  int b = -1;
  int b_knobs = 0;

  for (int g = 0; g < panel->n_groups; g++) {
    b = panel->groups[g].group == 1 ? g : b;
  }

  for (int i = 0; i < layout.n_slots; i++) {
    b_knobs += fm->type->params[layout.slot[i].param].group == 1;
  }

  DAW_TEST_ASSERT(b >= 0 && panel->groups[b].folded &&
                      panel->groups[b].w == DAW_UI_FOLD_W && b_knobs == 0 &&
                      panel->w == open_w - bw + DAW_UI_FOLD_W &&
                      layout.n_slots < open_slots,
                  "B folded: a column of %d, none of its knobs, the panel %d "
                  "narrower",
                  DAW_UI_FOLD_W, bw - DAW_UI_FOLD_W);
  DAW_UI_HIT hit =
      daw_ui_hit(&layout, panel->row + 3, panel->groups[b < 0 ? 0 : b].col + 1);

  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_GROUP && hit.index == 1,
                  "its column: the group's hit");
  hit =
      daw_ui_hit(&layout, panel->row + panel->h - 1, panel->groups[0].col + 1);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_GROUP &&
                      hit.index == (int)panel->groups[0].group,
                  "an open one's name in the bottom edge: its hit");
  hit = daw_ui_hit(&layout, panel->row, panel->col + 6);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_TITLE, "the top edge: the title");
  hit = daw_ui_hit(&layout, panel->row, panel->col + 1);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_POWER, "its switch still the switch");

  fm->folded = 1;
  DAW_DEVICE *rack = daw_chain_add(&lead_track->chain, DAW_EFFECT_RACK);
  DAW_CHAIN *the_chain = daw_rack_add_chain(rack, "One");

  daw_chain_add(the_chain, "daw.delay");
  rack->folded = 1;
  daw_ui_layout(&layout, &lead_track->chain, 3, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(
      layout.n_panels == 2 && layout.n_slots == 0 && layout.panel[0].folded &&
          layout.panel[0].w == DAW_UI_FOLD_W &&
          layout.panel[0].h == 2 + 3 * DAW_UI_SLOT_H &&
          layout.panel[1].folded && layout.panel[1].col == DAW_UI_FOLD_W + 1,
      "both folded: two columns of their titles, no knobs, the "
      "rack's chain not laid out");
  hit = daw_ui_hit(&layout, 5, 1);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_TITLE && hit.panel == 0,
                  "a folded one: its title all down");
  rack->folded = 0;
  daw_ui_layout(&layout, &lead_track->chain, 3, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(layout.n_panels == 3 && layout.n_slots > 0,
                  "unfolded: its chain back");
  daw_project_free(project);
}

/* a device dragged along its chain: the place it'd take, the line there */
static void test_drop(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_CHAIN *chain = &track->chain;

  daw_chain_add(chain, "daw.arpeggiator");
  daw_chain_add(chain, "daw.synth");
  daw_chain_add(chain, "daw.eq3");
  daw_chain_add(chain, "daw.delay");
  DAW_DEVICE *last = daw_chain_add(chain, "daw.utility");
  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, chain, 3, NULL, NULL, 1, 0);
  DAW_TEST_ASSERT(chain->n_devices == 5 &&
                      daw_ui_panel_of(&layout, last) == 4 &&
                      daw_ui_panel_of(&layout, NULL) == -1,
                  "five devices, a panel each");
  const DAW_UI_PANEL *eq = &layout.panel[2];
  const DAW_UI_PANEL *panel = &layout.panel[3];
  const DAW_UI_PANEL *ut = &layout.panel[4];
  int mark = -1;
  size_t to = daw_ui_drop(&layout, chain, 2, panel->col + 3, &mark);

  DAW_TEST_ASSERT(to == 3 && mark == panel->col + panel->w,
                  "onto the next: its place, the line past it");
  to = daw_ui_drop(&layout, chain, 4, eq->col, &mark);
  DAW_TEST_ASSERT(to == 2 && mark == eq->col - 1,
                  "back onto the first effect: the line before it");
  DAW_TEST_ASSERT(daw_ui_drop(&layout, chain, 3, panel->col + 5, &mark) == 3,
                  "over itself: it stays");
  DAW_TEST_ASSERT(daw_ui_drop(&layout, chain, 3, 0, &mark) == 2 &&
                      mark == eq->col - 1,
                  "over the instrument: the first of its own kind");
  DAW_TEST_ASSERT(daw_ui_drop(&layout, chain, 2, layout.w + 50, &mark) == 4 &&
                      mark == ut->col + ut->w,
                  "past them all: the last");
  DAW_TEST_ASSERT(daw_ui_drop(&layout, chain, 0, layout.w, &mark) == 0 &&
                      daw_ui_drop(&layout, chain, 1, 0, &mark) == 1 &&
                      daw_ui_drop(&layout, chain, 9, 0, &mark) == 9,
                  "the only one of its kind stays; none there: nothing");
  DAW_UI_HIT hit = daw_ui_hit(&layout, 0, eq->col + DAW_UI_HANDLE_X);

  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_TITLE && hit.panel == 2,
                  "its handle: the title's hit, not its switch's");
  daw_project_free(project);
}

/* d10d: an effect rack's split points are knobs only while it splits
 * into bands, one between each two */
static int split_knobs(const DAW_UI_LAYOUT *layout, const DAW_DEVICE *rack) {
  int count = 0;
  for (int i = 0; i < layout->n_slots; i++) {
    count += layout->panel[layout->slot[i].panel].dev == rack &&
             daw_rack_split_param(layout->slot[i].param);
  }

  return count;
}

static void test_split_knobs(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *rack = daw_chain_add(&bus_track->chain, DAW_EFFECT_RACK);

  for (int k = 0; k < 3; k++) {
    daw_rack_add_chain(rack, "c");
  }

  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  const int whole = split_knobs(&layout, rack);
  rack->split = DAW_RACK_BANDS;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);
  const int three = split_knobs(&layout, rack);

  for (int k = 0; k < 3; k++) {
    daw_rack_add_chain(rack, "c");
  }

  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);
  const int six = split_knobs(&layout, rack);

  rack->split = DAW_RACK_MID_SIDE;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);
  const int ms = split_knobs(&layout, rack);

  DAW_TEST_ASSERT(whole == 0 && three == 2 && six == 4 && ms == 0,
                  "split knobs: none whole, two for three bands, four for "
                  "six chains (five bands), none mid / side (%d %d %d %d)",
                  whole, three, six, ms);
  daw_project_free(project);
}

/* a device naming its groups (the synth): each from a column of its own,
 * a matrix's sources' views first in theirs, its rows a table after the
 * knobs (named last), the knobs' short names */
static void test_groups(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *lead_track = daw_track_add(project, "Lead", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *synth = daw_chain_add(&lead_track->chain, "daw.synth");
  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &lead_track->chain, 3, NULL, NULL, 0, 0);

  const DAW_UI_PANEL *panel = &layout.panel[0];
  const DAW_DEVICE_TYPE *type = synth->type;
  static const uint32_t ORDER[] = {0, 1, 2, 3, 4, 5, 6, 7, 9};
  /* (the LFOs' points are their editor's: no group on the panel) */
  int ok = panel->n_groups == (int)type->n_groups - 2;
  int cols = 0;

  for (int g = 0; ok && g < 9; g++) {
    ok &= panel->groups[g].group == ORDER[g] &&
          panel->groups[g].col ==
              1 + cols * DAW_UI_SLOT_W + g * DAW_UI_GROUP_GAP &&
          panel->groups[g].w % DAW_UI_SLOT_W == 0;
    cols += panel->groups[g].w / DAW_UI_SLOT_W;
  }

  /* 2 4 2 5 5 4+1 5+1 5+1 5 cells: 1+2+1+2+2+2+2+2+2 columns of three,
   * a gap before each but the first */
  DAW_TEST_ASSERT(ok && cols == 16,
                  "nine knob groups, each from its own "
                  "column (%d columns)",
                  cols);
  DAW_TEST_ASSERT(panel->groups[9].group == 8 &&
                      panel->groups[9].col ==
                          1 + 16 * DAW_UI_SLOT_W + 9 * DAW_UI_GROUP_GAP &&
                      panel->groups[9].w == DAW_UI_MOD_W &&
                      panel->w == 2 + 16 * DAW_UI_SLOT_W +
                                      9 * DAW_UI_GROUP_GAP + DAW_UI_MOD_W,
                  "the matrix a table after them, named last (%d wide)",
                  panel->w);
  DAW_TEST_ASSERT(
      panel->n_views == 3 && panel->views[0].v == 0 &&
          panel->views[0].col == 1 + 8 * DAW_UI_SLOT_W + 5 * DAW_UI_GROUP_GAP &&
          panel->views[0].row == 1 && panel->views[1].v == 1 &&
          panel->views[1].col == 1 + 10 * DAW_UI_SLOT_W + 6 * DAW_UI_GROUP_GAP,
      "Env 2 and the LFOs: their views first in their groups");
  DAW_UI_HIT hit =
      daw_ui_hit(&layout, 2, 1 + 10 * DAW_UI_SLOT_W + 6 * DAW_UI_GROUP_GAP + 3);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_SOURCE && hit.index == 1,
                  "a view hit as its source");
  int src = -1;
  int rows = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    src = layout.slot[i].param == SYN_MOD2_SRC ? i : src;
    rows += layout.slot[i].kind == DAW_UI_SLOT_MOD_SRC;
  }

  DAW_TEST_ASSERT(
      src >= 0 && layout.slot[src].kind == DAW_UI_SLOT_MOD_SRC &&
          layout.slot[src + 1].kind == DAW_UI_SLOT_MOD_DST &&
          layout.slot[src + 2].kind == DAW_UI_SLOT_MOD_AMT &&
          layout.slot[src].row == 3 && layout.slot[src + 1].row == 3 &&
          layout.slot[src + 1].col == panel->mod_col + DAW_UI_MOD_DST_X &&
          layout.slot[src].row_of == 1 && layout.slot[src].h == 1,
      "a matrix row a line: source, target, amount");
  DAW_TEST_ASSERT(rows == 3, "the rows in use and one more (%d)", rows);
  hit = daw_ui_hit(&layout, 3, panel->mod_col + DAW_UI_MOD_AMT_X + 9);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_SLOT && hit.index == src + 2,
                  "an amount hit across its width");
  synth->params[daw_synth_mod_src(9)] = SYN_SRC_ENV2;
  daw_ui_layout(&layout, &lead_track->chain, 1, NULL, NULL, 0, 0);
  panel = &layout.panel[0];
  DAW_TEST_ASSERT(panel->mod_cols == 2,
                  "one knob row: three rows a column, the fourth past them");
  DAW_TEST_ASSERT(
      !strcmp(daw_ui_label(&type->params[SYN_ENV2_A]), "attack") &&
          !strcmp(daw_ui_label(&type->params[SYN_CUTOFF]), "cutoff"),
      "knobs show the short names");
  daw_project_free(project);
}

/* g2: the Multiband Compressor's band display -- its thresholds and splits
 * handles in the picture, not knobs; a press the nearest's; a track's
 * places and values; the parts at each height; the readings falling away */
static void test_bands(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *multiband = daw_chain_add(&bus_track->chain, "daw.multiband");
  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  const DAW_UI_PANEL *panel = &layout.panel[0];
  DAW_UI_BANDS bands;
  DAW_TEST_ASSERT(
      daw_ui_bands(multiband, &multiband->type->pictures[0], &bands) &&
          bands.n == 3 && bands.split[0] == MB_LOW_SPLIT &&
          bands.split[1] == MB_HIGH_SPLIT &&
          bands.above[0] == daw_mb_param(0, MB_ABOVE) &&
          bands.below[2] == daw_mb_param(2, MB_BELOW),
      "its handles: the splits, each band's thresholds");

  int handles = 0;
  int knobs = 0;
  int first = -1;
  int split_on_knob = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout.slot[i];
    if (slot->kind == DAW_UI_SLOT_HANDLE) {
      first = first < 0 ? i : first;
      handles++;
    }

    else {
      knobs++;
      split_on_knob |= slot->param == MB_LOW_SPLIT ||
                       slot->param == daw_mb_param(1, MB_ABOVE);
    }
  }

  /* (Global's four, the low band's six, Lift's two) */
  DAW_TEST_ASSERT(handles == 8 && knobs == 12 && !split_on_knob && first == 0 &&
                      daw_ui_slot_knob(&layout.slot[0]),
                  "8 handles first (the keys reach them before the knobs), "
                  "%d knobs (the low band's alone), none of them a handle's",
                  knobs);
  DAW_UI_BANDS_GEO bands_geo;
  daw_ui_bands_geo(3, panel->views[0].w, panel->views[0].h, &bands_geo);

  const DAW_UI_SLOT *lo_split = &layout.slot[0];
  const DAW_UI_SLOT *mid_above = &layout.slot[4];

  DAW_TEST_ASSERT(
      panel->n_views == 1 && panel->views[0].w == 5 * DAW_UI_SLOT_W &&
          panel->views[0].h == 3 * DAW_UI_SLOT_H && bands_geo.lines == 3 &&
          bands_geo.labels && bands_geo.axis == 11 && bands_geo.band[2] == 2 &&
          bands_geo.band[0] == 8 && lo_split->row == 1 && lo_split->h == 2 &&
          lo_split->col == 1 + bands_geo.track_col &&
          lo_split->w == bands_geo.track_w && mid_above->row == 1 + 5 &&
          mid_above->param == daw_mb_param(1, MB_ABOVE) && mid_above->h == 3,
      "the picture the panel's height, 5 slots across: the "
      "crossover's two rows, three a band (the high on top), the "
      "scale");
  multiband->band = 1;

  {
    DAW_UI_LAYOUT mid;
    daw_ui_layout(&mid, &bus_track->chain, 3, NULL, NULL, 0, 0);

    int low = 0;
    int mids = 0;

    for (int i = 0; i < mid.n_slots; i++) {
      low += mid.slot[i].param == daw_mb_param(0, MB_IN);
      mids += mid.slot[i].param == daw_mb_param(1, MB_IN);
    }

    DAW_TEST_ASSERT(!low && mids == 1 && mid.panel[0].n_groups == 3 &&
                        mid.slot[4].param == layout.slot[4].param,
                    "the middle band picked: its knobs, the handles where "
                    "they were");
  }

  multiband->band = 0;
  /* the crossover by log: 20 Hz its first column, 20 kHz its last */
  const double x500 = daw_ui_handle_x(lo_split, 500.0f);
  DAW_TEST_ASSERT(
      daw_ui_handle_x(lo_split, 20.0f) == 0.0 &&
          daw_ui_handle_x(lo_split, 20000.0f) == lo_split->w - 1 &&
          fabsf(daw_ui_handle_value(lo_split, x500) - 500.0f) < 0.01f &&
          fabs(daw_ui_handle_x(mid_above, -40.0f) - (lo_split->w - 1) / 2.0) <
              1e-9,
      "a track's places and values: Hz by log, dB straight");
  /* 500 Hz is nearer the low split (120 Hz) than the high (2.5 kHz) */
  DAW_UI_HIT hit = daw_ui_hit(&layout, 1, lo_split->col + (int)lround(x500));

  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_SLOT && hit.index == 0,
                  "the crossover pressed: the nearer split (%d)", hit.index);
  hit = daw_ui_hit(&layout, 2, lo_split->col + lo_split->w - 2);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_SLOT && hit.index == 1,
                  "its labels' row too: near the top, the high split");
  /* the middle band: -20 dB nearer its above (0 dB) than its below (-80) */
  hit =
      daw_ui_hit(&layout, mid_above->row + 2,
                 mid_above->col + (int)lround(daw_ui_handle_x(mid_above, -20)));
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_SLOT && hit.index == 4,
                  "a band's rows: its nearer threshold");
  multiband->params[daw_mb_param(1, MB_BELOW)] = -30.0f;
  hit =
      daw_ui_hit(&layout, mid_above->row,
                 mid_above->col + (int)lround(daw_ui_handle_x(mid_above, -25)));
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_SLOT && hit.index == 5,
                  "its below moved to -30: nearer at -25");
  hit = daw_ui_hit(&layout, mid_above->row, 1);
  DAW_TEST_ASSERT(hit.kind != DAW_UI_HIT_SLOT, "its name: no handle");
  /* lower: two rows a band (no figures), then one */
  daw_ui_bands_geo(3, 32, 8, &bands_geo);
  DAW_TEST_ASSERT(bands_geo.lines == 2 && bands_geo.labels &&
                      bands_geo.axis < 0 && bands_geo.band[2] == 2 &&
                      bands_geo.band[0] == 6,
                  "two knob rows: a band its track and the level after");
  daw_ui_bands_geo(3, 24, 4, &bands_geo);
  DAW_TEST_ASSERT(bands_geo.lines == 1 && !bands_geo.labels &&
                      bands_geo.axis < 0 && bands_geo.band[2] == 1 &&
                      bands_geo.band[0] == 3 &&
                      bands_geo.track_w == 24 - DAW_UI_BANDS_NAME_W - 1,
                  "one: a row each, under the crossover");
  daw_ui_layout(&layout, &bus_track->chain, 1, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(layout.slot[0].kind == DAW_UI_SLOT_HANDLE &&
                      layout.slot[0].h == 1 && layout.slot[4].row == 1 + 2 &&
                      layout.slot[4].h == 1,
                  "the handles where the picture puts them at one row");
  /* not playing: nothing; a level shown falls away */
  DAW_UI_BANDS_SHOWN bands_shown = {0};

  daw_ui_bands_update(&bands_shown, multiband->type, NULL, 0.03);
  DAW_TEST_ASSERT(bands_shown.live && isinf(bands_shown.level[0]) &&
                      bands_shown.gain[0] == 0.0f,
                  "never played: no level, no gain");
  bands_shown.level[1] = -10.0f;
  bands_shown.gain[1] = -6.0f;
  daw_ui_bands_update(&bands_shown, multiband->type, NULL, 0.25);
  DAW_TEST_ASSERT(fabsf(bands_shown.level[1] + 16.0f) < 1e-4f &&
                      fabsf(bands_shown.gain[1]) < 1e-6f,
                  "stopped: the level falls (%.2f), the gain back to none",
                  bands_shown.level[1]);
  /* the bars as pixels: 41 cells of 10 x 20 px -- 2 dB a cell, a cell's
   * middle its dB -- -8 dB coming in, 4 taken off; above -20, below -60 */
  DAW_TEST_ASSERT(daw_ui_bands_zone(-12.5f) == 0 &&
                      daw_ui_bands_zone(-12.0f) == 1 &&
                      daw_ui_bands_zone(-3.0f) == 2,
                  "the zones: green, yellow from -12 dB, red from -3");
  enum { COLS = 41, CW = 10, CH = 20 };
  static unsigned char px[COLS * CW * 2 * CH * 4];
  const DAW_UI_BANDS_COLORS *bands_colors = &daw_ui_bands_colors;
  const DAW_UI_BAND_PAINT paint = {-8.0f, -4.0f, -20.0f, -60.0f, 2, 0, 0.0f, 0};
  daw_ui_bands_paint(&paint, bands_colors, COLS, 2, CW, CH, px);
  /* the px at dB (a cell's middle), y down */
#define PX(db, y)                                                              \
  (px + 4 * ((size_t)(y) * COLS * CW +                                         \
             (size_t)lround(((db) + 80.0) / 2.0 * CW + CW / 2.0)))
  const int bar_y = CH / 2 - 2;
  const int out_y = CH + CH / 2 - 2;

  DAW_TEST_ASSERT(!memcmp(PX(-30, bar_y), bands_colors->zone[0], 3) &&
                      !memcmp(PX(-9, bar_y), bands_colors->zone[1], 3) &&
                      memcmp(PX(-7, bar_y), bands_colors->zone[1], 3) &&
                      !memcmp(PX(-13, out_y), bands_colors->zone[0], 3) &&
                      !memcmp(PX(-10, out_y), bands_colors->taken, 3) &&
                      memcmp(PX(-7, out_y), bands_colors->taken, 3),
                  "coming in to -8 dB, yellow past -12; after its gain to "
                  "-12, the 4 taken off grey");
  DAW_TEST_ASSERT(!memcmp(PX(-60, 2 * CH - 1), bands_colors->focus, 3) &&
                      !memcmp(PX(-20, 2 * CH - 1), bands_colors->squash, 3) &&
                      PX(-20, 0)[3] == 0xff,
                  "its thresholds lines down it, the focused below lit");
#undef PX
  daw_project_free(project);
}

/* g2: the Multiband Compressor LP's -- a band's threshold and its
 * limiter's the handles, none below; as many bands as its count, their
 * splits between; the bands past it not on the panel; the limiter's
 * zone painted while it's on, its line grey while off */
static void test_bands_lp(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *mbdynamics = daw_chain_add(&bus_track->chain, "daw.mbdynamics");
  DAW_UI_BANDS bands;
  DAW_TEST_ASSERT(
      daw_ui_bands(mbdynamics, &mbdynamics->type->pictures[0], &bands) &&
          bands.n == 4 && bands.split[2] == MBD_SPLIT + 2 &&
          bands.above[3] == MBD_BAND(3) + MBD_THRESHOLD &&
          bands.lim[0] == MBD_BAND(0) + MBD_LIM_THRESHOLD &&
          bands.lim_on[1] == MBD_BAND(1) + MBD_LIM_ON &&
          bands.below[0] == DAW_UI_BANDS_NONE,
      "four bands: its splits, each band's threshold and its limiter's");

  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  int handles = 0;
  int knobs = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    handles += layout.slot[i].kind == DAW_UI_SLOT_HANDLE;
    knobs += layout.slot[i].kind == DAW_UI_SLOT_KNOB;
  }

  DAW_UI_BANDS_GEO bands_geo;
  const DAW_UI_PANEL *panel = &layout.panel[0];

  daw_ui_bands_geo(4, panel->views[0].w, panel->views[0].h, &bands_geo);
  /* (its bands, the low band's eleven, Out's three) */
  DAW_TEST_ASSERT(
      handles == 11 && knobs == 15 && layout.panel[0].n_groups == 3 &&
          layout.slot[3].param == MBD_BAND(3) + MBD_THRESHOLD &&
          layout.slot[3].row == 1 + bands_geo.band[3] &&
          layout.slot[4].param == MBD_BAND(3) + MBD_LIM_THRESHOLD &&
          layout.slot[10].param == MBD_BAND(0) + MBD_LIM_THRESHOLD &&
          layout.slot[10].row == 1 + bands_geo.band[0],
      "11 handles (%d knobs, the low band's alone): the splits, "
      "then the high band's two on its track ... the low band's "
      "on its",
      knobs);
  DAW_TEST_ASSERT(
      daw_ui_bands_band_of(mbdynamics, MBD_BAND(2) + MBD_LIM_THRESHOLD) == 2 &&
          daw_ui_bands_band_of(mbdynamics, MBD_BAND(0) + MBD_THRESHOLD) == 0 &&
          daw_ui_bands_band_of(mbdynamics, MBD_SPLIT) < 0 &&
          daw_ui_bands_band_of(mbdynamics, MBD_BAND(1) + MBD_RATIO) < 0,
      "a threshold's band; a split's and a knob's none");
  /* the fourth band picked, then two bands: the second's knobs */
  mbdynamics->band = 3;
  mbdynamics->params[MBD_N_BANDS] = 2;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);
  handles = 0;
  int others = 0;
  int second = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    const uint32_t q = layout.slot[i].param;
    handles += layout.slot[i].kind == DAW_UI_SLOT_HANDLE;
    others |= layout.slot[i].kind == DAW_UI_SLOT_KNOB && q >= MBD_BAND0 &&
              q < MBD_DETECTOR && (q < MBD_BAND(1) || q >= MBD_BAND(2));
    second += q == MBD_BAND(1) + MBD_RATIO;
  }

  daw_ui_bands(mbdynamics, &mbdynamics->type->pictures[0], &bands);
  DAW_TEST_ASSERT(bands.n == 2 && handles == 5 &&
                      layout.slot[0].param == MBD_SPLIT &&
                      layout.slot[1].param == MBD_BAND(1) + MBD_THRESHOLD &&
                      daw_ui_bands_selected(mbdynamics) == 1 && second == 1 &&
                      !others && layout.panel[0].n_groups == 3 &&
                      !strcmp(daw_ui_bands_name(1, 2), "High") &&
                      !strcmp(daw_ui_bands_name(0, 1), "All"),
                  "two bands: a split, their four thresholds; the fourth "
                  "picked, the second's knobs (the high one now)");
  /* the pixels: above -30, the limiter's at -10; nothing coming in */
  enum { COLS = 41, CW = 10, CH = 20 };
  static unsigned char px[COLS * CW * 2 * CH * 4];
  const DAW_UI_BANDS_COLORS *bands_colors = &daw_ui_bands_colors;
  DAW_UI_BAND_PAINT paint = {-INFINITY, 0.0f, -30.0f, -INFINITY,
                             0,         0,    -10.0f, 1};
  daw_ui_bands_paint(&paint, bands_colors, COLS, 2, CW, CH, px);
#define PX(db, y)                                                              \
  (px + 4 * ((size_t)(y) * COLS * CW +                                         \
             (size_t)lround(((db) + 80.0) / 2.0 * CW + CW / 2.0)))
  const int y = CH / 2 + 3; /* off the track's line */
  const int past_lim =
      PX(-6, y)[0] > bands_colors->bg[0] && PX(-6, y)[0] != PX(-20, y)[0];

  DAW_TEST_ASSERT(!memcmp(PX(-60, y), bands_colors->bg, 3) && past_lim &&
                      !memcmp(PX(-10, 2 * CH - 1), bands_colors->limit, 3) &&
                      !memcmp(PX(-30, 2 * CH - 1), bands_colors->squash, 3),
                  "no lift under; over the threshold tinted, over the "
                  "limiter's more; their lines");
  paint.lim_is = 2;
  daw_ui_bands_paint(&paint, bands_colors, COLS, 2, CW, CH, px);
  DAW_TEST_ASSERT(!memcmp(PX(-10, 2 * CH - 1), bands_colors->track, 3) &&
                      !memcmp(PX(-6, y), PX(-20, y), 3),
                  "its limiter off: its line grey, no zone of its own");
#undef PX
  daw_project_free(project);
}

/* g2: the Parametric EQ's curve -- a node a band, its frequency and gain
 * a pair of handles (a cut's frequency alone); a press the nearest node's,
 * both ways; the curve first, then Out's knobs, then the picked band's;
 * its response in braille */
/* g2: the dynamics' transfer curve -- the Compressor's threshold across
 * its plot, the Dynamics' two, the Limiter's ceiling up it; a press the
 * nearest; the curve's rows, the way each moves a level, the meter, the
 * readings falling, the pixels */
/* the device views' pen: a line across longer than it holds, whole on
 * its row; a colour from a point on; a lift a gap */
static void test_pen(void) {
  enum { W = 1200, H = 8 };
  static unsigned char px[W * H * 4];
  static const unsigned char color_a[3] = {200, 100, 50};
  static const unsigned char color_b[3] = {50, 100, 200};
  memset(px, 0, sizeof px);
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, px, W, H, 1.0, color_a);

  for (int x = 0; x < W; x++) {
    daw_ui_pen_color(&pen, x < 700 ? color_a : color_b);
    daw_ui_pen_to(&pen, x, 3.0);
  }

  daw_ui_pen_lift(&pen);
#define PEN_PX(x, y) (px + 4 * ((size_t)(y) * W + (size_t)(x)))
  int whole = 1;
  int beside = 0;

  for (int x = 0; x < W; x++) {
    whole &= !memcmp(PEN_PX(x, 3), x < 699 ? color_a : color_b, 3) &&
             PEN_PX(x, 3)[3] == 255;
    beside |= PEN_PX(x, 2)[3] || PEN_PX(x, 4)[3];
  }

  DAW_TEST_ASSERT(whole && !beside,
                  "1200 points (the pen holds %d): the row whole, nothing "
                  "beside; the colour from the last point on (the join "
                  "the new one's)",
                  DAW_UI_PEN_MAX);
  memset(px, 0, sizeof px);
  daw_ui_pen_begin(&pen, px, W, H, 1.0, color_a);

  for (int x = 0; x < 40; x++) {
    if (x == 20) {
      daw_ui_pen_lift(&pen);
    }

    daw_ui_pen_to(&pen, x < 20 ? x : x + 5, 3.0);
  }

  daw_ui_pen_lift(&pen);
  DAW_TEST_ASSERT(PEN_PX(19, 3)[3] == 255 && PEN_PX(22, 3)[3] == 0 &&
                      PEN_PX(25, 3)[3] == 255,
                  "lifted: a gap");
  memset(px, 0, sizeof px);
  daw_ui_pen_line(px, W, H, 0.0, 0.0, 7.0, 7.0, 1.0, color_b);
  DAW_TEST_ASSERT(!memcmp(PEN_PX(4, 4), color_b, 3) && PEN_PX(5, 4)[3] > 0 &&
                      PEN_PX(5, 4)[3] < 255,
                  "a slanted line: whole on it, its edge partly covered");
  /* a ramp a px at a time: one segment, the same px as the line whole;
   * a point past the tolerance a corner kept */
  static unsigned char px2[W * H * 4];

  memset(px, 0, sizeof px);
  memset(px2, 0, sizeof px2);
  daw_ui_pen_begin(&pen, px, W, H, 1.5, color_a);

  for (int x = 0; x <= 600; x++) {
    daw_ui_pen_to(&pen, x, 1.0 + 5.0 * x / 600.0);
  }

  daw_ui_pen_lift(&pen);
  daw_ui_pen_line(px2, W, H, 0.0, 1.0, 600.0, 6.0, 1.5, color_a);
  const int same = !memcmp(px, px2, sizeof px);

  daw_ui_pen_begin(&pen, px, W, H, 1.5, color_a);
  daw_ui_pen_to(&pen, 0.0, 1.0);
  daw_ui_pen_to(&pen, 300.0, 1.0 + DAW_UI_PEN_TOL * 3);
  daw_ui_pen_to(&pen, 600.0, 1.0);
  DAW_TEST_ASSERT(same && pen.n == 3,
                  "a ramp a px at a time: the line whole; a bend past %.1f "
                  "px kept",
                  DAW_UI_PEN_TOL);
  daw_ui_pen_lift(&pen);
#undef PEN_PX
}

static void test_transfer(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *compressor = daw_chain_add(&bus_track->chain, "daw.compressor");
  DAW_UI_TRANSFER transfer;
  DAW_TEST_ASSERT(
      daw_ui_transfer(compressor, &compressor->type->pictures[0], &transfer) &&
          transfer.n == 1 && transfer.param[0] == COMP_THRESHOLD &&
          transfer.kind[0] == DAW_UI_TRANSFER_ABOVE &&
          transfer.lo_db == -60.0f && transfer.ret == DAW_UI_TRANSFER_NONE,
      "the Compressor's: its threshold, on -60 .. 0 dB");

  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  int at = -1;
  int knob = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    at = layout.slot[i].kind == DAW_UI_SLOT_HANDLE ? i : at;
    knob += layout.slot[i].kind == DAW_UI_SLOT_KNOB &&
            layout.slot[i].param == COMP_THRESHOLD;
  }

  const DAW_UI_PANEL *panel = &layout.panel[0];
  DAW_UI_TRANSFER_GEO transfer_geo;
  daw_ui_transfer_geo(panel->views[0].w, panel->views[0].h, &transfer_geo);
  DAW_TEST_ASSERT(
      at >= 0 && !knob && layout.slot[at].param == COMP_THRESHOLD &&
          !layout.slot[at].axis && layout.slot[at].w == transfer_geo.plot_w &&
          layout.slot[at].h == transfer_geo.plot_h && panel->views[0].w == 24 &&
          transfer_geo.plot_w == 20 && transfer_geo.plot_h == 10 &&
          transfer_geo.meter_col == 21 && transfer_geo.figures == 0 &&
          transfer_geo.axis == 11,
      "a handle across its 20 x 10 plot, no knob; the meter "
      "after it");
  const DAW_UI_SLOT *slot = &layout.slot[at < 0 ? 0 : at];
  const int x = (int)lround(daw_ui_handle_x(slot, -30.0f));

  DAW_TEST_ASSERT(fabsf(daw_ui_handle_value(slot, x) + 30.0f) < 2.0f &&
                      daw_ui_hit(&layout, slot->row + 4, slot->col + 2).index ==
                          at,
                  "-30 dB halfway across; a press anywhere on it its");
  /* the curve: 4:1 at -18, a 6 dB knee -- under the unity line at the
   * top right, on it at the foot */
  enum { W = 20, H = 10 };
  uint32_t curve[W * H];
  uint32_t unity[W * H];

  daw_ui_transfer_braille(compressor, &transfer, 0, W, H, curve);
  daw_ui_transfer_braille(compressor, &transfer, 1, W, H, unity);
  DAW_TEST_ASSERT(unity[W - 1] && !curve[W - 1] && curve[9 * W] &&
                      unity[9 * W] && curve[9 * W] == unity[9 * W],
                  "pulled down over the threshold, the unity line under it");
  DAW_TEST_ASSERT(daw_ui_transfer_way(compressor, &transfer, 0) == -1 &&
                      fabsf(daw_ui_transfer_db(compressor, -40.0f) + 40.0f) <
                          0.01f,
                  "it pulls down past it; -40 dB untouched");
  DAW_TEST_ASSERT(daw_ui_transfer_meter(-12.0f, 8) == 32 &&
                      daw_ui_transfer_meter(-100.0f, 8) == 64 &&
                      daw_ui_transfer_meter(3.0f, 8) == 8,
                  "the meter: 12 dB half of it, a cut past its scale whole, "
                  "a lift its size");
  /* the readings: none, a level falling 24 dB/s once they stop */
  DAW_UI_TRANSFER_SHOWN transfer_shown = {0};

  daw_ui_transfer_update(&transfer_shown, compressor->type, NULL, 0.1);
  DAW_TEST_ASSERT(!isfinite(transfer_shown.level) &&
                      transfer_shown.gain == 0.0f,
                  "nothing playing");
  transfer_shown.level = -10.0f;
  transfer_shown.gain = -6.0f;
  daw_ui_transfer_update(&transfer_shown, compressor->type, NULL, 0.5);
  DAW_TEST_ASSERT(fabsf(transfer_shown.level + 22.0f) < 0.01f &&
                      fabsf(transfer_shown.gain + 0.0f) < 0.01f,
                  "falling: %.1f dB, its gain back to %.1f",
                  (double)transfer_shown.level, (double)transfer_shown.gain);
  /* the pixels: its threshold's line, the zone past it tinted, the curve
   * (anti-aliased: whole in a pixel by where it passes) */
  enum { CW = 8, CH = 16, IW = W + 3 };
  static unsigned char px[IW * CW * H * CH * 4];
  const DAW_UI_TRANSFER_COLORS *transfer_colors = &daw_ui_transfer_colors;

  transfer_shown.level = -6.0f;
  transfer_shown.gain = -6.0f;
  daw_ui_transfer_paint(compressor, &transfer, &transfer_shown, -1, 0,
                        transfer_colors, W, W + 1, IW, H, CW, CH, px);
#define TPX(x, y) (px + 4 * ((size_t)(y) * IW * CW + (size_t)(x)))
  const int tx =
      (int)lround((daw_ui_transfer_at(&transfer, -18.0f, W) + 0.5) * CW);
  const int cy =
      (int)lround((H - 0.5 -
                   daw_ui_transfer_at(
                       &transfer, daw_ui_transfer_db(compressor, -40.0f), H)) *
                  CH);
  const int cx =
      (int)lround((daw_ui_transfer_at(&transfer, -40.0f, W) + 0.5) * CW);
  DAW_TEST_ASSERT(
      memcmp(TPX(tx, H * CH / 2), transfer_colors->squash, 3) == 0 &&
          memcmp(TPX(tx + 3 * CW, 2), transfer_colors->bg, 3) != 0 &&
          (memcmp(TPX(cx, cy - 1), transfer_colors->line, 3) == 0 ||
           memcmp(TPX(cx, cy), transfer_colors->line, 3) == 0 ||
           memcmp(TPX(cx, cy + 1), transfer_colors->line, 3) == 0) &&
          memcmp(TPX((W + 1) * CW + 4, 2), transfer_colors->squash, 3) == 0 &&
          memcmp(TPX((W + 1) * CW + 4, H * CH - 2), transfer_colors->track,
                 3) == 0,
      "its line, the squash's tint past it, the curve; the meter "
      "lit from its head, unlit at its foot");
#undef TPX
  /* the Dynamics: its low and high, a press nearer the low its */
  DAW_DEVICE *dynamics = daw_chain_add(&bus_track->chain, "daw.dynamics");

  dynamics->params[UD_LOW_RATIO] = 2.0f;
  daw_ui_transfer(dynamics, &dynamics->type->pictures[0], &transfer);
  const int up = daw_ui_transfer_way(dynamics, &transfer, 0);

  dynamics->params[UD_LOW_RATIO] = 0.5f;
  DAW_TEST_ASSERT(transfer.n == 2 &&
                      transfer.kind[0] == DAW_UI_TRANSFER_BELOW &&
                      transfer.kind[1] == DAW_UI_TRANSFER_ABOVE && up == 1 &&
                      daw_ui_transfer_way(dynamics, &transfer, 0) == -1 &&
                      daw_ui_transfer_way(dynamics, &transfer, 1) == 0,
                  "the Dynamics': under its low a lift at 2:1, a cut at "
                  "1:2; its high at 1:1 nothing");
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);
  int lo_at = -1;
  int hi_at = -1;
  int views = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    lo_at =
        layout.slot[i].param == UD_LOW && layout.slot[i].panel == 1 ? i : lo_at;
    hi_at = layout.slot[i].param == UD_HIGH && layout.slot[i].panel == 1
                ? i
                : hi_at;
  }

  for (int v2 = 0; v2 < layout.panel[1].n_views; v2++) {
    views += layout.panel[1].views[v2].pic == 0;
  }

  const DAW_UI_SLOT *low_slot = &layout.slot[lo_at < 0 ? 0 : lo_at];
  const int lx = (int)lround(daw_ui_handle_x(low_slot, -40.0f));
  DAW_TEST_ASSERT(
      lo_at >= 0 && hi_at >= 0 && views == 1 &&
          daw_ui_hit(&layout, low_slot->row + 3, low_slot->col + lx - 1)
                  .index == lo_at,
      "both across; its picture once (its group comes twice); "
      "a press by the low its");
  /* the Limiter: its ceiling up the plot, pressed by the rows */
  DAW_DEVICE *limiter = daw_chain_add(&bus_track->chain, "daw.limiter");
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);
  int c_at = -1;

  for (int i = 0; i < layout.n_slots; i++) {
    c_at = layout.slot[i].param == LIM_CEILING && layout.slot[i].panel == 2
               ? i
               : c_at;
  }

  const DAW_UI_SLOT *cs = &layout.slot[c_at < 0 ? 0 : c_at];
  DAW_TEST_ASSERT(
      c_at >= 0 && cs->axis == 1 && !cs->pair &&
          daw_ui_hit(&layout, cs->row + 1, cs->col + 3).index == c_at &&
          fabsf(daw_ui_handle_value(cs, cs->h - 1) - 0.0f) < 1e-6f &&
          fabsf(daw_ui_transfer_db(limiter, -10.0f) + 10.0f) < 1e-6f &&
          fabsf(daw_ui_transfer_db(limiter, 0.0f) + 0.3f) < 1e-6f,
      "the Limiter's ceiling up the plot, pressed; its curve "
      "stops at it");
  daw_project_free(project);
}

/* g2: the Graphic EQ's bars -- the shown curve's 31 bands, each a handle
 * up its column; B's when picked; the tabs; the bars' eighths; the pixels */
static void test_bars(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *graphiceq = daw_chain_add(&bus_track->chain, "daw.graphiceq");
  DAW_UI_BARS other_bars;
  DAW_TEST_ASSERT(
      daw_ui_bars(graphiceq, &graphiceq->type->pictures[0], &other_bars) &&
          other_bars.n == 31 && other_bars.curve == 0 &&
          other_bars.param[0] == GEQ_A0 &&
          other_bars.other[30] == GEQ_B0 + 30 && other_bars.range == 16.0f &&
          !strcmp(daw_ui_bars_name(graphiceq, 1), "Side") &&
          fabsf(daw_ui_bars_hz(17) - 1000.0f) < 1e-3f,
      "curve A's bands shown, B's behind; Mid / Side");

  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  int bars = 0;
  int cols = 1;
  int knobs = 0;
  int first = -1;

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout.slot[i];
    if (slot->kind == DAW_UI_SLOT_HANDLE) {
      first = first < 0 ? i : first;
      cols &= slot->axis == 1 && slot->draw && slot->w == 1 &&
              slot->col == layout.slot[first].col + (i - first) &&
              slot->param == (uint32_t)(GEQ_A0 + (i - first));
      bars++;
    }

    knobs += slot->kind == DAW_UI_SLOT_KNOB;
  }

  const DAW_UI_PANEL *panel = &layout.panel[0];
  DAW_UI_BARS_GEO bars_geo;
  daw_ui_bars_geo(panel->views[0].w, panel->views[0].h, 31, &bars_geo);
  DAW_TEST_ASSERT(bars == 31 && cols && knobs == 3 && panel->views[0].w == 40 &&
                      bars_geo.plot_w == 31 && bars_geo.plot_h == 10 &&
                      bars_geo.plot_col == 4 && bars_geo.tabs == 0 &&
                      bars_geo.axis == 11,
                  "31 bars side by side, drawn; Out's three knobs; 40 "
                  "columns");
  const DAW_UI_SLOT *s0 = &layout.slot[first < 0 ? 0 : first];

  DAW_TEST_ASSERT(daw_ui_hit(&layout, s0->row, s0->col + 5).index ==
                          first + 5 &&
                      fabsf(daw_ui_handle_value(s0, s0->h - 1) - 16.0f) < 1e-6f,
                  "a press on a column its band; its top +16 dB");
  DAW_TEST_ASSERT(daw_ui_bars_tab(&bars_geo, 0, bars_geo.tab_col[1] + 1) == 1 &&
                      daw_ui_bars_tab(&bars_geo, 0, bars_geo.tab_col[0]) == 0 &&
                      daw_ui_bars_tab(&bars_geo, 1, bars_geo.tab_col[1]) == -1,
                  "the tabs");
  graphiceq->band = 1;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);
  int b_first = -1;

  for (int i = 0; i < layout.n_slots && b_first < 0; i++) {
    b_first = layout.slot[i].kind == DAW_UI_SLOT_HANDLE ? i : -1;
  }

  DAW_TEST_ASSERT(b_first >= 0 && layout.slot[b_first].param == GEQ_B0 &&
                      daw_ui_bands_band_of(graphiceq, GEQ_B0 + 3) == 1 &&
                      daw_ui_bands_band_of(graphiceq, GEQ_A0 + 3) == 0,
                  "B picked: its bands the handles");
  DAW_TEST_ASSERT(daw_ui_bars_eighths(16.0f, 16.0f, 10) == 36 &&
                      daw_ui_bars_eighths(-8.0f, 16.0f, 10) == -18 &&
                      daw_ui_bars_eighths(40.0f, 16.0f, 10) == 36,
                  "a bar's eighths: the top's middle at +16, half down");
  /* the pixels: B shown; band 4 lifted 8 dB, band 20 cut 8, A behind */
  graphiceq->params[GEQ_B0 + 4] = 8.0f;
  graphiceq->params[GEQ_B0 + 20] = -8.0f;
  daw_ui_bars(graphiceq, &graphiceq->type->pictures[0], &other_bars);
  enum { CW = 8, CH = 16 };
  static unsigned char px[31 * CW * 10 * CH * 4];
  const DAW_UI_BARS_COLORS *bars_colors = &daw_ui_bars_colors;

  daw_ui_bars_paint(graphiceq, &other_bars, &bars_geo, NULL, 20, 0, bars_colors,
                    CW, CH, px);
#define BPX(x, y) (px + 4 * ((size_t)(y) * 31 * CW + (size_t)(x)))
  DAW_TEST_ASSERT(
      memcmp(BPX(4 * CW + 4, 10 * CH / 2 - 20), bars_colors->lift, 3) == 0 &&
          memcmp(BPX(20 * CW + 4, 10 * CH / 2 + 20), bars_colors->focus, 3) ==
              0 &&
          memcmp(BPX(4 * CW + 4, 10 * CH / 2 + 20), bars_colors->lift, 3) &&
          memcmp(BPX(10 * CW + 4, 10), bars_colors->bg, 3) == 0,
      "band 4's bar up in the lift's, 20's (focused) down; "
      "nothing over the flat ones");
#undef BPX
  daw_project_free(project);
}

/* g2: the Vocoder's filterbank -- its low and high across the plot, its
 * gate up it; Noise's knobs for the noise carrier, Tracking's for pitch
 * tracking; each group once (its Vocodex knobs gathered into theirs); a
 * band's column; readings falling; the pixels */
/* g2: the Saturation's curve -- its drive up the plot and its bias across
 * it as handles, no knobs; the curve against the dry line; the input's
 * peak falling; the pixels */
static void test_shaper(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *saturator = daw_chain_add(&bus_track->chain, "daw.saturator");
  DAW_UI_SHAPER shaper;
  DAW_TEST_ASSERT(
      daw_ui_shaper(saturator, &saturator->type->pictures[0], &shaper) &&
          shaper.drive == SAT_DRIVE && shaper.bias == SAT_BIAS,
      "its drive and bias");

  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  int dr = -1;
  int bi = -1;
  int knob = 0;
  int curve = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout.slot[i];
    dr = slot->kind == DAW_UI_SLOT_HANDLE && slot->param == SAT_DRIVE ? i : dr;
    bi = slot->kind == DAW_UI_SLOT_HANDLE && slot->param == SAT_BIAS ? i : bi;
    knob += slot->kind == DAW_UI_SLOT_KNOB &&
            (slot->param == SAT_DRIVE || slot->param == SAT_BIAS);
    curve += slot->kind == DAW_UI_SLOT_KNOB && slot->param == SAT_CURVE;
  }

  const DAW_UI_PANEL *panel = &layout.panel[0];
  DAW_UI_SHAPER_GEO shaper_geo;
  daw_ui_shaper_geo(panel->views[0].w, panel->views[0].h, &shaper_geo);
  DAW_TEST_ASSERT(dr >= 0 && bi >= 0 && !knob && curve == 1 &&
                      layout.slot[dr].axis && !layout.slot[bi].axis &&
                      layout.slot[bi].w == shaper_geo.plot_w &&
                      layout.slot[dr].h == shaper_geo.plot_h &&
                      panel->n_groups == 2 && shaper_geo.figures == 0,
                  "the drive up its plot, the bias across, no knobs; the "
                  "curve a knob; Shaper and Out");
  /* a press low on the plot's right edge: the drive, put there */
  const DAW_UI_SLOT *slot = &layout.slot[dr < 0 ? 0 : dr];
  DAW_TEST_ASSERT(daw_ui_hit(&layout, slot->row + slot->h - 1,
                             slot->col + shaper_geo.plot_w - 1)
                              .index == dr &&
                      fabsf(daw_ui_handle_value(slot, 0.0) + 12.0f) < 0.01f,
                  "a press at its foot by the edge the drive's: -12 dB");
  const DAW_UI_SLOT *bs = &layout.slot[bi < 0 ? 0 : bi];

  DAW_TEST_ASSERT(
      daw_ui_hit(&layout, bs->row + 1, bs->col + shaper_geo.plot_w / 2).index ==
          bi,
      "one at the head by the middle the bias's");
  /* the curve: soft at +6 dB, above the dry line right of 0, on it at 0 */
  enum { W = 20, H = 10 };
  uint32_t cur[W * H];
  uint32_t dry[W * H];

  daw_ui_shaper_braille(saturator, 0, W, H, cur);
  daw_ui_shaper_braille(saturator, -1, W, H, dry);
  const float out = daw_ui_shaper_out(saturator, 0.25f, 0);

  DAW_TEST_ASSERT(out > 0.4f && out < 0.6f &&
                      daw_ui_shaper_out(saturator, 0.0f, 0) == 0.0f &&
                      dry[W - 1] && cur[(H - 1) * W] && !cur[W * H - 1] &&
                      !daw_ui_shaper_spread(saturator),
                  "0.25 in, %.2f out; the dry line to the top right, the "
                  "curve from the bottom left; one curve",
                  (double)out);
  saturator->params[SAT_SPREAD] = 0.2f;
  DAW_TEST_ASSERT(daw_ui_shaper_spread(saturator) &&
                      daw_ui_shaper_out(saturator, 0.1f, 0) !=
                          daw_ui_shaper_out(saturator, 0.1f, 1),
                  "spread: two curves");
  saturator->params[SAT_SPREAD] = 0.0f;
  /* the readings: none, a peak falling 24 dB/s once they stop */
  DAW_UI_SHAPER_SHOWN shaper_shown = {0};

  daw_ui_shaper_update(&shaper_shown, NULL, 0.1);
  DAW_TEST_ASSERT(!isfinite(shaper_shown.level) &&
                      daw_ui_shaper_peak(&shaper_shown) == 0.0f,
                  "nothing playing");
  shaper_shown.level = -6.0f;
  daw_ui_shaper_update(&shaper_shown, NULL, 0.25);
  DAW_TEST_ASSERT(fabsf(shaper_shown.level + 12.0f) < 0.01f &&
                      fabsf(daw_ui_shaper_peak(&shaper_shown) - 0.2512f) <
                          0.001f,
                  "falling: %.1f dB, %.3f", (double)shaper_shown.level,
                  (double)daw_ui_shaper_peak(&shaper_shown));
  /* the pixels: the curve's swept stretch in its meter zone, the rest in
   * the line's colour, the bias's head */
  enum { CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const DAW_UI_SHAPER_COLORS *shaper_colors = &daw_ui_shaper_colors;

  daw_ui_shaper_paint(saturator, &shaper, &shaper_shown, -1, 0, shaper_colors,
                      W, H, CW, CH, px);
#define SPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
#define SY(s) (int)lround((H - 0.5 - daw_ui_shaper_at((s), H)) * CH)
#define SX(s) (int)lround((daw_ui_shaper_at((s), W) + 0.5) * CW)
  DAW_TEST_ASSERT(
      memcmp(SPX(SX(0.1f), SY(daw_ui_shaper_out(saturator, 0.1f, 0))),
             daw_ui_bands_colors.zone[daw_ui_bands_zone(shaper_shown.level)],
             3) == 0,
      "the swept stretch in its meter zone");
  DAW_TEST_ASSERT(
      memcmp(SPX(SX(0.8f), SY(daw_ui_shaper_out(saturator, 0.8f, 0))),
             shaper_colors->line, 3) == 0,
      "past it the line's colour");
  DAW_TEST_ASSERT(memcmp(SPX(SX(0.0f), 1), shaper_colors->handle, 3) == 0,
                  "the bias's head");
#undef SPX
#undef SY
#undef SX
  daw_project_free(project);
}

/* g2: the Gain Tool's levels -- its gain and balance as handles across
 * tracks of their own, no knobs; the bars' fill; readings watched for, and
 * falling; the pixels */
static void test_levels(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *utility = daw_chain_add(&bus_track->chain, "daw.utility");
  DAW_UI_LEVELS levels;
  DAW_TEST_ASSERT(
      daw_ui_levels(utility, &utility->type->pictures[0], &levels) &&
          levels.gain == UT_GAIN && levels.balance == UT_BALANCE &&
          levels.gain_lo == DAW_UTILITY_FLOOR_DB && levels.gain_hi == 35.0f,
      "its gain (-70 .. 35) and balance");

  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  int gi = -1;
  int bi = -1;
  int knob = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout.slot[i];
    gi = slot->kind == DAW_UI_SLOT_HANDLE && slot->param == UT_GAIN ? i : gi;
    bi = slot->kind == DAW_UI_SLOT_HANDLE && slot->param == UT_BALANCE ? i : bi;
    knob += slot->kind == DAW_UI_SLOT_KNOB &&
            (slot->param == UT_GAIN || slot->param == UT_BALANCE);
  }

  const DAW_UI_PANEL *panel = &layout.panel[0];
  int view = -1;

  for (int v2 = 0; v2 < panel->n_views; v2++) {
    view = panel->views[v2].pic == 0 ? v2 : view;
  }

  DAW_UI_LEVELS_GEO levels_geo;
  daw_ui_levels_geo(panel->views[view < 0 ? 0 : view].w,
                    panel->views[view < 0 ? 0 : view].h, &levels_geo);
  DAW_TEST_ASSERT(view >= 0 && gi >= 0 && bi >= 0 && !knob &&
                      layout.slot[gi].h == 1 && layout.slot[bi].h == 1 &&
                      layout.slot[gi].row != layout.slot[bi].row &&
                      layout.slot[gi].w == levels_geo.w &&
                      levels_geo.figures == 0 && levels_geo.bar[0] == 1 &&
                      levels_geo.bar[3] == 5 && levels_geo.scale == 6,
                  "both across a row of their own, no knobs; the bars in "
                  "and out, the scale");
  const DAW_UI_SLOT *gs = &layout.slot[gi < 0 ? 0 : gi];
  const int zx = (int)lround(daw_ui_handle_x(gs, 0.0f));

  DAW_TEST_ASSERT(
      daw_ui_hit(&layout, gs->row, gs->col + gs->w - 1).index == gi &&
          fabsf(daw_ui_handle_value(gs, gs->w - 1) - 35.0f) < 0.01f &&
          zx == (int)lround(70.0 / 105.0 * (gs->w - 1)),
      "a press at its end the gain's: +35; 0 dB two thirds along");
  DAW_TEST_ASSERT(daw_ui_levels_fill(0.0f, 10) ==
                          (int)lround(60.0 / 66.0 * 80) &&
                      daw_ui_levels_fill(-INFINITY, 10) == 0 &&
                      daw_ui_levels_fill(12.0f, 10) == 80,
                  "the fill: 0 dB 60 of 66, none, past the top whole");
  /* the readings: asked for while drawn, the first not shown, then */
  const DAW_SETUP setup = {.rate = 48000, .max_block = 512};
  void *state = calloc(1, daw_utility_type.size(&setup));
  daw_utility_type.init(state, &setup, NULL);
  DAW_UI_LEVELS_SHOWN levels_shown = {0};
  daw_ui_levels_update(&levels_shown, state, 48000, 0.0);
  DAW_FX_LEVELS *other_levels = daw_utility_levels(state);

  DAW_TEST_ASSERT(atomic_load(&other_levels->watch) == 24000 &&
                      !isfinite(levels_shown.level[2]),
                  "drawn: half a second asked for; nothing yet");
  other_levels->peak[DAW_FX_OUT_L] = 0.5f;
  daw_fx_levels_publish(other_levels);
  daw_ui_levels_update(&levels_shown, state, 48000, 0.02);
  DAW_TEST_ASSERT(fabsf(levels_shown.level[2] + 6.02f) < 0.01f,
                  "a peak of 0.5: %.2f dB", (double)levels_shown.level[2]);
  daw_ui_levels_update(&levels_shown, NULL, 48000, 0.25);
  DAW_TEST_ASSERT(fabsf(levels_shown.level[2] + 12.02f) < 0.01f,
                  "falling: %.2f", (double)levels_shown.level[2]);
  free(state);
  /* the pixels: a bar lit in its zones to its level, the rest its track */
  enum { W = 19, H = 5, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const int rows[4] = {0, 1, 3, 4};
  DAW_UI_LEVELS_SHOWN pv = {{-30.0f, -INFINITY, -1.0f, -INFINITY}, 0, 0, 1};
  const DAW_UI_LEVELS_COLORS *levels_colors = &daw_ui_levels_colors;
  daw_ui_levels_paint(&pv, rows, 0, levels_colors, W, H, CW, CH, px);
#define LPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int mid = CH / 2;

  DAW_TEST_ASSERT(memcmp(LPX(3, mid), daw_ui_bands_colors.zone[0], 3) == 0 &&
                      memcmp(LPX(W * CW - 3, mid), levels_colors->track, 3) ==
                          0 &&
                      memcmp(LPX(3, CH + mid), levels_colors->track, 3) == 0 &&
                      memcmp(LPX((int)((daw_ui_levels_x(-2.0f, W) + 0.5) * CW),
                                 3 * CH + mid),
                             daw_ui_bands_colors.zone[2], 3) == 0,
                  "in left lit green from its foot, unlit at its end; in "
                  "right none; out left red near 0 dB");
#undef LPX
  daw_project_free(project);
}

/* g2: the Transient Shaper's hit -- its attack, pump and sustain up the
 * shape, each over its stretch (the pump's down as it deepens), no knobs;
 * a press by the column; the history kept while it comes, gone after; the
 * pixels */
static void test_onset(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *transient = daw_chain_add(&bus_track->chain, "daw.transient");
  DAW_UI_ONSET onset;
  DAW_TEST_ASSERT(
      daw_ui_onset(transient, &transient->type->pictures[0], &onset) &&
          onset.attack == TS_ATTACK && onset.pump == TS_PUMP &&
          onset.sustain == TS_SUSTAIN,
      "its attack, pump and sustain");

  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  int at[3] = {-1, -1, -1};
  int knob = 0;
  const uint32_t want[3] = {TS_ATTACK, TS_PUMP, TS_SUSTAIN};

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout.slot[i];
    for (int j = 0; j < 3; j++) {
      at[j] = slot->kind == DAW_UI_SLOT_HANDLE && slot->param == want[j]
                  ? i
                  : at[j];
      knob += slot->kind == DAW_UI_SLOT_KNOB && slot->param == want[j];
    }
  }

  const DAW_UI_PANEL *panel = &layout.panel[0];
  DAW_UI_ONSET_GEO onset_geo;
  daw_ui_onset_geo(panel->views[0].w, panel->views[0].h, &onset_geo);

  const DAW_UI_SLOT *slot = &layout.slot[at[0] < 0 ? 0 : at[0]];
  const DAW_UI_SLOT *pm = &layout.slot[at[1] < 0 ? 0 : at[1]];
  const DAW_UI_SLOT *ui_slot = &layout.slot[at[2] < 0 ? 0 : at[2]];

  DAW_TEST_ASSERT(
      at[0] >= 0 && at[1] >= 0 && at[2] >= 0 && !knob && slot->axis &&
          pm->axis && ui_slot->axis && pm->col == slot->col + slot->w &&
          ui_slot->col == pm->col + pm->w && slot->h == onset_geo.shape_h &&
          panel->views[0].w == 32 && onset_geo.shape_h == 6 &&
          onset_geo.hist_h == 4 && onset_geo.axis == 7,
      "the three up the shape side by side, no knobs; the shape "
      "6 rows, the history 4, a 32-column picture");
  DAW_TEST_ASSERT(
      daw_ui_hit(&layout, slot->row, pm->col + 1).index == at[1] &&
          daw_ui_hit(&layout, slot->row + slot->h - 1, ui_slot->col + 4)
                  .index == at[2] &&
          daw_ui_handle_value(pm, 0.0) == 100.0f &&
          daw_ui_handle_value(pm, pm->h - 1) == 0.0f,
      "a press in the pump's stretch its, in the tail's the "
      "sustain's; the pump 100 at its foot, 0 at its head");
  /* the history: none unwatched, kept while it comes, gone after */
  DAW_UI_ONSET_SHOWN onset_shown = {0};

  daw_ui_onset_update(&onset_shown, NULL, 48000, 0.1);
  DAW_TEST_ASSERT(!onset_shown.live &&
                      daw_ui_onset_gain_now(&onset_shown) == 0.0f,
                  "nothing playing");
  onset_shown.live = 1;
  onset_shown.gain[DAW_TS_TRACE - 1] = 4.0f;
  DAW_TEST_ASSERT(daw_ui_onset_gain_now(&onset_shown) == 4.0f,
                  "the newest gain");
  daw_ui_onset_update(&onset_shown, NULL, 48000, 0.3);
  DAW_TEST_ASSERT(!onset_shown.live &&
                      onset_shown.gain[DAW_TS_TRACE - 1] == 0.0f,
                  "stopped: gone");
  /* the pixels (anti-aliased: whole in a row by where it passes): at the
   * defaults the shaped on the hit (the line's colour);
   * attack up, the onset in the lift's; the focused handle white */
  enum { W = 31, H = 6, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const DAW_UI_ONSET_COLORS *onset_colors = &daw_ui_onset_colors;
  float hit[W * CW];
  float shaped[W * CW];

  daw_ui_onset_response(transient, 48000, W * CW, hit, shaped);
#define OPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
#define OY(db) (int)lround((H - 0.5 - daw_ui_onset_y((db), H)) * CH)
  daw_ui_onset_paint_shape(transient, &onset, 48000, -1, 0, onset_colors, 6, 12,
                           W, H, CW, CH, px);
  const int lx = W * CW - 10;

  DAW_TEST_ASSERT(
      memcmp(OPX(lx, OY(shaped[lx]) - 1), onset_colors->line, 3) == 0 ||
          memcmp(OPX(lx, OY(shaped[lx])), onset_colors->line, 3) == 0 ||
          memcmp(OPX(lx, OY(shaped[lx]) + 1), onset_colors->line, 3) == 0,
      "at its defaults the shaped on the hit");
  transient->params[TS_ATTACK] = 100.0f;
  daw_ui_onset_response(transient, 48000, W * CW, hit, shaped);
  daw_ui_onset_paint_shape(transient, &onset, 48000, 0, 0, onset_colors, 6, 12,
                           W, H, CW, CH, px);
  DAW_TEST_ASSERT(memcmp(OPX(2, OY(shaped[2])), onset_colors->lift, 3) == 0 &&
                      memcmp(OPX(3 * CW, (int)lround(0.5 * CH)),
                             onset_colors->focus, 3) == 0,
                  "attack +100: the onset raised; its handle at the top, "
                  "focused");
#undef OPX
#undef OY
  daw_project_free(project);
}

/* g2: the Delay's repeats -- synced, only its feedback a handle; free and
 * linked, one time over both halves; unlinked, each on its half; the
 * response kept until a setting moves; the pixels */
static void test_taps(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *delay = daw_chain_add(&bus_track->chain, "daw.delay");
  DAW_UI_TAPS taps;
  DAW_TEST_ASSERT(daw_ui_taps(delay, &delay->type->pictures[0], &taps) &&
                      taps.left == DLY_MS_L && taps.right == DLY_MS_R &&
                      taps.feedback == DLY_FEEDBACK && taps.synced &&
                      taps.linked && taps.fb_max == 95.0f,
                  "its times and feedback; synced and linked at first");

  DAW_UI_LAYOUT layout;
  int count[3];
  const uint32_t want[3] = {DLY_MS_L, DLY_MS_R, DLY_FEEDBACK};
  int at[3];
#define TAPS_COUNT()                                                           \
  do {                                                                         \
    daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);            \
    for (int j = 0; j < 3; j++) {                                              \
      count[j] = 0;                                                            \
      at[j] = -1;                                                              \
    }                                                                          \
    for (int i = 0; i < layout.n_slots; i++) {                                 \
      for (int j = 0; j < 3; j++) {                                            \
        if (layout.slot[i].param == want[j]) {                                 \
          count[j]++;                                                          \
          at[j] = layout.slot[i].kind == DAW_UI_SLOT_HANDLE ? i : at[j];       \
        }                                                                      \
      }                                                                        \
    }                                                                          \
  } while (0)
  TAPS_COUNT();
  DAW_TEST_ASSERT(count[0] == 0 && count[1] == 0 && count[2] == 1 &&
                      at[2] >= 0 && layout.slot[at[2]].axis,
                  "synced: no times, the feedback up the plot");
  delay->params[DLY_SYNC] = 0;
  TAPS_COUNT();
  DAW_UI_TAPS_GEO taps_geo;
  daw_ui_taps_geo(layout.panel[0].views[0].w, layout.panel[0].views[0].h,
                  &taps_geo);
  DAW_TEST_ASSERT(count[0] == 1 && count[1] == 0 && at[0] >= 0 &&
                      layout.slot[at[0]].h == taps_geo.plot_h &&
                      !layout.slot[at[0]].axis,
                  "free and linked: the left's over both halves");
  delay->params[DLY_LINK] = 0;
  TAPS_COUNT();
  const DAW_UI_SLOT *low_slot = &layout.slot[at[0] < 0 ? 0 : at[0]];
  const DAW_UI_SLOT *rs = &layout.slot[at[1] < 0 ? 0 : at[1]];

  DAW_TEST_ASSERT(count[0] == 1 && count[1] == 1 &&
                      low_slot->h == taps_geo.lane_h &&
                      rs->row == low_slot->row + taps_geo.lane_h &&
                      fabsf(daw_ui_handle_value(low_slot, low_slot->w - 1) -
                            2000.0f) < 0.01f &&
                      daw_ui_hit(&layout, rs->row + 1,
                                 rs->col + (int)lround(daw_ui_handle_x(
                                               rs, delay->params[DLY_MS_R])))
                              .index == at[1],
                  "unlinked: each on its half, to 2 s; a press by the "
                  "right's its");
#undef TAPS_COUNT
  /* the response: kept until a setting moves (the band off: the repeats
   * whole) */
  delay->params[DLY_FILTER] = 0.0f;
  static DAW_UI_TAPS_RESPONSE taps_response;
  const DAW_UI_TAPS_RESPONSE *other_taps_response =
      daw_ui_taps_response(&taps_response, delay, 48000, 120.0, 200);
  const float first =
      other_taps_response ? other_taps_response->left[25] : 0.0f;

  taps_response.left[25] = 99.0f;
  daw_ui_taps_response(&taps_response, delay, 48000, 120.0, 200);
  const float kept = taps_response.left[25];

  delay->params[DLY_FEEDBACK] = 10.0f;
  daw_ui_taps_response(&taps_response, delay, 48000, 120.0, 200);
  DAW_TEST_ASSERT(other_taps_response && first > 0.9f && kept == 99.0f &&
                      taps_response.left[25] == first,
                  "the left's repeat at 250 ms; kept, then worked out again");
  DAW_TEST_ASSERT(daw_ui_taps_height(1.0f) == 1.0 &&
                      fabs(daw_ui_taps_height(0.0631f) - 0.5) < 0.01 &&
                      daw_ui_taps_height(0.0f) == 0.0,
                  "heights: 0 dB whole, -24 half, none");
  /* the pixels: the left's first repeat up from the middle, nothing before
   * it; the right's down */
  enum { W = 31, H = 10, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];

  daw_ui_taps(delay, &delay->type->pictures[0], &taps);
  daw_ui_taps_response(&taps_response, delay, 48000, 120.0, W * CW);
  const DAW_UI_TAPS_COLORS *taps_colors = &daw_ui_taps_colors;
  daw_ui_taps_paint(delay, &taps, &taps_response, -1, 0, taps_colors, W, H, 5,
                    CW, CH, px);
#define TPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  /* (the bars' px for a time: the handles' mapping) */
  int xl = -1;
  int xr = -1;

  for (int x = 0; x < W * CW; x++) {
    const double ms = ((x + 0.5) / CW - 0.5) / (W - 1) * 2000.0;
    xl = xl < 0 && ms >= 250.0 ? x : xl;
    xr = xr < 0 && ms >= 375.0 ? x : xr;
  }

  const int lx = (int)lround((daw_ui_taps_x(250.0f, W) + 0.5) * CW);
  /* (a repeat a sample long: its bar a px or two either side) */
  int up = 0;
  int down = 0;

  for (int x = xl - 2; x <= xl + 2; x++) {
    up |= memcmp(TPX(x, 5 * CH - 4), taps_colors->tap, 3) == 0;
  }

  for (int x = xr - 2; x <= xr + 2; x++) {
    down |= memcmp(TPX(x, 5 * CH + 4), taps_colors->tap, 3) == 0;
  }

  DAW_TEST_ASSERT(abs(xl - lx) <= 1 && up && down &&
                      memcmp(TPX(xl / 2, 5 * CH - 4), taps_colors->bg, 3) == 0,
                  "the left's repeat up, none before it; the right's down");
#undef TPX
  daw_project_free(project);
}

/* g2: the Reverb's decay -- its predelay across the upper half, its decay
 * the lower, by log time, no knobs; a long decay carried on past what's
 * worked out; the pixels */
static void test_decay(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *reverb = daw_chain_add(&bus_track->chain, "daw.reverb");
  DAW_UI_DECAY decay;
  DAW_TEST_ASSERT(daw_ui_decay(reverb, &reverb->type->pictures[0], &decay) &&
                      decay.predelay == REV_PREDELAY &&
                      decay.decay == REV_DECAY,
                  "its predelay and decay");

  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  int param_at = -1;
  int di = -1;
  int knob = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout.slot[i];
    param_at = slot->kind == DAW_UI_SLOT_HANDLE && slot->param == REV_PREDELAY
                   ? i
                   : param_at;
    di = slot->kind == DAW_UI_SLOT_HANDLE && slot->param == REV_DECAY ? i : di;
    knob += slot->kind == DAW_UI_SLOT_KNOB &&
            (slot->param == REV_PREDELAY || slot->param == REV_DECAY);
  }

  const DAW_UI_SLOT *ps = &layout.slot[param_at < 0 ? 0 : param_at];
  const DAW_UI_SLOT *slot = &layout.slot[di < 0 ? 0 : di];
  const double one_s = daw_ui_handle_x(slot, 1.0f);

  DAW_TEST_ASSERT(param_at >= 0 && di >= 0 && !knob && ps->log && slot->log &&
                      slot->row == ps->row + ps->h &&
                      fabs(daw_ui_handle_x(ps, 1000.0f) - one_s) < 1e-6 &&
                      fabs(one_s - daw_ui_decay_x(1000.0f, slot->w)) < 1e-6,
                  "the predelay over the decay, both by log on one time "
                  "(a second's place the same in ms and s), no knobs");
  /* a 20 s decay: worked out to 4 s, carried on at 3 dB a second */
  reverb->params[REV_DECAY] = 20.0f;
  static DAW_UI_DECAY_RESPONSE decay_response;
  enum { NP = 240 };
  const DAW_UI_DECAY_RESPONSE *other_decay_response =
      daw_ui_decay_response(&decay_response, reverb, 48000, NP);
  int a = -1;
  int b = -1;

  for (int i = 0; i < NP; i++) {
    a = a < 0 && daw_ui_decay_ms(i, NP) >= 6000.0f ? i : a;
    b = b < 0 && daw_ui_decay_ms(i, NP) >= 10000.0f ? i : b;
  }

  const float slope =
      other_decay_response
          ? (decay_response.whole[a] - decay_response.whole[b]) /
                ((daw_ui_decay_ms(b, NP) - daw_ui_decay_ms(a, NP)) / 1000.0f)
          : 0.0f;
  DAW_TEST_ASSERT(other_decay_response &&
                      fabsf(decay_response.worked - 4000.0f) < 0.5f &&
                      fabsf(slope - 3.0f) < 0.01f,
                  "20 s: worked out to %.0f ms, on at %.2f dB a second",
                  (double)decay_response.worked, (double)slope);
  /* the pixels: the tail's line at 0.5 s, filled under */
  reverb->params[REV_DECAY] = 2.5f;
  enum { W = 31, H = 10, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  daw_ui_decay_response(&decay_response, reverb, 48000, W * CW);
  const DAW_UI_DECAY_COLORS *decay_colors = &daw_ui_decay_colors;
  daw_ui_decay_paint(reverb, &decay, &decay_response, -1, 0, decay_colors, W, H,
                     5, CW, CH, px);
#define DPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int x = (int)lround((daw_ui_decay_x(500.0f, W) + 0.5) * CW);
  const double tt = ((x + 0.5) / CW - 0.5) / (W - 1);
  const int i = (int)(tt * decay_response.n);
  const int y =
      (int)lround((H - 0.5 - daw_ui_decay_y(decay_response.whole[i], H)) * CH);

  DAW_TEST_ASSERT(memcmp(DPX(x, y), decay_colors->tail, 3) == 0 &&
                      memcmp(DPX(x, H * CH - 2), decay_colors->fill, 3) == 0,
                  "at 0.5 s the tail's line, filled under");
#undef DPX
  daw_project_free(project);
}

/* g2: Stereo Width's bands -- its splits across their row, each band's
 * width up its own stretch, as many as its bands; the pixels */
static void test_widths(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *imager = daw_chain_add(&bus_track->chain, "daw.imager");
  DAW_UI_WIDTHS widths;
  DAW_TEST_ASSERT(daw_ui_widths(imager, &imager->type->pictures[0], &widths) &&
                      widths.n == 4 && widths.split[0] == IM_SPLIT &&
                      widths.width[3] == IM_WIDTH + 3,
                  "four bands: three splits, four widths");

  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  int sp = 0;
  int wi[IM_BANDS] = {-1, -1, -1, -1};
  int knob = 0;
  int xrow = -1;

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout.slot[i];
    if (slot->kind == DAW_UI_SLOT_HANDLE && slot->param >= IM_SPLIT &&
        slot->param < IM_WIDTH) {
      sp++;
      xrow = slot->row;
    }

    for (int b = 0; b < IM_BANDS; b++) {
      wi[b] = slot->kind == DAW_UI_SLOT_HANDLE &&
                      slot->param == IM_WIDTH + (uint32_t)b
                  ? i
                  : wi[b];
    }

    knob += slot->kind == DAW_UI_SLOT_KNOB && slot->param >= IM_SPLIT &&
            slot->param < IM_STEREOIZE;
  }

  const DAW_UI_SLOT *w0 = &layout.slot[wi[0] < 0 ? 0 : wi[0]];
  const DAW_UI_SLOT *w1 = &layout.slot[wi[1] < 0 ? 0 : wi[1]];

  DAW_TEST_ASSERT(sp == 3 && wi[3] >= 0 && !knob && w0->axis &&
                      w1->col > w0->col + w0->w - 1 && w0->row == xrow + 1 &&
                      daw_ui_handle_value(w0, 0.0) == -100.0f,
                  "three splits on their row, the widths each over its band "
                  "under it, mono at their foot; no knobs");
  DAW_TEST_ASSERT(daw_ui_hit(&layout, w1->row + 1, w1->col + 1).index == wi[1],
                  "a press in the second band its width's");
  imager->params[IM_N_BANDS] = 2;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);
  sp = 0;
  int ws = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout.slot[i];
    sp += slot->kind == DAW_UI_SLOT_HANDLE && slot->param >= IM_SPLIT &&
          slot->param < IM_WIDTH;
    ws += slot->kind == DAW_UI_SLOT_HANDLE && slot->param >= IM_WIDTH &&
          slot->param < IM_STEREOIZE;
  }

  DAW_TEST_ASSERT(sp == 1 && ws == 2, "two bands: a split, two widths");
  /* the pixels: band 1 widened lit up from the middle, band 2 narrowed red
   * down from it */
  imager->params[IM_WIDTH] = 80.0f;
  imager->params[IM_WIDTH + 1] = -60.0f;
  daw_ui_widths(imager, &imager->type->pictures[0], &widths);
  enum { W = 31, H = 9, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const DAW_UI_WIDTHS_COLORS *widths_colors = &daw_ui_widths_colors;
  daw_ui_widths_paint(imager, &widths, -1, 0, widths_colors, W, H, CW, CH, px);
  int a0;
  int a1;
  int b0;
  int b1;

  daw_ui_widths_band(imager, &widths, 0, W, &a0, &a1);
  daw_ui_widths_band(imager, &widths, 1, W, &b0, &b1);
#define WPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int mid = H * CH / 2;

  DAW_TEST_ASSERT(
      memcmp(WPX(a0 * CW + CW, mid - 10), widths_colors->wide, 3) == 0 &&
          memcmp(WPX(a0 * CW + CW, mid + 10), widths_colors->wide, 3) != 0 &&
          memcmp(WPX(b1 * CW - CW, mid + 10), widths_colors->narrow, 3) == 0,
      "the first band lit up from the middle, the second red "
      "down");
#undef WPX
  daw_project_free(project);
}

/* g2: Multi FX's response -- its shelves as node pairs on the plot, its
 * filter's frequencies across their row (the comb's one, the formants'
 * five), no knobs; kept until a setting moves; the pixels */
static void test_response(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *multifx = daw_chain_add(&bus_track->chain, "daw.multifx");
  DAW_UI_RESPONSE response;
  DAW_TEST_ASSERT(
      daw_ui_response(multifx, &multifx->type->pictures[0], &response) &&
          response.freq[0] == SFX_LO_FREQ && response.gain[1] == SFX_HI_GAIN &&
          response.comb == SFX_COMB_FREQ &&
          response.formant[4] == SFX_FORMANT + 8 && !response.eq_on &&
          !response.bank,
      "its shelves, comb and formants; all off, the comb");

  DAW_UI_LAYOUT layout;
  int strip = 0;
  int pairs = 0;
  int knob = 0;
  int lf = -1;
  int comb = -1;
#define RESP_COUNT()                                                           \
  do {                                                                         \
    daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);            \
    strip = pairs = knob = 0;                                                  \
    lf = comb = -1;                                                            \
    for (int i = 0; i < layout.n_slots; i++) {                                 \
      const DAW_UI_SLOT *sl = &layout.slot[i];                                 \
      if (sl->kind == DAW_UI_SLOT_HANDLE && sl->h == 1) {                      \
        strip++;                                                               \
        comb = sl->param == SFX_COMB_FREQ ? i : comb;                          \
      }                                                                        \
      pairs += sl->kind == DAW_UI_SLOT_HANDLE && sl->pair == 1;                \
      lf =                                                                     \
          sl->kind == DAW_UI_SLOT_HANDLE && sl->param == SFX_LO_FREQ ? i : lf; \
      knob += sl->kind == DAW_UI_SLOT_KNOB &&                                  \
              (sl->param == SFX_LO_FREQ || sl->param == SFX_COMB_FREQ ||       \
               sl->param == SFX_FORMANT);                                      \
    }                                                                          \
  } while (0)
  RESP_COUNT();
  DAW_TEST_ASSERT(strip == 1 && comb >= 0 && pairs == 2 && !knob && lf >= 0 &&
                      layout.slot[lf].node && layout.slot[lf + 1].axis &&
                      layout.slot[lf + 1].param == SFX_LO_GAIN &&
                      layout.slot[comb].row + 1 == layout.slot[lf].row,
                  "the comb's on its row, two node pairs on the plot under "
                  "it, no knobs");
  multifx->params[SFX_FIL_TYPE] = SFX_BANK;
  RESP_COUNT();
  DAW_TEST_ASSERT(strip == 5 && comb < 0 && pairs == 2,
                  "the formants: five on the row, no comb");
#undef RESP_COUNT
  /* a press by the low node: its frequency's (a pair: both move) */
  const DAW_UI_SLOT *low_slot = &layout.slot[lf < 0 ? 0 : lf];
  const int next =
      (int)lround(daw_ui_handle_x(low_slot, multifx->params[SFX_LO_FREQ]));
  const int ny = (int)lround(
      daw_ui_handle_x(&layout.slot[lf + 1], multifx->params[SFX_LO_GAIN]));
  DAW_TEST_ASSERT(daw_ui_hit(&layout, low_slot->row + low_slot->h - 1 - ny,
                             low_slot->col + next)
                          .index == lf,
                  "a press on the low node its");
  /* kept until a setting moves */
  static DAW_UI_RESPONSE_KEPT response_kept;

  multifx->params[SFX_FIL_TYPE] = SFX_COMB;
  daw_ui_response_kept(&response_kept, multifx, 48000, 200);
  response_kept.db[10] = 99.0f;
  daw_ui_response_kept(&response_kept, multifx, 48000, 200);
  const float kept = response_kept.db[10];

  multifx->params[SFX_EQ_ON] = 1.0f;
  multifx->params[SFX_LO_GAIN] = 12.0f;
  daw_ui_response_kept(&response_kept, multifx, 48000, 200);
  DAW_TEST_ASSERT(kept == 99.0f && response_kept.db[10] > 10.0f,
                  "kept; worked out again: the shelf's %.1f dB",
                  (double)response_kept.db[10]);
  /* the pixels: the shelf's lift tinted under the curve, its node */
  enum { W = 31, H = 9, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];

  daw_ui_response(multifx, &multifx->type->pictures[0], &response);
  daw_ui_response_kept(&response_kept, multifx, 48000, W * CW);
  const DAW_UI_RESPONSE_COLORS *response_colors = &daw_ui_response_colors;
  daw_ui_response_paint(multifx, &response, &response_kept, -1, 0,
                        response_colors, W, H, CW, CH, px);
#define RPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int zy = (int)lround((H - 0.5 - daw_ui_response_y(0.0f, H)) * CH);
  const int nxp = (int)lround(
      (daw_ui_response_x(multifx->params[SFX_LO_FREQ], W) + 0.5) * CW);
  const int nyp = (int)lround(
      (H - 0.5 - daw_ui_response_y(multifx->params[SFX_LO_GAIN], H)) * CH);

  DAW_TEST_ASSERT(memcmp(RPX(CW, zy - 3), response_colors->lift, 3) == 0 &&
                      memcmp(RPX(nxp, nyp), response_colors->node, 3) == 0,
                  "the lift tinted at the low end, the low node");
#undef RPX
  daw_project_free(project);
}

/* g2: the Arpeggiator's pattern -- its picture in Style, no handles; the
 * pattern kept until a setting moves, an octave of rows at least; the
 * pixels */
static void test_steps(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *keys_track = daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *arpeggiator =
      daw_chain_add(&keys_track->chain, "daw.arpeggiator");
  DAW_TEST_ASSERT(
      daw_ui_steps_is(arpeggiator, &arpeggiator->type->pictures[0]) &&
          !arpeggiator->type->pictures[0].handles,
      "its pattern, no handles");
  static DAW_UI_STEPS steps;
  const DAW_UI_STEPS *other_steps = daw_ui_steps(&steps, arpeggiator, 48000);

  DAW_TEST_ASSERT(other_steps && steps.n == 32 && steps.lo <= 60 &&
                      steps.hi >= 71 && steps.hi - steps.lo >= 11,
                  "32 notes of C4 .. B4, rows %d .. %d", steps.lo, steps.hi);
  steps.step[0].pitch = 1;
  daw_ui_steps(&steps, arpeggiator, 48000);
  const int kept = steps.step[0].pitch;

  arpeggiator->params[0] = 1.0f; /* Down */
  daw_ui_steps(&steps, arpeggiator, 48000);
  DAW_TEST_ASSERT(kept == 1 && steps.step[0].pitch == 71,
                  "kept; then Down: B4 first");
  enum { W = 31, H = 10, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const DAW_UI_STEPS_COLORS *steps_colors = &daw_ui_steps_colors;
  daw_ui_steps_paint(&steps, 0, steps_colors, W, H, CW, CH, px);
#define SPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  /* the first note: B4 at the top rows, from the left edge */
  const double row = (double)(H * CH) / (steps.hi - steps.lo + 1);
  const int y = (int)lround((steps.hi - 71 + 0.5) * row);

  DAW_TEST_ASSERT(memcmp(SPX(2, y), steps_colors->bg, 3) != 0 &&
                      memcmp(SPX(2, y), steps_colors->beat, 3) != 0 &&
                      memcmp(SPX(2, H * CH - 2), steps_colors->octave, 3) == 0,
                  "the first note lit at B4's row; at the foot then only "
                  "C4's row's tint");
#undef SPX
  daw_project_free(project);
}

static void test_fbank(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *vocoder = daw_chain_add(&bus_track->chain, "daw.vocoder");
  DAW_UI_FBANK fbank;
  DAW_TEST_ASSERT(daw_ui_fbank(vocoder, &vocoder->type->pictures[0], &fbank) &&
                      fbank.low == VOC_LOW && fbank.high == VOC_HIGH &&
                      fbank.gate == VOC_GATE,
                  "its low, high and gate");

  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  int at[3] = {-1, -1, -1};
  int rate = 0;
  int low = 0;
  int knob = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout.slot[i];
    for (int j = 0; j < 3; j++) {
      const uint32_t want = j == 0 ? VOC_LOW : j == 1 ? VOC_HIGH : VOC_GATE;
      at[j] =
          slot->kind == DAW_UI_SLOT_HANDLE && slot->param == want ? i : at[j];
    }

    knob += slot->kind == DAW_UI_SLOT_KNOB &&
            (slot->param == VOC_LOW || slot->param == VOC_GATE);
    rate += slot->param == VOC_RATE;
    low += slot->param == VOC_TRACK_LOW;
  }

  const DAW_UI_PANEL *panel = &layout.panel[0];
  int names = 1;

  for (int a = 0; a < panel->n_groups; a++) {
    for (int b = a + 1; b < panel->n_groups; b++) {
      names &= panel->groups[a].group != panel->groups[b].group;
    }
  }

  DAW_TEST_ASSERT(at[0] >= 0 && at[1] >= 0 && at[2] >= 0 && !knob &&
                      layout.slot[at[0]].log && !layout.slot[at[0]].axis &&
                      layout.slot[at[2]].axis == 1 && !layout.slot[at[2]].log &&
                      rate == 1 && low == 0 && names && panel->n_groups == 7,
                  "low and high across by log, the gate up; Noise's rate, "
                  "no Tracking; seven groups, each once (%d)",
                  panel->n_groups);
  /* a press: the nearest of the three */
  const DAW_UI_SLOT *gs = &layout.slot[at[2] < 0 ? 0 : at[2]];
  const DAW_UI_SLOT *low_slot = &layout.slot[at[0] < 0 ? 0 : at[0]];
  const int lx = (int)lround(daw_ui_handle_x(low_slot, 80.0f));

  DAW_TEST_ASSERT(
      daw_ui_hit(&layout, gs->row + gs->h - 1, gs->col + lx + 8).index ==
              at[2] &&
          daw_ui_hit(&layout, gs->row + 2, gs->col + lx + 1).index == at[0],
      "at the foot off the lines the gate; by the low's line the low");
  vocoder->params[VOC_CARRIER] = DAW_VOCODER_TRACKING;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);
  rate = low = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    rate += layout.slot[i].param == VOC_RATE;
    low += layout.slot[i].param == VOC_TRACK_LOW;
  }

  DAW_TEST_ASSERT(!rate && low == 1, "pitch tracking: Tracking's, not Noise's");
  /* the columns: 20 bands over 31, the levels shown */
  DAW_UI_FBANK_SHOWN fbank_shown = {0};

  daw_ui_fbank_update(&fbank_shown, NULL, 0.1);
  fbank_shown.n = 20;

  for (int k = 0; k < 20; k++) {
    fbank_shown.level[k] = k == 10 ? -12.0f : -INFINITY;
  }

  float db[31];
  int band[31];
  int bands = 0;

  daw_ui_fbank_columns(vocoder, &fbank_shown, 31, db, band);
  for (int x = 0; x < 31; x++) {
    bands += band[x];
  }

  float hz[DAW_VOCODER_BANDS];
  daw_vocoder_band_hz(vocoder->params, hz);
  const int x10 = (int)lround(daw_ui_fbank_x(hz[10], 31));

  DAW_TEST_ASSERT(bands >= 15 && db[x10] == -12.0f &&
                      !isfinite(db[(int)lround(daw_ui_fbank_x(hz[0], 31))]),
                  "the bands' columns (%d), the 11th's level there", bands);
  daw_ui_fbank_update(&fbank_shown, NULL, 0.5);
  DAW_TEST_ASSERT(fabsf(fbank_shown.level[10] + 24.0f) < 0.01f,
                  "falling: %.1f dB", (double)fbank_shown.level[10]);
  /* the pixels: the 11th's bar up to -12 dB, the gate's line at -40, the
   * range's outside darker */
  fbank_shown.level[10] = -12.0f;
  vocoder->params[VOC_GATE] = -40.0f;
  enum { W = 31, H = 10, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const DAW_UI_FBANK_COLORS *fbank_colors = &daw_ui_fbank_colors;
  daw_ui_fbank_paint(vocoder, &fbank, &fbank_shown, -1, 0, fbank_colors, W, H,
                     CW, CH, px);
#define FPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int cx = (int)lround((daw_ui_fbank_x(hz[10], W) + 0.5) * CW);
  const int y12 = (int)lround((H - 0.5 - daw_ui_fbank_y(-12.0f, H)) * CH);
  const int y40 = (int)lround((H - 0.5 - daw_ui_fbank_y(-40.0f, H)) * CH);

  DAW_TEST_ASSERT(
      memcmp(FPX(cx, y12 + 4), fbank_colors->bar, 3) == 0 &&
          memcmp(FPX(cx, y12 - 4), fbank_colors->bar, 3) != 0 &&
          memcmp(FPX(2, y40), fbank_colors->gate, 3) == 0 &&
          memcmp(FPX(W * CW - 2, 3 * CH), fbank_colors->outside, 3) == 0,
      "the 11th's bar to -12 dB, the gate's line, past the high "
      "darker");
#undef FPX
  daw_project_free(project);
}

static void test_curve(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *eq8 = daw_chain_add(&bus_track->chain, "daw.eq8");
  DAW_UI_CURVE curve;
  DAW_TEST_ASSERT(daw_ui_curve(eq8, &eq8->type->pictures[0], &curve) &&
                      curve.n == 8 && curve.freq[2] == EQ8_BAND(2) + EQ8_FREQ &&
                      curve.gain[2] == EQ8_BAND(2) + EQ8_GAIN &&
                      curve.on[7] == EQ8_BAND(7) + EQ8_ON &&
                      curve.q[0] == EQ8_BAND(0) + EQ8_Q &&
                      !daw_ui_curve_has_gain(eq8, &curve, 0) &&
                      daw_ui_curve_has_gain(eq8, &curve, 2),
                  "its nodes' parameters; a cut has no gain, a bell has");

  DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);

  const DAW_UI_PANEL *panel = &layout.panel[0];
  int handles = 0;
  int pairs = 0;
  int knobs = 0;
  int out_at = -1;
  int band_at = -1;

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout.slot[i];
    handles += slot->kind == DAW_UI_SLOT_HANDLE;
    pairs += slot->kind == DAW_UI_SLOT_HANDLE && slot->pair == 1 &&
             layout.slot[i + 1].axis == 1 && layout.slot[i + 1].pair == -1;
    knobs += slot->kind == DAW_UI_SLOT_KNOB;
    out_at = out_at < 0 && slot->param == EQ8_SCALE ? i : out_at;
    band_at = band_at < 0 && slot->param == EQ8_BAND(0) + EQ8_ON ? i : band_at;
  }

  /* (bands 1 and 8 cuts: their frequencies alone) */
  DAW_TEST_ASSERT(handles == 14 && pairs == 6 && knobs == 5 && out_at == 14 &&
                      band_at == 16 && panel->views[0].col == 1 &&
                      layout.slot[out_at].col >
                          panel->views[0].col + panel->views[0].w - 2,
                  "14 handles (6 pairs), then Out's two, then the first "
                  "band's three; the curve first");
  /* band 3's node at 250 Hz, 0 dB: pressed from a cell up and right */
  int i3 = 0;

  while (i3 < layout.n_slots - 1 &&
         layout.slot[i3].param != EQ8_BAND(2) + EQ8_FREQ) {
    i3++;
  }

  const DAW_UI_SLOT *f3 = &layout.slot[i3];
  const DAW_UI_SLOT *g3 = &layout.slot[i3 + 1];
  const int x = (int)lround(daw_ui_handle_x(f3, 250.0f));
  const int y = (int)lround(daw_ui_handle_x(g3, 0.0f));
  DAW_TEST_ASSERT(f3->param == EQ8_BAND(2) + EQ8_FREQ &&
                      g3->param == EQ8_BAND(2) + EQ8_GAIN && f3->log &&
                      !g3->log && g3->lo == -18.0f && g3->hi == 18.0f &&
                      fabs(daw_ui_handle_x(g3, 18.0f) - (g3->h - 1)) < 1e-9,
                  "its frequency across by log, its gain up");
  DAW_UI_HIT hit =
      daw_ui_hit(&layout, f3->row + f3->h - 1 - y - 1, f3->col + x + 1);

  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_SLOT && hit.index == i3,
                  "a press beside it: its node, by its frequency's (%d)",
                  hit.index);
  /* band 4's at 800 Hz: a press nearer it across, but far above */
  eq8->params[EQ8_BAND(3) + EQ8_GAIN] = 12.0f;
  const int x4 = (int)lround(daw_ui_handle_x(f3, 800.0f));

  hit =
      daw_ui_hit(&layout, f3->row + f3->h - 1 - y, f3->col + (x + x4) / 2 + 1);
  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_SLOT && hit.index == i3,
                  "nearer the fourth across, but it's 12 dB up: the third");
  /* the third picked: its knobs */
  eq8->band = 2;
  daw_ui_layout(&layout, &bus_track->chain, 3, NULL, NULL, 0, 0);
  int third = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    third += layout.slot[i].param == EQ8_BAND(2) + EQ8_SHAPE;
  }

  DAW_TEST_ASSERT(third == 1 &&
                      daw_ui_bands_band_of(eq8, EQ8_BAND(2) + EQ8_GAIN) == 2,
                  "the third picked: its knobs; its gain's band");
  /* the response: a flat line, at 0 dB's row; a bell up, higher there */
  enum { W = 40, H = 9 };
  uint32_t cells[W * H];

  eq8->params[EQ8_BAND(3) + EQ8_GAIN] = 0.0f;
  daw_ui_curve_braille(eq8, 48000, W, H, cells);
  int flat = 1;

  for (int c = 0; c < W; c++) {
    flat &= cells[4 * W + c] != 0 && cells[3 * W + c] == 0;
  }

  eq8->params[EQ8_BAND(2) + EQ8_GAIN] = 12.0f;
  daw_ui_curve_braille(eq8, 48000, W, H, cells);
  const int bx = (int)lround(daw_ui_curve_x(250.0f, W));

  DAW_TEST_ASSERT(flat && cells[4 * W + 1] != 0 && cells[4 * W + bx] == 0 &&
                      (cells[1 * W + bx] || cells[2 * W + bx]),
                  "flat: on 0 dB's row; the third up 12 dB: above it there");
  /* the pixels: 40 x 9 cells of 10 x 20; the third (picked) up 12 dB at
   * 250 Hz: its disc, its ring, the lift under the curve there; off left
   * of it the curve on 0 dB (anti-aliased: whole in a row by it); the first
   * band (off) grey */
  enum { CW = 10, CH = 20 };
  static unsigned char px[W * CW * H * CH * 4];
  const DAW_UI_CURVE_COLORS *curve_colors = &daw_ui_curve_colors;
  daw_ui_curve_paint(eq8, &curve, 48000, NULL, 2, -1, 0, curve_colors, W, H, CW,
                     CH, px);
#define PX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int next = (int)lround((daw_ui_curve_x(250.0f, W) + 0.5) * CW);
  const int ny = (int)lround(H * CH - (daw_ui_curve_y(12.0f, H) + 0.5) * CH);
  const int zy = (int)lround(H * CH - (daw_ui_curve_y(0.0f, H) + 0.5) * CH);
  const int n1 = (int)lround((daw_ui_curve_x(30.0f, W) + 0.5) * CW);
  int ring = 0;

  for (int rx = next; rx < next + 2 * CW; rx++) {
    ring |= !memcmp(PX(rx, ny), curve_colors->ring, 3);
  }

  DAW_TEST_ASSERT(!memcmp(PX(next + 4, ny + 1), curve_colors->node, 3) &&
                      ring && memcmp(PX(next, zy - 4), curve_colors->bg, 3) &&
                      (!memcmp(PX(5 * CW, zy - 1), curve_colors->line, 3) ||
                       !memcmp(PX(5 * CW, zy), curve_colors->line, 3) ||
                       !memcmp(PX(5 * CW, zy + 1), curve_colors->line, 3)) &&
                      !memcmp(PX(n1 + 3, zy + 1), curve_colors->off, 3),
                  "the third's disc, ringed, the lift under it; the line on "
                  "0 dB; the first's disc grey");
  /* the spectrum behind: -45 dB from 1 kHz up (half way up its scale),
   * nothing under */
  static float bands[DAW_MON_BANDS];

  for (int i = 0; i < DAW_MON_BANDS; i++) {
    bands[i] = daw_mon_band_hz(i) >= 1000.0 ? -45.0f : -200.0f;
  }

  int up[W];
  daw_ui_curve_spectrum(bands, W, H, up);
  const int at1k = (int)ceil(daw_ui_curve_x(1100.0f, W));

  DAW_TEST_ASSERT(up[at1k] == 4 * H && up[at1k + 3] == 4 * H && up[2] == 0,
                  "a column half the plot's height over 1 kHz (%d eighths), "
                  "none under",
                  up[at1k]);
  daw_ui_curve_paint(eq8, &curve, 48000, bands, 2, -1, 0, curve_colors, W, H,
                     CW, CH, px);
  const int sx = (int)lround((daw_ui_curve_x(4000.0f, W) + 0.5) * CW);

  DAW_TEST_ASSERT(!memcmp(PX(sx, H * CH - 3), curve_colors->spectrum, 3) &&
                      !memcmp(PX(sx, 3), curve_colors->bg, 3) &&
                      !memcmp(PX(3, H * CH - 3), curve_colors->bg, 3),
                  "painted: the spectrum at its foot over 1 kHz, not above "
                  "its level, not under 1 kHz");
  {
    static unsigned char under[sizeof px];
    static unsigned char over[sizeof px];
    static unsigned char out[sizeof px];
    static int top[W * CW];
    static int was[W * CW];

    daw_ui_curve_layers(eq8, &curve, 48000, 2, -1, 0, curve_colors, W, H, CW,
                        CH, under, over);
    daw_ui_curve_tops(bands, W, H, CW, CH, top);
    daw_ui_curve_compose(under, over, W * CW, H * CH, top, NULL, out);
    DAW_TEST_ASSERT(!memcmp(out, px, sizeof px),
                    "the layers composed: the same bytes as painted whole");
    daw_ui_curve_tops(NULL, W, H, CW, CH, top);
    memset(was, 0xff, sizeof was);
    daw_ui_curve_compose(under, over, W * CW, H * CH, top, was, out);
    static float louder[DAW_MON_BANDS];

    for (int i = 0; i < DAW_MON_BANDS; i++) {
      louder[i] = bands[i] + (i % 3 ? 20.0f : -30.0f);
    }

    daw_ui_curve_paint(eq8, &curve, 48000, louder, 2, -1, 0, curve_colors, W, H,
                       CW, CH, px);
    daw_ui_curve_tops(bands, W, H, CW, CH, top);
    daw_ui_curve_compose(under, over, W * CW, H * CH, top, was, out);
    daw_ui_curve_tops(louder, W, H, CW, CH, top);
    daw_ui_curve_compose(under, over, W * CW, H * CH, top, was, out);
    DAW_TEST_ASSERT(!memcmp(out, px, sizeof px),
                    "... and step by step, only the rows that moved: the same "
                    "bytes again");
  }
#undef PX
  DAW_UI_CURVE_GEO curve_geo;
  daw_ui_curve_geo(64, 12, &curve_geo);
  DAW_TEST_ASSERT(curve_geo.figures == 0 && curve_geo.plot_row == 1 &&
                      curve_geo.plot_h == 9 && curve_geo.axis == 11 &&
                      curve_geo.plot_col == DAW_UI_CURVE_LABEL_W &&
                      curve_geo.plot_w == 64 - DAW_UI_CURVE_LABEL_W - 1,
                  "the figures' row, nine rows of plot (odd), the "
                  "frequencies'");
  daw_project_free(project);
}

static void test_help(void) {
  DAW_HELP_LINE lines[DAW_HELP_MAX];
  int n_lines = daw_help_lines(lines, DAW_HELP_MAX, NULL);
  DAW_TEST_ASSERT(n_lines > 20 && n_lines < DAW_HELP_MAX && lines[0].header &&
                      !strcmp(lines[0].what, "Transport") && !lines[1].header &&
                      !strcmp(lines[1].keys, "Space"),
                  "the lines: a section's header, then its keys");
  int has_q = 0;

  for (int i = 0; i < n_lines; i++) {
    has_q |= !lines[i].header && !strcmp(lines[i].keys, "?");
    DAW_TEST_ASSERT(lines[i].header || lines[i].keys[0],
                    "every key line has keys");
  }

  DAW_TEST_ASSERT(has_q, "? is in its own help");
  DAW_TEST_ASSERT(daw_help_width("shift+Tab ←") == 11 &&
                      daw_help_width("↑ ↓") == 3,
                  "a width counts code points");

  int s = daw_help_split(lines, n_lines);
  DAW_TEST_ASSERT(s > 0 && s < n_lines && lines[s].header,
                  "the split is at a header");
  int left = daw_help_rows(lines, 0, s);
  int right = daw_help_rows(lines, s, n_lines);
  int best = left > right ? left : right;

  for (int i = 1; i < n_lines; i++) {
    if (lines[i].header) {
      int a = daw_help_rows(lines, 0, i);
      int b = daw_help_rows(lines, i, n_lines);

      DAW_TEST_ASSERT((a > b ? a : b) >= best, "no header evens them better");
    }
  }

  DAW_HELP_LINE three[] = {{.header = 1, .what = "A"},
                           {.keys = "x", .what = "1"},
                           {.header = 1, .what = "B"},
                           {.keys = "y", .what = "2"}};
  DAW_TEST_ASSERT(daw_help_rows(three, 0, 4) == 5 &&
                      daw_help_rows(three, 2, 4) == 2,
                  "a blank before a header, not the column's first");

  /* a tall window: one column, all of it */
  DAW_HELP_BOX box;
  const char *hint = "[↑ ↓] scroll   [? Esc] close";

  daw_help_place(lines, n_lines, hint, 200, 400, &box);
  DAW_TEST_ASSERT(
      box.split == n_lines && box.total == daw_help_rows(lines, 0, n_lines) &&
          box.rows == box.total && box.h == box.total + DAW_HELP_CHROME &&
          box.w == box.col_w + 4,
      "a tall window: one column, every row");
  /* short and wide: two columns */
  daw_help_place(lines, n_lines, hint, 200, best + DAW_HELP_CHROME, &box);
  DAW_TEST_ASSERT(box.split == s && box.total == best &&
                      box.w == 2 * box.col_w + DAW_HELP_GAP + 4 &&
                      box.rows == box.total,
                  "short and wide: two columns, side by side");
  /* short and narrow: one column, scrolled */
  daw_help_place(lines, n_lines, hint, box.col_w + 10, 20, &box);
  DAW_TEST_ASSERT(box.split == n_lines && box.h == 20 &&
                      box.rows == 20 - DAW_HELP_CHROME,
                  "short and narrow: one column, cut to the window");
  int most = box.total - box.rows;

  DAW_TEST_ASSERT(daw_help_scroll(&box, 0, -1) == 0 &&
                      daw_help_scroll(&box, 0, 1000) == most &&
                      daw_help_scroll(&box, most, -1) == most - 1,
                  "the scroll stays in 0..total - rows");
  daw_help_place(lines, n_lines, hint, 2, 2, &box);
  DAW_TEST_ASSERT(box.w == 2 && box.h == 2 && box.rows == 0,
                  "a tiny window: cut to it, no rows");
}

static void test_pads(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *drums_track = daw_track_add(project, "drums", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&drums_track->chain, DAW_DRUM_RACK);

  daw_chain_add(daw_rack_add_pad(rack, "kick", 36), "daw.sampler");
  daw_chain_add(daw_rack_add_pad(rack, "snare", 38), "daw.sampler");
  daw_chain_add(daw_rack_add_pad(rack, "open", 46), "daw.sampler");
  static DAW_UI_LAYOUT layout;

  rack->show_knobs = 1;
  daw_ui_layout(&layout, &drums_track->chain, 2, NULL, NULL, 0, 0);
  const DAW_UI_PANEL *panel = &layout.panel[0];
  const int own_col = panel->own_col;
  DAW_TEST_ASSERT(panel->pad_lo == 36 && panel->pad_rows == 4 && panel->list &&
                      panel->own_w ==
                          2 + DAW_UI_PADS_X * DAW_UI_PAD_W + 6 * DAW_UI_SLOT_W,
                  "a drum rack: a 4x4 grid from 36 in place of the list, its "
                  "selector and macros beside it (9 knobs in two rows), then "
                  "the cell adding a modulator");
  DAW_UI_HIT hit = daw_ui_hit(&layout, 1 + 3 * DAW_UI_PAD_H, own_col + 1);
  DAW_UI_HIT h2 = daw_ui_hit(&layout, 1, own_col + 1 + 3 * DAW_UI_PAD_W + 2);
  DAW_UI_HIT h3 = daw_ui_hit(&layout, 1 + 2 * DAW_UI_PAD_H + 1,
                             own_col + 1 + 2 * DAW_UI_PAD_W);

  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_PAD && hit.index == 36 &&
                      h2.index == 51 && h3.index == 42,
                  "bottom left 36, top right 51, the second row's third 42");
  DAW_TEST_ASSERT(daw_ui_pad_chain(rack, 46) == 2 &&
                      daw_ui_pad_chain(rack, 37) == -1,
                  "46's pad is the third chain; 37 has none");
  /* a wider kit: from 32, six rows */
  daw_rack_add_pad(rack, "kick 2", 35);
  daw_rack_add_pad(rack, "splash", 55);
  daw_ui_layout(&layout, &drums_track->chain, 2, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(layout.panel[0].pad_lo == 32 && layout.panel[0].pad_rows == 6,
                  "35 to 55: from 32 in six rows");
  daw_project_free(project);
}

/* d5b: a track's mixer with its sends; a drum rack's returns under its
 * pads, the pad's or return's mixer inside the rack */
static int shown_k;
static int shown_fixed(void *user, const DAW_DEVICE *rack) {
  (void)user, (void)rack;
  return shown_k;
}

static void test_rack_returns(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *drums_track = daw_track_add(project, "drums", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&drums_track->chain, DAW_DRUM_RACK);

  daw_chain_add(daw_rack_add_pad(rack, "kick", 36), "daw.sampler");
  daw_rack_add_pad(rack, "snare", 38);
  daw_chain_add(daw_rack_add_return(rack, "Room"), "udsp.clip");
  daw_rack_add_return(rack, "Hall");
  static DAW_UI_LAYOUT layout;

  shown_k = 0;
  daw_ui_layout(&layout, &drums_track->chain, 2, shown_fixed, NULL, 1, 0x7u);
  const DAW_UI_PANEL *panel = &layout.panel[0];
  /* panels: the rack, the kick's sampler, the kick's mixer, the track's */
  const DAW_UI_PANEL *pm = &layout.panel[2];
  const DAW_UI_PANEL *tm = &layout.panel[3];
  DAW_TEST_ASSERT(layout.n_panels == 4 &&
                      panel->h == 2 + 4 * DAW_UI_PAD_H + 2 && !pm->dev &&
                      pm->mixer == &rack->chains[0]->mixer &&
                      pm->col > layout.panel[1].col && !tm->dev &&
                      tm->mixer == &drums_track->chain.mixer,
                  "the pads and the returns' two rows; the kick's devices, "
                  "then its mixer inside the rack; the track's after");
  int sends = 0;
  int tsends = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_UI_SLOT *slot = &layout.slot[i];
    sends += slot->panel == 2 && slot->param >= DAW_UI_MIXER_SEND;
    tsends += slot->panel == 3 && slot->param >= DAW_UI_MIXER_SEND;
  }

  DAW_TEST_ASSERT(sends == 2 && tsends == 3,
                  "the kick's sends to the rack's two returns; the track's "
                  "to three (%d %d)",
                  sends, tsends);
  int last = layout.n_slots - 1;
  DAW_TEST_ASSERT(layout.slot[last].param == DAW_UI_MIXER_SEND + 2 &&
                      daw_ui_slot_info(&layout, last) == &daw_ui_send_param &&
                      daw_ui_slot_value(&layout, last) == -60.0f &&
                      daw_ui_slot_set(&layout, last, -6.0f) == 2 &&
                      drums_track->chain.mixer.send[2] > 0.50f &&
                      drums_track->chain.mixer.send[2] < 0.51f,
                  "a send's knob: off at -60, -6 dB a gain of 0.501");
  const int row0 = 1 + 4 * DAW_UI_PAD_H;
  const int own_col = layout.panel[0].own_col;
  DAW_UI_HIT hit = daw_ui_hit(&layout, row0 + 1, own_col + 2);
  DAW_UI_HIT h2 =
      daw_ui_hit(&layout, row0, own_col + DAW_UI_PADS_X * DAW_UI_PAD_W - 1);

  DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_RETURN && hit.index == 1 &&
                      h2.kind == DAW_UI_HIT_RETURN_PRE && h2.index == 0,
                  "under the pads: B, A's Pre / Post at the end");
  shown_k = 2; /* A, past the pads' chains */
  daw_ui_layout(&layout, &drums_track->chain, 2, shown_fixed, NULL, 0, 0);
  sends = 0;

  for (int i = 0; i < layout.n_slots; i++) {
    sends += !layout.panel[layout.slot[i].panel].dev &&
             layout.slot[i].param >= DAW_UI_MIXER_SEND;
  }

  DAW_TEST_ASSERT(
      layout.panel[0].chain == 2 && layout.panel[0].shown == rack->returns[0] &&
          layout.panel[1].dev == rack->returns[0]->devices[0] &&
          layout.panel[2].mixer == &rack->returns[0]->mixer && sends == 0,
      "A shown: its device, its mixer, no sends");
  daw_project_free(project);
}

static void touch(const char *dir, const char *name) {
  char path[512];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  FILE *file = fopen(path, "w");

  if (file) {
    fclose(file);
  }
}

/* a plugin-like type: n parameters in two units, every fourth hidden;
 * its plugin a stand-in (only its being there counts) */
static DAW_PARAM_INFO plug_params[64];
static char plug_names[64][16];
static const char *const PLUG_GROUPS[] = {"", "Filter / Env"};
static const int PLUG_STANDIN = 1;
static DAW_DEVICE_TYPE plug_type;

static DAW_DEVICE *plug_device(uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    snprintf(plug_names[i], sizeof plug_names[i], "%s %u",
             i % 2 ? "Cutoff" : "Level", i);
    plug_params[i] =
        (DAW_PARAM_INFO){.id = 100 + i,
                         .name = plug_names[i],
                         .unit = "",
                         .max = 1,
                         .def = 0.5f,
                         .flags = i % 4 == 3 ? DAW_PARAM_HIDDEN : 0,
                         .group = i < count / 2 ? 0 : 1};
  }

  plug_type = (DAW_DEVICE_TYPE){.id = "vst3.TEST",
                                .name = "Plug",
                                .role = DAW_ROLE_EFFECT,
                                .n_params = count,
                                .params = plug_params,
                                .groups = PLUG_GROUPS,
                                .n_groups = 2,
                                .plugin = &PLUG_STANDIN};
  DAW_DEVICE *device = calloc(1, sizeof(*device));

  device->type = &plug_type;
  device->params = calloc(count, sizeof(float));
  return device;
}

static void plug_free(DAW_DEVICE *device) {
  free(device->params);
  free(device->shown);
  free(device);
}

/* a plugin's panel (d6c2): Ableton's Configure -- a small one's every
 * knob, a big one's none until picked, picked ones in their order; its
 * list in sections, searched, the cursor over the parameters */
static void test_plugin_panel(void) {
  DAW_DEVICE *device = plug_device(8);
  uint32_t idx[64];
  int count = daw_ui_plugin_knobs(device, idx, 64);

  DAW_TEST_ASSERT(count == 6 && idx[0] == 0 && idx[3] == 4,
                  "a small plugin: every knob it could have (%d, the hidden "
                  "left out)",
                  count);
  plug_free(device);
  device = plug_device(64);
  DAW_TEST_ASSERT(daw_ui_plugin_knobs(device, idx, 64) == 0,
                  "past %d: none until picked", DAW_UI_CONFIGURE_ALL);
  daw_device_show(device, 9, 1);
  daw_device_show(device, 2, 1);
  daw_device_show(device, 3, 1); /* hidden: kept, not a knob */
  count = daw_ui_plugin_knobs(device, idx, 64);
  DAW_TEST_ASSERT(device->configured && count == 2 && idx[0] == 9 &&
                      idx[1] == 2,
                  "picked: in the order picked, a hidden one not a knob");
  daw_device_show(device, 9, 0);
  DAW_TEST_ASSERT(daw_ui_plugin_knobs(device, idx, 64) == 1 && idx[0] == 2 &&
                      daw_device_shown(device, 9) < 0,
                  "taken off again");
  /* on the panel: its knobs, nothing else */
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_AUDIO, -1);

  track->chain.devices = malloc(sizeof(*track->chain.devices));
  track->chain.devices[0] = device;
  track->chain.n_devices = 1;
  daw_device_show(device, 5, 1);
  static DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &track->chain, 2, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(layout.n_slots == 2 && layout.slot[0].param == 2 &&
                      layout.slot[1].param == 5 &&
                      layout.panel[0].n_groups == 0,
                  "the panel: the picked knobs only, no sections");

  DAW_UI_PLIST plist;
  daw_ui_plist_open(&plist, device);
  DAW_TEST_ASSERT(plist.n_params == 48 && plist.rows[0].header == 0 &&
                      plist.rows[24].header && plist.rows[24].group == 1 &&
                      daw_ui_plist_param(&plist) == 0,
                  "the list: 48 parameters, the root's first, a heading "
                  "for the unit");
  daw_ui_plist_move(&plist, 24, 10);
  DAW_TEST_ASSERT(daw_ui_plist_param(&plist) == 32 && plist.cursor == 25 &&
                      plist.scroll == 16,
                  "moved past the heading, kept in view (%d, row %d)",
                  daw_ui_plist_param(&plist), plist.cursor);
  daw_ui_plist_filter(&plist, "cut");
  DAW_TEST_ASSERT(plist.n_params == 16 && daw_ui_plist_param(&plist) == 1,
                  "searched: the cutoffs, the cursor on the first (where it "
                  "was isn't one)");
  daw_ui_plist_move(&plist, 9, 10);
  daw_ui_plist_filter(&plist, "cu");
  DAW_TEST_ASSERT(daw_ui_plist_param(&plist) == 37,
                  "searched again: the cursor where it was");
  daw_ui_plist_filter(&plist, "env lev");
  DAW_TEST_ASSERT(plist.n_params == 16 && plist.rows[0].header &&
                      daw_ui_plist_param(&plist) == 32,
                  "two words: a unit's name and a parameter's (%d)",
                  plist.n_params);
  DAW_TEST_ASSERT(!daw_ui_plist_at(&plist, 0) && daw_ui_plist_at(&plist, 2) &&
                      daw_ui_plist_param(&plist) == 34,
                  "a click: on a parameter, not its heading");
  daw_ui_plist_filter(&plist, "nothing like it");
  DAW_TEST_ASSERT(plist.n == 0 && daw_ui_plist_param(&plist) == -1,
                  "nothing matching: nothing under the cursor");
  daw_ui_plist_free(&plist);
  track->chain.n_devices = 0;
  free(track->chain.devices);
  track->chain.devices = NULL;
  plug_free(device);
  daw_project_free(project);
}

/* an import's automation seen: the lane a track shows first the one
 * that moves, "2/3" among those that do; a plugin's automated parameters
 * on its panel (a big one's, a configured one's; a small one's already
 * are) */
static void test_env_knobs(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bass_track = daw_track_add(project, "Bass", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *device = plug_device(64);

  device->id = 7;
  bass_track->chain.devices = malloc(sizeof(*bass_track->chain.devices));
  bass_track->chain.devices[0] = device;
  bass_track->chain.n_devices = 1;
  DAW_ENVELOPE *wheel = daw_env_get(bass_track, DAW_AUTO_DEVICE, 7, 8);
  DAW_ENVELOPE *cut = daw_env_get(bass_track, DAW_AUTO_DEVICE, 7, 9);
  DAW_ENVELOPE *hid =
      daw_env_get(bass_track, DAW_AUTO_DEVICE, 7, 3); /* hidden */
  DAW_ENVELOPE *none = daw_env_get(bass_track, DAW_AUTO_DEVICE, 7, 10);

  daw_env_insert(wheel, 0, 0.2f);
  daw_env_insert(cut, 0, 0.7f);
  daw_env_insert(hid, 0, 0.1f);
  int at = 0;
  DAW_ENVELOPE *first = daw_ui_env_shown(bass_track);
  const int moving = daw_ui_env_moving(bass_track, cut, &at);
  DAW_TEST_ASSERT(first == wheel && first->shown && moving == 3 && at == 2,
                  "none picked: the first lane that moves shown; the cutoff "
                  "the 2nd of 3 moving");
  uint32_t idx[64];

  DAW_TEST_ASSERT(daw_ui_plugin_knobs(device, idx, 64) == 0 &&
                      daw_ui_env_knobs(project, bass_track) == 2 &&
                      daw_ui_plugin_knobs(device, idx, 64) == 2 &&
                      idx[0] == 8 && idx[1] == 9 &&
                      daw_device_shown(device, none->param) < 0,
                  "a big plugin: its two automated knobs on its panel (the "
                  "hidden one and the lane without points not)");
  DAW_TEST_ASSERT(daw_ui_env_knobs(project, bass_track) == 0 &&
                      daw_ui_plugin_knobs(device, idx, 64) == 2,
                  "again: nothing more");
  daw_device_show(device, 8, 0);
  daw_device_show(device, 20, 1);
  DAW_TEST_ASSERT(daw_ui_env_knobs(project, bass_track) == 1 &&
                      daw_ui_plugin_knobs(device, idx, 64) == 3 && idx[2] == 8,
                  "configured: an automated one taken off comes back, after "
                  "the picked");
  bass_track->chain.n_devices = 0;
  free(bass_track->chain.devices);
  bass_track->chain.devices = NULL;
  plug_free(device);
  device = plug_device(8);
  device->id = 7;
  bass_track->chain.devices = malloc(sizeof(*bass_track->chain.devices));
  bass_track->chain.devices[0] = device;
  bass_track->chain.n_devices = 1;
  daw_env_insert(daw_env_get(bass_track, DAW_AUTO_DEVICE, 7, 2), 0, 0.4f);
  DAW_TEST_ASSERT(daw_ui_env_knobs(project, bass_track) == 0 &&
                      !device->configured &&
                      daw_ui_plugin_knobs(device, idx, 64) == 6,
                  "a small plugin not configured: all its knobs stay");
  bass_track->chain.n_devices = 0;
  free(bass_track->chain.devices);
  bass_track->chain.devices = NULL;
  plug_free(device);
  daw_project_free(project);
}

/* the Plugins place: kinds, vendors, plugins, a plugin's id; up the
 * same way back */
static void test_browser_plugins(void) {
  static const DAW_BROWSER_PLUGIN_INFO infos[] = {
      {"Surge XT", "Surge Synth Team", "AAA", 1, NULL, 0},
      {"Surge XT Effects", "Surge Synth Team", "BBB", 0, NULL, 0},
      {"Dexed", "Digital Suburban", "CCC", 1, NULL, 0},
      {"Odd", "A/B", "DDD", 0, NULL, 0},
      {"Arp", "Notes Co", "EEE", 0, NULL, 1}, /* a note effect (m8b) */
  };
  DAW_BROWSER browser;
  memset(&browser, 0, sizeof browser);
  daw_browser_open(&browser, "", NULL);
  DAW_TEST_ASSERT(
      daw_browser_add_place(&browser, "Plugins", DAW_BROWSER_PLUGINS),
      "the Plugins place: not a folder, a place all the same");
  daw_browser_set_plugins(&browser, infos, 5);
  char buf[4096];

  daw_browser_enter(&browser, buf, sizeof buf);
  DAW_TEST_ASSERT(browser.n == 4 && browser.e[0].kind == DAW_BROWSER_UP &&
                      !strcmp(browser.e[1].name, "Effects") &&
                      !strcmp(browser.e[2].name, "Instruments") &&
                      !strcmp(browser.e[3].name, "MIDI Effects"),
                  "its top: Effects, Instruments, MIDI Effects");
  daw_browser_move(&browser, 2, 10);
  daw_browser_enter(&browser, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(browser.path, "vst3:Instruments") && browser.n == 3 &&
                      !strcmp(browser.e[1].name, "Digital Suburban") &&
                      !strcmp(browser.e[2].name, "Surge Synth Team"),
                  "the instruments' vendors (%s)", browser.path);
  daw_browser_move(&browser, 2, 10);
  daw_browser_enter(&browser, buf, sizeof buf);
  DAW_TEST_ASSERT(browser.n == 2 && browser.e[1].kind == DAW_BROWSER_PLUGIN &&
                      !strcmp(browser.e[1].name, "Surge XT") &&
                      !strcmp(browser.e[1].id, "AAA"),
                  "a vendor's instruments, their ids");
  daw_browser_move(&browser, 1, 10);
  int idx = daw_browser_enter(&browser, buf, sizeof buf);

  DAW_TEST_ASSERT(idx == 0 && !strcmp(buf, "vst3:Instruments/Surge Synth Team/"
                                           "Surge XT"),
                  "Enter on one: the caller's (%s)", buf);
  daw_browser_up(&browser);
  DAW_TEST_ASSERT(
      !strcmp(browser.path, "vst3:Instruments") &&
          !strcmp(browser.e[browser.cursor].name, "Surge Synth Team"),
      "up: the vendors, on the one it came from");
  daw_browser_up(&browser);
  DAW_TEST_ASSERT(!strcmp(browser.path, "vst3:") &&
                      !strcmp(browser.e[browser.cursor].name, "Instruments"),
                  "up: the top, on the kind");
  daw_browser_up(&browser);
  DAW_TEST_ASSERT(browser.path[0] == 0 &&
                      !strcmp(browser.e[browser.cursor].name, "Plugins"),
                  "up: the places, on Plugins");
  daw_browser_open(&browser, "vst3:MIDI Effects", NULL);
  DAW_TEST_ASSERT(browser.n == 2 && !strcmp(browser.e[1].name, "Notes Co"),
                  "the note effect's vendor under MIDI Effects");
  daw_browser_open(&browser, "vst3:Effects", NULL);
  DAW_TEST_ASSERT(browser.n == 3 && !strcmp(browser.e[1].name, "A-B"),
                  "a vendor with a slash: a folder's name all the same; the "
                  "note effect's not among the effects");
  daw_browser_set_plugins(&browser, infos, 2);
  DAW_TEST_ASSERT(browser.n == 2 &&
                      !strcmp(browser.e[1].name, "Surge Synth Team"),
                  "the list replaced: shown again from it");
  daw_browser_free(&browser);
}

static void test_browser(void) {
  char dir[] = "/tmp/daw-browse-XXXXXX";
  if (!mkdtemp(dir)) {
    return;
  }

  char path[512];
  snprintf(path, sizeof path, "%s/Kits", dir);
  daw_os_mkdir(path, 0755);
  snprintf(path, sizeof path, "%s/b dir", dir);
  daw_os_mkdir(path, 0755);
  touch(dir, "z.wav");
  touch(dir, "A.SFZ");
  touch(dir, "Mid.flac");
  touch(dir, ".hidden.wav");
  touch(dir, "notes.txt");
  DAW_BROWSER browser;
  daw_browser_init(&browser);

  int places = browser.n_places;
  DAW_TEST_ASSERT(
      daw_browser_add_place(&browser, "Test", dir) &&
          !daw_browser_add_place(&browser, "Nope", "/no/such/dir") &&
          browser.n == (size_t)places + 1 && !browser.path[0] &&
          browser.e[browser.n - 1].kind == DAW_BROWSER_PLACE,
      "the places: home's, then one added (a missing one not)");
  browser.cursor = (int)browser.n - 1;
  char buf[4096];
  DAW_TEST_ASSERT(daw_browser_enter(&browser, buf, sizeof buf) == 1 &&
                      !strcmp(browser.path, dir) && browser.n == 6,
                  "Enter on a place: its folder, six entries (%zu)", browser.n);
  const char *want[] = {"..", "b dir", "Kits", "A.SFZ", "Mid.flac", "z.wav"};
  const DAW_BROWSER_KIND kinds[] = {DAW_BROWSER_UP,    DAW_BROWSER_DIR,
                                    DAW_BROWSER_DIR,   DAW_BROWSER_SFZ,
                                    DAW_BROWSER_AUDIO, DAW_BROWSER_AUDIO};
  int order = browser.n == 6;

  for (size_t i = 0; order && i < 6; i++) {
    order =
        !strcmp(browser.e[i].name, want[i]) && browser.e[i].kind == kinds[i];
  }

  DAW_TEST_ASSERT(order, "\"..\", folders, then the SFZ and audio files by "
                         "name ignoring case; hidden and other files left out");
  browser.cursor = 2;
  DAW_TEST_ASSERT(daw_browser_enter(&browser, buf, sizeof buf) == 1 &&
                      browser.n == 1,
                  "into Kits: only \"..\" there");
  daw_browser_up(&browser);
  DAW_TEST_ASSERT(!strcmp(browser.path, dir) && browser.cursor == 2,
                  "up again: the cursor on Kits, where it came from");
  browser.cursor = 5;
  int idx = daw_browser_enter(&browser, buf, sizeof buf);

  snprintf(path, sizeof path, "%s/z.wav", dir);
  DAW_TEST_ASSERT(idx == 0 && !strcmp(buf, path) &&
                      daw_browser_selected(&browser, buf, sizeof buf) ==
                          DAW_BROWSER_AUDIO,
                  "Enter on a file: left to the caller, its full path");
  daw_browser_up(&browser);
  DAW_TEST_ASSERT(!browser.path[0] && browser.cursor == places,
                  "up from a place's folder: the places, on that place");
  /* the cursor in view: 3 rows of 6 */
  daw_browser_open(&browser, dir, NULL);
  daw_browser_move(&browser, 4, 3);
  DAW_TEST_ASSERT(browser.cursor == 4 && browser.scroll == 2,
                  "down 4 in 3 rows: scrolled 2");
  daw_browser_move(&browser, 100, 3);
  DAW_TEST_ASSERT(browser.cursor == 5 && browser.scroll == 3,
                  "past the end: on the last");
  daw_browser_move(&browser, -100, 3);
  DAW_TEST_ASSERT(browser.cursor == 0 && browser.scroll == 0,
                  "past the top: the first");
  DAW_TEST_ASSERT(!daw_browser_open(&browser, "/no/such/dir", NULL) &&
                      !strcmp(browser.path, dir),
                  "a folder that won't open: the list stays");
  daw_browser_free(&browser);

  if (daw_test_rm_rf(dir) != 0) {
    printf("left %s\n", dir);
  }
}

/* the library's l1: a ctui-daw project's folder listed as one, opened
 * as its tracks (a group's a step in, the master last), a track's
 * devices, a rack's chains, a chain's devices; up again onto where it
 * came from */
/* a macro of notes: stepped in semitones, shown and typed as notes */
static void test_macro_notes(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bass_track = daw_track_add(project, "Bass", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&bass_track->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *device =
      daw_chain_add(daw_rack_add_chain(rack, "a"), "daw.disperser");
  const uint32_t idx = (uint32_t)daw_param_index(device->type, "frequency");
  DAW_MACRO_MAP *mapped = daw_macro_map(project, rack, 0, device, idx);

  mapped->min = 440.0f; /* A4 .. A5 */
  mapped->max = 880.0f;
  const uint32_t macro = DAW_RACK_MACRO(0);
  char buf[16];

  DAW_TEST_ASSERT(
      !daw_ui_macro_note(project, rack, macro, 0.0f, buf, sizeof buf),
      "a plain macro has no note");
  DAW_TEST_ASSERT(daw_ui_macro_snap(project, rack, macro, 33.3f) == 33.3f,
                  "nor steps");
  rack->macro_notes = 1;
  snprintf(rack->macro_name[0], sizeof rack->macro_name[0], "Key");
  const float step = 127.0f / 12.0f;
  DAW_TEST_ASSERT(
      fabsf(daw_ui_macro_snap(project, rack, macro, 33.3f) - 3 * step) < 1e-3f,
      "snapped to a semitone");
  char want[8];
  char at[8];

  daw_keys_name(69, want, sizeof want);
  daw_ui_macro_note(project, rack, macro, 0.0f, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, want), "its low end, A (%s, %s)", buf, want);
  daw_keys_name(72, want, sizeof want);
  daw_ui_macro_note(project, rack, macro, 3 * step, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, want), "three semitones up, C (%s)", buf);
  float value = -1.0f;

  snprintf(at, sizeof at, "%s", want);
  DAW_TEST_ASSERT(daw_ui_macro_note_parse(project, rack, macro, at, &value) &&
                      fabsf(value - 3 * step) < 1e-3f,
                  "a note typed");
  DAW_TEST_ASSERT(!daw_ui_macro_note_parse(project, rack, macro, "x", &value),
                  "what isn't one refused");
  DAW_TEST_ASSERT(!strcmp(daw_ui_param_label(rack, macro), "Key"),
                  "its name on its knob");
  DAW_TEST_ASSERT(strcmp(daw_ui_param_label(rack, DAW_RACK_MACRO(1)), "Key"),
                  "the others' as they were");
  daw_project_free(project);
}

/* the Library place: its kinds, a kind's candidates, one's uses, back */
static void test_browser_library(void) {
  DAW_BROWSER browser;
  daw_browser_init(&browser);

  char buf[4096];
  DAW_LIB_USE uses[] = {{"/m/Song A", "Bass", "3/1", 0, 1, 2},
                        {"/m/Song B", "Bass", "4/2", 0, 2, 1}};
  DAW_LIB_CANDIDATE candidates[] = {{.kind = DAW_LIB_TRACK, .name = "Lead"},
                                    {.kind = DAW_LIB_RACK,
                                     .name = "Bass",
                                     .type = "FX Rack",
                                     .n_projects = 2,
                                     .n_variants = 2,
                                     .uses = uses,
                                     .n_uses = 2}};
  DAW_LIBRARY library = {.c = candidates, .n = 2};

  daw_browser_add_place(&browser, "Library", DAW_BROWSER_LIBRARY);
  DAW_TEST_ASSERT(daw_browser_open(&browser, DAW_BROWSER_LIBRARY, NULL) &&
                      browser.n == 2 && browser.e[1].kind == DAW_BROWSER_NOTE,
                  "nothing scanned: what to do");
  daw_browser_set_library(&browser, &library);
  DAW_TEST_ASSERT(browser.n == 5, "its kinds and .. (%zu)", browser.n);
  browser.cursor = 2;
  DAW_TEST_ASSERT(!strcmp(browser.e[2].name, "Racks"), "racks second (%s)",
                  browser.e[2].name);
  daw_browser_enter(&browser, buf, sizeof buf);
  DAW_TEST_ASSERT(browser.n == 2 && browser.e[1].kind == DAW_BROWSER_CANDIDATE,
                  "a kind's candidates (%zu)", browser.n);
  browser.cursor = 1;
  int kind = daw_browser_selected(&browser, buf, sizeof buf);

  DAW_TEST_ASSERT(kind == DAW_BROWSER_CANDIDATE &&
                      !strcmp(buf, "/m/Song A/project.json:3/1"),
                  "it's where its most common use is (%s)", buf);
  DAW_TEST_ASSERT(daw_browser_candidate(&browser) == &candidates[1],
                  "the candidate");
  DAW_TEST_ASSERT(daw_browser_enter(&browser, buf, sizeof buf) == 0,
                  "Enter is the caller's");
  daw_browser_into(&browser);
  DAW_TEST_ASSERT(browser.n == 3 && browser.e[2].kind == DAW_BROWSER_USE,
                  "its uses (%zu)", browser.n);
  browser.cursor = 2;
  daw_browser_selected(&browser, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "/m/Song B/project.json:4/2"), "a use's (%s)",
                  buf);
  DAW_TEST_ASSERT(daw_browser_candidate(&browser) == &candidates[1],
                  "still the candidate");
  daw_browser_up(&browser);
  DAW_TEST_ASSERT(browser.e[browser.cursor].kind == DAW_BROWSER_CANDIDATE &&
                      browser.e[browser.cursor].index == 1,
                  "back on it");
  daw_browser_up(&browser);
  DAW_TEST_ASSERT(!strcmp(browser.path, DAW_BROWSER_LIBRARY), "the kinds");
  daw_browser_up(&browser);
  DAW_TEST_ASSERT(!browser.path[0], "the places");
  daw_browser_free(&browser);
}

static void test_browser_project(void) {
  char dir[] = "/tmp/daw-browse-XXXXXX";
  if (!mkdtemp(dir)) {
    return;
  }

  char song[600];
  char err[256];
  char buf[4096];
  char want[4200];
  snprintf(song, sizeof song, "%s/Song", dir);
  DAW_PROJECT *project = daw_project_new(48000);

  daw_track_add(project, "Drums", DAW_TRACK_GROUP, -1);
  daw_track_add(project, "Kick", DAW_TRACK_MIDI, 0);
  DAW_TRACK *bass = daw_track_add(project, "Bass", DAW_TRACK_MIDI, -1);
  daw_chain_add(&bass->chain, "daw.saturator");
  DAW_DEVICE *rack = daw_chain_add(&bass->chain, DAW_EFFECT_RACK);

  daw_rack_add_chain(rack, "Dry");
  daw_chain_add(daw_rack_add_chain(rack, "Wet"), "daw.reverb");
  daw_chain_add(&project->master, "daw.limiter");
  const int saved = daw_project_save(project, song, err, sizeof err);
  daw_project_free(project);
  DAW_BROWSER browser;
  daw_browser_init(&browser);
  daw_browser_open(&browser, dir, NULL);
  DAW_TEST_ASSERT(saved && browser.n == 2 &&
                      browser.e[1].kind == DAW_BROWSER_SONG &&
                      !strcmp(browser.e[1].name, "Song"),
                  "a project's folder listed as one (%s)", saved ? "" : err);
  browser.cursor = 1;
  DAW_TEST_ASSERT(
      daw_browser_enter(&browser, buf, sizeof buf) == 1 && browser.n == 5 &&
          !strcmp(browser.e[1].name, "Drums") && browser.e[1].depth == 0 &&
          !strcmp(browser.e[2].name, "Kick") && browser.e[2].depth == 1 &&
          browser.e[2].kind == DAW_BROWSER_TRACK &&
          !strcmp(browser.e[4].name, "Master") &&
          browser.e[4].kind == DAW_BROWSER_CHAIN,
      "Enter: its tracks, Kick inside Drums, the master last");
  browser.cursor = 3;
  snprintf(want, sizeof want, "%s" DAW_BROWSER_INSIDE "2", song);
  DAW_TEST_ASSERT(daw_browser_enter(&browser, buf, sizeof buf) == 0 &&
                      !strcmp(buf, want),
                  "Enter on a track: the caller's (%s)", buf);
  DAW_TEST_ASSERT(daw_browser_into(&browser) && browser.n == 3 &&
                      browser.e[1].kind == DAW_BROWSER_DEVICE &&
                      browser.e[2].kind == DAW_BROWSER_RACK,
                  "right on it: its devices, the rack one");
  browser.cursor = 2;
  DAW_TEST_ASSERT(daw_browser_into(&browser) && browser.n == 3 &&
                      !strcmp(browser.e[2].name, "Wet") &&
                      browser.e[2].kind == DAW_BROWSER_CHAIN,
                  "right on the rack: its chains");
  browser.cursor = 2;
  DAW_TEST_ASSERT(daw_browser_enter(&browser, buf, sizeof buf) == 1 &&
                      browser.n == 2 && browser.e[1].kind == DAW_BROWSER_DEVICE,
                  "Enter on a chain: its devices");
  browser.cursor = 1;
  snprintf(want, sizeof want, "%s" DAW_BROWSER_INSIDE "2/1/1/0", song);
  DAW_TEST_ASSERT(daw_browser_enter(&browser, buf, sizeof buf) == 0 &&
                      !strcmp(buf, want),
                  "Enter on a device: the caller's, its path (%s)", buf);
  daw_browser_up(&browser);
  DAW_TEST_ASSERT(browser.n == 3 && browser.cursor == 2,
                  "up: the chains, on Wet");
  daw_browser_up(&browser);
  daw_browser_up(&browser);
  DAW_TEST_ASSERT(browser.n == 5 && browser.cursor == 3,
                  "up twice: the tracks, on Bass");
  browser.cursor = 4;
  daw_browser_into(&browser);
  DAW_TEST_ASSERT(browser.n == 2 && !strcmp(browser.e[1].name, "Limiter"),
                  "into the master: its devices (%s)",
                  browser.n == 2 ? browser.e[1].name : "");
  daw_browser_up(&browser);
  daw_browser_up(&browser);
  DAW_TEST_ASSERT(!strcmp(browser.path, dir) && browser.cursor == 1,
                  "up out of it: its folder, on it");
  daw_browser_free(&browser);

  if (daw_test_rm_rf(dir) != 0) {
    printf("left %s\n", dir);
  }
}

/* the effect picker's list, the sidechain's sources in turn, devices in
 * and out of a chain */
static void test_editing(void) {
  const DAW_DEVICE_TYPE *types[DAW_UI_PICK_MAX] = {0};
  int count = daw_ui_effects(types, DAW_UI_PICK_MAX);
  int eq = 0;
  int rack = 0;
  int inst = 0;

  for (int i = 0; i < count; i++) {
    eq |= strcmp(types[i]->id, "daw.eq8") == 0;
    rack |= strcmp(types[i]->id, DAW_EFFECT_RACK) == 0;
    inst |= types[i]->role == DAW_ROLE_INSTRUMENT;
  }

  DAW_TEST_ASSERT(count >= 8 && eq && rack && !inst,
                  "the picker: %d effects, the EQ and the effect rack, no "
                  "instruments",
                  count);
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *track_a = daw_track_add(project, "a", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_b = daw_track_add(project, "b", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_c = daw_track_add(project, "c", DAW_TRACK_MIDI, -1);
  uint32_t route = daw_ui_route_next(project, 0, 1);

  DAW_TEST_ASSERT(route == track_a->id, "from none: the first track");
  route = daw_ui_route_next(project, route, 1);
  DAW_TEST_ASSERT(route == track_c->id, "then past its own (b) to c");
  DAW_TEST_ASSERT(daw_ui_route_next(project, route, 1) == 0, "then none again");
  daw_track_add(project, "R", DAW_TRACK_RETURN, -1);
  DAW_TEST_ASSERT(daw_ui_route_next(project, track_c->id, 1) == 0,
                  "a return never: it plays after every send");
  DAW_DEVICE *eq8 = daw_chain_add(&track_b->chain, "daw.eq8");
  DAW_DEVICE *comp = daw_chain_add(&track_b->chain, "daw.compressor");
  uint32_t bus = 0;
  DAW_TEST_ASSERT(!daw_ui_route(eq8, NULL) && daw_ui_route(comp, &bus) &&
                      bus == 1,
                  "the EQ has no sidechain, the compressor's on bus 1");
  DAW_DEVICE *gate = daw_chain_insert(&track_b->chain, 1, "daw.gate");
  size_t at;
  int owner;
  DAW_TEST_ASSERT(
      track_b->chain.devices[1] == gate && track_b->chain.devices[2] == comp &&
          daw_project_find(project, comp, &at, &owner) == &track_b->chain &&
          at == 2 && owner == 1,
      "inserted between, found again: index 2 on track 1");
  daw_chain_remove(&track_b->chain, 0);
  DAW_TEST_ASSERT(track_b->chain.n_devices == 2 &&
                      track_b->chain.devices[0] == gate,
                  "the first one removed: the rest moved up");
  DAW_TEST_ASSERT(daw_project_find(project, comp, &at, &owner) && at == 1,
                  "the compressor found at its new index");
  count = daw_ui_instruments(types, DAW_UI_PICK_MAX);
  DAW_TEST_ASSERT(
      count == 6 && !strcmp(types[0]->id, "daw.synth") &&
          !strcmp(types[1]->id, "daw.fm") &&
          !strcmp(types[2]->id, "daw.granular") &&
          !strcmp(types[3]->id, "daw.external") &&
          !strcmp(types[5]->id, DAW_DRUM_RACK),
      "an empty track's instruments: the synth, FM, the granular, the "
      "External Instrument, the two racks");
  DAW_TEST_ASSERT(!daw_ui_has_instrument(&track_a->chain) &&
                      !daw_ui_has_instrument(&track_b->chain),
                  "no devices, effects only: no instrument");
  daw_chain_add(&track_a->chain, "daw.synth");
  daw_chain_add(&track_c->chain, DAW_DRUM_RACK);
  DAW_TEST_ASSERT(daw_ui_has_instrument(&track_a->chain) &&
                      daw_ui_has_instrument(&track_c->chain),
                  "a synth, a drum rack at the head: one");
  /* d11: the MIDI effects, where one goes */
  count = daw_ui_midi_effects(types, DAW_UI_PICK_MAX);
  int midi = count == 9 && !strcmp(types[8]->id, DAW_MIDI_RACK) &&
             !strcmp(types[7]->id, "daw.midi_out");

  for (int i = 0; i < 8 && midi; i++) {
    midi &= types[i]->role == DAW_ROLE_MIDI;
  }

  DAW_TEST_ASSERT(midi && !strcmp(types[0]->id, "daw.arpeggiator"),
                  "eight MIDI effects, the Arpeggiator first, MIDI Out last, "
                  "then the MIDI Effect Rack");
  daw_chain_insert(&track_a->chain, 0, "daw.arpeggiator");
  DAW_TEST_ASSERT(daw_ui_has_instrument(&track_a->chain) &&
                      daw_ui_midi_end(&track_a->chain) == 1 &&
                      daw_ui_midi_end(&track_b->chain) == 0,
                  "an Arpeggiator ahead of the synth: still an instrument, "
                  "the next MIDI effect after it");
  DAW_DEVICE *ir = daw_chain_add(&track_c->chain, DAW_INSTRUMENT_RACK);
  DAW_DEVICE *er = daw_chain_add(&track_b->chain, DAW_EFFECT_RACK);
  DAW_CHAIN *chain = daw_rack_add_chain(ir, "i");
  DAW_CHAIN *chain_e = daw_rack_add_chain(er, "e");
  DAW_TRACK *audio_track = daw_track_add(project, "au", DAW_TRACK_AUDIO, -1);
  DAW_TEST_ASSERT(daw_ui_takes_notes(project, &track_a->chain) &&
                      daw_ui_takes_notes(project, chain) &&
                      !daw_ui_takes_notes(project, chain_e) &&
                      !daw_ui_takes_notes(project, &audio_track->chain) &&
                      !daw_ui_takes_notes(project, &project->master),
                  "notes into a MIDI track's chain and an instrument rack's; "
                  "not an effect rack's, an audio track's, the master's");
  DAW_DEVICE *mr = daw_chain_insert(&track_a->chain, 1, DAW_MIDI_RACK);
  DAW_CHAIN *chain_m = daw_rack_add_chain(mr, "m");

  DAW_TEST_ASSERT(daw_ui_midi_end(&track_a->chain) == 2 &&
                      daw_ui_has_instrument(&track_a->chain) &&
                      daw_ui_takes_notes(project, chain_m) &&
                      daw_ui_midi_chain(project, chain_m) &&
                      !daw_ui_midi_chain(project, chain),
                  "a Note FX Rack after the Arpeggiator: both ahead of "
                  "the synth; its chain takes MIDI effects only");
  daw_project_free(project);
}

/* the macro keys, the tags, a range typed, knobs turned through the
 * mappings (src/ui/mapping.c) */
static void test_mapping(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *lone = daw_chain_add(&track->chain, "daw.synth");
  DAW_DEVICE *rack = daw_chain_add(&track->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *inner =
      daw_chain_add(daw_rack_add_chain(rack, "a"), DAW_EFFECT_RACK);
  DAW_DEVICE *eq = daw_chain_add(daw_rack_add_chain(inner, "b"), "daw.eq8");
  const uint32_t out = (uint32_t)daw_param_index(eq->type, "output");
  const uint32_t cut = (uint32_t)daw_param_index(lone->type, "cutoff");
  char msg[160];

  DAW_TEST_ASSERT(
      daw_ui_map_rack(project, eq, out) == inner &&
          daw_ui_map_rack(project, inner, DAW_RACK_MACRO(0)) == rack &&
          daw_ui_map_rack(project, inner, DAW_RACK_SELECTOR) == inner &&
          !daw_ui_map_rack(project, lone, cut),
      "the macro keys' rack: the innermost around it; a rack's "
      "macro the next one out; a selector its own; none for a "
      "lone device");
  DAW_TEST_ASSERT(!daw_ui_macro_key(project, lone, cut, 0, msg, sizeof msg) &&
                      strstr(msg, "group it"),
                  "a lone device: refused, \"%s\"", msg);
  eq->params[out] = 12.0f; /* three quarters of -24..24 */
  int rc = daw_ui_macro_key(project, eq, out, 2, msg, sizeof msg);
  int count = 0;
  char name[32];
  DAW_TEST_ASSERT(rc == 1 && inner->params[DAW_RACK_MACRO(2)] == 95.25f &&
                      daw_ui_mapping(project, eq, out, &count, name,
                                     sizeof name) == DAW_UI_MAP_MACRO &&
                      count == 3,
                  "3 on the EQ's output: onto the inner rack's Macro 3, "
                  "turned to where the knob is (95.25 of 127); tagged M3");
  char range[64];

  DAW_TEST_ASSERT(daw_ui_range_text(project, eq, out, range, sizeof range) &&
                      !strcmp(range, "-24.0 dB .. 24.0 dB"),
                  "its range as text: \"%s\"", range);
  DAW_TEST_ASSERT(
      daw_ui_range_set(project, eq, out, " -6 ..") &&
          daw_ui_range_text(project, eq, out, range, sizeof range) &&
          !strcmp(range, "-6.0 dB .. 24.0 dB") &&
          !daw_ui_range_set(project, eq, out, "-6 to 6") &&
          !daw_ui_range_set(project, lone, cut, "1 .. 2"),
      "\" -6 ..\" sets the min alone; no \"..\" or no mapping "
      "refused");
  /* the knobs: the EQ's output is the macro's, the macro moves it */
  static DAW_UI_LAYOUT layout;
  daw_ui_layout(&layout, &track->chain, 3, NULL, NULL, 0, 0);

  int s_out = -1;
  int s_macro = -1;
  int s_sel = -1;
  int s_cut = -1;

  for (int i = 0; i < layout.n_slots; i++) {
    const DAW_DEVICE *device = layout.panel[layout.slot[i].panel].dev;
    s_out = device == eq && layout.slot[i].param == out ? i : s_out;
    s_macro = device == inner && layout.slot[i].param == DAW_RACK_MACRO(2)
                  ? i
                  : s_macro;
    s_sel = device == inner && layout.slot[i].param == DAW_RACK_SELECTOR
                ? i
                : s_sel;
    s_cut = device == lone && layout.slot[i].param == cut ? i : s_cut;
  }

  DAW_TEST_ASSERT(
      s_out >= 0 && s_macro >= 0 && s_sel >= 0 && s_cut >= 0 &&
          daw_ui_slot_move(project, &layout, s_out, 0.0f) == -1 &&
          daw_ui_slot_move(project, &layout, s_macro, 127.0f) == 1 &&
          eq->params[out] == 24.0f &&
          daw_ui_slot_move(project, &layout, s_macro, 127.0f) == 0 &&
          daw_ui_slot_move(project, &layout, s_cut, 500.0f) == 1,
      "turned: the mapped knob refused, the macro to the top "
      "takes it to 24 dB (live), the same again nothing, a "
      "lone knob live");
  daw_ui_macro_key(project, inner, DAW_RACK_SELECTOR, 0, msg, sizeof msg);
  int s_m1 = -1;

  for (int i = 0; i < layout.n_slots; i++) {
    s_m1 = layout.panel[layout.slot[i].panel].dev == inner &&
                   layout.slot[i].param == DAW_RACK_MACRO(0)
               ? i
               : s_m1;
  }

  DAW_TEST_ASSERT(daw_ui_slot_move(project, &layout, s_m1, 100.0f) == 1 &&
                      inner->params[DAW_RACK_SELECTOR] == 100.0f,
                  "a macro on its rack's selector: moved, live (d9a)");
  DAW_TEST_ASSERT(daw_ui_macro_key(project, eq, out, 2, msg, sizeof msg) == 2 &&
                      daw_ui_mapping(project, eq, out, &count, name,
                                     sizeof name) == DAW_UI_MAP_NONE,
                  "3 again: off it (\"%s\")", msg);
  DAW_MIDI_EVENT cc = {0, DAW_MIDI_CC, 0, 74, 1.0f, 0, 0, NULL};
  daw_learn_set(project, lone, cut, &cc, NULL);
  DAW_MIDI_EVENT sel = {0, DAW_MIDI_CC, 0, 75, 0.0f, 0, 0, NULL};

  DAW_TEST_ASSERT(!daw_learn_set(project, inner, DAW_RACK_SELECTOR, &sel, NULL),
                  "the selector's on Macro 1: not learned");
  daw_ui_macro_key(project, inner, DAW_RACK_SELECTOR, 0, msg, sizeof msg);
  daw_learn_set(project, inner, DAW_RACK_SELECTOR, &sel, NULL);
  daw_ui_learned(project, &cc, NULL, NULL);
  const int cutoff = lone->params[cut] == 20000.0f;

  daw_ui_learned(project, &sel, NULL, NULL);
  DAW_TEST_ASSERT(daw_ui_mapping(project, lone, cut, &count, name,
                                 sizeof name) == DAW_UI_MAP_LEARNED &&
                      !strcmp(name, "CC 74") && cutoff &&
                      inner->params[DAW_RACK_SELECTOR] == 0.0f,
                  "learned: tagged \"%s\"; CC 74 moves the cutoff in the "
                  "model, CC 75 the selector",
                  name);
  daw_project_free(project);
}

/* the inputs (d4a): the patch from the tracks, the labels, the picker */
/* m5b: a dump kept as it came; the SysEx folder and a file's name */
static void test_sysex_ui(void) {
  DAW_UI_DUMP dump = {0};
  const uint8_t sysex_a[] = {0xf0, 0x41, 0xf7};
  const uint8_t sysex_b[] = {0xf0, 0x7e, 0x01, 0xf7};

  DAW_TEST_ASSERT(daw_ui_dump_add(&dump, sysex_a, 3) &&
                      daw_ui_dump_add(&dump, sysex_b, 4) && dump.msgs == 2 &&
                      dump.n == 7 && !memcmp(dump.bytes + 3, sysex_b, 4),
                  "two messages, one after the other");
  daw_ui_dump_clear(&dump);
  DAW_TEST_ASSERT(!dump.bytes && !dump.msgs, "cleared");
  char dir[256];
  char p1[300];
  char p2[300];
  char p3[300];
  setenv("CTUI_DAW_SYSEX", "/x/SysEx", 1);
  const int ok = daw_ui_sysex_dir(dir, sizeof dir);

  unsetenv("CTUI_DAW_SYSEX");
  daw_ui_sysex_path(dir, "TD-3/A", p1, sizeof p1);
  daw_ui_sysex_path(dir, "bank.SYX", p2, sizeof p2);
  daw_ui_sysex_path(dir, "", p3, sizeof p3);
  DAW_TEST_ASSERT(ok && !strcmp(p1, "/x/SysEx/TD-3-A.syx") &&
                      !strcmp(p2, "/x/SysEx/bank.SYX") &&
                      !strcmp(p3, "/x/SysEx/Dump.syx") &&
                      !daw_ui_sysex_path(dir, "n", p1, 8),
                  "the files: %s, %s, %s", p1, p2, p3);
  /* m5c: the folder's .syx, the first by name */
  char tmp[] = "/tmp/ctui-daw-syx-XXXXXX";

  if (!mkdtemp(tmp)) {
    DAW_TEST_ASSERT(0, "a scratch folder");
    return;
  }

  const char *files[] = {"b.syx",     "A.SYX",  "c.syx",
                         "notes.txt", ".h.syx", "d.syx"};
  for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
    snprintf(p1, sizeof p1, "%s/%s", tmp, files[i]);
    FILE *file = fopen(p1, "w");

    if (file) {
      fclose(file);
    }
  }

  static char names[3][DAW_UI_SYSEX_NAME];
  const int count = daw_ui_sysex_files(tmp, names, 3);

  DAW_TEST_ASSERT(count == 3 && !strcmp(names[0], "A.SYX") &&
                      !strcmp(names[1], "b.syx") && !strcmp(names[2], "c.syx"),
                  "the .syx in it, the first three by name, the hidden and "
                  "the text left out (%d: %s %s %s)",
                  count, names[0], names[1], names[2]);
  for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
    snprintf(p1, sizeof p1, "%s/%s", tmp, files[i]);
    unlink(p1);
  }

  rmdir(tmp);
}

/* m3: the MIDI tracks' ports a slot each, who hears the MIDI in and
 * the keyboard, who records, and the header's label */
static void test_midi_in(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *track_a = daw_track_add(project, "A", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_b = daw_track_add(project, "B", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_c = daw_track_add(project, "C", DAW_TRACK_MIDI, -1);
  DAW_TRACK *audio_track = daw_track_add(project, "Audio", DAW_TRACK_AUDIO, -1);

  track_a->midi_in = strdup("TD-3:TD-3 MIDI 1");
  track_a->midi_channel = 2;
  track_b->midi_in = strdup(DAW_MIDI_IN_KEYS);
  track_c->midi_in = strdup("TD-3:TD-3 MIDI 1");
  const char *names[DAW_UI_MIDI_IN_SLOTS];
  size_t len = daw_ui_midi_in_patch(project, names, DAW_UI_MIDI_IN_SLOTS);
  DAW_TEST_ASSERT(len == 1 && !strcmp(names[0], "TD-3:TD-3 MIDI 1") &&
                      track_a->midi_slot == 1 && track_c->midi_slot == 1 &&
                      track_b->midi_slot == 0,
                  "one port two tracks name: one slot, shared; the keyboard "
                  "none");
  DAW_ENGINE_LISTENER listeners[8];

  len = daw_ui_midi_listen(project, track_b->id, listeners, 8);
  DAW_TEST_ASSERT(len == 1 && listeners[0].track_id == track_b->id &&
                      listeners[0].port == DAW_MIDI_PORT_NONE &&
                      listeners[0].play &&
                      daw_ui_hears_keys(project, &listeners[0]),
                  "nothing armed: the selected track, the keyboard's alone");
  len = daw_ui_midi_listen(project, audio_track->id, listeners, 8);
  DAW_TEST_ASSERT(len == 0, "an audio track selected: no MIDI track hears");
  track_a->arm = track_c->arm = 1;
  track_c->monitor = DAW_MONITOR_OFF;
  track_b->monitor = DAW_MONITOR_IN;
  len = daw_ui_midi_listen(project, track_b->id, listeners, 8);
  DAW_TEST_ASSERT(
      len == 3 && listeners[0].track_id == track_a->id &&
          listeners[0].port == 1 && listeners[0].channel == 2 &&
          listeners[0].play && !daw_ui_hears_keys(project, &listeners[0]) &&
          listeners[1].track_id == track_b->id &&
          listeners[2].track_id == track_c->id && !listeners[2].play,
      "the armed ones (Off: recorded only) and the one on In");
  uint32_t ids[8];

  len = daw_ui_midi_rec(project, track_b->id, ids, 8);
  DAW_TEST_ASSERT(len == 2 && ids[0] == track_a->id && ids[1] == track_c->id,
                  "the armed ones record, the one on In doesn't");
  track_a->arm = track_c->arm = 0;
  track_b->monitor = DAW_MONITOR_AUTO;
  audio_track->arm = 1;
  DAW_TEST_ASSERT(daw_ui_midi_rec(project, track_b->id, ids, 8) == 0 &&
                      daw_ui_midi_listen(project, track_b->id, listeners, 8) ==
                          1,
                  "an audio track armed: the selected MIDI track plays, "
                  "not recorded");
  audio_track->arm = 0;
  DAW_TEST_ASSERT(daw_ui_midi_rec(project, track_a->id, ids, 8) == 1 &&
                      ids[0] == track_a->id,
                  "nothing armed: the selected one records (auto-arm)");
  free(track_a->midi_in);
  track_a->midi_in = strdup(DAW_MIDI_IN_OFF);
  track_a->arm = 1;
  DAW_TEST_ASSERT(daw_ui_midi_listen(project, track_a->id, listeners, 8) == 0 &&
                      daw_ui_midi_rec(project, track_a->id, ids, 8) == 0,
                  "no input: hears nothing, records nothing");
  free(track_a->midi_in);
  track_a->midi_in = NULL;
  daw_ui_midi_in_patch(project, names, DAW_UI_MIDI_IN_SLOTS);
  len = daw_ui_midi_listen(project, track_a->id, listeners, 8);
  DAW_TEST_ASSERT(len == 1 && listeners[0].port == DAW_MIDI_PORT_ANY &&
                      daw_ui_hears_keys(project, &listeners[0]),
                  "All ins: every port and the keyboard");
  const DAW_UI_PORT ports[] = {{"TD-3:TD-3 MIDI 1", "TD-3 MIDI 1"}};
  char label[64];
  daw_ui_midi_in_label(track_a, ports, 1, label, sizeof label);
  char l2[64];
  char l3[64];
  char l4[64];

  daw_ui_midi_in_label(track_c, ports, 1, l2, sizeof l2);
  daw_ui_midi_in_label(track_c, NULL, 0, l3, sizeof l3);
  daw_ui_midi_in_label(track_b, ports, 1, l4, sizeof l4);
  DAW_TEST_ASSERT(!strcmp(label, "All ins · 2") && !strcmp(l2, "TD-3 MIDI 1") &&
                      !strcmp(l3, "TD-3 MIDI 1 (not here)") &&
                      !strcmp(l4, "Keyboard"),
                  "the labels (%s; %s; %s; %s)", label, l2, l3, l4);
  /* eight more ports: `track_c`'s TD-3 the first slot, the ninth port none */
  DAW_TRACK *last = NULL;

  for (int k = 0; k < DAW_UI_MIDI_IN_SLOTS; k++) {
    char name[32];
    snprintf(name, sizeof name, "synth %d:in", k);
    last = daw_track_add(project, "X", DAW_TRACK_MIDI, -1);
    last->midi_in = strdup(name);
  }

  DAW_TEST_ASSERT(daw_ui_midi_in_patch(project, names, DAW_UI_MIDI_IN_SLOTS) ==
                          DAW_UI_MIDI_IN_SLOTS &&
                      !last->midi_slot,
                  "a ninth port: no slot");
  daw_ui_midi_in_label(last, ports, 1, label, sizeof label);
  daw_ui_midi_in_label(track_c, ports, 1, l2, sizeof l2);
  DAW_TEST_ASSERT(!strcmp(label, "in (past 8 ports: unheard)") &&
                      !strcmp(l2, "TD-3 MIDI 1"),
                  "its label says so (%s; %s)", label, l2);
  daw_project_free(project);
}

static void test_inputs(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *track_a = daw_track_add(project, "A", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *track = daw_track_add(project, "M", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_b = daw_track_add(project, "B", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *track_c = daw_track_add(project, "C", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *track_n = daw_track_add(project, "N", DAW_TRACK_AUDIO, -1);
  char src_a[] = "iface";
  char src_c[] = "mic";

  track_a->input = (DAW_INPUT){src_a, 0, 2}; /* 1/2 */
  track_b->input = (DAW_INPUT){src_a, 1, 1}; /* 2: shares a's */
  track_c->input = (DAW_INPUT){src_c, 0, 1};
  track->slot[0] = 7;
  DAW_UI_PATCH patch[DAW_UI_INPUT_SLOTS];
  size_t idx = daw_ui_patch(project, patch, DAW_UI_INPUT_SLOTS);

  DAW_TEST_ASSERT(idx == 3 && !strcmp(patch[0].source, "iface") &&
                      patch[0].channel == 0 && patch[1].channel == 1 &&
                      !strcmp(patch[2].source, "mic"),
                  "three slots: iface 1, iface 2, mic 1 (%zu)", idx);
  DAW_TEST_ASSERT(track_a->slot[0] == 0 && track_a->slot[1] == 1 &&
                      track_b->slot[0] == 1 && track_b->slot[1] == -1 &&
                      track_c->slot[0] == 2 && track_n->slot[0] == -1 &&
                      track->slot[0] == -1,
                  "a stereo pair, a channel shared, mono, none; a MIDI "
                  "track's cleared");
  idx = daw_ui_patch(project, patch, 2);
  DAW_TEST_ASSERT(idx == 2 && track_c->slot[0] == -1,
                  "past the slots: the track gets none");

  char buf[160];
  DAW_UI_SOURCE sources[2] = {{"mic", "USB Mic", 1, 0},
                              {"iface", "USB Interface", 4, 1}};

  daw_ui_input_label(&track_a->input, sources, 2, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "1/2 USB Interface"), "\"%s\"", buf);
  daw_ui_input_label(&track_b->input, sources, 1, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "2 (not here)"), "unplugged: \"%s\"", buf);
  daw_ui_input_label(&track_n->input, sources, 2, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "No input"), "\"%s\"", buf);

  DAW_UI_INPUT_CHOICE choices[16];
  size_t count = daw_ui_input_choices(sources, 2, choices, 16);

  DAW_TEST_ASSERT(count == 1 + 1 + 2 + 4 && choices[0].source == -1 &&
                      !strcmp(choices[1].label, "USB Mic: 1") &&
                      !strcmp(choices[2].label, "USB Interface: 1/2") &&
                      !strcmp(choices[3].label, "USB Interface: 3/4") &&
                      !strcmp(choices[4].label, "USB Interface: 1"),
                  "none, the mic's one channel, the pairs, then each (%zu)",
                  count);
  DAW_TEST_ASSERT(
      daw_ui_input_find(choices, count, sources, &track_a->input) == 2 &&
          daw_ui_input_find(choices, count, sources, &track_b->input) == 5 &&
          daw_ui_input_find(choices, count, sources, &track_n->input) == 0,
      "the tracks' inputs found among them");
  DAW_UI_INPUT_CHOICE choice;
  DAW_TEST_ASSERT(daw_ui_input_default(sources, 2, &choice) &&
                      choice.source == 1 && choice.channel == 0 &&
                      choice.channels == 2,
                  "a new track: the default source's 1/2");
  sources[1].is_default = 0;
  DAW_TEST_ASSERT(daw_ui_input_default(sources, 2, &choice) &&
                      choice.source == 0 && choice.channels == 1,
                  "no default: the first source's (mono: its 1)");
  DAW_TEST_ASSERT(!daw_ui_input_default(sources, 0, &choice),
                  "no source: none");

  for (size_t i = 0; i < project->n_tracks; i++) {
    project->tracks[i]->input.source = NULL; /* the test's strings */
  }

  daw_project_free(project);
}

/* d5a: the Mixer view's strips, folding, scroll, parts, the held peak */
static void test_mix_view(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *drums_track = daw_track_add(project, "Drums", DAW_TRACK_GROUP, -1);

  daw_track_add(project, "Kick", DAW_TRACK_AUDIO, 0);
  daw_track_add(project, "Snare", DAW_TRACK_AUDIO, 0);

  for (int i = 0; i < 6; i++) {
    daw_track_add(project, "Synth", DAW_TRACK_MIDI, -1);
  }

  DAW_MIX_VIEW view = {0};
  /* 5 strips' room: 4 tracks, the master */
  daw_mix_layout(&view, project, 5 * DAW_MIX_STRIP_W, 20, 0);
  DAW_TEST_ASSERT(view.n_all == 9 && view.n == 5 && view.strip[0].track == 0 &&
                      view.strip[1].track == 1 && view.strip[1].depth == 1 &&
                      view.strip[4].track == -1 &&
                      view.strip[4].col == 4 * DAW_MIX_STRIP_W,
                  "four track strips from the first, the group's inside "
                  "it, the master at the right");
  daw_mix_layout(&view, project, 5 * DAW_MIX_STRIP_W, 20, 8);
  DAW_TEST_ASSERT(view.first == 5 && view.strip[3].track == 8 &&
                      view.strip[3].col == 3 * DAW_MIX_STRIP_W,
                  "the last selected: scrolled so it's the last shown (%d)",
                  view.first);
  daw_mix_layout(&view, project, 5 * DAW_MIX_STRIP_W, 20, 6);
  DAW_TEST_ASSERT(view.first == 5, "one in view: no scroll");
  daw_mix_layout(&view, project, 5 * DAW_MIX_STRIP_W, 20, 2);
  DAW_TEST_ASSERT(view.first == 2, "back to the left: it's the first shown");
  drums_track->folded = 1;
  daw_mix_layout(&view, project, 30 * DAW_MIX_STRIP_W, 20, 0);
  DAW_TEST_ASSERT(view.n_all == 7 && view.first == 0 &&
                      view.strip[1].track == 3 &&
                      daw_mix_strip_of(&view, 1) < 0,
                  "folded: its tracks out");
  drums_track->folded = 0;

  daw_mix_layout(&view, project, 30 * DAW_MIX_STRIP_W, 20, 0);
  DAW_TEST_ASSERT(view.name_row == 0 && view.pan_row == 1 &&
                      view.pan_text_row == 3 && view.button_row == 4 &&
                      view.fader_row == 5 && view.fader_h == 13 &&
                      view.peak_row == 18 && view.vol_row == 19,
                  "the parts down a strip, the fader the rest");
  const int x1 = view.strip[1].col; /* Kick */
  DAW_MIX_HIT hit = daw_mix_hit(&view, project, 0, 0);

  DAW_TEST_ASSERT(hit.kind == DAW_MIX_HIT_FOLD && hit.track == 0,
                  "a group's name starts with its fold");
  hit = daw_mix_hit(&view, project, 4, x1 + DAW_MIX_ARM_COL);
  DAW_MIX_HIT hs = daw_mix_hit(&view, project, 4, x1 + DAW_MIX_SOLO_COL);
  DAW_MIX_HIT hg = daw_mix_hit(&view, project, 4, DAW_MIX_ARM_COL);

  DAW_TEST_ASSERT(hit.kind == DAW_MIX_HIT_ARM && hit.track == 1 &&
                      hs.kind == DAW_MIX_HIT_SOLO &&
                      hg.kind == DAW_MIX_HIT_STRIP,
                  "arm, solo; a group has no arm");
  hit = daw_mix_hit(&view, project, 12, x1 + DAW_MIX_FADER_COL + 1);
  hs = daw_mix_hit(&view, project, 12, x1 + DAW_MIX_METER_COL);
  hg = daw_mix_hit(&view, project, 12, x1 + DAW_MIX_STRIP_W - 1);
  DAW_TEST_ASSERT(hit.kind == DAW_MIX_HIT_FADER &&
                      hs.kind == DAW_MIX_HIT_METER &&
                      hg.kind == DAW_MIX_HIT_NONE,
                  "the fader, the meters; the separator nothing");
  const int col = view.strip[view.n - 1].col;

  hit = daw_mix_hit(&view, project, 4, col + DAW_MIX_MUTE_COL);
  hs = daw_mix_hit(&view, project, 18, col + 2);
  DAW_TEST_ASSERT(hit.kind == DAW_MIX_HIT_STRIP && hit.track == -1 &&
                      hs.kind == DAW_MIX_HIT_PEAK,
                  "the master: no buttons; its held peak");
  daw_mix_layout(&view, project, 30 * DAW_MIX_STRIP_W, 8, 0);
  DAW_TEST_ASSERT(view.pan_row < 0 && view.button_row == 1 &&
                      view.fader_row == 2 && view.fader_h == 4,
                  "short: no pan, the fader still there");
  /* d9c: the latency's row while there's any, from the fader */
  view.lat_wanted = 1;
  daw_mix_layout(&view, project, 30 * DAW_MIX_STRIP_W, 20, 0);
  hit = daw_mix_hit(&view, project, 5, x1 + DAW_MIX_FADER_COL);
  DAW_TEST_ASSERT(view.lat_row == 5 && view.fader_row == 6 &&
                      view.fader_h == 12 && hit.kind == DAW_MIX_HIT_STRIP,
                  "the latency under the buttons, the fader a row shorter");
  daw_mix_layout(&view, project, 30 * DAW_MIX_STRIP_W, 8, 0);
  DAW_TEST_ASSERT(view.lat_row == 2 && view.fader_h == 3,
                  "short: the fader keeps three (%d, %d)", view.lat_row,
                  view.fader_h);
  daw_mix_layout(&view, project, 30 * DAW_MIX_STRIP_W, 7, 0);
  DAW_TEST_ASSERT(view.lat_row < 0, "shorter: no latency row");
  view.lat_wanted = 0;

  DAW_MIX_HOLD hold = {0};
  daw_mix_hold(&hold, 0.5f, 1000);
  daw_mix_hold(&hold, 0.2f, 2000);
  const float kept = hold.held;
  daw_mix_hold(&hold, 0.1f, 2600);
  const float fell = hold.held;

  daw_mix_hold(&hold, 0.05f, 2700);
  DAW_TEST_ASSERT(kept == 0.5f && fell == 0.1f && hold.held == 0.05f &&
                      hold.top == 0.5f && !daw_mix_clipped(&hold),
                  "held 1.5 s, then following it down; the loudest kept");
  daw_mix_hold(&hold, 1.2f, 2800);
  DAW_TEST_ASSERT(daw_mix_clipped(&hold), "past 0 dBFS: clipped");

  char buf[16];
  char b2[16];
  char b3[16];
  char b4[16];

  daw_mix_pan_text(0.0f, buf, sizeof buf);
  daw_mix_pan_text(-0.74f, b2, sizeof b2);
  daw_mix_pan_text(1.0f, b3, sizeof b3);
  daw_mix_pan_text(0.004f, b4, sizeof b4);
  DAW_TEST_ASSERT(!strcmp(buf, "C") && !strcmp(b2, "37L") &&
                      !strcmp(b3, "50R") && !strcmp(b4, "C"),
                  "pans: %s %s %s %s", buf, b2, b3, b4);
  daw_mix_db_text(-60.0f, buf, sizeof buf);
  daw_mix_db_text(-6.02f, b2, sizeof b2);
  daw_mix_db_text(1.24f, b3, sizeof b3);
  daw_mix_db_text(-0.01f, b4, sizeof b4);
  DAW_TEST_ASSERT(!strcmp(buf, "-inf") && !strcmp(b2, "-6.0") &&
                      !strcmp(b3, "+1.2") && !strcmp(b4, "0.0"),
                  "levels: %s %s %s %s", buf, b2, b3, b4);
  daw_project_free(project);
}

/* d5b: return strips pinned left of the master's, a send row each,
 * Pre / Post in the arm's place */
static void test_mix_returns(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  for (int i = 0; i < 6; i++) {
    daw_track_add(project, "Synth", DAW_TRACK_MIDI, -1);
  }

  daw_track_add(project, "Verb", DAW_TRACK_RETURN, -1);
  daw_track_add(project, "Delay", DAW_TRACK_RETURN, -1);
  DAW_MIX_VIEW view = {0};
  const int W = 6 * DAW_MIX_STRIP_W;

  daw_mix_layout(&view, project, W, 20, 5);
  DAW_TEST_ASSERT(view.n_all == 6 && view.n == 6 && view.first == 3 &&
                      view.strip[3].track == 6 &&
                      view.strip[3].col == W - 3 * DAW_MIX_STRIP_W &&
                      view.strip[4].track == 7 && view.strip[5].track == -1,
                  "three tracks scrolled to the selected, the returns "
                  "pinned before the master");
  daw_mix_layout(&view, project, W, 20, 7);
  DAW_TEST_ASSERT(view.first == 3, "a return selected: no scroll");
  DAW_TEST_ASSERT(view.send_row == 4 && view.n_sends == 2 &&
                      view.button_row == 6 && view.fader_row == 7 &&
                      view.fader_h == 11,
                  "a send row a return under the pan, the buttons after");
  const int col = view.strip[0].col;
  const int xa = view.strip[3].col;
  const int xb = view.strip[4].col;
  const int xm = view.strip[5].col;
  DAW_MIX_HIT hit = daw_mix_hit(&view, project, 4, col + 3);
  DAW_MIX_HIT h2 = daw_mix_hit(&view, project, 5, col + 3);

  DAW_TEST_ASSERT(hit.kind == DAW_MIX_HIT_SEND && hit.send == 0 &&
                      h2.kind == DAW_MIX_HIT_SEND && h2.send == 1,
                  "a track's sends: A, B");
  hit = daw_mix_hit(&view, project, 4, xa + 3);
  h2 = daw_mix_hit(&view, project, 5, xa + 3);
  DAW_MIX_HIT hb = daw_mix_hit(&view, project, 5, xb + 3);
  DAW_MIX_HIT other_hit = daw_mix_hit(&view, project, 4, xm + 3);

  DAW_TEST_ASSERT(hit.kind == DAW_MIX_HIT_STRIP &&
                      h2.kind == DAW_MIX_HIT_SEND && h2.send == 1 &&
                      hb.kind == DAW_MIX_HIT_STRIP &&
                      other_hit.kind == DAW_MIX_HIT_STRIP,
                  "A's only into B; B's none; the master's none");
  hit = daw_mix_hit(&view, project, 6, xa + DAW_MIX_ARM_COL + 2);
  h2 = daw_mix_hit(&view, project, 6, col + DAW_MIX_ARM_COL + 2);
  DAW_TEST_ASSERT(hit.kind == DAW_MIX_HIT_PRE && h2.kind == DAW_MIX_HIT_STRIP,
                  "a return's Pre / Post where a track arms");
  daw_mix_layout(&view, project, W, 12, 0);
  DAW_TEST_ASSERT(view.n_sends == 2 && view.fader_h == 3,
                  "the fader keeps three");
  daw_mix_layout(&view, project, W, 11, 0);
  DAW_TEST_ASSERT(view.n_sends == 1 && view.button_row == 5,
                  "shorter: the sends that fit");
  char name_a[32];
  char name_b[32];
  char text[32];

  daw_mix_label(project, 6, name_a, sizeof name_a);
  daw_mix_label(project, 0, name_b, sizeof name_b);
  daw_mix_label(project, -1, text, sizeof text);
  DAW_TEST_ASSERT(!strcmp(name_a, "A Verb") && !strcmp(name_b, "Synth") &&
                      !strcmp(text, "Master"),
                  "labels: %s, %s, %s", name_a, name_b, text);
  /* a return's output: the master, then a group; none for a track */
  char o1[64];
  char o2[64];
  char o3[64] = "x";
  const int row1 = daw_mix_out_label(project, 6, o1, sizeof o1);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_GROUP, -1);
  const int returns = daw_return_track(project, 0);
  project->tracks[returns]->into = bus_track->id;
  const int r2 = daw_mix_out_label(project, returns, o2, sizeof o2);
  const int r3 = daw_mix_out_label(project, 0, o3, sizeof o3);

  DAW_TEST_ASSERT(row1 && !strcmp(o1, "→ Master") && r2 &&
                      !strcmp(o2, "→ Bus") && !r3 && !o3[0],
                  "a return's output: \"%s\", \"%s\"; a track's none", o1, o2);
  daw_project_free(project);
}

/* d5c: the Arrangement's automation -- the lane a track shows, cycling,
 * labels and texts, rows, the point at a column, the edits undone */
static void test_env_lanes(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *keys_track = daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *gain = daw_chain_add(&keys_track->chain, "utrk.gain");
  DAW_ENVELOPE *env = daw_ui_env_shown(keys_track);
  char buf[64];
  char txt[32];

  daw_ui_env_label(project, keys_track, env, buf, sizeof buf);
  daw_ui_env_text(project, keys_track, env,
                  daw_ui_env_value(project, keys_track, env, 0), txt,
                  sizeof txt);
  DAW_TEST_ASSERT(
      env && env->kind == DAW_AUTO_MIXER && env->param == DAW_MIXER_VOLUME &&
          env->shown && !strcmp(buf, "Mixer: volume") && !strcmp(txt, "0.0 dB"),
      "shown first: the volume, at the fader's 0 dB (%s, %s)", buf, txt);

  if (!env) {
    daw_project_free(project);
    return;
  }

  DAW_ENVELOPE *level_env =
      daw_env_get(keys_track, DAW_AUTO_DEVICE, gain->id, 0);
  daw_env_insert(level_env, 0, 0.5f);
  DAW_ENVELOPE *pan_env = daw_ui_env_cycle(project, keys_track, 1);
  DAW_ENVELOPE *third = daw_ui_env_cycle(project, keys_track, 1);
  DAW_ENVELOPE *back = daw_ui_env_cycle(project, keys_track, 1);
  DAW_ENVELOPE *prev = daw_ui_env_cycle(project, keys_track, -1);

  daw_ui_env_label(project, keys_track, third, buf, sizeof buf);
  DAW_TEST_ASSERT(pan_env && pan_env->param == DAW_MIXER_PAN &&
                      third == level_env && back == env && prev == level_env &&
                      level_env->shown && !env->shown &&
                      !strcmp(buf, "Tracker gain: level"),
                  "volume, pan, the gain's level (it has points), round; "
                  "back (%s)",
                  buf);
  DAW_TEST_ASSERT(daw_ui_env_dot(1.0, 2) == 0 && daw_ui_env_dot(0.0, 2) == 7 &&
                      daw_ui_env_dot_value(0, 2) == 1.0 &&
                      daw_ui_env_dot_value(7, 2) == 0.0,
                  "two rows: eight dots, the top 1");
  DAW_HISTORY *history = daw_history_new(project, 100);
  daw_edit_begin(history, "Add", 0);
  int added = daw_ui_env_toggle(history, env, 960, 0.8f);

  daw_edit_end(history);
  daw_edit_begin(history, "Add", 0);
  daw_ui_env_add(history, env, 1920, 0.2f);
  daw_ui_env_add(history, env, 2880, 0.6f);
  daw_edit_end(history);
  DAW_TEST_ASSERT(added == 1 && env->n_points == 3 &&
                      env->points[0].value == 0.8f &&
                      daw_ui_env_point_at(env, 1900, 100) == 1 &&
                      daw_ui_env_point_at(env, 2000, 100) == -1,
                  "a point at the empty lane's knob value, two more; the one "
                  "in a column found");
  daw_edit_begin(history, "Move", 0);
  int at = daw_ui_env_move(history, env, 1, 5000, 1.5f);

  daw_ui_env_curve(history, env, 0, 2.0f);
  daw_edit_end(history);
  DAW_TEST_ASSERT(at == 1 && env->points[1].tick == 2880 &&
                      env->points[1].value == 1.0f &&
                      env->points[0].curve == 1.0f,
                  "moved: stopped at its neighbour, clamped; a curve clamped");
  daw_history_undo(history);
  DAW_TEST_ASSERT(env->points[1].tick == 1920 && env->points[1].value == 0.2f &&
                      env->points[0].curve == 0.0f,
                  "undone: as it was");
  /* the handles: a curve's on its line halfway, the way its tension
   * moves it; a double curve's at a quarter; a hold's no way */
  double along = 0.0;
  double hv = 0.0;

  daw_edit_begin(history, "Bend", 0);
  daw_ui_env_curve(history, env, 0, 1.0f); /* 0.8 down to 0.2, late */
  daw_edit_end(history);
  const int got = daw_ui_env_handle(env, 0, &along, &hv);

  DAW_TEST_ASSERT(got && along == 0.5 &&
                      fabs(hv - (0.8 - 0.6 * pow(0.5, 4.0))) < 1e-6 &&
                      daw_ui_env_handle_dir(env, 0) == 1 &&
                      daw_ui_env_handle_dir(env, 1) == -1 &&
                      !daw_ui_env_handle(env, 2, &along, &hv),
                  "a fall bent late: its handle high, up with more tension; "
                  "a rise's down; none after the last (%g)",
                  hv);
  daw_edit_begin(history, "Type", 0);
  daw_ui_env_set_shape(history, env, 0, DAW_AUTO_SCURVE);
  daw_ui_env_set_shape(history, env, 1, DAW_AUTO_HOLD);
  daw_ui_env_set_shape(history, env, 2, DAW_AUTO_PULSE); /* the last: none */
  daw_edit_end(history);
  const int s0 = daw_ui_env_handle(env, 0, &along, &hv);

  DAW_TEST_ASSERT(s0 && along == 0.25 && env->points[0].curve == 1.0f &&
                      env->points[1].shape == DAW_AUTO_HOLD &&
                      env->points[2].shape == DAW_AUTO_CURVE &&
                      !daw_ui_env_handle_dir(env, 1) &&
                      daw_ui_env_segment(env, 1000) == 0 &&
                      daw_ui_env_segment(env, 1920) == 1 &&
                      daw_ui_env_segment(env, 2880) == -1 &&
                      daw_ui_env_segment(env, 10) == -1,
                  "shapes set, the tension kept; the segments found by tick");
  daw_history_undo(history);
  DAW_TEST_ASSERT(env->points[0].shape == DAW_AUTO_CURVE &&
                      env->points[1].shape == DAW_AUTO_CURVE,
                  "the shapes undone");
  daw_history_undo(history);
  daw_edit_begin(history, "Remove", 0);
  int out = daw_ui_env_toggle(history, env, 960, 0.0f);

  daw_edit_end(history);
  daw_history_undo(history);
  daw_history_undo(history);
  DAW_TEST_ASSERT(out == 0 && env->n_points == 1, "a toggle takes one out; two "
                                                  "undos leave the first");
  daw_history_free(history);
  daw_project_free(project);
}

/* the lane chooser's list: the mixer's (a send per return), each device's
 * in the chain's order, a rack's insides after it, the lanes elsewhere
 * last; one picked made and shown */
static void test_env_targets(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *keys_track = daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  DAW_TRACK *the_track = daw_track_add(project, "Other", DAW_TRACK_MIDI, -1);
  daw_track_add(project, "Verb", DAW_TRACK_RETURN, -1);
  DAW_DEVICE *gain = daw_chain_add(&keys_track->chain, "utrk.gain");
  DAW_DEVICE *rack = daw_chain_group(&keys_track->chain, 0);
  DAW_DEVICE *after = daw_chain_add(&keys_track->chain, "utrk.gain");
  DAW_DEVICE *gain_device = daw_chain_add(&the_track->chain, "utrk.gain");

  if (!gain || !rack || !after || !gain_device) {
    DAW_TEST_ASSERT(0, "the devices made");
    daw_project_free(project);
    return;
  }

  DAW_ENVELOPE *level_env =
      daw_env_get(keys_track, DAW_AUTO_DEVICE, gain->id, 0);
  DAW_ENVELOPE *env =
      daw_env_get(keys_track, DAW_AUTO_DEVICE, gain_device->id, 1);

  daw_env_insert(level_env, 0, 0.5f);
  daw_env_insert(env, 0, 0.5f);
  DAW_UI_ENV_TARGET targets[256];
  const size_t count = daw_ui_env_targets(project, keys_track, targets, 256);
  size_t rk = 0;
  size_t inner = 0;
  size_t outer = 0;
  size_t last = count ? count - 1 : 0;

  for (size_t i = 0; i < count; i++) {
    rk += targets[i].device == rack->id && targets[i].group == 1;
    inner += targets[i].device == gain->id && targets[i].group == 2;
    outer += targets[i].device == after->id && targets[i].group == 3;
  }

  DAW_TEST_ASSERT(count > 3 && targets[0].kind == DAW_AUTO_MIXER &&
                      targets[0].param == DAW_MIXER_VOLUME &&
                      targets[1].param == DAW_MIXER_PAN &&
                      targets[2].param == DAW_MIXER_SEND &&
                      targets[2].group == 0 && targets[3].group == 1,
                  "the mixer's volume, pan and one send (one return), then "
                  "the first device");
  DAW_TEST_ASSERT(rk > 0 && inner == 2 && outer == 2 &&
                      targets[last].env == env && targets[last].group == 4 &&
                      targets[last].device == gain_device->id,
                  "the rack, the gain inside it, the one after; the lane on "
                  "the other track's gain last, a group of its own");
  size_t at = 0;

  while (at < count &&
         !(targets[at].device == after->id && targets[at].param == 1)) {
    at++;
  }

  DAW_ENVELOPE *envelope = at < count && !targets[at].env
                               ? daw_ui_env_pick(keys_track, &targets[at])
                               : NULL;
  DAW_TEST_ASSERT(
      envelope && envelope->shown && !envelope->n_points && !level_env->shown &&
          daw_ui_env_shown(keys_track) == envelope &&
          daw_env_find(keys_track, DAW_AUTO_DEVICE, after->id, 1) == envelope,
      "the pan of the gain after the rack picked: its lane made, "
      "empty, the one shown");
  DAW_TEST_ASSERT(daw_ui_env_targets(project, keys_track, targets, 2) == count,
                  "two asked for: the count all the same");
  daw_project_free(project);
}

/* the tempo lane: its range and line, points made, moved, ramped and
 * taken out, each undone whole */
static void test_tempo_lane(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  uint32_t lo;
  uint32_t hi;
  daw_ui_tempo_range(project, &lo, &hi);
  DAW_TEST_ASSERT(lo == 110000 && hi == 130000 &&
                      daw_ui_tempo_dot(130000, lo, hi, 3) == 0 &&
                      daw_ui_tempo_dot(110000, lo, hi, 3) == 11 &&
                      daw_ui_tempo_y_bpm(0.5, lo, hi, 0) == 120000 &&
                      daw_ui_tempo_y_bpm(0.26, lo, hi, 1) == 124800,
                  "one point at 120: 110 .. 130 shown, 12 dots");
  DAW_HISTORY *history = daw_history_new(project, 100);
  const int64_t bar = 4 * DAW_PPQN;
  daw_edit_begin(history, "Add", 0);
  int ok = daw_ui_tempo_add(history, project, 4 * bar, 60000);

  ok &= daw_ui_tempo_ramp(history, project, 0, 1);
  daw_edit_end(history);
  daw_ui_tempo_range(project, &lo, &hi);
  DAW_TEST_ASSERT(
      ok && project->tempo.n > 2 && lo == 54000 && hi == 126000 &&
          daw_ui_tempo_bpm_at(project, 2 * bar) == 90000 &&
          daw_ui_tempo_bpm_at(project, 5 * bar) == 60000 &&
          daw_ui_tempo_point_at(&project->tempo, 4 * bar - 50, 100) ==
              &project->tempo.segs[project->tempo.n - 1] &&
          !daw_ui_tempo_point_at(&project->tempo, 2 * bar, 100),
      "120 ramping to 60 at bar 5: 90 halfway; its steps aren't "
      "points");
  daw_edit_begin(history, "Move", 0);
  const int64_t at = daw_ui_tempo_move(history, project, 4 * bar, -5, 80000);
  const int64_t first = daw_ui_tempo_move(history, project, 0, bar, 100000);

  daw_edit_end(history);
  DAW_TEST_ASSERT(at == 1 && first == 0 && project->tempo.segs[0].ramp &&
                      daw_ui_tempo_bpm_at(project, 0) == 100000 &&
                      daw_ui_tempo_bpm_at(project, 1) == 80000,
                  "moved: never onto the first point, which stays at 0, its "
                  "ramp kept");
  daw_history_undo(history);
  DAW_TEST_ASSERT(
      daw_ui_tempo_bpm_at(project, 2 * bar) == 90000 &&
          daw_tempo_map_next(&project->tempo, project->tempo.segs)->tick ==
              4 * bar,
      "undone: the ramp as it was");
  daw_edit_begin(history, "Remove", 0);
  ok = !daw_ui_tempo_remove(history, project, 0) &&
       daw_ui_tempo_remove(history, project, 4 * bar);
  daw_edit_end(history);
  DAW_TEST_ASSERT(ok && project->tempo.n == 1 &&
                      daw_ui_tempo_bpm_at(project, bar) == 120000,
                  "the first point stays; the second goes, the ramp flat");
  daw_history_undo(history);
  daw_history_undo(history);
  DAW_TEST_ASSERT(project->tempo.n == 1 && !project->tempo.segs[0].ramp,
                  "two undos: one point, no ramp");
  daw_history_free(history);
  daw_project_free(project);
}

/* d5c3: a stretch recorded over a lane, back to the old line after it,
 * thinned; one into an empty lane; the playhead back starts another */
static void test_env_record(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *keys_track = daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  DAW_ENVELOPE *env =
      daw_env_get(keys_track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);

  daw_env_insert(env, 0, 0.2f);
  daw_env_insert(env, 4000, 0.6f);
  DAW_HISTORY *history = daw_history_new(project, 100);
  DAW_UI_ENV_REC rec = {0};
  daw_edit_begin(history, "Record", 0);
  int ok = 1;

  for (int k = 0; k <= 10; k++) {
    ok &= daw_ui_env_rec_write(history, &rec, env, 1000 + k * 100, 0.9f);
  }

  const int off = env->off;
  daw_ui_env_rec_end(&rec);
  daw_edit_end(history);
  /* the old line at 999 (0.2 + 0.4 * 999/4000) and at 2001 */
  DAW_TEST_ASSERT(ok && off && !env->off && env->n_points == 6 &&
                      env->points[1].tick == 999 &&
                      fabsf(env->points[1].value - 0.2999f) < 1e-3f &&
                      env->points[2].tick == 1000 &&
                      env->points[3].tick == 2000 &&
                      env->points[4].tick == 2001 &&
                      fabsf(env->points[4].value - 0.4001f) < 1e-3f &&
                      env->points[5].tick == 4000,
                  "a flat stretch: its ends kept, the old line on both sides "
                  "(%zu points)",
                  env->n_points);
  daw_history_undo(history);
  DAW_TEST_ASSERT(env->n_points == 2, "one undo: as it was");
  DAW_ENVELOPE *pan_env =
      daw_env_get(keys_track, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN);

  daw_edit_begin(history, "Record", 0);
  daw_ui_env_rec_write(history, &rec, pan_env, 500, 0.1f);
  daw_ui_env_rec_write(history, &rec, pan_env, 600, 0.3f);
  daw_ui_env_rec_write(history, &rec, pan_env, 600, 0.4f);
  daw_ui_env_rec_write(history, &rec, pan_env, 100,
                       0.8f); /* the loop's start */
  daw_ui_env_rec_end(&rec);
  daw_edit_end(history);
  /* the first stretch: 500, 600 (its 600 replaced); the second, back at
   * 100, goes back to the first's line on both sides (99, 101) */
  DAW_TEST_ASSERT(
      pan_env->n_points == 5 && pan_env->points[0].tick == 99 &&
          pan_env->points[1].tick == 100 && pan_env->points[1].value == 0.8f &&
          pan_env->points[2].tick == 101 && pan_env->points[2].value == 0.1f &&
          pan_env->points[4].tick == 600 && pan_env->points[4].value == 0.4f,
      "an empty lane: no way back; the same tick replaced; the "
      "playhead back: another stretch, back to the first's line");
  daw_history_free(history);
  daw_project_free(project);
}

/* d13b: a rack's modulators on its panel -- the cell adding one, a
 * modulator in use a column of its view and its kind's knobs, the racks
 * a knob's modulators come from, a route's sweep, its depth typed, one
 * taken out */
static int mod_knobs(const DAW_UI_LAYOUT *layout, const DAW_DEVICE *rack,
                     int idx, uint32_t *fields) {
  int count = 0;
  for (int i = 0; i < layout->n_slots; i++) {
    const uint32_t param = layout->slot[i].param;
    if (layout->panel[layout->slot[i].panel].dev == rack &&
        daw_rack_mod_of(param) == idx) {
      fields[count++] = param - DAW_RACK_MOD(idx, 0);
    }
  }

  return count;
}

static int view_hit(const DAW_UI_LAYOUT *layout, DAW_UI_HIT_KIND kind,
                    int index) {
  for (int value = 0; value < layout->panel[0].n_views; value++) {
    const DAW_UI_HIT hit = daw_ui_hit(layout, layout->panel[0].views[value].row,
                                      layout->panel[0].views[value].col);
    if (hit.kind == kind && hit.index == index) {
      return 1;
    }
  }

  return 0;
}

static void test_rack_mods(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *bus_track = daw_track_add(project, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *rack = daw_chain_add(&bus_track->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *clip = daw_chain_add(daw_rack_add_chain(rack, "c"), "udsp.clip");
  DAW_TRACK *the_track = daw_track_add(project, "Other", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *udsp_clip = daw_chain_add(&the_track->chain, "udsp.clip");
  static DAW_UI_LAYOUT layout;
  uint32_t frames[DAW_MOD_FIELDS];

  rack->show_knobs = 1;
  daw_ui_layout(&layout, &bus_track->chain, 2, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(view_hit(&layout, DAW_UI_HIT_MOD_ADD, 0) &&
                      mod_knobs(&layout, rack, 0, frames) == 0 &&
                      layout.panel[0].n_groups == 2,
                  "no modulator: the cell adding the first, no knobs, the "
                  "macros and the output (dry / wet, gain) the groups");
  DAW_TEST_ASSERT(daw_ui_rack_mod_add(rack, 0, DAW_MOD_LFO) &&
                      !daw_ui_rack_mod_add(rack, 0, DAW_MOD_LFO),
                  "an LFO added (again: nothing to do)");
  daw_ui_layout(&layout, &bus_track->chain, 2, NULL, NULL, 0, 0);
  int count = mod_knobs(&layout, rack, 0, frames);

  DAW_TEST_ASSERT(view_hit(&layout, DAW_UI_HIT_MODULATOR, 0) &&
                      view_hit(&layout, DAW_UI_HIT_MOD_ADD, 1) && count == 6 &&
                      frames[0] == DAW_MOD_SHAPE && frames[1] == DAW_MOD_RATE &&
                      frames[2] == DAW_MOD_SYNC && frames[3] == DAW_MOD_PHASE &&
                      frames[4] == DAW_MOD_UNIPOLAR &&
                      frames[5] == DAW_MOD_RETRIG &&
                      layout.panel[0].n_groups == 3,
                  "an LFO: its view, shape rate sync phase unipolar retrig "
                  "in a group of its own; the next one's cell after it");
  rack->params[DAW_RACK_MOD(0, DAW_MOD_SYNC)] = 1.0f;
  daw_ui_rack_mod_add(rack, 0, DAW_MOD_RANDOM);
  daw_ui_layout(&layout, &bus_track->chain, 2, NULL, NULL, 0, 0);
  count = mod_knobs(&layout, rack, 0, frames);
  char name[32];

  DAW_TEST_ASSERT(
      count == 5 && frames[0] == DAW_MOD_SYNC && frames[1] == DAW_MOD_DIV &&
          frames[2] == DAW_MOD_SMOOTH && frames[3] == DAW_MOD_UNIPOLAR &&
          frames[4] == DAW_MOD_RETRIG &&
          !strcmp(daw_ui_rack_mod_name(rack, 0, name, sizeof name), "Random 1"),
      "made random, synced (its fields kept): sync, the "
      "division, smooth, unipolar, retrig; \"Random 1\"");
  daw_ui_rack_mod_add(rack, 0, DAW_MOD_ENV);
  daw_ui_layout(&layout, &bus_track->chain, 2, NULL, NULL, 0, 0);
  count = mod_knobs(&layout, rack, 0, frames);
  DAW_TEST_ASSERT(
      count == 7 && frames[0] == DAW_MOD_ATTACK &&
          frames[1] == DAW_MOD_A_SLOPE && frames[2] == DAW_MOD_DECAY &&
          frames[3] == DAW_MOD_D_SLOPE && frames[4] == DAW_MOD_SUSTAIN &&
          frames[5] == DAW_MOD_RELEASE && frames[6] == DAW_MOD_R_SLOPE &&
          !strcmp(daw_ui_rack_mod_name(rack, 0, name, sizeof name), "Env 1"),
      "an envelope: attack, decay, sustain, release, a slope "
      "after each segment; \"Env 1\"");
  daw_ui_rack_mod_add(rack, 0, DAW_MOD_RANDOM);
  /* who can move what */
  DAW_DEVICE *racks[4];

  DAW_TEST_ASSERT(
      daw_ui_mod_racks(project, clip, 0, racks, 4) == 1 && racks[0] == rack &&
          daw_ui_mod_racks(project, rack, DAW_RACK_MACRO(2), racks, 4) == 1 &&
          daw_ui_mod_racks(project, udsp_clip, 0, racks, 4) == 0,
      "the racks reaching a knob: its rack; the rack's own macro "
      "its own; none outside");
  DAW_TEST_ASSERT(
      daw_ui_mod_reaches(project, rack, clip, 0) &&
          daw_ui_mod_reaches(project, rack, rack, DAW_RACK_MACRO(0)) &&
          !daw_ui_mod_reaches(project, rack, udsp_clip, 0) &&
          !daw_ui_mod_reaches(project, rack, rack,
                              DAW_RACK_MOD(1, DAW_MOD_KIND)),
      "a knob inside, the rack's macro; not outside, not a kind");
  /* a route, its sweep */
  const double norm =
      daw_param_to_norm(&clip->type->params[0], clip->params[0]);
  double lo_n = 0;
  double hi_n = 0;

  DAW_TEST_ASSERT(!daw_ui_mod_sweep(project, clip, 0, norm, &lo_n, &hi_n) &&
                      daw_ui_mod_route(project, rack, 0, clip, 0, 0.25f) == 1 &&
                      daw_ui_mod_route(project, rack, 0, clip, 0, 0.25f) == 2 &&
                      !daw_ui_mod_route(project, rack, 0, udsp_clip, 0, 0.25f),
                  "routed (again: its depth); not outside");
  daw_ui_mod_sweep(project, clip, 0, norm, &lo_n, &hi_n);
  const int bi =
      fabs(lo_n - (norm - 0.25)) < 1e-9 && fabs(hi_n - (norm + 0.25)) < 1e-9;

  rack->params[DAW_RACK_MOD(0, DAW_MOD_UNIPOLAR)] = 1.0f;
  daw_ui_mod_sweep(project, clip, 0, norm, &lo_n, &hi_n);
  const int uni = lo_n == norm && fabs(hi_n - (norm + 0.25)) < 1e-9;
  DAW_TEST_ASSERT(bi && uni, "its sweep: a quarter either way, unipolar up");
  float depth = 0;
  DAW_TEST_ASSERT(daw_ui_depth_parse("+25 %", &depth) && depth == 0.25f &&
                      daw_ui_depth_parse("-40%", &depth) && depth == -0.4f &&
                      daw_ui_depth_parse("250", &depth) && depth == 1.0f &&
                      !daw_ui_depth_parse("deep", &depth) &&
                      !daw_ui_depth_parse("10 dB", &depth),
                  "depths typed: +25 %%, -40%%, 250 (clamped); not words");
  float y[16];

  daw_ui_rack_mod_add(rack, 1, DAW_MOD_LFO);
  rack->params[DAW_RACK_MOD(1, DAW_MOD_SHAPE)] = 2; /* saw up */
  daw_ui_rack_mod_shape(rack, 1, y, 16);
  /* alt+drag's route: the one picked last, else the first */
  DAW_DEVICE *by = NULL;
  daw_ui_mod_route(project, rack, 1, clip, 0, -0.5f);
  const DAW_MOD_ROUTE *first =
      daw_ui_mod_route_on(project, clip, 0, 0, -1, &by);
  const DAW_MOD_ROUTE *picked =
      daw_ui_mod_route_on(project, clip, 0, rack->id, 1, &by);
  const DAW_MOD_ROUTE *gone =
      daw_ui_mod_route_on(project, clip, 0, rack->id, 3, &by);

  DAW_TEST_ASSERT(first && first->mod == 0 && picked && picked->mod == 1 &&
                      by == rack && gone == first &&
                      !daw_ui_mod_route_on(project, clip, 1, 0, -1, &by),
                  "alt+drag's route: modulator 1's first, 2's when picked, "
                  "the first for one not on it; none on an unrouted knob");
  DAW_TEST_ASSERT(daw_ui_depth_drag(0.25f, -100, 200, 0) == 0.75f &&
                      fabsf(daw_ui_depth_drag(0.25f, 100, 200, 1) - 0.2f) <
                          1e-6f &&
                      daw_ui_depth_drag(0.9f, -100, 200, 0) == 1.0f &&
                      daw_ui_depth_drag(-0.9f, 100, 200, 0) == -1.0f,
                  "a depth dragged: up deeper, shift a tenth, clamped");
  daw_mod_unroute(rack, 1, clip->id, 0);
  DAW_TEST_ASSERT(y[0] == -1.0f && fabsf(y[15] - 0.875f) < 1e-6f,
                  "a saw's view over a turn: -1 up to 7/8 (%g .. %g)", y[0],
                  y[15]);
  DAW_TEST_ASSERT(daw_ui_rack_mod_remove(rack, 0) && rack->n_routes == 0 &&
                      !daw_ui_mod_sweep(project, clip, 0, norm, &lo_n, &hi_n) &&
                      daw_ui_rack_mod_free(rack) == 0,
                  "taken out: its routes gone, its slot the next free one");
  daw_project_free(project);
}

/* a search: the files under a folder by the words of a query */
static void test_browser_search(void) {
  char tmp[] = "/tmp/daw-search-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }

  char file_path[256];
  snprintf(file_path, sizeof file_path, "%s/Kicks", tmp);
  daw_os_mkdir(file_path, 0755);
  snprintf(file_path, sizeof file_path, "%s/Song", tmp);
  daw_os_mkdir(file_path, 0755);
  static const char *const files[] = {"Kicks/Deep Kick 01.wav",
                                      "Kicks/snare.wav",
                                      "kick.flac",
                                      "notes.txt",
                                      "Song/project.json",
                                      "Song/inside kick.wav",
                                      ".hid kick.wav"};

  for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
    snprintf(file_path, sizeof file_path, "%s/%s", tmp, files[i]);
    FILE *file = fopen(file_path, "w");

    if (file) {
      fputs("{}", file);
      fclose(file);
    }
  }

  DAW_BROWSER browser;
  daw_browser_init(&browser);
  DAW_TEST_ASSERT(daw_browser_open(&browser, tmp, NULL), "opened");
  DAW_TEST_ASSERT(daw_browser_search_begin(&browser),
                  "a folder can be searched");
  daw_browser_search(&browser, "kick");
  const char *const roots[] = {tmp};
  DAW_BROWSER_INDEX *index_of = daw_browser_index(roots, 1, NULL);

  DAW_TEST_ASSERT(index_of && index_of->n == 3,
                  "audio only, no hidden, no project: %zu",
                  index_of ? index_of->n : 0);
  daw_browser_search_index(&browser, index_of);
  DAW_TEST_ASSERT(browser.n == 3,
                  "the query typed meanwhile applied, folders match too: %zu",
                  browser.n);
  daw_browser_search(&browser, "KICK deep");
  DAW_TEST_ASSERT(browser.n == 1 &&
                      !strcmp(browser.e[0].name, "Kicks/Deep Kick 01.wav"),
                  "every word, any case, from the folder");
  char path[4096];

  DAW_TEST_ASSERT(daw_browser_selected(&browser, path, sizeof path) ==
                          DAW_BROWSER_AUDIO &&
                      strstr(path, "/Kicks/Deep Kick 01.wav") && path[0] == '/',
                  "selected as a whole path");
  daw_browser_search(&browser, "");
  DAW_TEST_ASSERT(browser.n == 3, "no words: all of it");
  daw_browser_search_end(&browser);
  DAW_TEST_ASSERT(!browser.searching && !browser.index &&
                      !strcmp(browser.e[0].name, ".."),
                  "the folder's list back");
  daw_browser_free(&browser);
}

/* the device picker (ui/picker.h): every built-in the picker offers in
 * a category of its own (none in Other), A-Z, ours before the plugins;
 * folds, a search, a VST3's category from its subcategories */
static void test_picker(void) {
  const DAW_DEVICE_TYPE *types[DAW_UI_PICK_MAX] = {0};
  int count = daw_ui_effects(types, DAW_UI_PICK_MAX);

  count += daw_ui_midi_effects(types + count, DAW_UI_PICK_MAX - count);
  count += daw_ui_instruments(types + count, DAW_UI_PICK_MAX - count);
  int other = 0;

  for (int i = 0; i < count; i++) {
    if (daw_pick_cat_of(types[i]) == DAW_PICK_OTHER) {
      printf("  %s: no category\n", types[i]->id);
      other++;
    }
  }

  DAW_TEST_ASSERT(count > 40 && !other, "every built-in has a category");
  DAW_TEST_ASSERT(
      daw_pick_cat_of_sub("Fx|Dynamics|Stereo", 0) == DAW_PICK_DYNAMICS &&
          daw_pick_cat_of_sub("Fx|EQ|Mono", 0) == DAW_PICK_EQ &&
          daw_pick_cat_of_sub("Fx|Reverb", 0) == DAW_PICK_SPACE &&
          daw_pick_cat_of_sub("Fx|Pitch Shift", 0) == DAW_PICK_PITCH &&
          daw_pick_cat_of_sub("Fx|Tools", 0) == DAW_PICK_UTILITY &&
          daw_pick_cat_of_sub("Fx", 0) == DAW_PICK_OTHER &&
          daw_pick_cat_of_sub(NULL, 0) == DAW_PICK_OTHER &&
          daw_pick_cat_of_sub("Instrument|Synth", 1) == DAW_PICK_INSTRUMENTS,
      "a VST3's category: the first subcategory known");

  static const DAW_DEVICE_TYPE PLUG_A = {
      .id = "vst3.A", .name = "alpha comp", .role = DAW_ROLE_EFFECT};
  static const DAW_DEVICE_TYPE PLUG_B = {
      .id = "vst3.B", .name = "Zeta Comp", .role = DAW_ROLE_EFFECT};
  DAW_PICKER picker;
  memset(&picker, 0, sizeof picker);

  for (int i = 0; i < count; i++) {
    daw_picker_add(&picker, types[i], NULL, daw_pick_cat_of(types[i]), 0);
  }

  daw_picker_add(&picker, &PLUG_B, "Vendor Z", DAW_PICK_DYNAMICS, 0);
  daw_picker_add(&picker, &PLUG_A, "Vendor A", DAW_PICK_DYNAMICS, 0);
  DAW_TEST_ASSERT(daw_picker_done(&picker, NULL), "the picker made");
  int sorted = 1;

  for (size_t i = 1; i < picker.n; i++) {
    const DAW_PICK_ENTRY *a = &picker.e[i - 1];
    const DAW_PICK_ENTRY *b = &picker.e[i];

    sorted &=
        a->cat < b->cat ||
        (a->cat == b->cat && (!a->vendor > !b->vendor ||
                              (!a->vendor == !b->vendor &&
                               strcasecmp(a->type->name, b->type->name) <= 0)));
    sorted &= a->cat <= b->cat;
  }

  DAW_TEST_ASSERT(sorted, "by category, ours first, A-Z ignoring case");
  int heads = 0;

  for (size_t r = 0; r < picker.n_rows; r++) {
    heads += picker.rows[r].kind == DAW_PICK_ROW_HEAD;
  }

  DAW_TEST_ASSERT(heads == (int)picker.n_rows && heads >= 10 &&
                      picker.sel == 0 && !daw_picker_current(&picker),
                  "all folded: the categories only, the cursor on the first");

  /* Dynamics unfolded: ours, a separator, the two plugins A-Z */
  daw_picker_fold(&picker, DAW_PICK_DYNAMICS, 1);
  const DAW_PICK_ROW *row = &picker.rows[picker.sel];
  DAW_TEST_ASSERT(row->kind == DAW_PICK_ROW_HEAD &&
                      row->cat == DAW_PICK_DYNAMICS && row->entry >= 10,
                  "unfolded: the cursor on its heading, its count");
  size_t sep = 0;

  for (size_t r = (size_t)picker.sel + 1;
       r < picker.n_rows && picker.rows[r].kind != DAW_PICK_ROW_HEAD; r++) {
    sep = picker.rows[r].kind == DAW_PICK_ROW_SEP ? r : sep;
  }

  DAW_TEST_ASSERT(sep && picker.e[picker.rows[sep + 1].entry].type == &PLUG_A &&
                      picker.e[picker.rows[sep + 2].entry].type == &PLUG_B &&
                      picker.e[picker.rows[sep - 1].entry].vendor == NULL,
                  "ours, then the plugins past a separator, A-Z");
  daw_picker_move(&picker, 1);
  const DAW_PICK_ENTRY *first = daw_picker_current(&picker);

  DAW_TEST_ASSERT(first && first->cat == DAW_PICK_DYNAMICS && !first->vendor,
                  "down: its first entry");
  picker.sel = (int)sep - 1;
  daw_picker_move(&picker, 1);
  DAW_TEST_ASSERT(picker.sel == (int)sep + 1, "the separator skipped");

  /* a search: under its categories, open; words in either order, the
   * vendor's too; the cursor on the first match */
  for (const char *c = "comp vendor"; *c; c++) {
    daw_picker_type(&picker, *c);
  }

  int items = 0;
  for (size_t r = 0; r < picker.n_rows; r++) {
    items += picker.rows[r].kind == DAW_PICK_ROW_ITEM;
  }

  DAW_TEST_ASSERT(items == 2 && daw_picker_current(&picker) &&
                      daw_picker_current(&picker)->type == &PLUG_A,
                  "a search: the two plugins, the cursor on the first");
  picker.search[0] = '\0';

  for (const char *c = "REVERB"; *c; c++) {
    daw_picker_type(&picker, *c);
  }

  DAW_TEST_ASSERT(
      daw_picker_current(&picker) &&
          !strcmp(daw_picker_current(&picker)->type->id, "daw.reverb"),
      "ignoring case, Space's category shown open");
  while (daw_picker_erase(&picker)) {
  }

  DAW_TEST_ASSERT(daw_picker_current(&picker) == NULL &&
                      picker.rows[picker.sel].cat == DAW_PICK_SPACE,
                  "the search gone: its category's heading (folded)");
  picker.search[0] = '\0';
  daw_picker_type(&picker, 'x');
  daw_picker_type(&picker, 'q');
  daw_picker_type(&picker, 'z');
  DAW_TEST_ASSERT(picker.n_rows == 0 && !daw_picker_current(&picker),
                  "nothing matches: no rows");
  daw_picker_move(&picker, 1);
  daw_picker_free(&picker);
}

/* the header bar (winframe.c): a 120-cell row, the buttons in its first 9
 * cells, the menus at [21, 55) */
static void test_winframe(void) {
  DAW_UI_FRAME frame;
  daw_ui_frame_layout(&frame, 120, 21, 55, 20, 0);
  DAW_TEST_ASSERT(frame.title_col == 56 && frame.title_w == 20 &&
                      frame.meter_w == 0,
                  "the title centred, pushed right of the menus: %d+%d",
                  frame.title_col, frame.title_w);
  DAW_TEST_ASSERT(daw_ui_frame_hit(&frame, 0) == DAW_UI_FRAME_CLOSE &&
                      daw_ui_frame_hit(&frame, 2) == DAW_UI_FRAME_CLOSE &&
                      daw_ui_frame_hit(&frame, 3) == DAW_UI_FRAME_MIN &&
                      daw_ui_frame_hit(&frame, 6) == DAW_UI_FRAME_MAX &&
                      daw_ui_frame_hit(&frame, 8) == DAW_UI_FRAME_MAX,
                  "close, minimize, maximize at the left: three cells each");
  DAW_TEST_ASSERT(daw_ui_frame_button_col(&frame, DAW_UI_FRAME_CLOSE) == 0 &&
                      daw_ui_frame_button_col(&frame, DAW_UI_FRAME_MIN) == 3 &&
                      daw_ui_frame_button_col(&frame, DAW_UI_FRAME_MAX) == 6,
                  "the buttons' columns");
  DAW_TEST_ASSERT(daw_ui_frame_hit(&frame, 9) == DAW_UI_FRAME_CAPTION &&
                      daw_ui_frame_hit(&frame, 12) == DAW_UI_FRAME_CAPTION &&
                      daw_ui_frame_hit(&frame, 21) == DAW_UI_FRAME_NONE &&
                      daw_ui_frame_hit(&frame, 54) == DAW_UI_FRAME_NONE &&
                      daw_ui_frame_hit(&frame, 55) == DAW_UI_FRAME_CAPTION &&
                      daw_ui_frame_hit(&frame, 119) == DAW_UI_FRAME_CAPTION &&
                      daw_ui_frame_hit(&frame, 120) == DAW_UI_FRAME_NONE &&
                      daw_ui_frame_hit(&frame, -1) == DAW_UI_FRAME_NONE,
                  "the gap, the app's name and the rest move the window; the "
                  "menus don't");
  /* a long title: pushed right of the menus, cut at the row's end */
  daw_ui_frame_layout(&frame, 120, 21, 55, 100, 0);
  DAW_TEST_ASSERT(frame.title_col == 56 && frame.title_w == 63,
                  "a long title from the menus' gap to the end: %d+%d",
                  frame.title_col, frame.title_w);
  daw_ui_frame_layout(&frame, 59, 21, 55, 20, 0);
  DAW_TEST_ASSERT(frame.title_w == 0, "no room: no title (%d)", frame.title_w);
  /* the load meter: a cell before the row's end, the title left of it */
  daw_ui_frame_layout(&frame, 120, 21, 55, 30, 9);
  DAW_TEST_ASSERT(frame.meter_col == 110 && frame.meter_w == 9 &&
                      frame.title_col == 56 && frame.title_w == 30 &&
                      daw_ui_frame_hit(&frame, 112) == DAW_UI_FRAME_CAPTION,
                  "the meter at %d+%d, the title at %d+%d, the meter moves "
                  "the window",
                  frame.meter_col, frame.meter_w, frame.title_col,
                  frame.title_w);
  daw_ui_frame_layout(&frame, 120, 21, 55, 60, 9);
  DAW_TEST_ASSERT(frame.title_col == 56 && frame.title_w == 53,
                  "a long title cut before the meter: %d+%d", frame.title_col,
                  frame.title_w);
  daw_ui_frame_layout(&frame, 160, 21, 55, 40, 9);
  DAW_TEST_ASSERT(frame.title_col == 60 && frame.meter_col == 150,
                  "room enough: the title centred on the window: %d",
                  frame.title_col);
  daw_ui_frame_layout(&frame, 71, 21, 55, 20, 9);
  DAW_TEST_ASSERT(frame.meter_w == 9 && frame.title_col == 56 &&
                      frame.title_w == 4,
                  "the meter while a title's least fits: %d, %d+%d",
                  frame.meter_w, frame.title_col, frame.title_w);
  daw_ui_frame_layout(&frame, 70, 21, 55, 20, 9);
  DAW_TEST_ASSERT(frame.meter_w == 0 && frame.meter_col == 70 &&
                      frame.title_w == 13,
                  "no room for both: the title, no meter (%d, %d)",
                  frame.meter_w, frame.title_w);
}

/* kitty's theme for our own window (io/kitty.c): 18 "#rrggbb" lines */
static void test_kitty_palette(void) {
  char out[18 * 8 + 1];
  for (int i = 0; i < 18; i++) {
    snprintf(out + i * 8, 9, "#%06x\n", i == 17 ? 0x161616 : i * 0x010101);
  }

  uint32_t palette[DAW_KITTY_COLOURS] = {0};
  DAW_TEST_ASSERT(daw_kitty_palette_parse(out, 18 * 8, palette) &&
                      palette[DAW_KITTY_BG] == 0x161616 &&
                      palette[5] == 0x050505,
                  "the background and an indexed colour: %06x %06x",
                  palette[DAW_KITTY_BG], palette[5]);
  uint32_t keep[DAW_KITTY_COLOURS] = {7};

  out[17 * 8 + 3] = 'g';
  DAW_TEST_ASSERT(!daw_kitty_palette_parse(out, 18 * 8, keep) && keep[0] == 7,
                  "a bad digit: refused, the palette left alone");
  DAW_TEST_ASSERT(!daw_kitty_palette_parse(out, 17 * 8, keep) &&
                      !daw_kitty_palette_parse("#161616\n", 8, keep),
                  "too few lines: refused");
}

/* Project info's box: typing in UTF-8 (control characters refused, a
 * full buffer kept), backspace a whole character, a field put in as an
 * undo step (trimmed; the same again: no step; empty: unset) */
static void test_projinfo(void) {
  char text[8] = "";
  daw_ui_text_type(text, sizeof text, 'C');
  daw_ui_text_type(text, sizeof text, 0xe9);
  daw_ui_text_type(text, sizeof text, 0x20ac);
  DAW_TEST_ASSERT(!strcmp(text, "C\xc3\xa9\xe2\x82\xac"), "typed in UTF-8");
  DAW_TEST_ASSERT(!daw_ui_text_type(text, sizeof text, 0x1f3b5) &&
                      !daw_ui_text_type(text, sizeof text, '\n') &&
                      !strcmp(text, "C\xc3\xa9\xe2\x82\xac"),
                  "past the buffer and a line feed: refused");
  daw_ui_text_back(text);
  DAW_TEST_ASSERT(!strcmp(text, "C\xc3\xa9"), "backspace: the whole euro sign");
  daw_ui_text_back(text);
  daw_ui_text_back(text);
  daw_ui_text_back(text);
  DAW_TEST_ASSERT(!text[0], "back to nothing, and past it");
  DAW_TEST_ASSERT(!strcmp(daw_ui_info_label(DAW_INFO_URL), "URL") &&
                      !daw_ui_info_label(DAW_INFO_FIELDS)[0],
                  "the labels");
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_HISTORY *history = daw_history_new(project, 16);

  daw_edit_begin(history, "Project info", 0);
  DAW_TEST_ASSERT(
      daw_ui_info_set(history, project, DAW_INFO_ARTIST, "  neuro.SYS "),
      "set");
  daw_edit_end(history);
  daw_edit_begin(history, "Project info", 0);
  const int again =
      daw_ui_info_set(history, project, DAW_INFO_ARTIST, "neuro.SYS");

  DAW_TEST_ASSERT(!again && !daw_edit_end(history) &&
                      daw_history_undos(history) == 1 &&
                      !strcmp(project->info[DAW_INFO_ARTIST], "neuro.SYS"),
                  "trimmed; the same again: no step");
  daw_edit_begin(history, "Project info", 0);
  daw_ui_info_set(history, project, DAW_INFO_ARTIST, " ");
  daw_edit_end(history);
  DAW_TEST_ASSERT(!project->info[DAW_INFO_ARTIST], "blank: unset");
  daw_history_undo(history);
  DAW_TEST_ASSERT(project->info[DAW_INFO_ARTIST] &&
                      !strcmp(project->info[DAW_INFO_ARTIST], "neuro.SYS"),
                  "undone: back");
  daw_history_undo(history);
  DAW_TEST_ASSERT(!project->info[DAW_INFO_ARTIST], "undone again: none");
  daw_history_redo(history);
  DAW_TEST_ASSERT(project->info[DAW_INFO_ARTIST] &&
                      !strcmp(project->info[DAW_INFO_ARTIST], "neuro.SYS"),
                  "redone");
  daw_history_free(history);
  daw_project_free(project);
}

int main(void) {
  test_projinfo();
  test_winframe();
  test_kitty_palette();
  test_picker();
  test_browser_search();
  test_browser_project();
  test_browser_library();
  test_macro_notes();
  test_env_record();
  test_env_lanes();
  test_env_targets();
  test_rack_returns();
  test_mix_returns();
  test_mix_view();
  test_inputs();
  test_midi_in();
  test_sysex_ui();
  test_keys();
  test_layout();
  test_groups();
  test_folding();
  test_drop();
  test_split_knobs();
  test_rack_mods();
  test_fm_view();
  test_mod_matrix();
  test_lfo_edit();
  test_lfo_edit_rack();
  test_mixer();
  test_knob_moves();
  test_help();
  test_browser();
  test_browser_plugins();
  test_plugin_panel();
  test_env_knobs();
  test_editing();
  test_pads();
  test_bands();
  test_bands_lp();
  test_curve();
  test_pen();
  test_transfer();
  test_bars();
  test_fbank();
  test_shaper();
  test_levels();
  test_onset();
  test_taps();
  test_decay();
  test_widths();
  test_response();
  test_steps();
  test_mapping();
  test_tempo_lane();

  return daw_test_summary();
}
