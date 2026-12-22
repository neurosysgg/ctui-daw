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
  DAW_KEYS k;
  daw_keys_init(&k);
  uint8_t p = 0;
  DAW_TEST_ASSERT(daw_keys_press(&k, 'a', &p) && p == 60,
                  "A plays C3 (60) at octave 3");
  DAW_TEST_ASSERT(!daw_keys_press(&k, 'a', &p),
                  "held: a second press (a repeat) starts nothing");
  DAW_TEST_ASSERT(daw_keys_press(&k, 'w', &p) && p == 61 &&
                      daw_keys_press(&k, 'k', &p) && p == 72 &&
                      daw_keys_press(&k, '\'', &p) && p == 77,
                  "W C#, K the next C, ' its F");
  DAW_TEST_ASSERT(!daw_keys_press(&k, 'q', &p) && !daw_keys_press(&k, 'A', &p),
                  "Q and shift+A: no notes");
  daw_keys_command(&k, 'x');
  DAW_TEST_ASSERT(daw_keys_release(&k, 'a', &p) && p == 60,
                  "the octave moved: A's release still ends its C3");
  DAW_TEST_ASSERT(daw_keys_press(&k, 'a', &p) && p == 72,
                  "... and its next press plays C4");
  DAW_TEST_ASSERT(!daw_keys_release(&k, 'g', &p), "G wasn't held: nothing");
  for (int i = 0; i < 12; i++) {
    daw_keys_command(&k, 'z');
  }
  DAW_TEST_ASSERT(k.octave == -2 && daw_keys_press(&k, 'd', &p) && p == 4,
                  "octave -2 at the bottom: D plays E-2 (4)");
  daw_keys_init(&k); /* nothing held */
  for (int i = 0; i < 12; i++) {
    daw_keys_command(&k, 'x');
  }
  DAW_TEST_ASSERT(k.octave == 8 && daw_keys_press(&k, 'a', &p) && p == 120 &&
                      daw_keys_press(&k, 'g', &p) && p == 127 &&
                      !daw_keys_press(&k, 'h', &p),
                  "octave 8: C8 (120) to G8 (127), A8 is past MIDI's top");
  for (int i = 0; i < 9; i++) {
    daw_keys_command(&k, 'c');
  }
  DAW_TEST_ASSERT(k.velocity == 1, "velocity down to 1");
  daw_keys_command(&k, 'v');
  DAW_TEST_ASSERT(k.velocity == 20, "... then up by 20s from 20");
  for (int i = 0; i < 9; i++) {
    daw_keys_command(&k, 'v');
  }
  DAW_TEST_ASSERT(k.velocity == 127, "up to 127");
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
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "utrk.voice");
  daw_chain_add(&t->chain, "udsp.svf");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 1, NULL, NULL, 0, 0);
  const DAW_DEVICE_TYPE *voice = t->chain.devices[0]->type;
  DAW_TEST_ASSERT(lo.n_panels == 2 && lo.n_slots == (int)voice->n_params + 3,
                  "two panels, a slot per parameter (%d)", lo.n_slots);
  int vw = 2 + (int)voice->n_params * DAW_UI_SLOT_W;
  DAW_TEST_ASSERT(lo.panel[0].col == 0 && lo.panel[0].w == vw &&
                      lo.panel[0].h == 2 + DAW_UI_SLOT_H &&
                      lo.panel[1].col == vw + 1 &&
                      lo.panel[1].w == 2 + 3 * DAW_UI_SLOT_W &&
                      lo.w == vw + 1 + lo.panel[1].w,
                  "side by side, a column apart, one row of knobs");
  DAW_TEST_ASSERT(lo.slot[0].row == 1 && lo.slot[0].col == 1 &&
                      lo.slot[1].col == 1 + DAW_UI_SLOT_W,
                  "slots inside the frame, left to right");
  daw_ui_layout(&lo, &t->chain, 2, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(lo.panel[1].h == 2 + 2 * DAW_UI_SLOT_H &&
                      lo.panel[1].w == 2 + 2 * DAW_UI_SLOT_W &&
                      lo.slot[voice->n_params + 1].row == 1 + DAW_UI_SLOT_H,
                  "two knob rows: the SVF's three in two columns, down first");
  daw_ui_layout(&lo, &t->chain, 1, NULL, NULL, 0, 0);
  int s = (int)voice->n_params;
  DAW_UI_HIT h = daw_ui_hit(&lo, lo.slot[s].row + 2, lo.slot[s].col + 3);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SLOT && h.index == s && h.panel == 1,
                  "a click on the SVF's first knob");
  h = daw_ui_hit(&lo, 0, vw + 2);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_POWER && h.panel == 1,
                  "its title's start: on/off");
  h = daw_ui_hit(&lo, 0, vw);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_NONE, "the gap between: nothing");

  /* a rack of two chains, the second shown: its devices inside it */
  DAW_TRACK *r = daw_track_add(p, "Layers", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&r->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *a = daw_rack_add_chain(rack, "Sine");
  DAW_CHAIN *b = daw_rack_add_chain(rack, "Saw");
  daw_chain_add(a, "utrk.voice");
  daw_chain_add(b, "utrk.voice");
  daw_chain_add(b, "udsp.svf");
  daw_chain_add(&r->chain, "udsp.delay");
  daw_ui_layout(&lo, &r->chain, 1, shown_second, NULL, 0, 0);
  const DAW_UI_PANEL *rp = &lo.panel[0];
  DAW_TEST_ASSERT(lo.n_panels == 4 && rp->shown == b && rp->chain == 1 &&
                      lo.panel[1].dev == b->devices[0] &&
                      lo.panel[2].dev == b->devices[1] &&
                      lo.panel[3].dev == r->chain.devices[1],
                  "the rack, the shown chain's two, then the delay after");
  const int in_col = rp->own_col + rp->own_w + 1;
  DAW_TEST_ASSERT(rp->list && !rp->knobs && rp->own_col == DAW_UI_STRIP_W + 1 &&
                      rp->own_w == 2 + DAW_UI_LIST_W && lo.panel[1].row == 0 &&
                      lo.panel[1].col == in_col && lo.panel[1].depth == 1 &&
                      lo.panel[2].col + lo.panel[2].w + 2 == rp->w &&
                      rp->h == 2 + DAW_UI_SLOT_H && rp->h >= lo.panel[2].h &&
                      lo.panel[3].col == rp->w + 1,
                  "its strip, its list framed (two chains; no knobs: nothing "
                  "to say), the shown chain's on the rack's rows, its bracket "
                  "after them; the delay past it");
  DAW_TEST_ASSERT(lo.n_slots && lo.slot[0].panel == 1,
                  "the rack's own knobs hidden: the first slot the voice's");
  h = daw_ui_hit(&lo, 0, 1);
  DAW_UI_HIT h2 = daw_ui_hit(&lo, DAW_UI_STRIP_FOLD, 1),
             h3 = daw_ui_hit(&lo, DAW_UI_STRIP_LIST, 1),
             h4 = daw_ui_hit(&lo, DAW_UI_STRIP_KNOBS, 1),
             h5 = daw_ui_hit(&lo, DAW_UI_STRIP_NAME, 1),
             h6 = daw_ui_hit(&lo, 2, rp->w - 1);
  DAW_TEST_ASSERT(
      h.kind == DAW_UI_HIT_POWER && h.panel == 0 &&
          h2.kind == DAW_UI_HIT_FOLD && h3.kind == DAW_UI_HIT_RACK_LIST &&
          h4.kind == DAW_UI_HIT_RACK_KNOBS && h5.kind == DAW_UI_HIT_TITLE &&
          h6.kind == DAW_UI_HIT_PANEL && h6.panel == 0,
      "the strip: on/off, fold, list, knobs, then its name (the "
      "title); the bracket the rack's");
  const int lx = rp->own_col + 1;
  h = daw_ui_hit(&lo, 2, lx + 2);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_CHAIN && h.panel == 0 && h.index == 1,
                  "the list's second row: Saw");
  h = daw_ui_hit(&lo, 1, lx + DAW_UI_LIST_W - 4);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_MUTE && h.index == 0, "Sine's M");
  h = daw_ui_hit(&lo, 1, lx + DAW_UI_LIST_W - 2);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SOLO && h.index == 0, "Sine's S");
  h = daw_ui_hit(&lo, 0, lo.panel[2].col + 1);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_POWER && h.panel == 2,
                  "the inner SVF's on/off, not the rack's");
  rack->show_knobs = 1;
  rack->show_list = -1;
  daw_ui_layout(&lo, &r->chain, 1, shown_second, NULL, 0, 0);
  DAW_TEST_ASSERT(!rp->list && rp->knobs && lo.slot[0].panel == 0 &&
                      lo.slot[0].col == rp->own_col + 1,
                  "the list hidden, the knobs shown: the selector first in "
                  "its frame");
  rack->show_knobs = -1;
  daw_ui_layout(&lo, &r->chain, 1, shown_second, NULL, 0, 0);
  DAW_TEST_ASSERT(!rp->own_w && lo.panel[1].col == DAW_UI_STRIP_W + 1,
                  "both hidden: no frame, the chain right after the strip");
  /* deep: four racks in each other, the innermost device on row 0 */
  DAW_TRACK *dt = daw_track_add(p, "Deep", DAW_TRACK_AUDIO, -1);
  DAW_CHAIN *dc = &dt->chain;
  for (int k = 0; k < 4; k++) {
    dc = daw_rack_add_chain(daw_chain_add(dc, DAW_EFFECT_RACK), "c");
  }
  daw_chain_add(dc, "udsp.svf");
  daw_ui_layout(&lo, &dt->chain, 3, NULL, NULL, 0, 0);
  const DAW_UI_PANEL *last = &lo.panel[lo.n_panels - 1];
  DAW_TEST_ASSERT(lo.n_panels == 5 && last->depth == 4 && last->row == 0 &&
                      lo.h == 2 + 3 * DAW_UI_SLOT_H &&
                      last->col == 4 * (DAW_UI_STRIP_W + 1),
                  "four racks deep: the device on the top row, the chain as "
                  "tall as one knob panel, three columns a rack");
  daw_project_free(p);
}

static void test_mixer(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "udsp.svf");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 2, NULL, NULL, 1, 0);
  const DAW_UI_PANEL *m = &lo.panel[1];
  DAW_TEST_ASSERT(lo.n_panels == 2 && !m->dev && m->mixer == &t->chain.mixer &&
                      lo.plus_col == lo.panel[0].w + 1 &&
                      m->col == lo.plus_col + DAW_UI_PLUS_W + 1 &&
                      lo.w == m->col + m->w,
                  "a + after the devices, then the mixer");
  DAW_TEST_ASSERT(daw_ui_hit(&lo, 1, lo.plus_col + 1).kind == DAW_UI_HIT_PLUS &&
                      daw_ui_hit(&lo, 1, m->col - 1).kind != DAW_UI_HIT_PLUS,
                  "the + hit");
  DAW_TEST_ASSERT(lo.n_slots == 5 && lo.slot[3].h == 2 * DAW_UI_SLOT_H &&
                      lo.slot[4].h == DAW_UI_SLOT_H &&
                      daw_ui_slot_info(&lo, 3) ==
                          &daw_ui_mixer_params[DAW_UI_MIXER_VOLUME],
                  "a fader as tall as the knobs, the pan's knob beside it");
  DAW_UI_HIT h = daw_ui_hit(&lo, 1 + 6, lo.slot[3].col);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SLOT && h.index == 3,
                  "the fader's lower half is the fader too");
  h = daw_ui_hit(&lo, 0, m->col + 1);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_PANEL, "a mixer has no on/off");
  DAW_TEST_ASSERT(daw_ui_slot_value(&lo, 3) == 0.0f &&
                      daw_ui_slot_set(&lo, 3, -6.0f) == 2 &&
                      t->chain.mixer.volume > 0.50f &&
                      t->chain.mixer.volume < 0.51f &&
                      daw_ui_slot_set(&lo, 3, -6.0f) == 0,
                  "-6 dB: a gain of 0.501, the song built again; the same: "
                  "nothing");
  DAW_TEST_ASSERT(daw_ui_slot_set(&lo, 3, -80.0f) == 2 &&
                      t->chain.mixer.volume == 0.0f &&
                      daw_ui_slot_value(&lo, 3) == -60.0f,
                  "at the bottom: silence, -60 shown");
  DAW_TEST_ASSERT(daw_ui_slot_set(&lo, 4, 0.5f) == 2 &&
                      t->chain.mixer.pan == 0.5f,
                  "the pan");
  DAW_TEST_ASSERT(daw_ui_slot_set(&lo, 0, 500.0f) == 1 &&
                      t->chain.devices[0]->params[0] == 500.0f,
                  "a device's knob: taken live");
  daw_project_free(p);
}

static void test_knob_moves(void) {
  const DAW_DEVICE_TYPE *svf = daw_device_type("udsp.svf");
  const DAW_PARAM_INFO *cut = &svf->params[0], *mode = &svf->params[2];
  float v = daw_ui_drag(cut, 0.5, -100, 200, 0);
  DAW_TEST_ASSERT(v == daw_param_from_norm(cut, 1.0),
                  "100 px up of 200: half way more, the top");
  v = daw_ui_drag(cut, 0.5, -100, 200, 1);
  DAW_TEST_ASSERT(v == daw_param_from_norm(cut, 0.55), "fine: a tenth of it");
  v = daw_ui_drag(cut, 0.5, 400, 200, 0);
  DAW_TEST_ASSERT(v == cut->min, "past the bottom: clamped");
  v = daw_ui_step(cut, 1000.0f, 1, 0);
  DAW_TEST_ASSERT(
      v == daw_param_from_norm(cut, daw_param_to_norm(cut, 1000.0f) + 0.01),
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
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.synth");
  int shown[16];
  /* the defaults: lfo 1 -> pitch, wheel -> cutoff (at 0), rows 3.. off */
  DAW_TEST_ASSERT(daw_ui_mod_shown(d, shown, 16) == 3 && shown[0] == 0 &&
                      shown[1] == 1 && shown[2] == 2,
                  "shown: the rows in use, then the first spare");
  int added;
  const int r = daw_ui_mod_add(d, SYN_SRC_LFO2, SYN_RES, 0.25f, &added);
  DAW_TEST_ASSERT(r == 2 && added &&
                      d->params[daw_synth_mod_src(2)] == SYN_SRC_LFO2 &&
                      d->params[daw_synth_mod_src(2) + 1] == SYN_DST_RES &&
                      d->params[daw_synth_mod_src(2) + 2] == 0.25f,
                  "LFO 2 onto res: the spare row, at 25 %%");
  DAW_TEST_ASSERT(daw_ui_mod_add(d, SYN_SRC_LFO2, SYN_RES, 0.9f, &added) == 2 &&
                      !added && d->params[daw_synth_mod_src(2) + 2] == 0.25f,
                  "again: the same row, its amount kept");
  DAW_TEST_ASSERT(daw_ui_mod_add(d, SYN_SRC_LFO1, SYN_OSC1_WAVE, 0.5f, &added) <
                          0 &&
                      daw_ui_mod_find(d, SYN_SRC_LFO2, SYN_RES) == 2,
                  "a list knob takes none");
  double lo, hi;
  DAW_TEST_ASSERT(daw_ui_mod_range(d, SYN_RES, 0.5, &lo, &hi) &&
                      fabs(lo - 0.25) < 1e-6 && fabs(hi - 0.75) < 1e-6,
                  "an LFO swings both ways: 0.25 .. 0.75");
  daw_ui_mod_add(d, SYN_SRC_VELOCITY, SYN_RES, -0.5f, &added);
  DAW_TEST_ASSERT(daw_ui_mod_range(d, SYN_RES, 0.5, &lo, &hi) && lo == 0.0 &&
                      fabs(hi - 0.75) < 1e-6,
                  "velocity at -50 %% down only: clamped at 0");
  d->params[daw_synth_mod_src(1) + 2] = 1.0f; /* the wheel onto cutoff */
  DAW_TEST_ASSERT(daw_ui_mod_range(d, SYN_CUTOFF, 0.2, &lo, &hi) && lo == 0.2 &&
                      fabs(hi - (0.2 + 5.0 / 9.965784284662087)) < 1e-6 &&
                      !daw_ui_mod_range(d, SYN_FM_AMOUNT, 0.2, &lo, &hi),
                  "cutoff's +-60 st in its travel; FM moved by none");
  int rows[16];
  DAW_TEST_ASSERT(daw_ui_mod_rows_on(d, SYN_RES, rows, 16) == 2 &&
                      rows[0] == 2 && rows[1] == 3,
                  "the rows onto res");
  daw_ui_mod_clear(d, 2);
  DAW_TEST_ASSERT(daw_ui_mod_shown(d, shown, 16) == 4 && shown[3] == 2 &&
                      daw_ui_mod_rows_on(d, SYN_RES, rows, 16) == 1,
                  "a row cleared: the spare one now");
  float y[16];
  d->params[SYN_LFO1_SHAPE] = 4; /* square */
  daw_ui_mod_shape(d, 1, y, 16);
  DAW_TEST_ASSERT(y[0] == 1.0f && y[7] == 1.0f && y[8] == -1.0f &&
                      y[15] == -1.0f &&
                      !strcmp(daw_ui_mod_view_name(d, 1), "LFO 1"),
                  "LFO 1's square: up the first half");
  daw_ui_mod_shape(d, 0, y, 16);
  DAW_TEST_ASSERT(y[0] > 0.0f && y[15] < 0.05f && y[8] == 0.0f &&
                      !strcmp(daw_ui_mod_view_name(d, 0), "Env 2"),
                  "Env 2's shape: up, down to its sustain (0), released");
  daw_project_free(p);
}

/* a rack's modulator drawn by points (d13): an LFO only, made "drawn"
 * from its list shape on the first edit, as the synth's */
static void test_lfo_edit_rack(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *r = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  daw_ui_rack_mod_add(r, 1, DAW_MOD_RANDOM);
  DAW_TEST_ASSERT(!daw_ui_lfo_has(r, 0) && !daw_ui_lfo_has(r, 1) &&
                      daw_ui_lfo_max(r) == DAW_MOD_MAX_POINTS,
                  "a rack: none drawn while no LFO (off, random)");
  daw_ui_rack_mod_add(r, 1, DAW_MOD_LFO);
  r->params[DAW_RACK_MOD(1, DAW_MOD_SHAPE)] = 2; /* saw up */
  DAW_TEST_ASSERT(daw_ui_lfo_has(r, 1) && !daw_ui_lfo_custom(r, 1) &&
                      daw_ui_lfo_shape(r, 1) ==
                          DAW_RACK_MOD(1, DAW_MOD_SHAPE) &&
                      daw_ui_lfo_at(r, 1, 0.5) == 0.0f,
                  "an LFO: its list shape (a saw: 0 halfway)");
  float x, y, c;
  DAW_TEST_ASSERT(
      daw_ui_lfo_make_custom(r, 1) &&
          r->params[DAW_RACK_MOD(1, DAW_MOD_SHAPE)] == DAW_MOD_DRAWN &&
          daw_ui_lfo_n(r, 1) == 2 && daw_ui_lfo_insert(r, 1, 0.25f, 1.0f) == 1,
      "made drawn: the saw's two points, one more inserted");
  daw_ui_lfo_point(r, 1, 1, &x, &y, &c);
  float shape[8];
  daw_ui_rack_mod_shape(r, 1, shape, 8);
  DAW_TEST_ASSERT(x == 0.25f && y == 1.0f &&
                      r->params[DAW_RACK_MOD(1, DAW_MOD_POINTS)] == 3.0f &&
                      daw_ui_lfo_at(r, 1, 0.25) == 1.0f && shape[2] == 1.0f,
                  "its points the rack's parameters; the view draws them");
  daw_project_free(p);
}

/* an LFO's drawn shape (lfoedit.h): made from its list shape on the first
 * edit, points kept sorted and between their neighbours, the cursor's
 * point and segment, the list shapes as points */
static void test_lfo_edit(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.synth");
  const int v = 1; /* LFO 1 */
  DAW_TEST_ASSERT(daw_ui_lfo_has(d, v) && !daw_ui_lfo_has(d, 0) &&
                      !daw_ui_lfo_custom(d, v) && daw_ui_lfo_n(d, v) == 0 &&
                      daw_ui_lfo_max(d) == SYN_LFO_POINTS,
                  "the LFOs have points, Env 2 none; a sine at first");
  DAW_TEST_ASSERT(fabsf(daw_ui_lfo_at(d, v, 0.25) - 1.0f) < 1e-3f,
                  "drawn as its list shape: the sine's peak at 1/4");
  DAW_TEST_ASSERT(daw_ui_lfo_make_custom(d, v) && daw_ui_lfo_custom(d, v) &&
                      daw_ui_lfo_n(d, v) == 4 && !daw_ui_lfo_make_custom(d, v),
                  "made custom: the sine as four points, once");
  int close = 1;
  for (int k = 0; k < 32; k++) {
    const double x = (k + 0.5) / 32;
    close &=
        fabs(daw_ui_lfo_at(d, v, x) - sin(2 * 3.14159265358979 * x)) < 0.05;
  }
  DAW_TEST_ASSERT(close, "its points within 0.05 of the sine");
  const int i = daw_ui_lfo_insert(d, v, 0.375f, 0.5f);
  float x, y, c;
  daw_ui_lfo_point(d, v, i, &x, &y, &c);
  DAW_TEST_ASSERT(i == 2 && daw_ui_lfo_n(d, v) == 5 && x == 0.375f &&
                      y == 0.5f && c == 0.0f,
                  "inserted by x: between 1/4 and 1/2");
  daw_ui_lfo_move(d, v, i, 0.9f, 2.0f);
  daw_ui_lfo_point(d, v, i, &x, &y, &c);
  DAW_TEST_ASSERT(x == 0.5f && y == 1.0f,
                  "moved: kept at its neighbour (1/2) and in range");
  DAW_TEST_ASSERT(daw_ui_lfo_near(d, v, 0.26, 1.0 / 32) == 1 &&
                      daw_ui_lfo_near(d, v, 0.15, 1.0 / 32) < 0 &&
                      daw_ui_lfo_segment(d, v, 0.3) == 1 &&
                      daw_ui_lfo_segment(d, v, 0.0) == 0,
                  "the point near the cursor, the segment it's in");
  daw_ui_lfo_curve(d, v, 1, 3.0f);
  daw_ui_lfo_point(d, v, 1, &x, &y, &c);
  DAW_TEST_ASSERT(c == 1.0f, "a curve clamped to 1");
  daw_ui_lfo_remove(d, v, 2);
  DAW_TEST_ASSERT(daw_ui_lfo_n(d, v) == 4, "removed: four again");
  daw_ui_lfo_from_shape(d, v, 4); /* square */
  DAW_TEST_ASSERT(daw_ui_lfo_n(d, v) == 4 && daw_ui_lfo_at(d, v, 0.2) == 1.0f &&
                      daw_ui_lfo_at(d, v, 0.7) == -1.0f,
                  "a square's points: up, then down");
  daw_ui_lfo_from_shape(d, v, 5); /* random */
  DAW_TEST_ASSERT(daw_ui_lfo_n(d, v) == 16 &&
                      daw_ui_lfo_at(d, v, 0.01) == daw_ui_lfo_at(d, v, 0.12),
                  "random: eight held steps");
  for (int k = 0; k < SYN_LFO_POINTS + 2; k++) {
    daw_ui_lfo_insert(d, v, 0.5f, 0.0f);
  }
  DAW_TEST_ASSERT(daw_ui_lfo_n(d, v) == SYN_LFO_POINTS &&
                      daw_ui_lfo_insert(d, v, 0.1f, 0.0f) < 0,
                  "32 at most");
  daw_ui_lfo_clear(d, v);
  DAW_TEST_ASSERT(daw_ui_lfo_n(d, v) == 0 && daw_ui_lfo_at(d, v, 0.3) == 0.0f,
                  "cleared: flat");
  DAW_TEST_ASSERT(daw_ui_lfo_snap(0.27, 16) == 0.25 &&
                      daw_ui_lfo_snap(1.2, 16) == 1.0,
                  "snapped to sixteenths, kept in the cycle");
  daw_project_free(p);
}

/* FM's view (d8d, fmedit.c): the algorithms drawn, boxes hit; an
 * envelope's corners on its log scale, dragged; partials from a wave's
 * recipe, painted; its panel's pictures in their groups */
static void test_fm_view(void) {
  DAW_UI_FM_ALGO g;
  char row[128];
  daw_ui_fm_algo(2, &g); /* B + (D > C) > A */
  static const char *const A3[] = {"        [D]    ", "         │     ",
                                   "    [B] [C]    ", "     └─┬─┘     ",
                                   "      [A]      ", "       │       ",
                                   "      out      "};
  int ok = g.h == 7;
  for (int r = 0; ok && r < g.h; r++) {
    daw_ui_fm_algo_row(&g, r, row, sizeof row);
    ok &= !strcmp(row, A3[r]);
  }
  DAW_TEST_ASSERT(ok, "algorithm 3 drawn: D over C, B and C into A, out");
  DAW_TEST_ASSERT(daw_ui_fm_algo_at(&g, 2, 4) == 1 &&
                      daw_ui_fm_algo_at(&g, 0, 10) == 3 &&
                      daw_ui_fm_algo_at(&g, 1, 9) == -1 &&
                      daw_ui_fm_algo_at(&g, 9, 0) == -1,
                  "a box hit across its brackets, a line not");
  daw_ui_fm_algo(5, &g); /* D > A, B and C */
  daw_ui_fm_algo_row(&g, 1, row, sizeof row);
  DAW_TEST_ASSERT(!strcmp(row, "   ┌───┼───┐   "), "D into three: %s", row);
  /* every modulator a level over what it modulates, the carriers last */
  int levels_ok = 1;
  for (int a = 0; a < FM_ALGORITHMS; a++) {
    uint32_t mods[FM_OPS];
    const uint32_t out = daw_fm_algorithm(a, mods);
    daw_ui_fm_algo(a, &g);
    for (int c = 0; c < FM_OPS; c++) {
      for (int m = 0; m < FM_OPS; m++) {
        levels_ok &=
            !(mods[c] & (1u << m)) || (g.box_row[m] == g.box_row[c] - 2 &&
                                       abs(g.box_col[m] - g.box_col[c]) <= 6);
      }
      levels_ok &= !(out & (1u << c)) || g.box_row[c] == g.h - 3;
    }
  }
  DAW_TEST_ASSERT(levels_ok, "every algorithm's lines a level each");

  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bell", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.fm");
  DAW_TEST_ASSERT(daw_ui_fm_is(d) && daw_ui_fm_target_of(d, FM_ALGORITHM) < 0 &&
                      daw_ui_fm_target_of(d, daw_fm_param(2, FM_P_DECAY)) ==
                          2 &&
                      daw_ui_fm_target_of(d, daw_fm_partial(3, 9)) == 3 &&
                      daw_ui_fm_target_of(d, FM_CUTOFF) == DAW_UI_FM_FENV &&
                      daw_ui_fm_target_of(d, FM_PENV_A + 1) == DAW_UI_FM_PENV,
                  "a knob's target: its operator's, the envelopes'");
  DAW_TEST_ASSERT(daw_ui_fm_source_target(d, 0) < 0 &&
                      daw_ui_fm_source_target(d, 1) == DAW_UI_FM_FENV &&
                      daw_ui_fm_source_target(d, 2) == DAW_UI_FM_PENV,
                  "the matrix's envelopes stand for theirs, the LFO not");

  /* A's envelope across 61 columns: 12 held, 16 a segment at most */
  const uint32_t at = daw_fm_param(0, FM_P_ATTACK),
                 dc = daw_fm_param(0, FM_P_DECAY);
  d->params[at] = 0.1f;
  d->params[dc] = 20000.0f;
  DAW_UI_FM_SHAPE sh;
  daw_ui_fm_shape(d, 0, 61, &sh);
  DAW_TEST_ASSERT(sh.seg == 16.0 && sh.x[DAW_UI_FM_PEAK] < 1e-6 &&
                      fabs(sh.x[DAW_UI_FM_SUSTAIN] - 16.0) < 1e-6 &&
                      fabs(sh.x[DAW_UI_FM_HELD] - 28.0) < 1e-6 &&
                      sh.level[DAW_UI_FM_PEAK] == 1.0 &&
                      sh.level[DAW_UI_FM_END] == 0.0,
                  "the shortest attack none wide, the longest decay a whole "
                  "segment, the hold after");
  d->params[daw_fm_param(0, FM_P_SUSTAIN)] = 50.0f;
  daw_ui_fm_shape(d, 0, 61, &sh);
  DAW_TEST_ASSERT(fabs(daw_ui_fm_shape_at(d, 0, &sh, 8.0) - 0.75) < 1e-6 &&
                      daw_ui_fm_shape_at(d, 0, &sh, 20.0) == 0.5,
                  "a line halfway down the decay, then held");
  d->params[daw_fm_param(0, FM_P_D_SLOPE)] = 1.0f;
  DAW_TEST_ASSERT(daw_ui_fm_shape_at(d, 0, &sh, 8.0) > 0.94,
                  "a late slope: still near the peak halfway");
  DAW_TEST_ASSERT(daw_ui_fm_corner_near(&sh, 15.4, 1.5) == DAW_UI_FM_SUSTAIN &&
                      daw_ui_fm_corner_near(&sh, 0.2, 1.5) == DAW_UI_FM_PEAK &&
                      daw_ui_fm_corner_near(&sh, 22.0, 1.5) < 0,
                  "the corner near a column (of two at one, the later)");
  DAW_TEST_ASSERT(daw_ui_fm_slope_at(0, &sh, 3.0) ==
                          (int)daw_fm_param(0, FM_P_D_SLOPE) &&
                      daw_ui_fm_slope_at(0, &sh, 20.0) < 0,
                  "a segment's slope under a column, the hold none");
  daw_ui_fm_corner_set(d, 0, &sh, DAW_UI_FM_SUSTAIN, 8.0, 0.25);
  DAW_TEST_ASSERT(fabsf(d->params[dc] - 44.72136f) < 0.01f &&
                      d->params[daw_fm_param(0, FM_P_SUSTAIN)] == 25.0f,
                  "dragged halfway: the decay the scale's middle, 44.7 ms; the "
                  "sustain a quarter (%g)",
                  (double)d->params[dc]);
  daw_ui_fm_corner_set(d, 0, &sh, DAW_UI_FM_PEAK, -3.0, 2.0);
  DAW_TEST_ASSERT(d->params[at] == 0.1f &&
                      d->params[daw_fm_param(0, FM_P_PEAK)] == 100.0f,
                  "dragged past the edges: clamped");
  DAW_TEST_ASSERT(daw_ui_fm_corner_level(0, DAW_UI_FM_END) < 0 &&
                      daw_ui_fm_corner_level(DAW_UI_FM_PENV, DAW_UI_FM_END) ==
                          FM_PENV + FM_E_END,
                  "an operator ends at 0, the pitch envelope at its end");
  daw_ui_fm_shape(d, DAW_UI_FM_PENV, 61, &sh);
  DAW_TEST_ASSERT(sh.level[DAW_UI_FM_START] == 0.5 &&
                      sh.level[DAW_UI_FM_PEAK] == 1.0,
                  "the pitch envelope's 0 the middle");
  d->params[daw_fm_param(0, FM_P_LOOP)] = FM_LOOP_TRIGGER;
  daw_ui_fm_shape(d, 0, 61, &sh);
  DAW_TEST_ASSERT(sh.x[DAW_UI_FM_HELD] == sh.x[DAW_UI_FM_SUSTAIN],
                  "trigger: nothing held");

  /* B's partials: a saw of 16's recipe, made the user wave, painted */
  d->params[daw_fm_param(1, FM_P_WAVE)] = FM_WAVE_SAW3 + 4;
  DAW_TEST_ASSERT(!daw_ui_fm_user(d, 1) &&
                      daw_ui_fm_partial(d, 1, 4) == 0.25f &&
                      daw_ui_fm_partial(d, 1, 17) == 0.0f,
                  "saw 16's partials: 1/h to the 16th");
  DAW_TEST_ASSERT(daw_ui_fm_make_user(d, 1) && daw_ui_fm_user(d, 1) &&
                      d->params[daw_fm_partial(1, 4)] == 0.25f &&
                      !daw_ui_fm_make_user(d, 1),
                  "made the user wave: the recipe its partials, once");
  daw_ui_fm_partial_line(d, 1, 40, 1.0f, 20, 0.0f);
  DAW_TEST_ASSERT(d->params[daw_fm_partial(1, 20)] == 0.0f &&
                      d->params[daw_fm_partial(1, 30)] == 0.5f &&
                      d->params[daw_fm_partial(1, 40)] == 1.0f,
                  "a drag's line, either way");
  daw_ui_fm_partial_set(d, 1, 64, 3.0f);
  daw_ui_fm_partial_set(d, 1, 65, 1.0f);
  DAW_TEST_ASSERT(d->params[daw_fm_partial(1, 64)] == 1.0f,
                  "clamped; past the 64th nothing");
  daw_ui_fm_partials_clear(d, 1);
  float w[32], peak = 0.0f;
  daw_ui_fm_wave(d, 1, w, 32);
  for (int i = 0; i < 32; i++) {
    peak = fabsf(w[i]) > peak ? fabsf(w[i]) : peak;
  }
  DAW_TEST_ASSERT(daw_ui_fm_partial(d, 1, 1) == 1.0f &&
                      daw_ui_fm_partial(d, 1, 2) == 0.0f &&
                      fabsf(w[8] - 1.0f) < 1e-3f && fabsf(peak - 1.0f) < 1e-3f,
                  "cleared: a sine, its picture's peak at a quarter");
  d->params[daw_fm_param(2, FM_P_WAVE)] = FM_WAVE_NOISE;
  daw_ui_fm_partial_set(d, 2, 3, 0.5f);
  DAW_TEST_ASSERT(daw_ui_fm_partial(d, 2, 3) == 0.5f &&
                      daw_ui_fm_make_user(d, 2) &&
                      d->params[daw_fm_partial(2, 3)] == 0.5f,
                  "noise: the user wave's own partials, kept");

  /* the panel: the algorithm in Voice, waves and envelopes in theirs,
   * the matrix's envelopes as sources (every section open) */
  d->folded_groups = 0;
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  const DAW_UI_PANEL *pn = &lo.panel[0];
  int pics = 0, srcs = 0, voice = -1;
  for (int k = 0; k < pn->n_views; k++) {
    pics += pn->views[k].pic >= 0;
    srcs += pn->views[k].pic < 0 && pn->views[k].v >= 0;
    voice = pn->views[k].pic == 0 ? k : voice;
  }
  DAW_TEST_ASSERT(pics == 9 && srcs == 3 && voice >= 0 &&
                      d->type->pictures[0].kind == DAW_PICTURE_ALGORITHM,
                  "nine pictures and the three sources (%d, %d)", pics, srcs);
  const int vi = voice < 0 ? 0 : voice; /* a failed count: still in bounds */
  const DAW_UI_HIT h =
      daw_ui_hit(&lo, pn->views[vi].row + 1, pn->views[vi].col + 2);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_PICTURE && h.index == 0,
                  "a picture hit as one");
  daw_project_free(p);
}

/* folding (d10a): FM starts with its unused sections folded; a folded
 * group a narrow column without its knobs, hit by its name; a folded
 * device a column of its title, a rack's chain not laid out */
static void test_folding(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.fm");
  const char *const *G = d->type->groups;
  uint32_t want = 0;
  for (uint32_t g = 0; g < d->type->n_groups; g++) {
    static const char *const FOLDED[] = {"B",     "C",     "D",      "B env",
                                         "C env", "D env", "Filter", "F env",
                                         "P env", "LFO"};
    for (size_t k = 0; k < sizeof FOLDED / sizeof *FOLDED; k++) {
      want |= !strcmp(G[g], FOLDED[k]) ? 1u << g : 0;
    }
  }
  DAW_TEST_ASSERT(
      d->folded_groups == want && !d->folded,
      "a new FM: B, C, D, their envelopes, the filter, F env, P env "
      "and the LFO folded (%#x, %#x)",
      d->folded_groups, want);

  DAW_UI_LAYOUT lo;
  d->folded_groups = 0;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  const int open_w = lo.panel[0].w, open_slots = lo.n_slots;
  int bw = 0;
  for (int g = 0; g < lo.panel[0].n_groups; g++) {
    bw = lo.panel[0].groups[g].group == 1 ? lo.panel[0].groups[g].w : bw;
  }
  d->folded_groups = 1u << 1; /* B */
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  const DAW_UI_PANEL *pn = &lo.panel[0];
  int b = -1, b_knobs = 0;
  for (int g = 0; g < pn->n_groups; g++) {
    b = pn->groups[g].group == 1 ? g : b;
  }
  for (int i = 0; i < lo.n_slots; i++) {
    b_knobs += d->type->params[lo.slot[i].param].group == 1;
  }
  DAW_TEST_ASSERT(b >= 0 && pn->groups[b].folded &&
                      pn->groups[b].w == DAW_UI_FOLD_W && b_knobs == 0 &&
                      pn->w == open_w - bw + DAW_UI_FOLD_W &&
                      lo.n_slots < open_slots,
                  "B folded: a column of %d, none of its knobs, the panel %d "
                  "narrower",
                  DAW_UI_FOLD_W, bw - DAW_UI_FOLD_W);
  DAW_UI_HIT h =
      daw_ui_hit(&lo, pn->row + 3, pn->groups[b < 0 ? 0 : b].col + 1);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_GROUP && h.index == 1,
                  "its column: the group's hit");
  h = daw_ui_hit(&lo, pn->row + pn->h - 1, pn->groups[0].col + 1);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_GROUP &&
                      h.index == (int)pn->groups[0].group,
                  "an open one's name in the bottom edge: its hit");
  h = daw_ui_hit(&lo, pn->row, pn->col + 6);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_TITLE, "the top edge: the title");
  h = daw_ui_hit(&lo, pn->row, pn->col + 1);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_POWER, "its switch still the switch");

  d->folded = 1;
  DAW_DEVICE *rack = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  DAW_CHAIN *ch = daw_rack_add_chain(rack, "One");
  daw_chain_add(ch, "daw.delay");
  rack->folded = 1;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(lo.n_panels == 2 && lo.n_slots == 0 && lo.panel[0].folded &&
                      lo.panel[0].w == DAW_UI_FOLD_W &&
                      lo.panel[0].h == 2 + 3 * DAW_UI_SLOT_H &&
                      lo.panel[1].folded &&
                      lo.panel[1].col == DAW_UI_FOLD_W + 1,
                  "both folded: two columns of their titles, no knobs, the "
                  "rack's chain not laid out");
  h = daw_ui_hit(&lo, 5, 1);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_TITLE && h.panel == 0,
                  "a folded one: its title all down");
  rack->folded = 0;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(lo.n_panels == 3 && lo.n_slots > 0,
                  "unfolded: its chain back");
  daw_project_free(p);
}

/* a device dragged along its chain: the place it'd take, the line there */
static void test_drop(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  DAW_CHAIN *c = &t->chain;
  daw_chain_add(c, "daw.arpeggiator");
  daw_chain_add(c, "daw.synth");
  daw_chain_add(c, "daw.eq3");
  daw_chain_add(c, "daw.delay");
  DAW_DEVICE *last = daw_chain_add(c, "daw.utility");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, c, 3, NULL, NULL, 1, 0);
  DAW_TEST_ASSERT(c->n_devices == 5 && daw_ui_panel_of(&lo, last) == 4 &&
                      daw_ui_panel_of(&lo, NULL) == -1,
                  "five devices, a panel each");
  const DAW_UI_PANEL *eq = &lo.panel[2], *dl = &lo.panel[3], *ut = &lo.panel[4];
  int mark = -1;
  size_t to = daw_ui_drop(&lo, c, 2, dl->col + 3, &mark);
  DAW_TEST_ASSERT(to == 3 && mark == dl->col + dl->w,
                  "onto the next: its place, the line past it");
  to = daw_ui_drop(&lo, c, 4, eq->col, &mark);
  DAW_TEST_ASSERT(to == 2 && mark == eq->col - 1,
                  "back onto the first effect: the line before it");
  DAW_TEST_ASSERT(daw_ui_drop(&lo, c, 3, dl->col + 5, &mark) == 3,
                  "over itself: it stays");
  DAW_TEST_ASSERT(daw_ui_drop(&lo, c, 3, 0, &mark) == 2 && mark == eq->col - 1,
                  "over the instrument: the first of its own kind");
  DAW_TEST_ASSERT(daw_ui_drop(&lo, c, 2, lo.w + 50, &mark) == 4 &&
                      mark == ut->col + ut->w,
                  "past them all: the last");
  DAW_TEST_ASSERT(daw_ui_drop(&lo, c, 0, lo.w, &mark) == 0 &&
                      daw_ui_drop(&lo, c, 1, 0, &mark) == 1 &&
                      daw_ui_drop(&lo, c, 9, 0, &mark) == 9,
                  "the only one of its kind stays; none there: nothing");
  DAW_UI_HIT h = daw_ui_hit(&lo, 0, eq->col + DAW_UI_HANDLE_X);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_TITLE && h.panel == 2,
                  "its handle: the title's hit, not its switch's");
  daw_project_free(p);
}

/* d10d: an effect rack's split points are knobs only while it splits
 * into bands, one between each two */
static int split_knobs(const DAW_UI_LAYOUT *lo, const DAW_DEVICE *rack) {
  int n = 0;
  for (int i = 0; i < lo->n_slots; i++) {
    n += lo->panel[lo->slot[i].panel].dev == rack &&
         daw_rack_split_param(lo->slot[i].param);
  }
  return n;
}

static void test_split_knobs(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *rack = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  for (int k = 0; k < 3; k++) {
    daw_rack_add_chain(rack, "c");
  }
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  const int whole = split_knobs(&lo, rack);
  rack->split = DAW_RACK_BANDS;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  const int three = split_knobs(&lo, rack);
  for (int k = 0; k < 3; k++) {
    daw_rack_add_chain(rack, "c");
  }
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  const int six = split_knobs(&lo, rack);
  rack->split = DAW_RACK_MID_SIDE;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  const int ms = split_knobs(&lo, rack);
  DAW_TEST_ASSERT(whole == 0 && three == 2 && six == 4 && ms == 0,
                  "split knobs: none whole, two for three bands, four for "
                  "six chains (five bands), none mid / side (%d %d %d %d)",
                  whole, three, six, ms);
  daw_project_free(p);
}

/* a device naming its groups (the synth): each from a column of its own,
 * a matrix's sources' views first in theirs, its rows a table after the
 * knobs (named last), the knobs' short names */
static void test_groups(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.synth");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  const DAW_UI_PANEL *pn = &lo.panel[0];
  const DAW_DEVICE_TYPE *ty = d->type;
  static const uint32_t ORDER[] = {0, 1, 2, 3, 4, 5, 6, 7, 9};
  /* (the LFOs' points are their editor's: no group on the panel) */
  int ok = pn->n_groups == (int)ty->n_groups - 2, cols = 0;
  for (int g = 0; ok && g < 9; g++) {
    ok &=
        pn->groups[g].group == ORDER[g] &&
        pn->groups[g].col == 1 + cols * DAW_UI_SLOT_W + g * DAW_UI_GROUP_GAP &&
        pn->groups[g].w % DAW_UI_SLOT_W == 0;
    cols += pn->groups[g].w / DAW_UI_SLOT_W;
  }
  /* 2 4 2 5 5 4+1 5+1 5+1 5 cells: 1+2+1+2+2+2+2+2+2 columns of three,
   * a gap before each but the first */
  DAW_TEST_ASSERT(ok && cols == 16,
                  "nine knob groups, each from its own "
                  "column (%d columns)",
                  cols);
  DAW_TEST_ASSERT(
      pn->groups[9].group == 8 &&
          pn->groups[9].col == 1 + 16 * DAW_UI_SLOT_W + 9 * DAW_UI_GROUP_GAP &&
          pn->groups[9].w == DAW_UI_MOD_W &&
          pn->w == 2 + 16 * DAW_UI_SLOT_W + 9 * DAW_UI_GROUP_GAP + DAW_UI_MOD_W,
      "the matrix a table after them, named last (%d wide)", pn->w);
  DAW_TEST_ASSERT(
      pn->n_views == 3 && pn->views[0].v == 0 &&
          pn->views[0].col == 1 + 8 * DAW_UI_SLOT_W + 5 * DAW_UI_GROUP_GAP &&
          pn->views[0].row == 1 && pn->views[1].v == 1 &&
          pn->views[1].col == 1 + 10 * DAW_UI_SLOT_W + 6 * DAW_UI_GROUP_GAP,
      "Env 2 and the LFOs: their views first in their groups");
  DAW_UI_HIT h =
      daw_ui_hit(&lo, 2, 1 + 10 * DAW_UI_SLOT_W + 6 * DAW_UI_GROUP_GAP + 3);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SOURCE && h.index == 1,
                  "a view hit as its source");
  int src = -1, rows = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    src = lo.slot[i].param == SYN_MOD2_SRC ? i : src;
    rows += lo.slot[i].kind == DAW_UI_SLOT_MOD_SRC;
  }
  DAW_TEST_ASSERT(src >= 0 && lo.slot[src].kind == DAW_UI_SLOT_MOD_SRC &&
                      lo.slot[src + 1].kind == DAW_UI_SLOT_MOD_DST &&
                      lo.slot[src + 2].kind == DAW_UI_SLOT_MOD_AMT &&
                      lo.slot[src].row == 3 && lo.slot[src + 1].row == 3 &&
                      lo.slot[src + 1].col == pn->mod_col + DAW_UI_MOD_DST_X &&
                      lo.slot[src].row_of == 1 && lo.slot[src].h == 1,
                  "a matrix row a line: source, target, amount");
  DAW_TEST_ASSERT(rows == 3, "the rows in use and one more (%d)", rows);
  h = daw_ui_hit(&lo, 3, pn->mod_col + DAW_UI_MOD_AMT_X + 9);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SLOT && h.index == src + 2,
                  "an amount hit across its width");
  d->params[daw_synth_mod_src(9)] = SYN_SRC_ENV2;
  daw_ui_layout(&lo, &t->chain, 1, NULL, NULL, 0, 0);
  pn = &lo.panel[0];
  DAW_TEST_ASSERT(pn->mod_cols == 2,
                  "one knob row: three rows a column, the fourth past them");
  DAW_TEST_ASSERT(!strcmp(daw_ui_label(&ty->params[SYN_ENV2_A]), "attack") &&
                      !strcmp(daw_ui_label(&ty->params[SYN_CUTOFF]), "cutoff"),
                  "knobs show the short names");
  daw_project_free(p);
}

/* g2: the Multiband Compressor's band display -- its thresholds and splits
 * handles in the picture, not knobs; a press the nearest's; a track's
 * places and values; the parts at each height; the readings falling away */
static void test_bands(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.multiband");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  const DAW_UI_PANEL *pn = &lo.panel[0];
  DAW_UI_BANDS b;
  DAW_TEST_ASSERT(daw_ui_bands(d, &d->type->pictures[0], &b) && b.n == 3 &&
                      b.split[0] == MB_LOW_SPLIT &&
                      b.split[1] == MB_HIGH_SPLIT &&
                      b.above[0] == daw_mb_param(0, MB_ABOVE) &&
                      b.below[2] == daw_mb_param(2, MB_BELOW),
                  "its handles: the splits, each band's thresholds");
  int handles = 0, knobs = 0, first = -1, split_on_knob = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &lo.slot[i];
    if (sl->kind == DAW_UI_SLOT_HANDLE) {
      first = first < 0 ? i : first;
      handles++;
    } else {
      knobs++;
      split_on_knob |=
          sl->param == MB_LOW_SPLIT || sl->param == daw_mb_param(1, MB_ABOVE);
    }
  }
  /* (Global's four, the low band's six, Lift's two) */
  DAW_TEST_ASSERT(handles == 8 && knobs == 12 && !split_on_knob && first == 0 &&
                      daw_ui_slot_knob(&lo.slot[0]),
                  "8 handles first (the keys reach them before the knobs), "
                  "%d knobs (the low band's alone), none of them a handle's",
                  knobs);
  DAW_UI_BANDS_GEO g;
  daw_ui_bands_geo(3, pn->views[0].w, pn->views[0].h, &g);
  const DAW_UI_SLOT *lo_split = &lo.slot[0], *mid_above = &lo.slot[4];
  DAW_TEST_ASSERT(pn->n_views == 1 && pn->views[0].w == 5 * DAW_UI_SLOT_W &&
                      pn->views[0].h == 3 * DAW_UI_SLOT_H && g.lines == 3 &&
                      g.labels && g.axis == 11 && g.band[2] == 2 &&
                      g.band[0] == 8 && lo_split->row == 1 &&
                      lo_split->h == 2 && lo_split->col == 1 + g.track_col &&
                      lo_split->w == g.track_w && mid_above->row == 1 + 5 &&
                      mid_above->param == daw_mb_param(1, MB_ABOVE) &&
                      mid_above->h == 3,
                  "the picture the panel's height, 5 slots across: the "
                  "crossover's two rows, three a band (the high on top), the "
                  "scale");
  d->band = 1;
  {
    DAW_UI_LAYOUT mid;
    daw_ui_layout(&mid, &t->chain, 3, NULL, NULL, 0, 0);
    int low = 0, mids = 0;
    for (int i = 0; i < mid.n_slots; i++) {
      low += mid.slot[i].param == daw_mb_param(0, MB_IN);
      mids += mid.slot[i].param == daw_mb_param(1, MB_IN);
    }
    DAW_TEST_ASSERT(!low && mids == 1 && mid.panel[0].n_groups == 3 &&
                        mid.slot[4].param == lo.slot[4].param,
                    "the middle band picked: its knobs, the handles where "
                    "they were");
  }
  d->band = 0;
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
  DAW_UI_HIT h = daw_ui_hit(&lo, 1, lo_split->col + (int)lround(x500));
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SLOT && h.index == 0,
                  "the crossover pressed: the nearer split (%d)", h.index);
  h = daw_ui_hit(&lo, 2, lo_split->col + lo_split->w - 2);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SLOT && h.index == 1,
                  "its labels' row too: near the top, the high split");
  /* the middle band: -20 dB nearer its above (0 dB) than its below (-80) */
  h = daw_ui_hit(&lo, mid_above->row + 2,
                 mid_above->col + (int)lround(daw_ui_handle_x(mid_above, -20)));
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SLOT && h.index == 4,
                  "a band's rows: its nearer threshold");
  d->params[daw_mb_param(1, MB_BELOW)] = -30.0f;
  h = daw_ui_hit(&lo, mid_above->row,
                 mid_above->col + (int)lround(daw_ui_handle_x(mid_above, -25)));
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SLOT && h.index == 5,
                  "its below moved to -30: nearer at -25");
  h = daw_ui_hit(&lo, mid_above->row, 1);
  DAW_TEST_ASSERT(h.kind != DAW_UI_HIT_SLOT, "its name: no handle");
  /* lower: two rows a band (no figures), then one */
  daw_ui_bands_geo(3, 32, 8, &g);
  DAW_TEST_ASSERT(g.lines == 2 && g.labels && g.axis < 0 && g.band[2] == 2 &&
                      g.band[0] == 6,
                  "two knob rows: a band its track and the level after");
  daw_ui_bands_geo(3, 24, 4, &g);
  DAW_TEST_ASSERT(g.lines == 1 && !g.labels && g.axis < 0 && g.band[2] == 1 &&
                      g.band[0] == 3 &&
                      g.track_w == 24 - DAW_UI_BANDS_NAME_W - 1,
                  "one: a row each, under the crossover");
  daw_ui_layout(&lo, &t->chain, 1, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(lo.slot[0].kind == DAW_UI_SLOT_HANDLE && lo.slot[0].h == 1 &&
                      lo.slot[4].row == 1 + 2 && lo.slot[4].h == 1,
                  "the handles where the picture puts them at one row");
  /* not playing: nothing; a level shown falls away */
  DAW_UI_BANDS_SHOWN v = {0};
  daw_ui_bands_update(&v, d->type, NULL, 0.03);
  DAW_TEST_ASSERT(v.live && isinf(v.level[0]) && v.gain[0] == 0.0f,
                  "never played: no level, no gain");
  v.level[1] = -10.0f;
  v.gain[1] = -6.0f;
  daw_ui_bands_update(&v, d->type, NULL, 0.25);
  DAW_TEST_ASSERT(fabsf(v.level[1] + 16.0f) < 1e-4f && fabsf(v.gain[1]) < 1e-6f,
                  "stopped: the level falls (%.2f), the gain back to none",
                  v.level[1]);
  /* the bars as pixels: 41 cells of 10 x 20 px -- 2 dB a cell, a cell's
   * middle its dB -- -8 dB coming in, 4 taken off; above -20, below -60 */
  DAW_TEST_ASSERT(daw_ui_bands_zone(-12.5f) == 0 &&
                      daw_ui_bands_zone(-12.0f) == 1 &&
                      daw_ui_bands_zone(-3.0f) == 2,
                  "the zones: green, yellow from -12 dB, red from -3");
  enum { COLS = 41, CW = 10, CH = 20 };
  static unsigned char px[COLS * CW * 2 * CH * 4];
  const DAW_UI_BANDS_COLORS *bc = &daw_ui_bands_colors;
  const DAW_UI_BAND_PAINT bp = {-8.0f, -4.0f, -20.0f, -60.0f, 2, 0, 0.0f, 0};
  daw_ui_bands_paint(&bp, bc, COLS, 2, CW, CH, px);
  /* the px at dB (a cell's middle), y down */
#define PX(db, y)                                                              \
  (px + 4 * ((size_t)(y) * COLS * CW +                                         \
             (size_t)lround(((db) + 80.0) / 2.0 * CW + CW / 2.0)))
  const int bar_y = CH / 2 - 2, out_y = CH + CH / 2 - 2;
  DAW_TEST_ASSERT(!memcmp(PX(-30, bar_y), bc->zone[0], 3) &&
                      !memcmp(PX(-9, bar_y), bc->zone[1], 3) &&
                      memcmp(PX(-7, bar_y), bc->zone[1], 3) &&
                      !memcmp(PX(-13, out_y), bc->zone[0], 3) &&
                      !memcmp(PX(-10, out_y), bc->taken, 3) &&
                      memcmp(PX(-7, out_y), bc->taken, 3),
                  "coming in to -8 dB, yellow past -12; after its gain to "
                  "-12, the 4 taken off grey");
  DAW_TEST_ASSERT(!memcmp(PX(-60, 2 * CH - 1), bc->focus, 3) &&
                      !memcmp(PX(-20, 2 * CH - 1), bc->squash, 3) &&
                      PX(-20, 0)[3] == 0xff,
                  "its thresholds lines down it, the focused below lit");
#undef PX
  daw_project_free(p);
}

/* g2: the Multiband Compressor LP's -- a band's threshold and its
 * limiter's the handles, none below; as many bands as its count, their
 * splits between; the bands past it not on the panel; the limiter's
 * zone painted while it's on, its line grey while off */
static void test_bands_lp(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.mbdynamics");
  DAW_UI_BANDS b;
  DAW_TEST_ASSERT(
      daw_ui_bands(d, &d->type->pictures[0], &b) && b.n == 4 &&
          b.split[2] == MBD_SPLIT + 2 &&
          b.above[3] == MBD_BAND(3) + MBD_THRESHOLD &&
          b.lim[0] == MBD_BAND(0) + MBD_LIM_THRESHOLD &&
          b.lim_on[1] == MBD_BAND(1) + MBD_LIM_ON &&
          b.below[0] == DAW_UI_BANDS_NONE,
      "four bands: its splits, each band's threshold and its limiter's");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int handles = 0, knobs = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    handles += lo.slot[i].kind == DAW_UI_SLOT_HANDLE;
    knobs += lo.slot[i].kind == DAW_UI_SLOT_KNOB;
  }
  DAW_UI_BANDS_GEO g;
  const DAW_UI_PANEL *pn = &lo.panel[0];
  daw_ui_bands_geo(4, pn->views[0].w, pn->views[0].h, &g);
  /* (its bands, the low band's eleven, Out's three) */
  DAW_TEST_ASSERT(handles == 11 && knobs == 15 && lo.panel[0].n_groups == 3 &&
                      lo.slot[3].param == MBD_BAND(3) + MBD_THRESHOLD &&
                      lo.slot[3].row == 1 + g.band[3] &&
                      lo.slot[4].param == MBD_BAND(3) + MBD_LIM_THRESHOLD &&
                      lo.slot[10].param == MBD_BAND(0) + MBD_LIM_THRESHOLD &&
                      lo.slot[10].row == 1 + g.band[0],
                  "11 handles (%d knobs, the low band's alone): the splits, "
                  "then the high band's two on its track ... the low band's "
                  "on its",
                  knobs);
  DAW_TEST_ASSERT(
      daw_ui_bands_band_of(d, MBD_BAND(2) + MBD_LIM_THRESHOLD) == 2 &&
          daw_ui_bands_band_of(d, MBD_BAND(0) + MBD_THRESHOLD) == 0 &&
          daw_ui_bands_band_of(d, MBD_SPLIT) < 0 &&
          daw_ui_bands_band_of(d, MBD_BAND(1) + MBD_RATIO) < 0,
      "a threshold's band; a split's and a knob's none");
  /* the fourth band picked, then two bands: the second's knobs */
  d->band = 3;
  d->params[MBD_N_BANDS] = 2;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  handles = 0;
  int others = 0, second = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    const uint32_t q = lo.slot[i].param;
    handles += lo.slot[i].kind == DAW_UI_SLOT_HANDLE;
    others |= lo.slot[i].kind == DAW_UI_SLOT_KNOB && q >= MBD_BAND0 &&
              q < MBD_DETECTOR && (q < MBD_BAND(1) || q >= MBD_BAND(2));
    second += q == MBD_BAND(1) + MBD_RATIO;
  }
  daw_ui_bands(d, &d->type->pictures[0], &b);
  DAW_TEST_ASSERT(b.n == 2 && handles == 5 && lo.slot[0].param == MBD_SPLIT &&
                      lo.slot[1].param == MBD_BAND(1) + MBD_THRESHOLD &&
                      daw_ui_bands_selected(d) == 1 && second == 1 && !others &&
                      lo.panel[0].n_groups == 3 &&
                      !strcmp(daw_ui_bands_name(1, 2), "High") &&
                      !strcmp(daw_ui_bands_name(0, 1), "All"),
                  "two bands: a split, their four thresholds; the fourth "
                  "picked, the second's knobs (the high one now)");
  /* the pixels: above -30, the limiter's at -10; nothing coming in */
  enum { COLS = 41, CW = 10, CH = 20 };
  static unsigned char px[COLS * CW * 2 * CH * 4];
  const DAW_UI_BANDS_COLORS *bc = &daw_ui_bands_colors;
  DAW_UI_BAND_PAINT bp = {-INFINITY, 0.0f, -30.0f, -INFINITY, 0, 0, -10.0f, 1};
  daw_ui_bands_paint(&bp, bc, COLS, 2, CW, CH, px);
#define PX(db, y)                                                              \
  (px + 4 * ((size_t)(y) * COLS * CW +                                         \
             (size_t)lround(((db) + 80.0) / 2.0 * CW + CW / 2.0)))
  const int y = CH / 2 + 3; /* off the track's line */
  const int past_lim =
      PX(-6, y)[0] > bc->bg[0] && PX(-6, y)[0] != PX(-20, y)[0];
  DAW_TEST_ASSERT(!memcmp(PX(-60, y), bc->bg, 3) && past_lim &&
                      !memcmp(PX(-10, 2 * CH - 1), bc->limit, 3) &&
                      !memcmp(PX(-30, 2 * CH - 1), bc->squash, 3),
                  "no lift under; over the threshold tinted, over the "
                  "limiter's more; their lines");
  bp.lim_is = 2;
  daw_ui_bands_paint(&bp, bc, COLS, 2, CW, CH, px);
  DAW_TEST_ASSERT(!memcmp(PX(-10, 2 * CH - 1), bc->track, 3) &&
                      !memcmp(PX(-6, y), PX(-20, y), 3),
                  "its limiter off: its line grey, no zone of its own");
#undef PX
  daw_project_free(p);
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
  static const unsigned char a[3] = {200, 100, 50}, b[3] = {50, 100, 200};
  memset(px, 0, sizeof px);
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, px, W, H, 1.0, a);
  for (int x = 0; x < W; x++) {
    daw_ui_pen_color(&pen, x < 700 ? a : b);
    daw_ui_pen_to(&pen, x, 3.0);
  }
  daw_ui_pen_lift(&pen);
#define PEN_PX(x, y) (px + 4 * ((size_t)(y) * W + (size_t)(x)))
  int whole = 1, beside = 0;
  for (int x = 0; x < W; x++) {
    whole &=
        !memcmp(PEN_PX(x, 3), x < 699 ? a : b, 3) && PEN_PX(x, 3)[3] == 255;
    beside |= PEN_PX(x, 2)[3] || PEN_PX(x, 4)[3];
  }
  DAW_TEST_ASSERT(whole && !beside,
                  "1200 points (the pen holds %d): the row whole, nothing "
                  "beside; the colour from the last point on (the join "
                  "the new one's)",
                  DAW_UI_PEN_MAX);
  memset(px, 0, sizeof px);
  daw_ui_pen_begin(&pen, px, W, H, 1.0, a);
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
  daw_ui_pen_line(px, W, H, 0.0, 0.0, 7.0, 7.0, 1.0, b);
  DAW_TEST_ASSERT(!memcmp(PEN_PX(4, 4), b, 3) && PEN_PX(5, 4)[3] > 0 &&
                      PEN_PX(5, 4)[3] < 255,
                  "a slanted line: whole on it, its edge partly covered");
  /* a ramp a px at a time: one segment, the same px as the line whole;
   * a point past the tolerance a corner kept */
  static unsigned char px2[W * H * 4];
  memset(px, 0, sizeof px);
  memset(px2, 0, sizeof px2);
  daw_ui_pen_begin(&pen, px, W, H, 1.5, a);
  for (int x = 0; x <= 600; x++) {
    daw_ui_pen_to(&pen, x, 1.0 + 5.0 * x / 600.0);
  }
  daw_ui_pen_lift(&pen);
  daw_ui_pen_line(px2, W, H, 0.0, 1.0, 600.0, 6.0, 1.5, a);
  const int same = !memcmp(px, px2, sizeof px);
  daw_ui_pen_begin(&pen, px, W, H, 1.5, a);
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
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.compressor");
  DAW_UI_TRANSFER tr;
  DAW_TEST_ASSERT(daw_ui_transfer(d, &d->type->pictures[0], &tr) && tr.n == 1 &&
                      tr.param[0] == COMP_THRESHOLD &&
                      tr.kind[0] == DAW_UI_TRANSFER_ABOVE &&
                      tr.lo_db == -60.0f && tr.ret == DAW_UI_TRANSFER_NONE,
                  "the Compressor's: its threshold, on -60 .. 0 dB");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int at = -1, knob = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    at = lo.slot[i].kind == DAW_UI_SLOT_HANDLE ? i : at;
    knob += lo.slot[i].kind == DAW_UI_SLOT_KNOB &&
            lo.slot[i].param == COMP_THRESHOLD;
  }
  const DAW_UI_PANEL *pn = &lo.panel[0];
  DAW_UI_TRANSFER_GEO g;
  daw_ui_transfer_geo(pn->views[0].w, pn->views[0].h, &g);
  DAW_TEST_ASSERT(at >= 0 && !knob && lo.slot[at].param == COMP_THRESHOLD &&
                      !lo.slot[at].axis && lo.slot[at].w == g.plot_w &&
                      lo.slot[at].h == g.plot_h && pn->views[0].w == 24 &&
                      g.plot_w == 20 && g.plot_h == 10 && g.meter_col == 21 &&
                      g.figures == 0 && g.axis == 11,
                  "a handle across its 20 x 10 plot, no knob; the meter "
                  "after it");
  const DAW_UI_SLOT *sl = &lo.slot[at < 0 ? 0 : at];
  const int x = (int)lround(daw_ui_handle_x(sl, -30.0f));
  DAW_TEST_ASSERT(fabsf(daw_ui_handle_value(sl, x) + 30.0f) < 2.0f &&
                      daw_ui_hit(&lo, sl->row + 4, sl->col + 2).index == at,
                  "-30 dB halfway across; a press anywhere on it its");
  /* the curve: 4:1 at -18, a 6 dB knee -- under the unity line at the
   * top right, on it at the foot */
  enum { W = 20, H = 10 };
  uint32_t curve[W * H], unity[W * H];
  daw_ui_transfer_braille(d, &tr, 0, W, H, curve);
  daw_ui_transfer_braille(d, &tr, 1, W, H, unity);
  DAW_TEST_ASSERT(unity[W - 1] && !curve[W - 1] && curve[9 * W] &&
                      unity[9 * W] && curve[9 * W] == unity[9 * W],
                  "pulled down over the threshold, the unity line under it");
  DAW_TEST_ASSERT(daw_ui_transfer_way(d, &tr, 0) == -1 &&
                      fabsf(daw_ui_transfer_db(d, -40.0f) + 40.0f) < 0.01f,
                  "it pulls down past it; -40 dB untouched");
  DAW_TEST_ASSERT(daw_ui_transfer_meter(-12.0f, 8) == 32 &&
                      daw_ui_transfer_meter(-100.0f, 8) == 64 &&
                      daw_ui_transfer_meter(3.0f, 8) == 8,
                  "the meter: 12 dB half of it, a cut past its scale whole, "
                  "a lift its size");
  /* the readings: none, a level falling 24 dB/s once they stop */
  DAW_UI_TRANSFER_SHOWN v = {0};
  daw_ui_transfer_update(&v, d->type, NULL, 0.1);
  DAW_TEST_ASSERT(!isfinite(v.level) && v.gain == 0.0f, "nothing playing");
  v.level = -10.0f;
  v.gain = -6.0f;
  daw_ui_transfer_update(&v, d->type, NULL, 0.5);
  DAW_TEST_ASSERT(fabsf(v.level + 22.0f) < 0.01f &&
                      fabsf(v.gain + 0.0f) < 0.01f,
                  "falling: %.1f dB, its gain back to %.1f", (double)v.level,
                  (double)v.gain);
  /* the pixels: its threshold's line, the zone past it tinted, the curve
   * (anti-aliased: whole in a pixel by where it passes) */
  enum { CW = 8, CH = 16, IW = W + 3 };
  static unsigned char px[IW * CW * H * CH * 4];
  const DAW_UI_TRANSFER_COLORS *k = &daw_ui_transfer_colors;
  v.level = -6.0f;
  v.gain = -6.0f;
  daw_ui_transfer_paint(d, &tr, &v, -1, 0, k, W, W + 1, IW, H, CW, CH, px);
#define TPX(x, y) (px + 4 * ((size_t)(y) * IW * CW + (size_t)(x)))
  const int tx = (int)lround((daw_ui_transfer_at(&tr, -18.0f, W) + 0.5) * CW);
  const int cy = (int)lround(
      (H - 0.5 - daw_ui_transfer_at(&tr, daw_ui_transfer_db(d, -40.0f), H)) *
      CH);
  const int cx = (int)lround((daw_ui_transfer_at(&tr, -40.0f, W) + 0.5) * CW);
  DAW_TEST_ASSERT(memcmp(TPX(tx, H * CH / 2), k->squash, 3) == 0 &&
                      memcmp(TPX(tx + 3 * CW, 2), k->bg, 3) != 0 &&
                      (memcmp(TPX(cx, cy - 1), k->line, 3) == 0 ||
                       memcmp(TPX(cx, cy), k->line, 3) == 0 ||
                       memcmp(TPX(cx, cy + 1), k->line, 3) == 0) &&
                      memcmp(TPX((W + 1) * CW + 4, 2), k->squash, 3) == 0 &&
                      memcmp(TPX((W + 1) * CW + 4, H * CH - 2), k->track, 3) ==
                          0,
                  "its line, the squash's tint past it, the curve; the meter "
                  "lit from its head, unlit at its foot");
#undef TPX
  /* the Dynamics: its low and high, a press nearer the low its */
  DAW_DEVICE *u = daw_chain_add(&t->chain, "daw.dynamics");
  u->params[UD_LOW_RATIO] = 2.0f;
  daw_ui_transfer(u, &u->type->pictures[0], &tr);
  const int up = daw_ui_transfer_way(u, &tr, 0);
  u->params[UD_LOW_RATIO] = 0.5f;
  DAW_TEST_ASSERT(tr.n == 2 && tr.kind[0] == DAW_UI_TRANSFER_BELOW &&
                      tr.kind[1] == DAW_UI_TRANSFER_ABOVE && up == 1 &&
                      daw_ui_transfer_way(u, &tr, 0) == -1 &&
                      daw_ui_transfer_way(u, &tr, 1) == 0,
                  "the Dynamics': under its low a lift at 2:1, a cut at "
                  "1:2; its high at 1:1 nothing");
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int lo_at = -1, hi_at = -1, views = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    lo_at = lo.slot[i].param == UD_LOW && lo.slot[i].panel == 1 ? i : lo_at;
    hi_at = lo.slot[i].param == UD_HIGH && lo.slot[i].panel == 1 ? i : hi_at;
  }
  for (int v2 = 0; v2 < lo.panel[1].n_views; v2++) {
    views += lo.panel[1].views[v2].pic == 0;
  }
  const DAW_UI_SLOT *ls = &lo.slot[lo_at < 0 ? 0 : lo_at];
  const int lx = (int)lround(daw_ui_handle_x(ls, -40.0f));
  DAW_TEST_ASSERT(lo_at >= 0 && hi_at >= 0 && views == 1 &&
                      daw_ui_hit(&lo, ls->row + 3, ls->col + lx - 1).index ==
                          lo_at,
                  "both across; its picture once (its group comes twice); "
                  "a press by the low its");
  /* the Limiter: its ceiling up the plot, pressed by the rows */
  DAW_DEVICE *l = daw_chain_add(&t->chain, "daw.limiter");
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int c_at = -1;
  for (int i = 0; i < lo.n_slots; i++) {
    c_at = lo.slot[i].param == LIM_CEILING && lo.slot[i].panel == 2 ? i : c_at;
  }
  const DAW_UI_SLOT *cs = &lo.slot[c_at < 0 ? 0 : c_at];
  DAW_TEST_ASSERT(c_at >= 0 && cs->axis == 1 && !cs->pair &&
                      daw_ui_hit(&lo, cs->row + 1, cs->col + 3).index == c_at &&
                      fabsf(daw_ui_handle_value(cs, cs->h - 1) - 0.0f) <
                          1e-6f &&
                      fabsf(daw_ui_transfer_db(l, -10.0f) + 10.0f) < 1e-6f &&
                      fabsf(daw_ui_transfer_db(l, 0.0f) + 0.3f) < 1e-6f,
                  "the Limiter's ceiling up the plot, pressed; its curve "
                  "stops at it");
  daw_project_free(p);
}

/* g2: the Graphic EQ's bars -- the shown curve's 31 bands, each a handle
 * up its column; B's when picked; the tabs; the bars' eighths; the pixels */
static void test_bars(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.graphiceq");
  DAW_UI_BARS b;
  DAW_TEST_ASSERT(daw_ui_bars(d, &d->type->pictures[0], &b) && b.n == 31 &&
                      b.curve == 0 && b.param[0] == GEQ_A0 &&
                      b.other[30] == GEQ_B0 + 30 && b.range == 16.0f &&
                      !strcmp(daw_ui_bars_name(d, 1), "Side") &&
                      fabsf(daw_ui_bars_hz(17) - 1000.0f) < 1e-3f,
                  "curve A's bands shown, B's behind; Mid / Side");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int bars = 0, cols = 1, knobs = 0, first = -1;
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &lo.slot[i];
    if (sl->kind == DAW_UI_SLOT_HANDLE) {
      first = first < 0 ? i : first;
      cols &= sl->axis == 1 && sl->draw && sl->w == 1 &&
              sl->col == lo.slot[first].col + (i - first) &&
              sl->param == (uint32_t)(GEQ_A0 + (i - first));
      bars++;
    }
    knobs += sl->kind == DAW_UI_SLOT_KNOB;
  }
  const DAW_UI_PANEL *pn = &lo.panel[0];
  DAW_UI_BARS_GEO g;
  daw_ui_bars_geo(pn->views[0].w, pn->views[0].h, 31, &g);
  DAW_TEST_ASSERT(bars == 31 && cols && knobs == 3 && pn->views[0].w == 40 &&
                      g.plot_w == 31 && g.plot_h == 10 && g.plot_col == 4 &&
                      g.tabs == 0 && g.axis == 11,
                  "31 bars side by side, drawn; Out's three knobs; 40 "
                  "columns");
  const DAW_UI_SLOT *s0 = &lo.slot[first < 0 ? 0 : first];
  DAW_TEST_ASSERT(daw_ui_hit(&lo, s0->row, s0->col + 5).index == first + 5 &&
                      fabsf(daw_ui_handle_value(s0, s0->h - 1) - 16.0f) < 1e-6f,
                  "a press on a column its band; its top +16 dB");
  DAW_TEST_ASSERT(daw_ui_bars_tab(&g, 0, g.tab_col[1] + 1) == 1 &&
                      daw_ui_bars_tab(&g, 0, g.tab_col[0]) == 0 &&
                      daw_ui_bars_tab(&g, 1, g.tab_col[1]) == -1,
                  "the tabs");
  d->band = 1;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int b_first = -1;
  for (int i = 0; i < lo.n_slots && b_first < 0; i++) {
    b_first = lo.slot[i].kind == DAW_UI_SLOT_HANDLE ? i : -1;
  }
  DAW_TEST_ASSERT(b_first >= 0 && lo.slot[b_first].param == GEQ_B0 &&
                      daw_ui_bands_band_of(d, GEQ_B0 + 3) == 1 &&
                      daw_ui_bands_band_of(d, GEQ_A0 + 3) == 0,
                  "B picked: its bands the handles");
  DAW_TEST_ASSERT(daw_ui_bars_eighths(16.0f, 16.0f, 10) == 36 &&
                      daw_ui_bars_eighths(-8.0f, 16.0f, 10) == -18 &&
                      daw_ui_bars_eighths(40.0f, 16.0f, 10) == 36,
                  "a bar's eighths: the top's middle at +16, half down");
  /* the pixels: B shown; band 4 lifted 8 dB, band 20 cut 8, A behind */
  d->params[GEQ_B0 + 4] = 8.0f;
  d->params[GEQ_B0 + 20] = -8.0f;
  daw_ui_bars(d, &d->type->pictures[0], &b);
  enum { CW = 8, CH = 16 };
  static unsigned char px[31 * CW * 10 * CH * 4];
  const DAW_UI_BARS_COLORS *k = &daw_ui_bars_colors;
  daw_ui_bars_paint(d, &b, &g, NULL, 20, 0, k, CW, CH, px);
#define BPX(x, y) (px + 4 * ((size_t)(y) * 31 * CW + (size_t)(x)))
  DAW_TEST_ASSERT(memcmp(BPX(4 * CW + 4, 10 * CH / 2 - 20), k->lift, 3) == 0 &&
                      memcmp(BPX(20 * CW + 4, 10 * CH / 2 + 20), k->focus, 3) ==
                          0 &&
                      memcmp(BPX(4 * CW + 4, 10 * CH / 2 + 20), k->lift, 3) &&
                      memcmp(BPX(10 * CW + 4, 10), k->bg, 3) == 0,
                  "band 4's bar up in the lift's, 20's (focused) down; "
                  "nothing over the flat ones");
#undef BPX
  daw_project_free(p);
}

/* g2: the Vocoder's filterbank -- its low and high across the plot, its
 * gate up it; Noise's knobs for the noise carrier, Tracking's for pitch
 * tracking; each group once (its Vocodex knobs gathered into theirs); a
 * band's column; readings falling; the pixels */
/* g2: the Saturation's curve -- its drive up the plot and its bias across
 * it as handles, no knobs; the curve against the dry line; the input's
 * peak falling; the pixels */
static void test_shaper(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.saturator");
  DAW_UI_SHAPER sh;
  DAW_TEST_ASSERT(daw_ui_shaper(d, &d->type->pictures[0], &sh) &&
                      sh.drive == SAT_DRIVE && sh.bias == SAT_BIAS,
                  "its drive and bias");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int dr = -1, bi = -1, knob = 0, curve = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &lo.slot[i];
    dr = sl->kind == DAW_UI_SLOT_HANDLE && sl->param == SAT_DRIVE ? i : dr;
    bi = sl->kind == DAW_UI_SLOT_HANDLE && sl->param == SAT_BIAS ? i : bi;
    knob += sl->kind == DAW_UI_SLOT_KNOB &&
            (sl->param == SAT_DRIVE || sl->param == SAT_BIAS);
    curve += sl->kind == DAW_UI_SLOT_KNOB && sl->param == SAT_CURVE;
  }
  const DAW_UI_PANEL *pn = &lo.panel[0];
  DAW_UI_SHAPER_GEO g;
  daw_ui_shaper_geo(pn->views[0].w, pn->views[0].h, &g);
  DAW_TEST_ASSERT(dr >= 0 && bi >= 0 && !knob && curve == 1 &&
                      lo.slot[dr].axis && !lo.slot[bi].axis &&
                      lo.slot[bi].w == g.plot_w && lo.slot[dr].h == g.plot_h &&
                      pn->n_groups == 2 && g.figures == 0,
                  "the drive up its plot, the bias across, no knobs; the "
                  "curve a knob; Shaper and Out");
  /* a press low on the plot's right edge: the drive, put there */
  const DAW_UI_SLOT *ds = &lo.slot[dr < 0 ? 0 : dr];
  DAW_TEST_ASSERT(
      daw_ui_hit(&lo, ds->row + ds->h - 1, ds->col + g.plot_w - 1).index ==
              dr &&
          fabsf(daw_ui_handle_value(ds, 0.0) + 12.0f) < 0.01f,
      "a press at its foot by the edge the drive's: -12 dB");
  const DAW_UI_SLOT *bs = &lo.slot[bi < 0 ? 0 : bi];
  DAW_TEST_ASSERT(daw_ui_hit(&lo, bs->row + 1, bs->col + g.plot_w / 2).index ==
                      bi,
                  "one at the head by the middle the bias's");
  /* the curve: soft at +6 dB, above the dry line right of 0, on it at 0 */
  enum { W = 20, H = 10 };
  uint32_t c[W * H], dry[W * H];
  daw_ui_shaper_braille(d, 0, W, H, c);
  daw_ui_shaper_braille(d, -1, W, H, dry);
  const float o = daw_ui_shaper_out(d, 0.25f, 0);
  DAW_TEST_ASSERT(o > 0.4f && o < 0.6f &&
                      daw_ui_shaper_out(d, 0.0f, 0) == 0.0f && dry[W - 1] &&
                      c[(H - 1) * W] && !c[W * H - 1] &&
                      !daw_ui_shaper_spread(d),
                  "0.25 in, %.2f out; the dry line to the top right, the "
                  "curve from the bottom left; one curve",
                  (double)o);
  d->params[SAT_SPREAD] = 0.2f;
  DAW_TEST_ASSERT(daw_ui_shaper_spread(d) && daw_ui_shaper_out(d, 0.1f, 0) !=
                                                 daw_ui_shaper_out(d, 0.1f, 1),
                  "spread: two curves");
  d->params[SAT_SPREAD] = 0.0f;
  /* the readings: none, a peak falling 24 dB/s once they stop */
  DAW_UI_SHAPER_SHOWN v = {0};
  daw_ui_shaper_update(&v, NULL, 0.1);
  DAW_TEST_ASSERT(!isfinite(v.level) && daw_ui_shaper_peak(&v) == 0.0f,
                  "nothing playing");
  v.level = -6.0f;
  daw_ui_shaper_update(&v, NULL, 0.25);
  DAW_TEST_ASSERT(fabsf(v.level + 12.0f) < 0.01f &&
                      fabsf(daw_ui_shaper_peak(&v) - 0.2512f) < 0.001f,
                  "falling: %.1f dB, %.3f", (double)v.level,
                  (double)daw_ui_shaper_peak(&v));
  /* the pixels: the curve's swept stretch in its meter zone, the rest in
   * the line's colour, the bias's head */
  enum { CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const DAW_UI_SHAPER_COLORS *k = &daw_ui_shaper_colors;
  daw_ui_shaper_paint(d, &sh, &v, -1, 0, k, W, H, CW, CH, px);
#define SPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
#define SY(s) (int)lround((H - 0.5 - daw_ui_shaper_at((s), H)) * CH)
#define SX(s) (int)lround((daw_ui_shaper_at((s), W) + 0.5) * CW)
  DAW_TEST_ASSERT(memcmp(SPX(SX(0.1f), SY(daw_ui_shaper_out(d, 0.1f, 0))),
                         daw_ui_bands_colors.zone[daw_ui_bands_zone(v.level)],
                         3) == 0,
                  "the swept stretch in its meter zone");
  DAW_TEST_ASSERT(
      memcmp(SPX(SX(0.8f), SY(daw_ui_shaper_out(d, 0.8f, 0))), k->line, 3) == 0,
      "past it the line's colour");
  DAW_TEST_ASSERT(memcmp(SPX(SX(0.0f), 1), k->handle, 3) == 0,
                  "the bias's head");
#undef SPX
#undef SY
#undef SX
  daw_project_free(p);
}

/* g2: the Gain Tool's levels -- its gain and balance as handles across
 * tracks of their own, no knobs; the bars' fill; readings watched for, and
 * falling; the pixels */
static void test_levels(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.utility");
  DAW_UI_LEVELS lv;
  DAW_TEST_ASSERT(daw_ui_levels(d, &d->type->pictures[0], &lv) &&
                      lv.gain == UT_GAIN && lv.balance == UT_BALANCE &&
                      lv.gain_lo == DAW_UTILITY_FLOOR_DB && lv.gain_hi == 35.0f,
                  "its gain (-70 .. 35) and balance");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int gi = -1, bi = -1, knob = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &lo.slot[i];
    gi = sl->kind == DAW_UI_SLOT_HANDLE && sl->param == UT_GAIN ? i : gi;
    bi = sl->kind == DAW_UI_SLOT_HANDLE && sl->param == UT_BALANCE ? i : bi;
    knob += sl->kind == DAW_UI_SLOT_KNOB &&
            (sl->param == UT_GAIN || sl->param == UT_BALANCE);
  }
  const DAW_UI_PANEL *pn = &lo.panel[0];
  int view = -1;
  for (int v2 = 0; v2 < pn->n_views; v2++) {
    view = pn->views[v2].pic == 0 ? v2 : view;
  }
  DAW_UI_LEVELS_GEO g;
  daw_ui_levels_geo(pn->views[view < 0 ? 0 : view].w,
                    pn->views[view < 0 ? 0 : view].h, &g);
  DAW_TEST_ASSERT(view >= 0 && gi >= 0 && bi >= 0 && !knob &&
                      lo.slot[gi].h == 1 && lo.slot[bi].h == 1 &&
                      lo.slot[gi].row != lo.slot[bi].row &&
                      lo.slot[gi].w == g.w && g.figures == 0 && g.bar[0] == 1 &&
                      g.bar[3] == 5 && g.scale == 6,
                  "both across a row of their own, no knobs; the bars in "
                  "and out, the scale");
  const DAW_UI_SLOT *gs = &lo.slot[gi < 0 ? 0 : gi];
  const int zx = (int)lround(daw_ui_handle_x(gs, 0.0f));
  DAW_TEST_ASSERT(daw_ui_hit(&lo, gs->row, gs->col + gs->w - 1).index == gi &&
                      fabsf(daw_ui_handle_value(gs, gs->w - 1) - 35.0f) <
                          0.01f &&
                      zx == (int)lround(70.0 / 105.0 * (gs->w - 1)),
                  "a press at its end the gain's: +35; 0 dB two thirds along");
  DAW_TEST_ASSERT(daw_ui_levels_fill(0.0f, 10) ==
                          (int)lround(60.0 / 66.0 * 80) &&
                      daw_ui_levels_fill(-INFINITY, 10) == 0 &&
                      daw_ui_levels_fill(12.0f, 10) == 80,
                  "the fill: 0 dB 60 of 66, none, past the top whole");
  /* the readings: asked for while drawn, the first not shown, then */
  const DAW_SETUP setup = {.rate = 48000, .max_block = 512};
  void *st = calloc(1, daw_utility_type.size(&setup));
  daw_utility_type.init(st, &setup, NULL);
  DAW_UI_LEVELS_SHOWN v = {0};
  daw_ui_levels_update(&v, st, 48000, 0.0);
  DAW_FX_LEVELS *m = daw_utility_levels(st);
  DAW_TEST_ASSERT(atomic_load(&m->watch) == 24000 && !isfinite(v.level[2]),
                  "drawn: half a second asked for; nothing yet");
  m->peak[DAW_FX_OUT_L] = 0.5f;
  daw_fx_levels_publish(m);
  daw_ui_levels_update(&v, st, 48000, 0.02);
  DAW_TEST_ASSERT(fabsf(v.level[2] + 6.02f) < 0.01f, "a peak of 0.5: %.2f dB",
                  (double)v.level[2]);
  daw_ui_levels_update(&v, NULL, 48000, 0.25);
  DAW_TEST_ASSERT(fabsf(v.level[2] + 12.02f) < 0.01f, "falling: %.2f",
                  (double)v.level[2]);
  free(st);
  /* the pixels: a bar lit in its zones to its level, the rest its track */
  enum { W = 19, H = 5, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const int rows[4] = {0, 1, 3, 4};
  DAW_UI_LEVELS_SHOWN pv = {{-30.0f, -INFINITY, -1.0f, -INFINITY}, 0, 0, 1};
  const DAW_UI_LEVELS_COLORS *k = &daw_ui_levels_colors;
  daw_ui_levels_paint(&pv, rows, 0, k, W, H, CW, CH, px);
#define LPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int mid = CH / 2;
  DAW_TEST_ASSERT(memcmp(LPX(3, mid), daw_ui_bands_colors.zone[0], 3) == 0 &&
                      memcmp(LPX(W * CW - 3, mid), k->track, 3) == 0 &&
                      memcmp(LPX(3, CH + mid), k->track, 3) == 0 &&
                      memcmp(LPX((int)((daw_ui_levels_x(-2.0f, W) + 0.5) * CW),
                                 3 * CH + mid),
                             daw_ui_bands_colors.zone[2], 3) == 0,
                  "in left lit green from its foot, unlit at its end; in "
                  "right none; out left red near 0 dB");
#undef LPX
  daw_project_free(p);
}

/* g2: the Transient Shaper's hit -- its attack, pump and sustain up the
 * shape, each over its stretch (the pump's down as it deepens), no knobs;
 * a press by the column; the history kept while it comes, gone after; the
 * pixels */
static void test_onset(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.transient");
  DAW_UI_ONSET on;
  DAW_TEST_ASSERT(daw_ui_onset(d, &d->type->pictures[0], &on) &&
                      on.attack == TS_ATTACK && on.pump == TS_PUMP &&
                      on.sustain == TS_SUSTAIN,
                  "its attack, pump and sustain");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int at[3] = {-1, -1, -1}, knob = 0;
  const uint32_t want[3] = {TS_ATTACK, TS_PUMP, TS_SUSTAIN};
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &lo.slot[i];
    for (int j = 0; j < 3; j++) {
      at[j] =
          sl->kind == DAW_UI_SLOT_HANDLE && sl->param == want[j] ? i : at[j];
      knob += sl->kind == DAW_UI_SLOT_KNOB && sl->param == want[j];
    }
  }
  const DAW_UI_PANEL *pn = &lo.panel[0];
  DAW_UI_ONSET_GEO g;
  daw_ui_onset_geo(pn->views[0].w, pn->views[0].h, &g);
  const DAW_UI_SLOT *a = &lo.slot[at[0] < 0 ? 0 : at[0]],
                    *pm = &lo.slot[at[1] < 0 ? 0 : at[1]],
                    *su = &lo.slot[at[2] < 0 ? 0 : at[2]];
  DAW_TEST_ASSERT(at[0] >= 0 && at[1] >= 0 && at[2] >= 0 && !knob && a->axis &&
                      pm->axis && su->axis && pm->col == a->col + a->w &&
                      su->col == pm->col + pm->w && a->h == g.shape_h &&
                      pn->views[0].w == 32 && g.shape_h == 6 && g.hist_h == 4 &&
                      g.axis == 7,
                  "the three up the shape side by side, no knobs; the shape "
                  "6 rows, the history 4, a 32-column picture");
  DAW_TEST_ASSERT(daw_ui_hit(&lo, a->row, pm->col + 1).index == at[1] &&
                      daw_ui_hit(&lo, a->row + a->h - 1, su->col + 4).index ==
                          at[2] &&
                      daw_ui_handle_value(pm, 0.0) == 100.0f &&
                      daw_ui_handle_value(pm, pm->h - 1) == 0.0f,
                  "a press in the pump's stretch its, in the tail's the "
                  "sustain's; the pump 100 at its foot, 0 at its head");
  /* the history: none unwatched, kept while it comes, gone after */
  DAW_UI_ONSET_SHOWN v = {0};
  daw_ui_onset_update(&v, NULL, 48000, 0.1);
  DAW_TEST_ASSERT(!v.live && daw_ui_onset_gain_now(&v) == 0.0f,
                  "nothing playing");
  v.live = 1;
  v.gain[DAW_TS_TRACE - 1] = 4.0f;
  DAW_TEST_ASSERT(daw_ui_onset_gain_now(&v) == 4.0f, "the newest gain");
  daw_ui_onset_update(&v, NULL, 48000, 0.3);
  DAW_TEST_ASSERT(!v.live && v.gain[DAW_TS_TRACE - 1] == 0.0f, "stopped: gone");
  /* the pixels (anti-aliased: whole in a row by where it passes): at the
   * defaults the shaped on the hit (the line's colour);
   * attack up, the onset in the lift's; the focused handle white */
  enum { W = 31, H = 6, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const DAW_UI_ONSET_COLORS *k = &daw_ui_onset_colors;
  float hit[W * CW], shaped[W * CW];
  daw_ui_onset_response(d, 48000, W * CW, hit, shaped);
#define OPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
#define OY(db) (int)lround((H - 0.5 - daw_ui_onset_y((db), H)) * CH)
  daw_ui_onset_paint_shape(d, &on, 48000, -1, 0, k, 6, 12, W, H, CW, CH, px);
  const int lx = W * CW - 10;
  DAW_TEST_ASSERT(memcmp(OPX(lx, OY(shaped[lx]) - 1), k->line, 3) == 0 ||
                      memcmp(OPX(lx, OY(shaped[lx])), k->line, 3) == 0 ||
                      memcmp(OPX(lx, OY(shaped[lx]) + 1), k->line, 3) == 0,
                  "at its defaults the shaped on the hit");
  d->params[TS_ATTACK] = 100.0f;
  daw_ui_onset_response(d, 48000, W * CW, hit, shaped);
  daw_ui_onset_paint_shape(d, &on, 48000, 0, 0, k, 6, 12, W, H, CW, CH, px);
  DAW_TEST_ASSERT(memcmp(OPX(2, OY(shaped[2])), k->lift, 3) == 0 &&
                      memcmp(OPX(3 * CW, (int)lround(0.5 * CH)), k->focus, 3) ==
                          0,
                  "attack +100: the onset raised; its handle at the top, "
                  "focused");
#undef OPX
#undef OY
  daw_project_free(p);
}

/* g2: the Delay's repeats -- synced, only its feedback a handle; free and
 * linked, one time over both halves; unlinked, each on its half; the
 * response kept until a setting moves; the pixels */
static void test_taps(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.delay");
  DAW_UI_TAPS tp;
  DAW_TEST_ASSERT(daw_ui_taps(d, &d->type->pictures[0], &tp) &&
                      tp.left == DLY_MS_L && tp.right == DLY_MS_R &&
                      tp.feedback == DLY_FEEDBACK && tp.synced && tp.linked &&
                      tp.fb_max == 95.0f,
                  "its times and feedback; synced and linked at first");
  DAW_UI_LAYOUT lo;
  int n[3];
  const uint32_t want[3] = {DLY_MS_L, DLY_MS_R, DLY_FEEDBACK};
  int at[3];
#define TAPS_COUNT()                                                           \
  do {                                                                         \
    daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);                        \
    for (int j = 0; j < 3; j++) {                                              \
      n[j] = 0;                                                                \
      at[j] = -1;                                                              \
    }                                                                          \
    for (int i = 0; i < lo.n_slots; i++) {                                     \
      for (int j = 0; j < 3; j++) {                                            \
        if (lo.slot[i].param == want[j]) {                                     \
          n[j]++;                                                              \
          at[j] = lo.slot[i].kind == DAW_UI_SLOT_HANDLE ? i : at[j];           \
        }                                                                      \
      }                                                                        \
    }                                                                          \
  } while (0)
  TAPS_COUNT();
  DAW_TEST_ASSERT(n[0] == 0 && n[1] == 0 && n[2] == 1 && at[2] >= 0 &&
                      lo.slot[at[2]].axis,
                  "synced: no times, the feedback up the plot");
  d->params[DLY_SYNC] = 0;
  TAPS_COUNT();
  DAW_UI_TAPS_GEO g;
  daw_ui_taps_geo(lo.panel[0].views[0].w, lo.panel[0].views[0].h, &g);
  DAW_TEST_ASSERT(n[0] == 1 && n[1] == 0 && at[0] >= 0 &&
                      lo.slot[at[0]].h == g.plot_h && !lo.slot[at[0]].axis,
                  "free and linked: the left's over both halves");
  d->params[DLY_LINK] = 0;
  TAPS_COUNT();
  const DAW_UI_SLOT *ls = &lo.slot[at[0] < 0 ? 0 : at[0]],
                    *rs = &lo.slot[at[1] < 0 ? 0 : at[1]];
  DAW_TEST_ASSERT(
      n[0] == 1 && n[1] == 1 && ls->h == g.lane_h &&
          rs->row == ls->row + g.lane_h &&
          fabsf(daw_ui_handle_value(ls, ls->w - 1) - 2000.0f) < 0.01f &&
          daw_ui_hit(&lo, rs->row + 1,
                     rs->col +
                         (int)lround(daw_ui_handle_x(rs, d->params[DLY_MS_R])))
                  .index == at[1],
      "unlinked: each on its half, to 2 s; a press by the "
      "right's its");
#undef TAPS_COUNT
  /* the response: kept until a setting moves (the band off: the repeats
   * whole) */
  d->params[DLY_FILTER] = 0.0f;
  static DAW_UI_TAPS_RESPONSE r;
  const DAW_UI_TAPS_RESPONSE *a =
      daw_ui_taps_response(&r, d, 48000, 120.0, 200);
  const float first = a ? a->left[25] : 0.0f;
  r.left[25] = 99.0f;
  daw_ui_taps_response(&r, d, 48000, 120.0, 200);
  const float kept = r.left[25];
  d->params[DLY_FEEDBACK] = 10.0f;
  daw_ui_taps_response(&r, d, 48000, 120.0, 200);
  DAW_TEST_ASSERT(a && first > 0.9f && kept == 99.0f && r.left[25] == first,
                  "the left's repeat at 250 ms; kept, then worked out again");
  DAW_TEST_ASSERT(daw_ui_taps_height(1.0f) == 1.0 &&
                      fabs(daw_ui_taps_height(0.0631f) - 0.5) < 0.01 &&
                      daw_ui_taps_height(0.0f) == 0.0,
                  "heights: 0 dB whole, -24 half, none");
  /* the pixels: the left's first repeat up from the middle, nothing before
   * it; the right's down */
  enum { W = 31, H = 10, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  daw_ui_taps(d, &d->type->pictures[0], &tp);
  daw_ui_taps_response(&r, d, 48000, 120.0, W * CW);
  const DAW_UI_TAPS_COLORS *k = &daw_ui_taps_colors;
  daw_ui_taps_paint(d, &tp, &r, -1, 0, k, W, H, 5, CW, CH, px);
#define TPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  /* (the bars' px for a time: the handles' mapping) */
  int xl = -1, xr = -1;
  for (int x = 0; x < W * CW; x++) {
    const double ms = ((x + 0.5) / CW - 0.5) / (W - 1) * 2000.0;
    xl = xl < 0 && ms >= 250.0 ? x : xl;
    xr = xr < 0 && ms >= 375.0 ? x : xr;
  }
  const int lx = (int)lround((daw_ui_taps_x(250.0f, W) + 0.5) * CW);
  /* (a repeat a sample long: its bar a px or two either side) */
  int up = 0, down = 0;
  for (int x = xl - 2; x <= xl + 2; x++) {
    up |= memcmp(TPX(x, 5 * CH - 4), k->tap, 3) == 0;
  }
  for (int x = xr - 2; x <= xr + 2; x++) {
    down |= memcmp(TPX(x, 5 * CH + 4), k->tap, 3) == 0;
  }
  DAW_TEST_ASSERT(abs(xl - lx) <= 1 && up && down &&
                      memcmp(TPX(xl / 2, 5 * CH - 4), k->bg, 3) == 0,
                  "the left's repeat up, none before it; the right's down");
#undef TPX
  daw_project_free(p);
}

/* g2: the Reverb's decay -- its predelay across the upper half, its decay
 * the lower, by log time, no knobs; a long decay carried on past what's
 * worked out; the pixels */
static void test_decay(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.reverb");
  DAW_UI_DECAY dc;
  DAW_TEST_ASSERT(daw_ui_decay(d, &d->type->pictures[0], &dc) &&
                      dc.predelay == REV_PREDELAY && dc.decay == REV_DECAY,
                  "its predelay and decay");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int pi = -1, di = -1, knob = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &lo.slot[i];
    pi = sl->kind == DAW_UI_SLOT_HANDLE && sl->param == REV_PREDELAY ? i : pi;
    di = sl->kind == DAW_UI_SLOT_HANDLE && sl->param == REV_DECAY ? i : di;
    knob += sl->kind == DAW_UI_SLOT_KNOB &&
            (sl->param == REV_PREDELAY || sl->param == REV_DECAY);
  }
  const DAW_UI_SLOT *ps = &lo.slot[pi < 0 ? 0 : pi],
                    *ds = &lo.slot[di < 0 ? 0 : di];
  const double one_s = daw_ui_handle_x(ds, 1.0f);
  DAW_TEST_ASSERT(pi >= 0 && di >= 0 && !knob && ps->log && ds->log &&
                      ds->row == ps->row + ps->h &&
                      fabs(daw_ui_handle_x(ps, 1000.0f) - one_s) < 1e-6 &&
                      fabs(one_s - daw_ui_decay_x(1000.0f, ds->w)) < 1e-6,
                  "the predelay over the decay, both by log on one time "
                  "(a second's place the same in ms and s), no knobs");
  /* a 20 s decay: worked out to 4 s, carried on at 3 dB a second */
  d->params[REV_DECAY] = 20.0f;
  static DAW_UI_DECAY_RESPONSE r;
  enum { NP = 240 };
  const DAW_UI_DECAY_RESPONSE *rr = daw_ui_decay_response(&r, d, 48000, NP);
  int a = -1, b = -1;
  for (int i = 0; i < NP; i++) {
    a = a < 0 && daw_ui_decay_ms(i, NP) >= 6000.0f ? i : a;
    b = b < 0 && daw_ui_decay_ms(i, NP) >= 10000.0f ? i : b;
  }
  const float slope =
      rr ? (r.whole[a] - r.whole[b]) /
               ((daw_ui_decay_ms(b, NP) - daw_ui_decay_ms(a, NP)) / 1000.0f)
         : 0.0f;
  DAW_TEST_ASSERT(rr && fabsf(r.worked - 4000.0f) < 0.5f &&
                      fabsf(slope - 3.0f) < 0.01f,
                  "20 s: worked out to %.0f ms, on at %.2f dB a second",
                  (double)r.worked, (double)slope);
  /* the pixels: the tail's line at 0.5 s, filled under */
  d->params[REV_DECAY] = 2.5f;
  enum { W = 31, H = 10, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  daw_ui_decay_response(&r, d, 48000, W * CW);
  const DAW_UI_DECAY_COLORS *k = &daw_ui_decay_colors;
  daw_ui_decay_paint(d, &dc, &r, -1, 0, k, W, H, 5, CW, CH, px);
#define DPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int x = (int)lround((daw_ui_decay_x(500.0f, W) + 0.5) * CW);
  const double tt = ((x + 0.5) / CW - 0.5) / (W - 1);
  const int i = (int)(tt * r.n);
  const int y = (int)lround((H - 0.5 - daw_ui_decay_y(r.whole[i], H)) * CH);
  DAW_TEST_ASSERT(memcmp(DPX(x, y), k->tail, 3) == 0 &&
                      memcmp(DPX(x, H * CH - 2), k->fill, 3) == 0,
                  "at 0.5 s the tail's line, filled under");
#undef DPX
  daw_project_free(p);
}

/* g2: Stereo Width's bands -- its splits across their row, each band's
 * width up its own stretch, as many as its bands; the pixels */
static void test_widths(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.imager");
  DAW_UI_WIDTHS wd;
  DAW_TEST_ASSERT(daw_ui_widths(d, &d->type->pictures[0], &wd) && wd.n == 4 &&
                      wd.split[0] == IM_SPLIT && wd.width[3] == IM_WIDTH + 3,
                  "four bands: three splits, four widths");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int sp = 0, wi[IM_BANDS] = {-1, -1, -1, -1}, knob = 0, xrow = -1;
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &lo.slot[i];
    if (sl->kind == DAW_UI_SLOT_HANDLE && sl->param >= IM_SPLIT &&
        sl->param < IM_WIDTH) {
      sp++;
      xrow = sl->row;
    }
    for (int b = 0; b < IM_BANDS; b++) {
      wi[b] =
          sl->kind == DAW_UI_SLOT_HANDLE && sl->param == IM_WIDTH + (uint32_t)b
              ? i
              : wi[b];
    }
    knob += sl->kind == DAW_UI_SLOT_KNOB && sl->param >= IM_SPLIT &&
            sl->param < IM_STEREOIZE;
  }
  const DAW_UI_SLOT *w0 = &lo.slot[wi[0] < 0 ? 0 : wi[0]],
                    *w1 = &lo.slot[wi[1] < 0 ? 0 : wi[1]];
  DAW_TEST_ASSERT(sp == 3 && wi[3] >= 0 && !knob && w0->axis &&
                      w1->col > w0->col + w0->w - 1 && w0->row == xrow + 1 &&
                      daw_ui_handle_value(w0, 0.0) == -100.0f,
                  "three splits on their row, the widths each over its band "
                  "under it, mono at their foot; no knobs");
  DAW_TEST_ASSERT(daw_ui_hit(&lo, w1->row + 1, w1->col + 1).index == wi[1],
                  "a press in the second band its width's");
  d->params[IM_N_BANDS] = 2;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  sp = 0;
  int ws = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &lo.slot[i];
    sp += sl->kind == DAW_UI_SLOT_HANDLE && sl->param >= IM_SPLIT &&
          sl->param < IM_WIDTH;
    ws += sl->kind == DAW_UI_SLOT_HANDLE && sl->param >= IM_WIDTH &&
          sl->param < IM_STEREOIZE;
  }
  DAW_TEST_ASSERT(sp == 1 && ws == 2, "two bands: a split, two widths");
  /* the pixels: band 1 widened lit up from the middle, band 2 narrowed red
   * down from it */
  d->params[IM_WIDTH] = 80.0f;
  d->params[IM_WIDTH + 1] = -60.0f;
  daw_ui_widths(d, &d->type->pictures[0], &wd);
  enum { W = 31, H = 9, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const DAW_UI_WIDTHS_COLORS *k = &daw_ui_widths_colors;
  daw_ui_widths_paint(d, &wd, -1, 0, k, W, H, CW, CH, px);
  int a0, a1, b0, b1;
  daw_ui_widths_band(d, &wd, 0, W, &a0, &a1);
  daw_ui_widths_band(d, &wd, 1, W, &b0, &b1);
#define WPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int mid = H * CH / 2;
  DAW_TEST_ASSERT(memcmp(WPX(a0 * CW + CW, mid - 10), k->wide, 3) == 0 &&
                      memcmp(WPX(a0 * CW + CW, mid + 10), k->wide, 3) != 0 &&
                      memcmp(WPX(b1 * CW - CW, mid + 10), k->narrow, 3) == 0,
                  "the first band lit up from the middle, the second red "
                  "down");
#undef WPX
  daw_project_free(p);
}

/* g2: Multi FX's response -- its shelves as node pairs on the plot, its
 * filter's frequencies across their row (the comb's one, the formants'
 * five), no knobs; kept until a setting moves; the pixels */
static void test_response(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.multifx");
  DAW_UI_RESPONSE rs;
  DAW_TEST_ASSERT(daw_ui_response(d, &d->type->pictures[0], &rs) &&
                      rs.freq[0] == SFX_LO_FREQ && rs.gain[1] == SFX_HI_GAIN &&
                      rs.comb == SFX_COMB_FREQ &&
                      rs.formant[4] == SFX_FORMANT + 8 && !rs.eq_on && !rs.bank,
                  "its shelves, comb and formants; all off, the comb");
  DAW_UI_LAYOUT lo;
  int strip = 0, pairs = 0, knob = 0, lf = -1, comb = -1;
#define RESP_COUNT()                                                           \
  do {                                                                         \
    daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);                        \
    strip = pairs = knob = 0;                                                  \
    lf = comb = -1;                                                            \
    for (int i = 0; i < lo.n_slots; i++) {                                     \
      const DAW_UI_SLOT *sl = &lo.slot[i];                                     \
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
                      lo.slot[lf].node && lo.slot[lf + 1].axis &&
                      lo.slot[lf + 1].param == SFX_LO_GAIN &&
                      lo.slot[comb].row + 1 == lo.slot[lf].row,
                  "the comb's on its row, two node pairs on the plot under "
                  "it, no knobs");
  d->params[SFX_FIL_TYPE] = SFX_BANK;
  RESP_COUNT();
  DAW_TEST_ASSERT(strip == 5 && comb < 0 && pairs == 2,
                  "the formants: five on the row, no comb");
#undef RESP_COUNT
  /* a press by the low node: its frequency's (a pair: both move) */
  const DAW_UI_SLOT *ls = &lo.slot[lf < 0 ? 0 : lf];
  const int nx = (int)lround(daw_ui_handle_x(ls, d->params[SFX_LO_FREQ]));
  const int ny =
      (int)lround(daw_ui_handle_x(&lo.slot[lf + 1], d->params[SFX_LO_GAIN]));
  DAW_TEST_ASSERT(
      daw_ui_hit(&lo, ls->row + ls->h - 1 - ny, ls->col + nx).index == lf,
      "a press on the low node its");
  /* kept until a setting moves */
  static DAW_UI_RESPONSE_KEPT r;
  d->params[SFX_FIL_TYPE] = SFX_COMB;
  daw_ui_response_kept(&r, d, 48000, 200);
  r.db[10] = 99.0f;
  daw_ui_response_kept(&r, d, 48000, 200);
  const float kept = r.db[10];
  d->params[SFX_EQ_ON] = 1.0f;
  d->params[SFX_LO_GAIN] = 12.0f;
  daw_ui_response_kept(&r, d, 48000, 200);
  DAW_TEST_ASSERT(kept == 99.0f && r.db[10] > 10.0f,
                  "kept; worked out again: the shelf's %.1f dB",
                  (double)r.db[10]);
  /* the pixels: the shelf's lift tinted under the curve, its node */
  enum { W = 31, H = 9, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  daw_ui_response(d, &d->type->pictures[0], &rs);
  daw_ui_response_kept(&r, d, 48000, W * CW);
  const DAW_UI_RESPONSE_COLORS *k = &daw_ui_response_colors;
  daw_ui_response_paint(d, &rs, &r, -1, 0, k, W, H, CW, CH, px);
#define RPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int zy = (int)lround((H - 0.5 - daw_ui_response_y(0.0f, H)) * CH);
  const int nxp =
      (int)lround((daw_ui_response_x(d->params[SFX_LO_FREQ], W) + 0.5) * CW);
  const int nyp = (int)lround(
      (H - 0.5 - daw_ui_response_y(d->params[SFX_LO_GAIN], H)) * CH);
  DAW_TEST_ASSERT(memcmp(RPX(CW, zy - 3), k->lift, 3) == 0 &&
                      memcmp(RPX(nxp, nyp), k->node, 3) == 0,
                  "the lift tinted at the low end, the low node");
#undef RPX
  daw_project_free(p);
}

/* g2: the Arpeggiator's pattern -- its picture in Style, no handles; the
 * pattern kept until a setting moves, an octave of rows at least; the
 * pixels */
static void test_steps(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.arpeggiator");
  DAW_TEST_ASSERT(daw_ui_steps_is(d, &d->type->pictures[0]) &&
                      !d->type->pictures[0].handles,
                  "its pattern, no handles");
  static DAW_UI_STEPS st;
  const DAW_UI_STEPS *a = daw_ui_steps(&st, d, 48000);
  DAW_TEST_ASSERT(a && st.n == 32 && st.lo <= 60 && st.hi >= 71 &&
                      st.hi - st.lo >= 11,
                  "32 notes of C4 .. B4, rows %d .. %d", st.lo, st.hi);
  st.step[0].pitch = 1;
  daw_ui_steps(&st, d, 48000);
  const int kept = st.step[0].pitch;
  d->params[0] = 1.0f; /* Down */
  daw_ui_steps(&st, d, 48000);
  DAW_TEST_ASSERT(kept == 1 && st.step[0].pitch == 71,
                  "kept; then Down: B4 first");
  enum { W = 31, H = 10, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const DAW_UI_STEPS_COLORS *k = &daw_ui_steps_colors;
  daw_ui_steps_paint(&st, 0, k, W, H, CW, CH, px);
#define SPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  /* the first note: B4 at the top rows, from the left edge */
  const double row = (double)(H * CH) / (st.hi - st.lo + 1);
  const int y = (int)lround((st.hi - 71 + 0.5) * row);
  DAW_TEST_ASSERT(memcmp(SPX(2, y), k->bg, 3) != 0 &&
                      memcmp(SPX(2, y), k->beat, 3) != 0 &&
                      memcmp(SPX(2, H * CH - 2), k->octave, 3) == 0,
                  "the first note lit at B4's row; at the foot then only "
                  "C4's row's tint");
#undef SPX
  daw_project_free(p);
}

static void test_fbank(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.vocoder");
  DAW_UI_FBANK fb;
  DAW_TEST_ASSERT(daw_ui_fbank(d, &d->type->pictures[0], &fb) &&
                      fb.low == VOC_LOW && fb.high == VOC_HIGH &&
                      fb.gate == VOC_GATE,
                  "its low, high and gate");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int at[3] = {-1, -1, -1}, rate = 0, low = 0, knob = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &lo.slot[i];
    for (int j = 0; j < 3; j++) {
      const uint32_t want = j == 0 ? VOC_LOW : j == 1 ? VOC_HIGH : VOC_GATE;
      at[j] = sl->kind == DAW_UI_SLOT_HANDLE && sl->param == want ? i : at[j];
    }
    knob += sl->kind == DAW_UI_SLOT_KNOB &&
            (sl->param == VOC_LOW || sl->param == VOC_GATE);
    rate += sl->param == VOC_RATE;
    low += sl->param == VOC_TRACK_LOW;
  }
  const DAW_UI_PANEL *pn = &lo.panel[0];
  int names = 1;
  for (int a = 0; a < pn->n_groups; a++) {
    for (int b = a + 1; b < pn->n_groups; b++) {
      names &= pn->groups[a].group != pn->groups[b].group;
    }
  }
  DAW_TEST_ASSERT(at[0] >= 0 && at[1] >= 0 && at[2] >= 0 && !knob &&
                      lo.slot[at[0]].log && !lo.slot[at[0]].axis &&
                      lo.slot[at[2]].axis == 1 && !lo.slot[at[2]].log &&
                      rate == 1 && low == 0 && names && pn->n_groups == 7,
                  "low and high across by log, the gate up; Noise's rate, "
                  "no Tracking; seven groups, each once (%d)",
                  pn->n_groups);
  /* a press: the nearest of the three */
  const DAW_UI_SLOT *gs = &lo.slot[at[2] < 0 ? 0 : at[2]];
  const DAW_UI_SLOT *ls = &lo.slot[at[0] < 0 ? 0 : at[0]];
  const int lx = (int)lround(daw_ui_handle_x(ls, 80.0f));
  DAW_TEST_ASSERT(
      daw_ui_hit(&lo, gs->row + gs->h - 1, gs->col + lx + 8).index == at[2] &&
          daw_ui_hit(&lo, gs->row + 2, gs->col + lx + 1).index == at[0],
      "at the foot off the lines the gate; by the low's line the low");
  d->params[VOC_CARRIER] = DAW_VOCODER_TRACKING;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  rate = low = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    rate += lo.slot[i].param == VOC_RATE;
    low += lo.slot[i].param == VOC_TRACK_LOW;
  }
  DAW_TEST_ASSERT(!rate && low == 1, "pitch tracking: Tracking's, not Noise's");
  /* the columns: 20 bands over 31, the levels shown */
  DAW_UI_FBANK_SHOWN v = {0};
  daw_ui_fbank_update(&v, NULL, 0.1);
  v.n = 20;
  for (int k = 0; k < 20; k++) {
    v.level[k] = k == 10 ? -12.0f : -INFINITY;
  }
  float db[31];
  int band[31], bands = 0;
  daw_ui_fbank_columns(d, &v, 31, db, band);
  for (int x = 0; x < 31; x++) {
    bands += band[x];
  }
  float hz[DAW_VOCODER_BANDS];
  daw_vocoder_band_hz(d->params, hz);
  const int x10 = (int)lround(daw_ui_fbank_x(hz[10], 31));
  DAW_TEST_ASSERT(bands >= 15 && db[x10] == -12.0f &&
                      !isfinite(db[(int)lround(daw_ui_fbank_x(hz[0], 31))]),
                  "the bands' columns (%d), the 11th's level there", bands);
  daw_ui_fbank_update(&v, NULL, 0.5);
  DAW_TEST_ASSERT(fabsf(v.level[10] + 24.0f) < 0.01f, "falling: %.1f dB",
                  (double)v.level[10]);
  /* the pixels: the 11th's bar up to -12 dB, the gate's line at -40, the
   * range's outside darker */
  v.level[10] = -12.0f;
  d->params[VOC_GATE] = -40.0f;
  enum { W = 31, H = 10, CW = 8, CH = 16 };
  static unsigned char px[W * CW * H * CH * 4];
  const DAW_UI_FBANK_COLORS *k = &daw_ui_fbank_colors;
  daw_ui_fbank_paint(d, &fb, &v, -1, 0, k, W, H, CW, CH, px);
#define FPX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int cx = (int)lround((daw_ui_fbank_x(hz[10], W) + 0.5) * CW);
  const int y12 = (int)lround((H - 0.5 - daw_ui_fbank_y(-12.0f, H)) * CH);
  const int y40 = (int)lround((H - 0.5 - daw_ui_fbank_y(-40.0f, H)) * CH);
  DAW_TEST_ASSERT(memcmp(FPX(cx, y12 + 4), k->bar, 3) == 0 &&
                      memcmp(FPX(cx, y12 - 4), k->bar, 3) != 0 &&
                      memcmp(FPX(2, y40), k->gate, 3) == 0 &&
                      memcmp(FPX(W * CW - 2, 3 * CH), k->outside, 3) == 0,
                  "the 11th's bar to -12 dB, the gate's line, past the high "
                  "darker");
#undef FPX
  daw_project_free(p);
}

static void test_curve(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.eq8");
  DAW_UI_CURVE cv;
  DAW_TEST_ASSERT(
      daw_ui_curve(d, &d->type->pictures[0], &cv) && cv.n == 8 &&
          cv.freq[2] == EQ8_BAND(2) + EQ8_FREQ &&
          cv.gain[2] == EQ8_BAND(2) + EQ8_GAIN &&
          cv.on[7] == EQ8_BAND(7) + EQ8_ON && cv.q[0] == EQ8_BAND(0) + EQ8_Q &&
          !daw_ui_curve_has_gain(d, &cv, 0) && daw_ui_curve_has_gain(d, &cv, 2),
      "its nodes' parameters; a cut has no gain, a bell has");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  const DAW_UI_PANEL *pn = &lo.panel[0];
  int handles = 0, pairs = 0, knobs = 0, out_at = -1, band_at = -1;
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &lo.slot[i];
    handles += sl->kind == DAW_UI_SLOT_HANDLE;
    pairs += sl->kind == DAW_UI_SLOT_HANDLE && sl->pair == 1 &&
             lo.slot[i + 1].axis == 1 && lo.slot[i + 1].pair == -1;
    knobs += sl->kind == DAW_UI_SLOT_KNOB;
    out_at = out_at < 0 && sl->param == EQ8_SCALE ? i : out_at;
    band_at = band_at < 0 && sl->param == EQ8_BAND(0) + EQ8_ON ? i : band_at;
  }
  /* (bands 1 and 8 cuts: their frequencies alone) */
  DAW_TEST_ASSERT(handles == 14 && pairs == 6 && knobs == 5 && out_at == 14 &&
                      band_at == 16 && pn->views[0].col == 1 &&
                      lo.slot[out_at].col >
                          pn->views[0].col + pn->views[0].w - 2,
                  "14 handles (6 pairs), then Out's two, then the first "
                  "band's three; the curve first");
  /* band 3's node at 250 Hz, 0 dB: pressed from a cell up and right */
  int i3 = 0;
  while (i3 < lo.n_slots - 1 && lo.slot[i3].param != EQ8_BAND(2) + EQ8_FREQ) {
    i3++;
  }
  const DAW_UI_SLOT *f3 = &lo.slot[i3], *g3 = &lo.slot[i3 + 1];
  const int x = (int)lround(daw_ui_handle_x(f3, 250.0f)),
            y = (int)lround(daw_ui_handle_x(g3, 0.0f));
  DAW_TEST_ASSERT(f3->param == EQ8_BAND(2) + EQ8_FREQ &&
                      g3->param == EQ8_BAND(2) + EQ8_GAIN && f3->log &&
                      !g3->log && g3->lo == -18.0f && g3->hi == 18.0f &&
                      fabs(daw_ui_handle_x(g3, 18.0f) - (g3->h - 1)) < 1e-9,
                  "its frequency across by log, its gain up");
  DAW_UI_HIT h = daw_ui_hit(&lo, f3->row + f3->h - 1 - y - 1, f3->col + x + 1);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SLOT && h.index == i3,
                  "a press beside it: its node, by its frequency's (%d)",
                  h.index);
  /* band 4's at 800 Hz: a press nearer it across, but far above */
  d->params[EQ8_BAND(3) + EQ8_GAIN] = 12.0f;
  const int x4 = (int)lround(daw_ui_handle_x(f3, 800.0f));
  h = daw_ui_hit(&lo, f3->row + f3->h - 1 - y, f3->col + (x + x4) / 2 + 1);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SLOT && h.index == i3,
                  "nearer the fourth across, but it's 12 dB up: the third");
  /* the third picked: its knobs */
  d->band = 2;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int third = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    third += lo.slot[i].param == EQ8_BAND(2) + EQ8_SHAPE;
  }
  DAW_TEST_ASSERT(third == 1 &&
                      daw_ui_bands_band_of(d, EQ8_BAND(2) + EQ8_GAIN) == 2,
                  "the third picked: its knobs; its gain's band");
  /* the response: a flat line, at 0 dB's row; a bell up, higher there */
  enum { W = 40, H = 9 };
  uint32_t cells[W * H];
  d->params[EQ8_BAND(3) + EQ8_GAIN] = 0.0f;
  daw_ui_curve_braille(d, 48000, W, H, cells);
  int flat = 1;
  for (int c = 0; c < W; c++) {
    flat &= cells[4 * W + c] != 0 && cells[3 * W + c] == 0;
  }
  d->params[EQ8_BAND(2) + EQ8_GAIN] = 12.0f;
  daw_ui_curve_braille(d, 48000, W, H, cells);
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
  const DAW_UI_CURVE_COLORS *k = &daw_ui_curve_colors;
  daw_ui_curve_paint(d, &cv, 48000, NULL, 2, -1, 0, k, W, H, CW, CH, px);
#define PX(x, y) (px + 4 * ((size_t)(y) * W * CW + (size_t)(x)))
  const int nx = (int)lround((daw_ui_curve_x(250.0f, W) + 0.5) * CW),
            ny = (int)lround(H * CH - (daw_ui_curve_y(12.0f, H) + 0.5) * CH),
            zy = (int)lround(H * CH - (daw_ui_curve_y(0.0f, H) + 0.5) * CH),
            n1 = (int)lround((daw_ui_curve_x(30.0f, W) + 0.5) * CW);
  int ring = 0;
  for (int rx = nx; rx < nx + 2 * CW; rx++) {
    ring |= !memcmp(PX(rx, ny), k->ring, 3);
  }
  DAW_TEST_ASSERT(!memcmp(PX(nx + 4, ny + 1), k->node, 3) && ring &&
                      memcmp(PX(nx, zy - 4), k->bg, 3) &&
                      (!memcmp(PX(5 * CW, zy - 1), k->line, 3) ||
                       !memcmp(PX(5 * CW, zy), k->line, 3) ||
                       !memcmp(PX(5 * CW, zy + 1), k->line, 3)) &&
                      !memcmp(PX(n1 + 3, zy + 1), k->off, 3),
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
  daw_ui_curve_paint(d, &cv, 48000, bands, 2, -1, 0, k, W, H, CW, CH, px);
  const int sx = (int)lround((daw_ui_curve_x(4000.0f, W) + 0.5) * CW);
  DAW_TEST_ASSERT(!memcmp(PX(sx, H * CH - 3), k->spectrum, 3) &&
                      !memcmp(PX(sx, 3), k->bg, 3) &&
                      !memcmp(PX(3, H * CH - 3), k->bg, 3),
                  "painted: the spectrum at its foot over 1 kHz, not above "
                  "its level, not under 1 kHz");
  {
    static unsigned char under[sizeof px], over[sizeof px], out[sizeof px];
    static int top[W * CW], was[W * CW];
    daw_ui_curve_layers(d, &cv, 48000, 2, -1, 0, k, W, H, CW, CH, under, over);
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
    daw_ui_curve_paint(d, &cv, 48000, louder, 2, -1, 0, k, W, H, CW, CH, px);
    daw_ui_curve_tops(bands, W, H, CW, CH, top);
    daw_ui_curve_compose(under, over, W * CW, H * CH, top, was, out);
    daw_ui_curve_tops(louder, W, H, CW, CH, top);
    daw_ui_curve_compose(under, over, W * CW, H * CH, top, was, out);
    DAW_TEST_ASSERT(!memcmp(out, px, sizeof px),
                    "... and step by step, only the rows that moved: the same "
                    "bytes again");
  }
#undef PX
  DAW_UI_CURVE_GEO g;
  daw_ui_curve_geo(64, 12, &g);
  DAW_TEST_ASSERT(g.figures == 0 && g.plot_row == 1 && g.plot_h == 9 &&
                      g.axis == 11 && g.plot_col == DAW_UI_CURVE_LABEL_W &&
                      g.plot_w == 64 - DAW_UI_CURVE_LABEL_W - 1,
                  "the figures' row, nine rows of plot (odd), the "
                  "frequencies'");
  daw_project_free(p);
}

static void test_help(void) {
  DAW_HELP_LINE l[DAW_HELP_MAX];
  int n = daw_help_lines(l, DAW_HELP_MAX, NULL);
  DAW_TEST_ASSERT(n > 20 && n < DAW_HELP_MAX && l[0].header &&
                      !strcmp(l[0].what, "Transport") && !l[1].header &&
                      !strcmp(l[1].keys, "Space"),
                  "the lines: a section's header, then its keys");
  int has_q = 0;
  for (int i = 0; i < n; i++) {
    has_q |= !l[i].header && !strcmp(l[i].keys, "?");
    DAW_TEST_ASSERT(l[i].header || l[i].keys[0], "every key line has keys");
  }
  DAW_TEST_ASSERT(has_q, "? is in its own help");
  DAW_TEST_ASSERT(daw_help_width("shift+Tab ←") == 11 &&
                      daw_help_width("↑ ↓") == 3,
                  "a width counts code points");

  int s = daw_help_split(l, n);
  DAW_TEST_ASSERT(s > 0 && s < n && l[s].header, "the split is at a header");
  int left = daw_help_rows(l, 0, s), right = daw_help_rows(l, s, n);
  int best = left > right ? left : right;
  for (int i = 1; i < n; i++) {
    if (l[i].header) {
      int a = daw_help_rows(l, 0, i), b = daw_help_rows(l, i, n);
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
  DAW_HELP_BOX b;
  const char *hint = "[↑ ↓] scroll   [? Esc] close";
  daw_help_place(l, n, hint, 200, 400, &b);
  DAW_TEST_ASSERT(b.split == n && b.total == daw_help_rows(l, 0, n) &&
                      b.rows == b.total && b.h == b.total + DAW_HELP_CHROME &&
                      b.w == b.col_w + 4,
                  "a tall window: one column, every row");
  /* short and wide: two columns */
  daw_help_place(l, n, hint, 200, best + DAW_HELP_CHROME, &b);
  DAW_TEST_ASSERT(b.split == s && b.total == best &&
                      b.w == 2 * b.col_w + DAW_HELP_GAP + 4 &&
                      b.rows == b.total,
                  "short and wide: two columns, side by side");
  /* short and narrow: one column, scrolled */
  daw_help_place(l, n, hint, b.col_w + 10, 20, &b);
  DAW_TEST_ASSERT(b.split == n && b.h == 20 && b.rows == 20 - DAW_HELP_CHROME,
                  "short and narrow: one column, cut to the window");
  int most = b.total - b.rows;
  DAW_TEST_ASSERT(daw_help_scroll(&b, 0, -1) == 0 &&
                      daw_help_scroll(&b, 0, 1000) == most &&
                      daw_help_scroll(&b, most, -1) == most - 1,
                  "the scroll stays in 0..total - rows");
  daw_help_place(l, n, hint, 2, 2, &b);
  DAW_TEST_ASSERT(b.w == 2 && b.h == 2 && b.rows == 0,
                  "a tiny window: cut to it, no rows");
}

static void test_pads(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "drums", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&t->chain, DAW_DRUM_RACK);
  daw_chain_add(daw_rack_add_pad(rack, "kick", 36), "daw.sampler");
  daw_chain_add(daw_rack_add_pad(rack, "snare", 38), "daw.sampler");
  daw_chain_add(daw_rack_add_pad(rack, "open", 46), "daw.sampler");
  static DAW_UI_LAYOUT lo;
  rack->show_knobs = 1;
  daw_ui_layout(&lo, &t->chain, 2, NULL, NULL, 0, 0);
  const DAW_UI_PANEL *pp = &lo.panel[0];
  const int ox = pp->own_col;
  DAW_TEST_ASSERT(pp->pad_lo == 36 && pp->pad_rows == 4 && pp->list &&
                      pp->own_w ==
                          2 + DAW_UI_PADS_X * DAW_UI_PAD_W + 6 * DAW_UI_SLOT_W,
                  "a drum rack: a 4x4 grid from 36 in place of the list, its "
                  "selector and macros beside it (9 knobs in two rows), then "
                  "the cell adding a modulator");
  DAW_UI_HIT h = daw_ui_hit(&lo, 1 + 3 * DAW_UI_PAD_H, ox + 1);
  DAW_UI_HIT h2 = daw_ui_hit(&lo, 1, ox + 1 + 3 * DAW_UI_PAD_W + 2);
  DAW_UI_HIT h3 =
      daw_ui_hit(&lo, 1 + 2 * DAW_UI_PAD_H + 1, ox + 1 + 2 * DAW_UI_PAD_W);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_PAD && h.index == 36 && h2.index == 51 &&
                      h3.index == 42,
                  "bottom left 36, top right 51, the second row's third 42");
  DAW_TEST_ASSERT(daw_ui_pad_chain(rack, 46) == 2 &&
                      daw_ui_pad_chain(rack, 37) == -1,
                  "46's pad is the third chain; 37 has none");
  /* a wider kit: from 32, six rows */
  daw_rack_add_pad(rack, "kick 2", 35);
  daw_rack_add_pad(rack, "splash", 55);
  daw_ui_layout(&lo, &t->chain, 2, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(lo.panel[0].pad_lo == 32 && lo.panel[0].pad_rows == 6,
                  "35 to 55: from 32 in six rows");
  daw_project_free(p);
}

/* d5b: a track's mixer with its sends; a drum rack's returns under its
 * pads, the pad's or return's mixer inside the rack */
static int shown_k;
static int shown_fixed(void *user, const DAW_DEVICE *rack) {
  (void)user, (void)rack;
  return shown_k;
}

static void test_rack_returns(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "drums", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&t->chain, DAW_DRUM_RACK);
  daw_chain_add(daw_rack_add_pad(rack, "kick", 36), "daw.sampler");
  daw_rack_add_pad(rack, "snare", 38);
  daw_chain_add(daw_rack_add_return(rack, "Room"), "udsp.clip");
  daw_rack_add_return(rack, "Hall");
  static DAW_UI_LAYOUT lo;
  shown_k = 0;
  daw_ui_layout(&lo, &t->chain, 2, shown_fixed, NULL, 1, 0x7u);
  const DAW_UI_PANEL *pp = &lo.panel[0];
  /* panels: the rack, the kick's sampler, the kick's mixer, the track's */
  const DAW_UI_PANEL *pm = &lo.panel[2], *tm = &lo.panel[3];
  DAW_TEST_ASSERT(lo.n_panels == 4 && pp->h == 2 + 4 * DAW_UI_PAD_H + 2 &&
                      !pm->dev && pm->mixer == &rack->chains[0]->mixer &&
                      pm->col > lo.panel[1].col && !tm->dev &&
                      tm->mixer == &t->chain.mixer,
                  "the pads and the returns' two rows; the kick's devices, "
                  "then its mixer inside the rack; the track's after");
  int sends = 0, tsends = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &lo.slot[i];
    sends += sl->panel == 2 && sl->param >= DAW_UI_MIXER_SEND;
    tsends += sl->panel == 3 && sl->param >= DAW_UI_MIXER_SEND;
  }
  DAW_TEST_ASSERT(sends == 2 && tsends == 3,
                  "the kick's sends to the rack's two returns; the track's "
                  "to three (%d %d)",
                  sends, tsends);
  int last = lo.n_slots - 1;
  DAW_TEST_ASSERT(lo.slot[last].param == DAW_UI_MIXER_SEND + 2 &&
                      daw_ui_slot_info(&lo, last) == &daw_ui_send_param &&
                      daw_ui_slot_value(&lo, last) == -60.0f &&
                      daw_ui_slot_set(&lo, last, -6.0f) == 2 &&
                      t->chain.mixer.send[2] > 0.50f &&
                      t->chain.mixer.send[2] < 0.51f,
                  "a send's knob: off at -60, -6 dB a gain of 0.501");
  const int r0 = 1 + 4 * DAW_UI_PAD_H;
  const int ox = lo.panel[0].own_col;
  DAW_UI_HIT h = daw_ui_hit(&lo, r0 + 1, ox + 2);
  DAW_UI_HIT h2 = daw_ui_hit(&lo, r0, ox + DAW_UI_PADS_X * DAW_UI_PAD_W - 1);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_RETURN && h.index == 1 &&
                      h2.kind == DAW_UI_HIT_RETURN_PRE && h2.index == 0,
                  "under the pads: B, A's Pre / Post at the end");
  shown_k = 2; /* A, past the pads' chains */
  daw_ui_layout(&lo, &t->chain, 2, shown_fixed, NULL, 0, 0);
  sends = 0;
  for (int i = 0; i < lo.n_slots; i++) {
    sends += !lo.panel[lo.slot[i].panel].dev &&
             lo.slot[i].param >= DAW_UI_MIXER_SEND;
  }
  DAW_TEST_ASSERT(
      lo.panel[0].chain == 2 && lo.panel[0].shown == rack->returns[0] &&
          lo.panel[1].dev == rack->returns[0]->devices[0] &&
          lo.panel[2].mixer == &rack->returns[0]->mixer && sends == 0,
      "A shown: its device, its mixer, no sends");
  daw_project_free(p);
}

static void touch(const char *dir, const char *name) {
  char p[512];
  snprintf(p, sizeof p, "%s/%s", dir, name);
  FILE *f = fopen(p, "w");
  if (f) {
    fclose(f);
  }
}

/* a plugin-like type: n parameters in two units, every fourth hidden;
 * its plugin a stand-in (only its being there counts) */
static DAW_PARAM_INFO plug_params[64];
static char plug_names[64][16];
static const char *const PLUG_GROUPS[] = {"", "Filter / Env"};
static const int PLUG_STANDIN = 1;
static DAW_DEVICE_TYPE plug_type;

static DAW_DEVICE *plug_device(uint32_t n) {
  for (uint32_t i = 0; i < n; i++) {
    snprintf(plug_names[i], sizeof plug_names[i], "%s %u",
             i % 2 ? "Cutoff" : "Level", i);
    plug_params[i] =
        (DAW_PARAM_INFO){.id = 100 + i,
                         .name = plug_names[i],
                         .unit = "",
                         .max = 1,
                         .def = 0.5f,
                         .flags = i % 4 == 3 ? DAW_PARAM_HIDDEN : 0,
                         .group = i < n / 2 ? 0 : 1};
  }
  plug_type = (DAW_DEVICE_TYPE){.id = "vst3.TEST",
                                .name = "Plug",
                                .role = DAW_ROLE_EFFECT,
                                .n_params = n,
                                .params = plug_params,
                                .groups = PLUG_GROUPS,
                                .n_groups = 2,
                                .plugin = &PLUG_STANDIN};
  DAW_DEVICE *d = calloc(1, sizeof(*d));
  d->type = &plug_type;
  d->params = calloc(n, sizeof(float));
  return d;
}

static void plug_free(DAW_DEVICE *d) {
  free(d->params);
  free(d->shown);
  free(d);
}

/* a plugin's panel (d6c2): Ableton's Configure -- a small one's every
 * knob, a big one's none until picked, picked ones in their order; its
 * list in sections, searched, the cursor over the parameters */
static void test_plugin_panel(void) {
  DAW_DEVICE *d = plug_device(8);
  uint32_t k[64];
  int n = daw_ui_plugin_knobs(d, k, 64);
  DAW_TEST_ASSERT(n == 6 && k[0] == 0 && k[3] == 4,
                  "a small plugin: every knob it could have (%d, the hidden "
                  "left out)",
                  n);
  plug_free(d);
  d = plug_device(64);
  DAW_TEST_ASSERT(daw_ui_plugin_knobs(d, k, 64) == 0,
                  "past %d: none until picked", DAW_UI_CONFIGURE_ALL);
  daw_device_show(d, 9, 1);
  daw_device_show(d, 2, 1);
  daw_device_show(d, 3, 1); /* hidden: kept, not a knob */
  n = daw_ui_plugin_knobs(d, k, 64);
  DAW_TEST_ASSERT(d->configured && n == 2 && k[0] == 9 && k[1] == 2,
                  "picked: in the order picked, a hidden one not a knob");
  daw_device_show(d, 9, 0);
  DAW_TEST_ASSERT(daw_ui_plugin_knobs(d, k, 64) == 1 && k[0] == 2 &&
                      daw_device_shown(d, 9) < 0,
                  "taken off again");
  /* on the panel: its knobs, nothing else */
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_AUDIO, -1);
  t->chain.devices = malloc(sizeof(*t->chain.devices));
  t->chain.devices[0] = d;
  t->chain.n_devices = 1;
  daw_device_show(d, 5, 1);
  static DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 2, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(lo.n_slots == 2 && lo.slot[0].param == 2 &&
                      lo.slot[1].param == 5 && lo.panel[0].n_groups == 0,
                  "the panel: the picked knobs only, no sections");

  DAW_UI_PLIST l;
  daw_ui_plist_open(&l, d);
  DAW_TEST_ASSERT(l.n_params == 48 && l.rows[0].header == 0 &&
                      l.rows[24].header && l.rows[24].group == 1 &&
                      daw_ui_plist_param(&l) == 0,
                  "the list: 48 parameters, the root's first, a heading "
                  "for the unit");
  daw_ui_plist_move(&l, 24, 10);
  DAW_TEST_ASSERT(daw_ui_plist_param(&l) == 32 && l.cursor == 25 &&
                      l.scroll == 16,
                  "moved past the heading, kept in view (%d, row %d)",
                  daw_ui_plist_param(&l), l.cursor);
  daw_ui_plist_filter(&l, "cut");
  DAW_TEST_ASSERT(l.n_params == 16 && daw_ui_plist_param(&l) == 1,
                  "searched: the cutoffs, the cursor on the first (where it "
                  "was isn't one)");
  daw_ui_plist_move(&l, 9, 10);
  daw_ui_plist_filter(&l, "cu");
  DAW_TEST_ASSERT(daw_ui_plist_param(&l) == 37,
                  "searched again: the cursor where it was");
  daw_ui_plist_filter(&l, "env lev");
  DAW_TEST_ASSERT(
      l.n_params == 16 && l.rows[0].header && daw_ui_plist_param(&l) == 32,
      "two words: a unit's name and a parameter's (%d)", l.n_params);
  DAW_TEST_ASSERT(!daw_ui_plist_at(&l, 0) && daw_ui_plist_at(&l, 2) &&
                      daw_ui_plist_param(&l) == 34,
                  "a click: on a parameter, not its heading");
  daw_ui_plist_filter(&l, "nothing like it");
  DAW_TEST_ASSERT(l.n == 0 && daw_ui_plist_param(&l) == -1,
                  "nothing matching: nothing under the cursor");
  daw_ui_plist_free(&l);
  t->chain.n_devices = 0;
  free(t->chain.devices);
  t->chain.devices = NULL;
  plug_free(d);
  daw_project_free(p);
}

/* an import's automation seen: the lane a track shows first the one
 * that moves, "2/3" among those that do; a plugin's automated parameters
 * on its panel (a big one's, a configured one's; a small one's already
 * are) */
static void test_env_knobs(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bass", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = plug_device(64);
  d->id = 7;
  t->chain.devices = malloc(sizeof(*t->chain.devices));
  t->chain.devices[0] = d;
  t->chain.n_devices = 1;
  DAW_ENVELOPE *wheel = daw_env_get(t, DAW_AUTO_DEVICE, 7, 8);
  DAW_ENVELOPE *cut = daw_env_get(t, DAW_AUTO_DEVICE, 7, 9);
  DAW_ENVELOPE *hid = daw_env_get(t, DAW_AUTO_DEVICE, 7, 3); /* hidden */
  DAW_ENVELOPE *none = daw_env_get(t, DAW_AUTO_DEVICE, 7, 10);
  daw_env_insert(wheel, 0, 0.2f);
  daw_env_insert(cut, 0, 0.7f);
  daw_env_insert(hid, 0, 0.1f);
  int at = 0;
  DAW_ENVELOPE *first = daw_ui_env_shown(t);
  const int moving = daw_ui_env_moving(t, cut, &at);
  DAW_TEST_ASSERT(first == wheel && first->shown && moving == 3 && at == 2,
                  "none picked: the first lane that moves shown; the cutoff "
                  "the 2nd of 3 moving");
  uint32_t k[64];
  DAW_TEST_ASSERT(daw_ui_plugin_knobs(d, k, 64) == 0 &&
                      daw_ui_env_knobs(p, t) == 2 &&
                      daw_ui_plugin_knobs(d, k, 64) == 2 && k[0] == 8 &&
                      k[1] == 9 && daw_device_shown(d, none->param) < 0,
                  "a big plugin: its two automated knobs on its panel (the "
                  "hidden one and the lane without points not)");
  DAW_TEST_ASSERT(daw_ui_env_knobs(p, t) == 0 &&
                      daw_ui_plugin_knobs(d, k, 64) == 2,
                  "again: nothing more");
  daw_device_show(d, 8, 0);
  daw_device_show(d, 20, 1);
  DAW_TEST_ASSERT(daw_ui_env_knobs(p, t) == 1 &&
                      daw_ui_plugin_knobs(d, k, 64) == 3 && k[2] == 8,
                  "configured: an automated one taken off comes back, after "
                  "the picked");
  t->chain.n_devices = 0;
  free(t->chain.devices);
  t->chain.devices = NULL;
  plug_free(d);
  d = plug_device(8);
  d->id = 7;
  t->chain.devices = malloc(sizeof(*t->chain.devices));
  t->chain.devices[0] = d;
  t->chain.n_devices = 1;
  daw_env_insert(daw_env_get(t, DAW_AUTO_DEVICE, 7, 2), 0, 0.4f);
  DAW_TEST_ASSERT(daw_ui_env_knobs(p, t) == 0 && !d->configured &&
                      daw_ui_plugin_knobs(d, k, 64) == 6,
                  "a small plugin not configured: all its knobs stay");
  t->chain.n_devices = 0;
  free(t->chain.devices);
  t->chain.devices = NULL;
  plug_free(d);
  daw_project_free(p);
}

/* the Plugins place: kinds, vendors, plugins, a plugin's id; up the
 * same way back */
static void test_browser_plugins(void) {
  static const DAW_BROWSER_PLUGIN_INFO P[] = {
      {"Surge XT", "Surge Synth Team", "AAA", 1, NULL, 0},
      {"Surge XT Effects", "Surge Synth Team", "BBB", 0, NULL, 0},
      {"Dexed", "Digital Suburban", "CCC", 1, NULL, 0},
      {"Odd", "A/B", "DDD", 0, NULL, 0},
      {"Arp", "Notes Co", "EEE", 0, NULL, 1}, /* a note effect (m8b) */
  };
  DAW_BROWSER b;
  memset(&b, 0, sizeof b);
  daw_browser_open(&b, "", NULL);
  DAW_TEST_ASSERT(daw_browser_add_place(&b, "Plugins", DAW_BROWSER_PLUGINS),
                  "the Plugins place: not a folder, a place all the same");
  daw_browser_set_plugins(&b, P, 5);
  char buf[4096];
  daw_browser_enter(&b, buf, sizeof buf);
  DAW_TEST_ASSERT(b.n == 4 && b.e[0].kind == DAW_BROWSER_UP &&
                      !strcmp(b.e[1].name, "Effects") &&
                      !strcmp(b.e[2].name, "Instruments") &&
                      !strcmp(b.e[3].name, "MIDI Effects"),
                  "its top: Effects, Instruments, MIDI Effects");
  daw_browser_move(&b, 2, 10);
  daw_browser_enter(&b, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(b.path, "vst3:Instruments") && b.n == 3 &&
                      !strcmp(b.e[1].name, "Digital Suburban") &&
                      !strcmp(b.e[2].name, "Surge Synth Team"),
                  "the instruments' vendors (%s)", b.path);
  daw_browser_move(&b, 2, 10);
  daw_browser_enter(&b, buf, sizeof buf);
  DAW_TEST_ASSERT(b.n == 2 && b.e[1].kind == DAW_BROWSER_PLUGIN &&
                      !strcmp(b.e[1].name, "Surge XT") &&
                      !strcmp(b.e[1].id, "AAA"),
                  "a vendor's instruments, their ids");
  daw_browser_move(&b, 1, 10);
  int k = daw_browser_enter(&b, buf, sizeof buf);
  DAW_TEST_ASSERT(k == 0 && !strcmp(buf, "vst3:Instruments/Surge Synth Team/"
                                         "Surge XT"),
                  "Enter on one: the caller's (%s)", buf);
  daw_browser_up(&b);
  DAW_TEST_ASSERT(!strcmp(b.path, "vst3:Instruments") &&
                      !strcmp(b.e[b.cursor].name, "Surge Synth Team"),
                  "up: the vendors, on the one it came from");
  daw_browser_up(&b);
  DAW_TEST_ASSERT(!strcmp(b.path, "vst3:") &&
                      !strcmp(b.e[b.cursor].name, "Instruments"),
                  "up: the top, on the kind");
  daw_browser_up(&b);
  DAW_TEST_ASSERT(b.path[0] == 0 && !strcmp(b.e[b.cursor].name, "Plugins"),
                  "up: the places, on Plugins");
  daw_browser_open(&b, "vst3:MIDI Effects", NULL);
  DAW_TEST_ASSERT(b.n == 2 && !strcmp(b.e[1].name, "Notes Co"),
                  "the note effect's vendor under MIDI Effects");
  daw_browser_open(&b, "vst3:Effects", NULL);
  DAW_TEST_ASSERT(b.n == 3 && !strcmp(b.e[1].name, "A-B"),
                  "a vendor with a slash: a folder's name all the same; the "
                  "note effect's not among the effects");
  daw_browser_set_plugins(&b, P, 2);
  DAW_TEST_ASSERT(b.n == 2 && !strcmp(b.e[1].name, "Surge Synth Team"),
                  "the list replaced: shown again from it");
  daw_browser_free(&b);
}

static void test_browser(void) {
  char dir[] = "/tmp/daw-browse-XXXXXX";
  if (!mkdtemp(dir)) {
    return;
  }
  char p[512];
  snprintf(p, sizeof p, "%s/Kits", dir);
  daw_os_mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/b dir", dir);
  daw_os_mkdir(p, 0755);
  touch(dir, "z.wav");
  touch(dir, "A.SFZ");
  touch(dir, "Mid.flac");
  touch(dir, ".hidden.wav");
  touch(dir, "notes.txt");
  DAW_BROWSER b;
  daw_browser_init(&b);
  int places = b.n_places;
  DAW_TEST_ASSERT(daw_browser_add_place(&b, "Test", dir) &&
                      !daw_browser_add_place(&b, "Nope", "/no/such/dir") &&
                      b.n == (size_t)places + 1 && !b.path[0] &&
                      b.e[b.n - 1].kind == DAW_BROWSER_PLACE,
                  "the places: home's, then one added (a missing one not)");
  b.cursor = (int)b.n - 1;
  char buf[4096];
  DAW_TEST_ASSERT(daw_browser_enter(&b, buf, sizeof buf) == 1 &&
                      !strcmp(b.path, dir) && b.n == 6,
                  "Enter on a place: its folder, six entries (%zu)", b.n);
  const char *want[] = {"..", "b dir", "Kits", "A.SFZ", "Mid.flac", "z.wav"};
  const DAW_BROWSER_KIND kinds[] = {DAW_BROWSER_UP,    DAW_BROWSER_DIR,
                                    DAW_BROWSER_DIR,   DAW_BROWSER_SFZ,
                                    DAW_BROWSER_AUDIO, DAW_BROWSER_AUDIO};
  int order = b.n == 6;
  for (size_t i = 0; order && i < 6; i++) {
    order = !strcmp(b.e[i].name, want[i]) && b.e[i].kind == kinds[i];
  }
  DAW_TEST_ASSERT(order, "\"..\", folders, then the SFZ and audio files by "
                         "name ignoring case; hidden and other files left out");
  b.cursor = 2;
  DAW_TEST_ASSERT(daw_browser_enter(&b, buf, sizeof buf) == 1 && b.n == 1,
                  "into Kits: only \"..\" there");
  daw_browser_up(&b);
  DAW_TEST_ASSERT(!strcmp(b.path, dir) && b.cursor == 2,
                  "up again: the cursor on Kits, where it came from");
  b.cursor = 5;
  int k = daw_browser_enter(&b, buf, sizeof buf);
  snprintf(p, sizeof p, "%s/z.wav", dir);
  DAW_TEST_ASSERT(k == 0 && !strcmp(buf, p) &&
                      daw_browser_selected(&b, buf, sizeof buf) ==
                          DAW_BROWSER_AUDIO,
                  "Enter on a file: left to the caller, its full path");
  daw_browser_up(&b);
  DAW_TEST_ASSERT(!b.path[0] && b.cursor == places,
                  "up from a place's folder: the places, on that place");
  /* the cursor in view: 3 rows of 6 */
  daw_browser_open(&b, dir, NULL);
  daw_browser_move(&b, 4, 3);
  DAW_TEST_ASSERT(b.cursor == 4 && b.scroll == 2,
                  "down 4 in 3 rows: scrolled 2");
  daw_browser_move(&b, 100, 3);
  DAW_TEST_ASSERT(b.cursor == 5 && b.scroll == 3, "past the end: on the last");
  daw_browser_move(&b, -100, 3);
  DAW_TEST_ASSERT(b.cursor == 0 && b.scroll == 0, "past the top: the first");
  DAW_TEST_ASSERT(!daw_browser_open(&b, "/no/such/dir", NULL) &&
                      !strcmp(b.path, dir),
                  "a folder that won't open: the list stays");
  daw_browser_free(&b);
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
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bass", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *d = daw_chain_add(daw_rack_add_chain(rack, "a"), "daw.disperser");
  const uint32_t idx = (uint32_t)daw_param_index(d->type, "frequency");
  DAW_MACRO_MAP *m = daw_macro_map(p, rack, 0, d, idx);
  m->min = 440.0f; /* A4 .. A5 */
  m->max = 880.0f;
  const uint32_t macro = DAW_RACK_MACRO(0);
  char buf[16];
  DAW_TEST_ASSERT(!daw_ui_macro_note(p, rack, macro, 0.0f, buf, sizeof buf),
                  "a plain macro has no note");
  DAW_TEST_ASSERT(daw_ui_macro_snap(p, rack, macro, 33.3f) == 33.3f,
                  "nor steps");
  rack->macro_notes = 1;
  snprintf(rack->macro_name[0], sizeof rack->macro_name[0], "Key");
  const float step = 127.0f / 12.0f;
  DAW_TEST_ASSERT(fabsf(daw_ui_macro_snap(p, rack, macro, 33.3f) - 3 * step) <
                      1e-3f,
                  "snapped to a semitone");
  char want[8], at[8];
  daw_keys_name(69, want, sizeof want);
  daw_ui_macro_note(p, rack, macro, 0.0f, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, want), "its low end, A (%s, %s)", buf, want);
  daw_keys_name(72, want, sizeof want);
  daw_ui_macro_note(p, rack, macro, 3 * step, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, want), "three semitones up, C (%s)", buf);
  float v = -1.0f;
  snprintf(at, sizeof at, "%s", want);
  DAW_TEST_ASSERT(daw_ui_macro_note_parse(p, rack, macro, at, &v) &&
                      fabsf(v - 3 * step) < 1e-3f,
                  "a note typed");
  DAW_TEST_ASSERT(!daw_ui_macro_note_parse(p, rack, macro, "x", &v),
                  "what isn't one refused");
  DAW_TEST_ASSERT(!strcmp(daw_ui_param_label(rack, macro), "Key"),
                  "its name on its knob");
  DAW_TEST_ASSERT(strcmp(daw_ui_param_label(rack, DAW_RACK_MACRO(1)), "Key"),
                  "the others' as they were");
  daw_project_free(p);
}

/* the Library place: its kinds, a kind's candidates, one's uses, back */
static void test_browser_library(void) {
  DAW_BROWSER b;
  daw_browser_init(&b);
  char buf[4096];
  DAW_LIB_USE uses[] = {{"/m/Song A", "Bass", "3/1", 0, 1, 2},
                        {"/m/Song B", "Bass", "4/2", 0, 2, 1}};
  DAW_LIB_CANDIDATE c[] = {{.kind = DAW_LIB_TRACK, .name = "Lead"},
                           {.kind = DAW_LIB_RACK,
                            .name = "Bass",
                            .type = "FX Rack",
                            .n_projects = 2,
                            .n_variants = 2,
                            .uses = uses,
                            .n_uses = 2}};
  DAW_LIBRARY l = {.c = c, .n = 2};
  daw_browser_add_place(&b, "Library", DAW_BROWSER_LIBRARY);
  DAW_TEST_ASSERT(daw_browser_open(&b, DAW_BROWSER_LIBRARY, NULL) && b.n == 2 &&
                      b.e[1].kind == DAW_BROWSER_NOTE,
                  "nothing scanned: what to do");
  daw_browser_set_library(&b, &l);
  DAW_TEST_ASSERT(b.n == 5, "its kinds and .. (%zu)", b.n);
  b.cursor = 2;
  DAW_TEST_ASSERT(!strcmp(b.e[2].name, "Racks"), "racks second (%s)",
                  b.e[2].name);
  daw_browser_enter(&b, buf, sizeof buf);
  DAW_TEST_ASSERT(b.n == 2 && b.e[1].kind == DAW_BROWSER_CANDIDATE,
                  "a kind's candidates (%zu)", b.n);
  b.cursor = 1;
  int kind = daw_browser_selected(&b, buf, sizeof buf);
  DAW_TEST_ASSERT(kind == DAW_BROWSER_CANDIDATE &&
                      !strcmp(buf, "/m/Song A/project.json:3/1"),
                  "it's where its most common use is (%s)", buf);
  DAW_TEST_ASSERT(daw_browser_candidate(&b) == &c[1], "the candidate");
  DAW_TEST_ASSERT(daw_browser_enter(&b, buf, sizeof buf) == 0,
                  "Enter is the caller's");
  daw_browser_into(&b);
  DAW_TEST_ASSERT(b.n == 3 && b.e[2].kind == DAW_BROWSER_USE, "its uses (%zu)",
                  b.n);
  b.cursor = 2;
  daw_browser_selected(&b, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "/m/Song B/project.json:4/2"), "a use's (%s)",
                  buf);
  DAW_TEST_ASSERT(daw_browser_candidate(&b) == &c[1], "still the candidate");
  daw_browser_up(&b);
  DAW_TEST_ASSERT(b.e[b.cursor].kind == DAW_BROWSER_CANDIDATE &&
                      b.e[b.cursor].index == 1,
                  "back on it");
  daw_browser_up(&b);
  DAW_TEST_ASSERT(!strcmp(b.path, DAW_BROWSER_LIBRARY), "the kinds");
  daw_browser_up(&b);
  DAW_TEST_ASSERT(!b.path[0], "the places");
  daw_browser_free(&b);
}

static void test_browser_project(void) {
  char dir[] = "/tmp/daw-browse-XXXXXX";
  if (!mkdtemp(dir)) {
    return;
  }
  char song[600], err[256], buf[4096], want[4200];
  snprintf(song, sizeof song, "%s/Song", dir);
  DAW_PROJECT *p = daw_project_new(48000);
  daw_track_add(p, "Drums", DAW_TRACK_GROUP, -1);
  daw_track_add(p, "Kick", DAW_TRACK_MIDI, 0);
  DAW_TRACK *bass = daw_track_add(p, "Bass", DAW_TRACK_MIDI, -1);
  daw_chain_add(&bass->chain, "daw.saturator");
  DAW_DEVICE *rack = daw_chain_add(&bass->chain, DAW_EFFECT_RACK);
  daw_rack_add_chain(rack, "Dry");
  daw_chain_add(daw_rack_add_chain(rack, "Wet"), "daw.reverb");
  daw_chain_add(&p->master, "daw.limiter");
  const int saved = daw_project_save(p, song, err, sizeof err);
  daw_project_free(p);
  DAW_BROWSER b;
  daw_browser_init(&b);
  daw_browser_open(&b, dir, NULL);
  DAW_TEST_ASSERT(saved && b.n == 2 && b.e[1].kind == DAW_BROWSER_SONG &&
                      !strcmp(b.e[1].name, "Song"),
                  "a project's folder listed as one (%s)", saved ? "" : err);
  b.cursor = 1;
  DAW_TEST_ASSERT(daw_browser_enter(&b, buf, sizeof buf) == 1 && b.n == 5 &&
                      !strcmp(b.e[1].name, "Drums") && b.e[1].depth == 0 &&
                      !strcmp(b.e[2].name, "Kick") && b.e[2].depth == 1 &&
                      b.e[2].kind == DAW_BROWSER_TRACK &&
                      !strcmp(b.e[4].name, "Master") &&
                      b.e[4].kind == DAW_BROWSER_CHAIN,
                  "Enter: its tracks, Kick inside Drums, the master last");
  b.cursor = 3;
  snprintf(want, sizeof want, "%s" DAW_BROWSER_INSIDE "2", song);
  DAW_TEST_ASSERT(daw_browser_enter(&b, buf, sizeof buf) == 0 &&
                      !strcmp(buf, want),
                  "Enter on a track: the caller's (%s)", buf);
  DAW_TEST_ASSERT(daw_browser_into(&b) && b.n == 3 &&
                      b.e[1].kind == DAW_BROWSER_DEVICE &&
                      b.e[2].kind == DAW_BROWSER_RACK,
                  "right on it: its devices, the rack one");
  b.cursor = 2;
  DAW_TEST_ASSERT(daw_browser_into(&b) && b.n == 3 &&
                      !strcmp(b.e[2].name, "Wet") &&
                      b.e[2].kind == DAW_BROWSER_CHAIN,
                  "right on the rack: its chains");
  b.cursor = 2;
  DAW_TEST_ASSERT(daw_browser_enter(&b, buf, sizeof buf) == 1 && b.n == 2 &&
                      b.e[1].kind == DAW_BROWSER_DEVICE,
                  "Enter on a chain: its devices");
  b.cursor = 1;
  snprintf(want, sizeof want, "%s" DAW_BROWSER_INSIDE "2/1/1/0", song);
  DAW_TEST_ASSERT(daw_browser_enter(&b, buf, sizeof buf) == 0 &&
                      !strcmp(buf, want),
                  "Enter on a device: the caller's, its path (%s)", buf);
  daw_browser_up(&b);
  DAW_TEST_ASSERT(b.n == 3 && b.cursor == 2, "up: the chains, on Wet");
  daw_browser_up(&b);
  daw_browser_up(&b);
  DAW_TEST_ASSERT(b.n == 5 && b.cursor == 3, "up twice: the tracks, on Bass");
  b.cursor = 4;
  daw_browser_into(&b);
  DAW_TEST_ASSERT(b.n == 2 && !strcmp(b.e[1].name, "Limiter"),
                  "into the master: its devices (%s)",
                  b.n == 2 ? b.e[1].name : "");
  daw_browser_up(&b);
  daw_browser_up(&b);
  DAW_TEST_ASSERT(!strcmp(b.path, dir) && b.cursor == 1,
                  "up out of it: its folder, on it");
  daw_browser_free(&b);
  if (daw_test_rm_rf(dir) != 0) {
    printf("left %s\n", dir);
  }
}

/* the effect picker's list, the sidechain's sources in turn, devices in
 * and out of a chain */
static void test_editing(void) {
  const DAW_DEVICE_TYPE *t[DAW_UI_PICK_MAX] = {0};
  int n = daw_ui_effects(t, DAW_UI_PICK_MAX);
  int eq = 0, rack = 0, inst = 0;
  for (int i = 0; i < n; i++) {
    eq |= strcmp(t[i]->id, "daw.eq8") == 0;
    rack |= strcmp(t[i]->id, DAW_EFFECT_RACK) == 0;
    inst |= t[i]->role == DAW_ROLE_INSTRUMENT;
  }
  DAW_TEST_ASSERT(n >= 8 && eq && rack && !inst,
                  "the picker: %d effects, the EQ and the effect rack, no "
                  "instruments",
                  n);
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *a = daw_track_add(p, "a", DAW_TRACK_MIDI, -1);
  DAW_TRACK *b = daw_track_add(p, "b", DAW_TRACK_MIDI, -1);
  DAW_TRACK *c = daw_track_add(p, "c", DAW_TRACK_MIDI, -1);
  uint32_t r = daw_ui_route_next(p, 0, 1);
  DAW_TEST_ASSERT(r == a->id, "from none: the first track");
  r = daw_ui_route_next(p, r, 1);
  DAW_TEST_ASSERT(r == c->id, "then past its own (b) to c");
  DAW_TEST_ASSERT(daw_ui_route_next(p, r, 1) == 0, "then none again");
  daw_track_add(p, "R", DAW_TRACK_RETURN, -1);
  DAW_TEST_ASSERT(daw_ui_route_next(p, c->id, 1) == 0,
                  "a return never: it plays after every send");
  DAW_DEVICE *eq8 = daw_chain_add(&b->chain, "daw.eq8");
  DAW_DEVICE *comp = daw_chain_add(&b->chain, "daw.compressor");
  uint32_t bus = 0;
  DAW_TEST_ASSERT(!daw_ui_route(eq8, NULL) && daw_ui_route(comp, &bus) &&
                      bus == 1,
                  "the EQ has no sidechain, the compressor's on bus 1");
  DAW_DEVICE *gate = daw_chain_insert(&b->chain, 1, "daw.gate");
  size_t at;
  int owner;
  DAW_TEST_ASSERT(b->chain.devices[1] == gate && b->chain.devices[2] == comp &&
                      daw_project_find(p, comp, &at, &owner) == &b->chain &&
                      at == 2 && owner == 1,
                  "inserted between, found again: index 2 on track 1");
  daw_chain_remove(&b->chain, 0);
  DAW_TEST_ASSERT(b->chain.n_devices == 2 && b->chain.devices[0] == gate,
                  "the first one removed: the rest moved up");
  DAW_TEST_ASSERT(daw_project_find(p, comp, &at, &owner) && at == 1,
                  "the compressor found at its new index");
  n = daw_ui_instruments(t, DAW_UI_PICK_MAX);
  DAW_TEST_ASSERT(
      n == 6 && !strcmp(t[0]->id, "daw.synth") && !strcmp(t[1]->id, "daw.fm") &&
          !strcmp(t[2]->id, "daw.granular") &&
          !strcmp(t[3]->id, "daw.external") && !strcmp(t[5]->id, DAW_DRUM_RACK),
      "an empty track's instruments: the synth, FM, the granular, the "
      "External Instrument, the two racks");
  DAW_TEST_ASSERT(!daw_ui_has_instrument(&a->chain) &&
                      !daw_ui_has_instrument(&b->chain),
                  "no devices, effects only: no instrument");
  daw_chain_add(&a->chain, "daw.synth");
  daw_chain_add(&c->chain, DAW_DRUM_RACK);
  DAW_TEST_ASSERT(daw_ui_has_instrument(&a->chain) &&
                      daw_ui_has_instrument(&c->chain),
                  "a synth, a drum rack at the head: one");
  /* d11: the MIDI effects, where one goes */
  n = daw_ui_midi_effects(t, DAW_UI_PICK_MAX);
  int midi = n == 9 && !strcmp(t[8]->id, DAW_MIDI_RACK) &&
             !strcmp(t[7]->id, "daw.midi_out");
  for (int i = 0; i < 8 && midi; i++) {
    midi &= t[i]->role == DAW_ROLE_MIDI;
  }
  DAW_TEST_ASSERT(midi && !strcmp(t[0]->id, "daw.arpeggiator"),
                  "eight MIDI effects, the Arpeggiator first, MIDI Out last, "
                  "then the MIDI Effect Rack");
  daw_chain_insert(&a->chain, 0, "daw.arpeggiator");
  DAW_TEST_ASSERT(daw_ui_has_instrument(&a->chain) &&
                      daw_ui_midi_end(&a->chain) == 1 &&
                      daw_ui_midi_end(&b->chain) == 0,
                  "an Arpeggiator ahead of the synth: still an instrument, "
                  "the next MIDI effect after it");
  DAW_DEVICE *ir = daw_chain_add(&c->chain, DAW_INSTRUMENT_RACK);
  DAW_DEVICE *er = daw_chain_add(&b->chain, DAW_EFFECT_RACK);
  DAW_CHAIN *ic = daw_rack_add_chain(ir, "i"),
            *ec = daw_rack_add_chain(er, "e");
  DAW_TRACK *au = daw_track_add(p, "au", DAW_TRACK_AUDIO, -1);
  DAW_TEST_ASSERT(daw_ui_takes_notes(p, &a->chain) &&
                      daw_ui_takes_notes(p, ic) && !daw_ui_takes_notes(p, ec) &&
                      !daw_ui_takes_notes(p, &au->chain) &&
                      !daw_ui_takes_notes(p, &p->master),
                  "notes into a MIDI track's chain and an instrument rack's; "
                  "not an effect rack's, an audio track's, the master's");
  DAW_DEVICE *mr = daw_chain_insert(&a->chain, 1, DAW_MIDI_RACK);
  DAW_CHAIN *mc = daw_rack_add_chain(mr, "m");
  DAW_TEST_ASSERT(daw_ui_midi_end(&a->chain) == 2 &&
                      daw_ui_has_instrument(&a->chain) &&
                      daw_ui_takes_notes(p, mc) && daw_ui_midi_chain(p, mc) &&
                      !daw_ui_midi_chain(p, ic),
                  "a Note FX Rack after the Arpeggiator: both ahead of "
                  "the synth; its chain takes MIDI effects only");
  daw_project_free(p);
}

/* the macro keys, the tags, a range typed, knobs turned through the
 * mappings (src/ui/mapping.c) */
static void test_mapping(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *lone = daw_chain_add(&t->chain, "daw.synth");
  DAW_DEVICE *rack = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *inner =
      daw_chain_add(daw_rack_add_chain(rack, "a"), DAW_EFFECT_RACK);
  DAW_DEVICE *eq = daw_chain_add(daw_rack_add_chain(inner, "b"), "daw.eq8");
  const uint32_t out = (uint32_t)daw_param_index(eq->type, "output");
  const uint32_t cut = (uint32_t)daw_param_index(lone->type, "cutoff");
  char msg[160];
  DAW_TEST_ASSERT(daw_ui_map_rack(p, eq, out) == inner &&
                      daw_ui_map_rack(p, inner, DAW_RACK_MACRO(0)) == rack &&
                      daw_ui_map_rack(p, inner, DAW_RACK_SELECTOR) == inner &&
                      !daw_ui_map_rack(p, lone, cut),
                  "the macro keys' rack: the innermost around it; a rack's "
                  "macro the next one out; a selector its own; none for a "
                  "lone device");
  DAW_TEST_ASSERT(!daw_ui_macro_key(p, lone, cut, 0, msg, sizeof msg) &&
                      strstr(msg, "group it"),
                  "a lone device: refused, \"%s\"", msg);
  eq->params[out] = 12.0f; /* three quarters of -24..24 */
  int r = daw_ui_macro_key(p, eq, out, 2, msg, sizeof msg);
  int n = 0;
  char name[32];
  DAW_TEST_ASSERT(r == 1 && inner->params[DAW_RACK_MACRO(2)] == 95.25f &&
                      daw_ui_mapping(p, eq, out, &n, name, sizeof name) ==
                          DAW_UI_MAP_MACRO &&
                      n == 3,
                  "3 on the EQ's output: onto the inner rack's Macro 3, "
                  "turned to where the knob is (95.25 of 127); tagged M3");
  char range[64];
  DAW_TEST_ASSERT(daw_ui_range_text(p, eq, out, range, sizeof range) &&
                      !strcmp(range, "-24.0 dB .. 24.0 dB"),
                  "its range as text: \"%s\"", range);
  DAW_TEST_ASSERT(daw_ui_range_set(p, eq, out, " -6 ..") &&
                      daw_ui_range_text(p, eq, out, range, sizeof range) &&
                      !strcmp(range, "-6.0 dB .. 24.0 dB") &&
                      !daw_ui_range_set(p, eq, out, "-6 to 6") &&
                      !daw_ui_range_set(p, lone, cut, "1 .. 2"),
                  "\" -6 ..\" sets the min alone; no \"..\" or no mapping "
                  "refused");
  /* the knobs: the EQ's output is the macro's, the macro moves it */
  static DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0, 0);
  int s_out = -1, s_macro = -1, s_sel = -1, s_cut = -1;
  for (int i = 0; i < lo.n_slots; i++) {
    const DAW_DEVICE *d = lo.panel[lo.slot[i].panel].dev;
    s_out = d == eq && lo.slot[i].param == out ? i : s_out;
    s_macro = d == inner && lo.slot[i].param == DAW_RACK_MACRO(2) ? i : s_macro;
    s_sel = d == inner && lo.slot[i].param == DAW_RACK_SELECTOR ? i : s_sel;
    s_cut = d == lone && lo.slot[i].param == cut ? i : s_cut;
  }
  DAW_TEST_ASSERT(s_out >= 0 && s_macro >= 0 && s_sel >= 0 && s_cut >= 0 &&
                      daw_ui_slot_move(p, &lo, s_out, 0.0f) == -1 &&
                      daw_ui_slot_move(p, &lo, s_macro, 127.0f) == 1 &&
                      eq->params[out] == 24.0f &&
                      daw_ui_slot_move(p, &lo, s_macro, 127.0f) == 0 &&
                      daw_ui_slot_move(p, &lo, s_cut, 500.0f) == 1,
                  "turned: the mapped knob refused, the macro to the top "
                  "takes it to 24 dB (live), the same again nothing, a "
                  "lone knob live");
  daw_ui_macro_key(p, inner, DAW_RACK_SELECTOR, 0, msg, sizeof msg);
  int s_m1 = -1;
  for (int i = 0; i < lo.n_slots; i++) {
    s_m1 = lo.panel[lo.slot[i].panel].dev == inner &&
                   lo.slot[i].param == DAW_RACK_MACRO(0)
               ? i
               : s_m1;
  }
  DAW_TEST_ASSERT(daw_ui_slot_move(p, &lo, s_m1, 100.0f) == 1 &&
                      inner->params[DAW_RACK_SELECTOR] == 100.0f,
                  "a macro on its rack's selector: moved, live (d9a)");
  DAW_TEST_ASSERT(daw_ui_macro_key(p, eq, out, 2, msg, sizeof msg) == 2 &&
                      daw_ui_mapping(p, eq, out, &n, name, sizeof name) ==
                          DAW_UI_MAP_NONE,
                  "3 again: off it (\"%s\")", msg);
  DAW_MIDI_EVENT cc = {0, DAW_MIDI_CC, 0, 74, 1.0f, 0, 0, NULL};
  daw_learn_set(p, lone, cut, &cc, NULL);
  DAW_MIDI_EVENT sel = {0, DAW_MIDI_CC, 0, 75, 0.0f, 0, 0, NULL};
  DAW_TEST_ASSERT(!daw_learn_set(p, inner, DAW_RACK_SELECTOR, &sel, NULL),
                  "the selector's on Macro 1: not learned");
  daw_ui_macro_key(p, inner, DAW_RACK_SELECTOR, 0, msg, sizeof msg);
  daw_learn_set(p, inner, DAW_RACK_SELECTOR, &sel, NULL);
  daw_ui_learned(p, &cc, NULL, NULL);
  const int cutoff = lone->params[cut] == 20000.0f;
  daw_ui_learned(p, &sel, NULL, NULL);
  DAW_TEST_ASSERT(daw_ui_mapping(p, lone, cut, &n, name, sizeof name) ==
                          DAW_UI_MAP_LEARNED &&
                      !strcmp(name, "CC 74") && cutoff &&
                      inner->params[DAW_RACK_SELECTOR] == 0.0f,
                  "learned: tagged \"%s\"; CC 74 moves the cutoff in the "
                  "model, CC 75 the selector",
                  name);
  daw_project_free(p);
}

/* the inputs (d4a): the patch from the tracks, the labels, the picker */
/* m5b: a dump kept as it came; the SysEx folder and a file's name */
static void test_sysex_ui(void) {
  DAW_UI_DUMP d = {0};
  const uint8_t a[] = {0xf0, 0x41, 0xf7}, b[] = {0xf0, 0x7e, 0x01, 0xf7};
  DAW_TEST_ASSERT(daw_ui_dump_add(&d, a, 3) && daw_ui_dump_add(&d, b, 4) &&
                      d.msgs == 2 && d.n == 7 && !memcmp(d.bytes + 3, b, 4),
                  "two messages, one after the other");
  daw_ui_dump_clear(&d);
  DAW_TEST_ASSERT(!d.bytes && !d.msgs, "cleared");
  char dir[256], p1[300], p2[300], p3[300];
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
    FILE *f = fopen(p1, "w");
    if (f) {
      fclose(f);
    }
  }
  static char names[3][DAW_UI_SYSEX_NAME];
  const int n = daw_ui_sysex_files(tmp, names, 3);
  DAW_TEST_ASSERT(n == 3 && !strcmp(names[0], "A.SYX") &&
                      !strcmp(names[1], "b.syx") && !strcmp(names[2], "c.syx"),
                  "the .syx in it, the first three by name, the hidden and "
                  "the text left out (%d: %s %s %s)",
                  n, names[0], names[1], names[2]);
  for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
    snprintf(p1, sizeof p1, "%s/%s", tmp, files[i]);
    unlink(p1);
  }
  rmdir(tmp);
}

/* m3: the MIDI tracks' ports a slot each, who hears the MIDI in and
 * the keyboard, who records, and the header's label */
static void test_midi_in(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *a = daw_track_add(p, "A", DAW_TRACK_MIDI, -1);
  DAW_TRACK *b = daw_track_add(p, "B", DAW_TRACK_MIDI, -1);
  DAW_TRACK *c = daw_track_add(p, "C", DAW_TRACK_MIDI, -1);
  DAW_TRACK *au = daw_track_add(p, "Audio", DAW_TRACK_AUDIO, -1);
  a->midi_in = strdup("TD-3:TD-3 MIDI 1");
  a->midi_channel = 2;
  b->midi_in = strdup(DAW_MIDI_IN_KEYS);
  c->midi_in = strdup("TD-3:TD-3 MIDI 1");
  const char *names[DAW_UI_MIDI_IN_SLOTS];
  size_t n = daw_ui_midi_in_patch(p, names, DAW_UI_MIDI_IN_SLOTS);
  DAW_TEST_ASSERT(n == 1 && !strcmp(names[0], "TD-3:TD-3 MIDI 1") &&
                      a->midi_slot == 1 && c->midi_slot == 1 &&
                      b->midi_slot == 0,
                  "one port two tracks name: one slot, shared; the keyboard "
                  "none");
  DAW_ENGINE_LISTENER l[8];
  n = daw_ui_midi_listen(p, b->id, l, 8);
  DAW_TEST_ASSERT(n == 1 && l[0].track_id == b->id &&
                      l[0].port == DAW_MIDI_PORT_NONE && l[0].play &&
                      daw_ui_hears_keys(p, &l[0]),
                  "nothing armed: the selected track, the keyboard's alone");
  n = daw_ui_midi_listen(p, au->id, l, 8);
  DAW_TEST_ASSERT(n == 0, "an audio track selected: no MIDI track hears");
  a->arm = c->arm = 1;
  c->monitor = DAW_MONITOR_OFF;
  b->monitor = DAW_MONITOR_IN;
  n = daw_ui_midi_listen(p, b->id, l, 8);
  DAW_TEST_ASSERT(n == 3 && l[0].track_id == a->id && l[0].port == 1 &&
                      l[0].channel == 2 && l[0].play &&
                      !daw_ui_hears_keys(p, &l[0]) && l[1].track_id == b->id &&
                      l[2].track_id == c->id && !l[2].play,
                  "the armed ones (Off: recorded only) and the one on In");
  uint32_t ids[8];
  n = daw_ui_midi_rec(p, b->id, ids, 8);
  DAW_TEST_ASSERT(n == 2 && ids[0] == a->id && ids[1] == c->id,
                  "the armed ones record, the one on In doesn't");
  a->arm = c->arm = 0;
  b->monitor = DAW_MONITOR_AUTO;
  au->arm = 1;
  DAW_TEST_ASSERT(daw_ui_midi_rec(p, b->id, ids, 8) == 0 &&
                      daw_ui_midi_listen(p, b->id, l, 8) == 1,
                  "an audio track armed: the selected MIDI track plays, "
                  "not recorded");
  au->arm = 0;
  DAW_TEST_ASSERT(daw_ui_midi_rec(p, a->id, ids, 8) == 1 && ids[0] == a->id,
                  "nothing armed: the selected one records (auto-arm)");
  free(a->midi_in);
  a->midi_in = strdup(DAW_MIDI_IN_OFF);
  a->arm = 1;
  DAW_TEST_ASSERT(daw_ui_midi_listen(p, a->id, l, 8) == 0 &&
                      daw_ui_midi_rec(p, a->id, ids, 8) == 0,
                  "no input: hears nothing, records nothing");
  free(a->midi_in);
  a->midi_in = NULL;
  daw_ui_midi_in_patch(p, names, DAW_UI_MIDI_IN_SLOTS);
  n = daw_ui_midi_listen(p, a->id, l, 8);
  DAW_TEST_ASSERT(n == 1 && l[0].port == DAW_MIDI_PORT_ANY &&
                      daw_ui_hears_keys(p, &l[0]),
                  "All ins: every port and the keyboard");
  const DAW_UI_PORT ports[] = {{"TD-3:TD-3 MIDI 1", "TD-3 MIDI 1"}};
  char label[64];
  daw_ui_midi_in_label(a, ports, 1, label, sizeof label);
  char l2[64], l3[64], l4[64];
  daw_ui_midi_in_label(c, ports, 1, l2, sizeof l2);
  daw_ui_midi_in_label(c, NULL, 0, l3, sizeof l3);
  daw_ui_midi_in_label(b, ports, 1, l4, sizeof l4);
  DAW_TEST_ASSERT(!strcmp(label, "All ins · 2") && !strcmp(l2, "TD-3 MIDI 1") &&
                      !strcmp(l3, "TD-3 MIDI 1 (not here)") &&
                      !strcmp(l4, "Keyboard"),
                  "the labels (%s; %s; %s; %s)", label, l2, l3, l4);
  /* eight more ports: c's TD-3 the first slot, the ninth port none */
  DAW_TRACK *last = NULL;
  for (int k = 0; k < DAW_UI_MIDI_IN_SLOTS; k++) {
    char name[32];
    snprintf(name, sizeof name, "synth %d:in", k);
    last = daw_track_add(p, "X", DAW_TRACK_MIDI, -1);
    last->midi_in = strdup(name);
  }
  DAW_TEST_ASSERT(daw_ui_midi_in_patch(p, names, DAW_UI_MIDI_IN_SLOTS) ==
                          DAW_UI_MIDI_IN_SLOTS &&
                      !last->midi_slot,
                  "a ninth port: no slot");
  daw_ui_midi_in_label(last, ports, 1, label, sizeof label);
  daw_ui_midi_in_label(c, ports, 1, l2, sizeof l2);
  DAW_TEST_ASSERT(!strcmp(label, "in (past 8 ports: unheard)") &&
                      !strcmp(l2, "TD-3 MIDI 1"),
                  "its label says so (%s; %s)", label, l2);
  daw_project_free(p);
}

static void test_inputs(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *a = daw_track_add(p, "A", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *m = daw_track_add(p, "M", DAW_TRACK_MIDI, -1);
  DAW_TRACK *b = daw_track_add(p, "B", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *c = daw_track_add(p, "C", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *n = daw_track_add(p, "N", DAW_TRACK_AUDIO, -1);
  char src_a[] = "iface", src_c[] = "mic";
  a->input = (DAW_INPUT){src_a, 0, 2}; /* 1/2 */
  b->input = (DAW_INPUT){src_a, 1, 1}; /* 2: shares a's */
  c->input = (DAW_INPUT){src_c, 0, 1};
  m->slot[0] = 7;
  DAW_UI_PATCH patch[DAW_UI_INPUT_SLOTS];
  size_t k = daw_ui_patch(p, patch, DAW_UI_INPUT_SLOTS);
  DAW_TEST_ASSERT(k == 3 && !strcmp(patch[0].source, "iface") &&
                      patch[0].channel == 0 && patch[1].channel == 1 &&
                      !strcmp(patch[2].source, "mic"),
                  "three slots: iface 1, iface 2, mic 1 (%zu)", k);
  DAW_TEST_ASSERT(a->slot[0] == 0 && a->slot[1] == 1 && b->slot[0] == 1 &&
                      b->slot[1] == -1 && c->slot[0] == 2 && n->slot[0] == -1 &&
                      m->slot[0] == -1,
                  "a stereo pair, a channel shared, mono, none; a MIDI "
                  "track's cleared");
  k = daw_ui_patch(p, patch, 2);
  DAW_TEST_ASSERT(k == 2 && c->slot[0] == -1,
                  "past the slots: the track gets none");

  char buf[160];
  DAW_UI_SOURCE src[2] = {{"mic", "USB Mic", 1, 0},
                          {"iface", "USB Interface", 4, 1}};
  daw_ui_input_label(&a->input, src, 2, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "1/2 USB Interface"), "\"%s\"", buf);
  daw_ui_input_label(&b->input, src, 1, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "2 (not here)"), "unplugged: \"%s\"", buf);
  daw_ui_input_label(&n->input, src, 2, buf, sizeof buf);
  DAW_TEST_ASSERT(!strcmp(buf, "No input"), "\"%s\"", buf);

  DAW_UI_INPUT_CHOICE ch[16];
  size_t nc = daw_ui_input_choices(src, 2, ch, 16);
  DAW_TEST_ASSERT(nc == 1 + 1 + 2 + 4 && ch[0].source == -1 &&
                      !strcmp(ch[1].label, "USB Mic: 1") &&
                      !strcmp(ch[2].label, "USB Interface: 1/2") &&
                      !strcmp(ch[3].label, "USB Interface: 3/4") &&
                      !strcmp(ch[4].label, "USB Interface: 1"),
                  "none, the mic's one channel, the pairs, then each (%zu)",
                  nc);
  DAW_TEST_ASSERT(daw_ui_input_find(ch, nc, src, &a->input) == 2 &&
                      daw_ui_input_find(ch, nc, src, &b->input) == 5 &&
                      daw_ui_input_find(ch, nc, src, &n->input) == 0,
                  "the tracks' inputs found among them");
  DAW_UI_INPUT_CHOICE d;
  DAW_TEST_ASSERT(daw_ui_input_default(src, 2, &d) && d.source == 1 &&
                      d.channel == 0 && d.channels == 2,
                  "a new track: the default source's 1/2");
  src[1].is_default = 0;
  DAW_TEST_ASSERT(daw_ui_input_default(src, 2, &d) && d.source == 0 &&
                      d.channels == 1,
                  "no default: the first source's (mono: its 1)");
  DAW_TEST_ASSERT(!daw_ui_input_default(src, 0, &d), "no source: none");
  for (size_t i = 0; i < p->n_tracks; i++) {
    p->tracks[i]->input.source = NULL; /* the test's strings */
  }
  daw_project_free(p);
}

/* d5a: the Mixer view's strips, folding, scroll, parts, the held peak */
static void test_mix_view(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *g = daw_track_add(p, "Drums", DAW_TRACK_GROUP, -1);
  daw_track_add(p, "Kick", DAW_TRACK_AUDIO, 0);
  daw_track_add(p, "Snare", DAW_TRACK_AUDIO, 0);
  for (int i = 0; i < 6; i++) {
    daw_track_add(p, "Synth", DAW_TRACK_MIDI, -1);
  }
  DAW_MIX_VIEW v = {0};
  /* 5 strips' room: 4 tracks, the master */
  daw_mix_layout(&v, p, 5 * DAW_MIX_STRIP_W, 20, 0);
  DAW_TEST_ASSERT(v.n_all == 9 && v.n == 5 && v.strip[0].track == 0 &&
                      v.strip[1].track == 1 && v.strip[1].depth == 1 &&
                      v.strip[4].track == -1 &&
                      v.strip[4].col == 4 * DAW_MIX_STRIP_W,
                  "four track strips from the first, the group's inside "
                  "it, the master at the right");
  daw_mix_layout(&v, p, 5 * DAW_MIX_STRIP_W, 20, 8);
  DAW_TEST_ASSERT(v.first == 5 && v.strip[3].track == 8 &&
                      v.strip[3].col == 3 * DAW_MIX_STRIP_W,
                  "the last selected: scrolled so it's the last shown (%d)",
                  v.first);
  daw_mix_layout(&v, p, 5 * DAW_MIX_STRIP_W, 20, 6);
  DAW_TEST_ASSERT(v.first == 5, "one in view: no scroll");
  daw_mix_layout(&v, p, 5 * DAW_MIX_STRIP_W, 20, 2);
  DAW_TEST_ASSERT(v.first == 2, "back to the left: it's the first shown");
  g->folded = 1;
  daw_mix_layout(&v, p, 30 * DAW_MIX_STRIP_W, 20, 0);
  DAW_TEST_ASSERT(v.n_all == 7 && v.first == 0 && v.strip[1].track == 3 &&
                      daw_mix_strip_of(&v, 1) < 0,
                  "folded: its tracks out");
  g->folded = 0;

  daw_mix_layout(&v, p, 30 * DAW_MIX_STRIP_W, 20, 0);
  DAW_TEST_ASSERT(v.name_row == 0 && v.pan_row == 1 && v.pan_text_row == 3 &&
                      v.button_row == 4 && v.fader_row == 5 &&
                      v.fader_h == 13 && v.peak_row == 18 && v.vol_row == 19,
                  "the parts down a strip, the fader the rest");
  const int x1 = v.strip[1].col; /* Kick */
  DAW_MIX_HIT h = daw_mix_hit(&v, p, 0, 0);
  DAW_TEST_ASSERT(h.kind == DAW_MIX_HIT_FOLD && h.track == 0,
                  "a group's name starts with its fold");
  h = daw_mix_hit(&v, p, 4, x1 + DAW_MIX_ARM_COL);
  DAW_MIX_HIT hs = daw_mix_hit(&v, p, 4, x1 + DAW_MIX_SOLO_COL);
  DAW_MIX_HIT hg = daw_mix_hit(&v, p, 4, DAW_MIX_ARM_COL);
  DAW_TEST_ASSERT(h.kind == DAW_MIX_HIT_ARM && h.track == 1 &&
                      hs.kind == DAW_MIX_HIT_SOLO &&
                      hg.kind == DAW_MIX_HIT_STRIP,
                  "arm, solo; a group has no arm");
  h = daw_mix_hit(&v, p, 12, x1 + DAW_MIX_FADER_COL + 1);
  hs = daw_mix_hit(&v, p, 12, x1 + DAW_MIX_METER_COL);
  hg = daw_mix_hit(&v, p, 12, x1 + DAW_MIX_STRIP_W - 1);
  DAW_TEST_ASSERT(h.kind == DAW_MIX_HIT_FADER && hs.kind == DAW_MIX_HIT_METER &&
                      hg.kind == DAW_MIX_HIT_NONE,
                  "the fader, the meters; the separator nothing");
  const int xm = v.strip[v.n - 1].col;
  h = daw_mix_hit(&v, p, 4, xm + DAW_MIX_MUTE_COL);
  hs = daw_mix_hit(&v, p, 18, xm + 2);
  DAW_TEST_ASSERT(h.kind == DAW_MIX_HIT_STRIP && h.track == -1 &&
                      hs.kind == DAW_MIX_HIT_PEAK,
                  "the master: no buttons; its held peak");
  daw_mix_layout(&v, p, 30 * DAW_MIX_STRIP_W, 8, 0);
  DAW_TEST_ASSERT(v.pan_row < 0 && v.button_row == 1 && v.fader_row == 2 &&
                      v.fader_h == 4,
                  "short: no pan, the fader still there");
  /* d9c: the latency's row while there's any, from the fader */
  v.lat_wanted = 1;
  daw_mix_layout(&v, p, 30 * DAW_MIX_STRIP_W, 20, 0);
  h = daw_mix_hit(&v, p, 5, x1 + DAW_MIX_FADER_COL);
  DAW_TEST_ASSERT(v.lat_row == 5 && v.fader_row == 6 && v.fader_h == 12 &&
                      h.kind == DAW_MIX_HIT_STRIP,
                  "the latency under the buttons, the fader a row shorter");
  daw_mix_layout(&v, p, 30 * DAW_MIX_STRIP_W, 8, 0);
  DAW_TEST_ASSERT(v.lat_row == 2 && v.fader_h == 3,
                  "short: the fader keeps three (%d, %d)", v.lat_row,
                  v.fader_h);
  daw_mix_layout(&v, p, 30 * DAW_MIX_STRIP_W, 7, 0);
  DAW_TEST_ASSERT(v.lat_row < 0, "shorter: no latency row");
  v.lat_wanted = 0;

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

  char buf[16], b2[16], b3[16], b4[16];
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
  daw_project_free(p);
}

/* d5b: return strips pinned left of the master's, a send row each,
 * Pre / Post in the arm's place */
static void test_mix_returns(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  for (int i = 0; i < 6; i++) {
    daw_track_add(p, "Synth", DAW_TRACK_MIDI, -1);
  }
  daw_track_add(p, "Verb", DAW_TRACK_RETURN, -1);
  daw_track_add(p, "Delay", DAW_TRACK_RETURN, -1);
  DAW_MIX_VIEW v = {0};
  const int W = 6 * DAW_MIX_STRIP_W;
  daw_mix_layout(&v, p, W, 20, 5);
  DAW_TEST_ASSERT(v.n_all == 6 && v.n == 6 && v.first == 3 &&
                      v.strip[3].track == 6 &&
                      v.strip[3].col == W - 3 * DAW_MIX_STRIP_W &&
                      v.strip[4].track == 7 && v.strip[5].track == -1,
                  "three tracks scrolled to the selected, the returns "
                  "pinned before the master");
  daw_mix_layout(&v, p, W, 20, 7);
  DAW_TEST_ASSERT(v.first == 3, "a return selected: no scroll");
  DAW_TEST_ASSERT(v.send_row == 4 && v.n_sends == 2 && v.button_row == 6 &&
                      v.fader_row == 7 && v.fader_h == 11,
                  "a send row a return under the pan, the buttons after");
  const int xt = v.strip[0].col, xa = v.strip[3].col, xb = v.strip[4].col,
            xm = v.strip[5].col;
  DAW_MIX_HIT h = daw_mix_hit(&v, p, 4, xt + 3);
  DAW_MIX_HIT h2 = daw_mix_hit(&v, p, 5, xt + 3);
  DAW_TEST_ASSERT(h.kind == DAW_MIX_HIT_SEND && h.send == 0 &&
                      h2.kind == DAW_MIX_HIT_SEND && h2.send == 1,
                  "a track's sends: A, B");
  h = daw_mix_hit(&v, p, 4, xa + 3);
  h2 = daw_mix_hit(&v, p, 5, xa + 3);
  DAW_MIX_HIT hb = daw_mix_hit(&v, p, 5, xb + 3);
  DAW_MIX_HIT hm = daw_mix_hit(&v, p, 4, xm + 3);
  DAW_TEST_ASSERT(h.kind == DAW_MIX_HIT_STRIP && h2.kind == DAW_MIX_HIT_SEND &&
                      h2.send == 1 && hb.kind == DAW_MIX_HIT_STRIP &&
                      hm.kind == DAW_MIX_HIT_STRIP,
                  "A's only into B; B's none; the master's none");
  h = daw_mix_hit(&v, p, 6, xa + DAW_MIX_ARM_COL + 2);
  h2 = daw_mix_hit(&v, p, 6, xt + DAW_MIX_ARM_COL + 2);
  DAW_TEST_ASSERT(h.kind == DAW_MIX_HIT_PRE && h2.kind == DAW_MIX_HIT_STRIP,
                  "a return's Pre / Post where a track arms");
  daw_mix_layout(&v, p, W, 12, 0);
  DAW_TEST_ASSERT(v.n_sends == 2 && v.fader_h == 3, "the fader keeps three");
  daw_mix_layout(&v, p, W, 11, 0);
  DAW_TEST_ASSERT(v.n_sends == 1 && v.button_row == 5,
                  "shorter: the sends that fit");
  char a[32], b[32], m[32];
  daw_mix_label(p, 6, a, sizeof a);
  daw_mix_label(p, 0, b, sizeof b);
  daw_mix_label(p, -1, m, sizeof m);
  DAW_TEST_ASSERT(!strcmp(a, "A Verb") && !strcmp(b, "Synth") &&
                      !strcmp(m, "Master"),
                  "labels: %s, %s, %s", a, b, m);
  /* a return's output: the master, then a group; none for a track */
  char o1[64], o2[64], o3[64] = "x";
  const int r1 = daw_mix_out_label(p, 6, o1, sizeof o1);
  DAW_TRACK *g = daw_track_add(p, "Bus", DAW_TRACK_GROUP, -1);
  const int ret = daw_return_track(p, 0);
  p->tracks[ret]->into = g->id;
  const int r2 = daw_mix_out_label(p, ret, o2, sizeof o2);
  const int r3 = daw_mix_out_label(p, 0, o3, sizeof o3);
  DAW_TEST_ASSERT(r1 && !strcmp(o1, "→ Master") && r2 && !strcmp(o2, "→ Bus") &&
                      !r3 && !o3[0],
                  "a return's output: \"%s\", \"%s\"; a track's none", o1, o2);
  daw_project_free(p);
}

/* d5c: the Arrangement's automation -- the lane a track shows, cycling,
 * labels and texts, rows, the point at a column, the edits undone */
static void test_env_lanes(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *g = daw_chain_add(&t->chain, "utrk.gain");
  DAW_ENVELOPE *v = daw_ui_env_shown(t);
  char buf[64], txt[32];
  daw_ui_env_label(p, t, v, buf, sizeof buf);
  daw_ui_env_text(p, t, v, daw_ui_env_value(p, t, v, 0), txt, sizeof txt);
  DAW_TEST_ASSERT(
      v && v->kind == DAW_AUTO_MIXER && v->param == DAW_MIXER_VOLUME &&
          v->shown && !strcmp(buf, "Mixer: volume") && !strcmp(txt, "0.0 dB"),
      "shown first: the volume, at the fader's 0 dB (%s, %s)", buf, txt);
  if (!v) {
    daw_project_free(p);
    return;
  }
  DAW_ENVELOPE *lv = daw_env_get(t, DAW_AUTO_DEVICE, g->id, 0);
  daw_env_insert(lv, 0, 0.5f);
  DAW_ENVELOPE *pan = daw_ui_env_cycle(p, t, 1);
  DAW_ENVELOPE *third = daw_ui_env_cycle(p, t, 1);
  DAW_ENVELOPE *back = daw_ui_env_cycle(p, t, 1);
  DAW_ENVELOPE *prev = daw_ui_env_cycle(p, t, -1);
  daw_ui_env_label(p, t, third, buf, sizeof buf);
  DAW_TEST_ASSERT(pan && pan->param == DAW_MIXER_PAN && third == lv &&
                      back == v && prev == lv && lv->shown && !v->shown &&
                      !strcmp(buf, "Tracker gain: level"),
                  "volume, pan, the gain's level (it has points), round; "
                  "back (%s)",
                  buf);
  DAW_TEST_ASSERT(daw_ui_env_dot(1.0, 2) == 0 && daw_ui_env_dot(0.0, 2) == 7 &&
                      daw_ui_env_dot_value(0, 2) == 1.0 &&
                      daw_ui_env_dot_value(7, 2) == 0.0,
                  "two rows: eight dots, the top 1");
  DAW_HISTORY *h = daw_history_new(p, 100);
  daw_edit_begin(h, "Add", 0);
  int added = daw_ui_env_toggle(h, v, 960, 0.8f);
  daw_edit_end(h);
  daw_edit_begin(h, "Add", 0);
  daw_ui_env_add(h, v, 1920, 0.2f);
  daw_ui_env_add(h, v, 2880, 0.6f);
  daw_edit_end(h);
  DAW_TEST_ASSERT(added == 1 && v->n_points == 3 &&
                      v->points[0].value == 0.8f &&
                      daw_ui_env_point_at(v, 1900, 100) == 1 &&
                      daw_ui_env_point_at(v, 2000, 100) == -1,
                  "a point at the empty lane's knob value, two more; the one "
                  "in a column found");
  daw_edit_begin(h, "Move", 0);
  int at = daw_ui_env_move(h, v, 1, 5000, 1.5f);
  daw_ui_env_curve(h, v, 0, 2.0f);
  daw_edit_end(h);
  DAW_TEST_ASSERT(at == 1 && v->points[1].tick == 2880 &&
                      v->points[1].value == 1.0f && v->points[0].curve == 1.0f,
                  "moved: stopped at its neighbour, clamped; a curve clamped");
  daw_history_undo(h);
  DAW_TEST_ASSERT(v->points[1].tick == 1920 && v->points[1].value == 0.2f &&
                      v->points[0].curve == 0.0f,
                  "undone: as it was");
  /* the handles: a curve's on its line halfway, the way its tension
   * moves it; a double curve's at a quarter; a hold's no way */
  double along = 0.0, hv = 0.0;
  daw_edit_begin(h, "Bend", 0);
  daw_ui_env_curve(h, v, 0, 1.0f); /* 0.8 down to 0.2, late */
  daw_edit_end(h);
  const int got = daw_ui_env_handle(v, 0, &along, &hv);
  DAW_TEST_ASSERT(got && along == 0.5 &&
                      fabs(hv - (0.8 - 0.6 * pow(0.5, 4.0))) < 1e-6 &&
                      daw_ui_env_handle_dir(v, 0) == 1 &&
                      daw_ui_env_handle_dir(v, 1) == -1 &&
                      !daw_ui_env_handle(v, 2, &along, &hv),
                  "a fall bent late: its handle high, up with more tension; "
                  "a rise's down; none after the last (%g)",
                  hv);
  daw_edit_begin(h, "Type", 0);
  daw_ui_env_set_shape(h, v, 0, DAW_AUTO_SCURVE);
  daw_ui_env_set_shape(h, v, 1, DAW_AUTO_HOLD);
  daw_ui_env_set_shape(h, v, 2, DAW_AUTO_PULSE); /* the last: none */
  daw_edit_end(h);
  const int s0 = daw_ui_env_handle(v, 0, &along, &hv);
  DAW_TEST_ASSERT(
      s0 && along == 0.25 && v->points[0].curve == 1.0f &&
          v->points[1].shape == DAW_AUTO_HOLD &&
          v->points[2].shape == DAW_AUTO_CURVE &&
          !daw_ui_env_handle_dir(v, 1) && daw_ui_env_segment(v, 1000) == 0 &&
          daw_ui_env_segment(v, 1920) == 1 &&
          daw_ui_env_segment(v, 2880) == -1 && daw_ui_env_segment(v, 10) == -1,
      "shapes set, the tension kept; the segments found by tick");
  daw_history_undo(h);
  DAW_TEST_ASSERT(v->points[0].shape == DAW_AUTO_CURVE &&
                      v->points[1].shape == DAW_AUTO_CURVE,
                  "the shapes undone");
  daw_history_undo(h);
  daw_edit_begin(h, "Remove", 0);
  int out = daw_ui_env_toggle(h, v, 960, 0.0f);
  daw_edit_end(h);
  daw_history_undo(h);
  daw_history_undo(h);
  DAW_TEST_ASSERT(out == 0 && v->n_points == 1, "a toggle takes one out; two "
                                                "undos leave the first");
  daw_history_free(h);
  daw_project_free(p);
}

/* the lane chooser's list: the mixer's (a send per return), each device's
 * in the chain's order, a rack's insides after it, the lanes elsewhere
 * last; one picked made and shown */
static void test_env_targets(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  DAW_TRACK *o = daw_track_add(p, "Other", DAW_TRACK_MIDI, -1);
  daw_track_add(p, "Verb", DAW_TRACK_RETURN, -1);
  DAW_DEVICE *in = daw_chain_add(&t->chain, "utrk.gain");
  DAW_DEVICE *rack = daw_chain_group(&t->chain, 0);
  DAW_DEVICE *after = daw_chain_add(&t->chain, "utrk.gain");
  DAW_DEVICE *far = daw_chain_add(&o->chain, "utrk.gain");
  if (!in || !rack || !after || !far) {
    DAW_TEST_ASSERT(0, "the devices made");
    daw_project_free(p);
    return;
  }
  DAW_ENVELOPE *lv = daw_env_get(t, DAW_AUTO_DEVICE, in->id, 0);
  DAW_ENVELOPE *el = daw_env_get(t, DAW_AUTO_DEVICE, far->id, 1);
  daw_env_insert(lv, 0, 0.5f);
  daw_env_insert(el, 0, 0.5f);
  DAW_UI_ENV_TARGET g[256];
  const size_t n = daw_ui_env_targets(p, t, g, 256);
  size_t rk = 0, inner = 0, outer = 0, last = n ? n - 1 : 0;
  for (size_t i = 0; i < n; i++) {
    rk += g[i].device == rack->id && g[i].group == 1;
    inner += g[i].device == in->id && g[i].group == 2;
    outer += g[i].device == after->id && g[i].group == 3;
  }
  DAW_TEST_ASSERT(
      n > 3 && g[0].kind == DAW_AUTO_MIXER && g[0].param == DAW_MIXER_VOLUME &&
          g[1].param == DAW_MIXER_PAN && g[2].param == DAW_MIXER_SEND &&
          g[2].group == 0 && g[3].group == 1,
      "the mixer's volume, pan and one send (one return), then "
      "the first device");
  DAW_TEST_ASSERT(rk > 0 && inner == 2 && outer == 2 && g[last].env == el &&
                      g[last].group == 4 && g[last].device == far->id,
                  "the rack, the gain inside it, the one after; the lane on "
                  "the other track's gain last, a group of its own");
  size_t at = 0;
  while (at < n && !(g[at].device == after->id && g[at].param == 1)) {
    at++;
  }
  DAW_ENVELOPE *e = at < n && !g[at].env ? daw_ui_env_pick(t, &g[at]) : NULL;
  DAW_TEST_ASSERT(e && e->shown && !e->n_points && !lv->shown &&
                      daw_ui_env_shown(t) == e &&
                      daw_env_find(t, DAW_AUTO_DEVICE, after->id, 1) == e,
                  "the pan of the gain after the rack picked: its lane made, "
                  "empty, the one shown");
  DAW_TEST_ASSERT(daw_ui_env_targets(p, t, g, 2) == n,
                  "two asked for: the count all the same");
  daw_project_free(p);
}

/* the tempo lane: its range and line, points made, moved, ramped and
 * taken out, each undone whole */
static void test_tempo_lane(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  uint32_t lo, hi;
  daw_ui_tempo_range(p, &lo, &hi);
  DAW_TEST_ASSERT(lo == 110000 && hi == 130000 &&
                      daw_ui_tempo_dot(130000, lo, hi, 3) == 0 &&
                      daw_ui_tempo_dot(110000, lo, hi, 3) == 11 &&
                      daw_ui_tempo_y_bpm(0.5, lo, hi, 0) == 120000 &&
                      daw_ui_tempo_y_bpm(0.26, lo, hi, 1) == 124800,
                  "one point at 120: 110 .. 130 shown, 12 dots");
  DAW_HISTORY *h = daw_history_new(p, 100);
  const int64_t bar = 4 * DAW_PPQN;
  daw_edit_begin(h, "Add", 0);
  int ok = daw_ui_tempo_add(h, p, 4 * bar, 60000);
  ok &= daw_ui_tempo_ramp(h, p, 0, 1);
  daw_edit_end(h);
  daw_ui_tempo_range(p, &lo, &hi);
  DAW_TEST_ASSERT(ok && p->tempo.n > 2 && lo == 54000 && hi == 126000 &&
                      daw_ui_tempo_bpm_at(p, 2 * bar) == 90000 &&
                      daw_ui_tempo_bpm_at(p, 5 * bar) == 60000 &&
                      daw_ui_tempo_point_at(&p->tempo, 4 * bar - 50, 100) ==
                          &p->tempo.segs[p->tempo.n - 1] &&
                      !daw_ui_tempo_point_at(&p->tempo, 2 * bar, 100),
                  "120 ramping to 60 at bar 5: 90 halfway; its steps aren't "
                  "points");
  daw_edit_begin(h, "Move", 0);
  const int64_t at = daw_ui_tempo_move(h, p, 4 * bar, -5, 80000);
  const int64_t first = daw_ui_tempo_move(h, p, 0, bar, 100000);
  daw_edit_end(h);
  DAW_TEST_ASSERT(at == 1 && first == 0 && p->tempo.segs[0].ramp &&
                      daw_ui_tempo_bpm_at(p, 0) == 100000 &&
                      daw_ui_tempo_bpm_at(p, 1) == 80000,
                  "moved: never onto the first point, which stays at 0, its "
                  "ramp kept");
  daw_history_undo(h);
  DAW_TEST_ASSERT(daw_ui_tempo_bpm_at(p, 2 * bar) == 90000 &&
                      daw_tempo_map_next(&p->tempo, p->tempo.segs)->tick ==
                          4 * bar,
                  "undone: the ramp as it was");
  daw_edit_begin(h, "Remove", 0);
  ok = !daw_ui_tempo_remove(h, p, 0) && daw_ui_tempo_remove(h, p, 4 * bar);
  daw_edit_end(h);
  DAW_TEST_ASSERT(ok && p->tempo.n == 1 &&
                      daw_ui_tempo_bpm_at(p, bar) == 120000,
                  "the first point stays; the second goes, the ramp flat");
  daw_history_undo(h);
  daw_history_undo(h);
  DAW_TEST_ASSERT(p->tempo.n == 1 && !p->tempo.segs[0].ramp,
                  "two undos: one point, no ramp");
  daw_history_free(h);
  daw_project_free(p);
}

/* d5c3: a stretch recorded over a lane, back to the old line after it,
 * thinned; one into an empty lane; the playhead back starts another */
static void test_env_record(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  DAW_ENVELOPE *e = daw_env_get(t, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  daw_env_insert(e, 0, 0.2f);
  daw_env_insert(e, 4000, 0.6f);
  DAW_HISTORY *h = daw_history_new(p, 100);
  DAW_UI_ENV_REC r = {0};
  daw_edit_begin(h, "Record", 0);
  int ok = 1;
  for (int k = 0; k <= 10; k++) {
    ok &= daw_ui_env_rec_write(h, &r, e, 1000 + k * 100, 0.9f);
  }
  const int off = e->off;
  daw_ui_env_rec_end(&r);
  daw_edit_end(h);
  /* the old line at 999 (0.2 + 0.4 * 999/4000) and at 2001 */
  DAW_TEST_ASSERT(ok && off && !e->off && e->n_points == 6 &&
                      e->points[1].tick == 999 &&
                      fabsf(e->points[1].value - 0.2999f) < 1e-3f &&
                      e->points[2].tick == 1000 && e->points[3].tick == 2000 &&
                      e->points[4].tick == 2001 &&
                      fabsf(e->points[4].value - 0.4001f) < 1e-3f &&
                      e->points[5].tick == 4000,
                  "a flat stretch: its ends kept, the old line on both sides "
                  "(%zu points)",
                  e->n_points);
  daw_history_undo(h);
  DAW_TEST_ASSERT(e->n_points == 2, "one undo: as it was");
  DAW_ENVELOPE *pan = daw_env_get(t, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN);
  daw_edit_begin(h, "Record", 0);
  daw_ui_env_rec_write(h, &r, pan, 500, 0.1f);
  daw_ui_env_rec_write(h, &r, pan, 600, 0.3f);
  daw_ui_env_rec_write(h, &r, pan, 600, 0.4f);
  daw_ui_env_rec_write(h, &r, pan, 100, 0.8f); /* the loop's start */
  daw_ui_env_rec_end(&r);
  daw_edit_end(h);
  /* the first stretch: 500, 600 (its 600 replaced); the second, back at
   * 100, goes back to the first's line on both sides (99, 101) */
  DAW_TEST_ASSERT(
      pan->n_points == 5 && pan->points[0].tick == 99 &&
          pan->points[1].tick == 100 && pan->points[1].value == 0.8f &&
          pan->points[2].tick == 101 && pan->points[2].value == 0.1f &&
          pan->points[4].tick == 600 && pan->points[4].value == 0.4f,
      "an empty lane: no way back; the same tick replaced; the "
      "playhead back: another stretch, back to the first's line");
  daw_history_free(h);
  daw_project_free(p);
}

/* d13b: a rack's modulators on its panel -- the cell adding one, a
 * modulator in use a column of its view and its kind's knobs, the racks
 * a knob's modulators come from, a route's sweep, its depth typed, one
 * taken out */
static int mod_knobs(const DAW_UI_LAYOUT *lo, const DAW_DEVICE *rack, int k,
                     uint32_t *fields) {
  int n = 0;
  for (int i = 0; i < lo->n_slots; i++) {
    const uint32_t pr = lo->slot[i].param;
    if (lo->panel[lo->slot[i].panel].dev == rack && daw_rack_mod_of(pr) == k) {
      fields[n++] = pr - DAW_RACK_MOD(k, 0);
    }
  }
  return n;
}

static int view_hit(const DAW_UI_LAYOUT *lo, DAW_UI_HIT_KIND kind, int index) {
  for (int v = 0; v < lo->panel[0].n_views; v++) {
    const DAW_UI_HIT h =
        daw_ui_hit(lo, lo->panel[0].views[v].row, lo->panel[0].views[v].col);
    if (h.kind == kind && h.index == index) {
      return 1;
    }
  }
  return 0;
}

static void test_rack_mods(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Bus", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *rack = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *clip = daw_chain_add(daw_rack_add_chain(rack, "c"), "udsp.clip");
  DAW_TRACK *t2 = daw_track_add(p, "Other", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *out = daw_chain_add(&t2->chain, "udsp.clip");
  static DAW_UI_LAYOUT lo;
  uint32_t f[DAW_MOD_FIELDS];
  rack->show_knobs = 1;
  daw_ui_layout(&lo, &t->chain, 2, NULL, NULL, 0, 0);
  DAW_TEST_ASSERT(view_hit(&lo, DAW_UI_HIT_MOD_ADD, 0) &&
                      mod_knobs(&lo, rack, 0, f) == 0 &&
                      lo.panel[0].n_groups == 2,
                  "no modulator: the cell adding the first, no knobs, the "
                  "macros and the output (dry / wet, gain) the groups");
  DAW_TEST_ASSERT(daw_ui_rack_mod_add(rack, 0, DAW_MOD_LFO) &&
                      !daw_ui_rack_mod_add(rack, 0, DAW_MOD_LFO),
                  "an LFO added (again: nothing to do)");
  daw_ui_layout(&lo, &t->chain, 2, NULL, NULL, 0, 0);
  int n = mod_knobs(&lo, rack, 0, f);
  DAW_TEST_ASSERT(view_hit(&lo, DAW_UI_HIT_MODULATOR, 0) &&
                      view_hit(&lo, DAW_UI_HIT_MOD_ADD, 1) && n == 6 &&
                      f[0] == DAW_MOD_SHAPE && f[1] == DAW_MOD_RATE &&
                      f[2] == DAW_MOD_SYNC && f[3] == DAW_MOD_PHASE &&
                      f[4] == DAW_MOD_UNIPOLAR && f[5] == DAW_MOD_RETRIG &&
                      lo.panel[0].n_groups == 3,
                  "an LFO: its view, shape rate sync phase unipolar retrig "
                  "in a group of its own; the next one's cell after it");
  rack->params[DAW_RACK_MOD(0, DAW_MOD_SYNC)] = 1.0f;
  daw_ui_rack_mod_add(rack, 0, DAW_MOD_RANDOM);
  daw_ui_layout(&lo, &t->chain, 2, NULL, NULL, 0, 0);
  n = mod_knobs(&lo, rack, 0, f);
  char name[32];
  DAW_TEST_ASSERT(
      n == 5 && f[0] == DAW_MOD_SYNC && f[1] == DAW_MOD_DIV &&
          f[2] == DAW_MOD_SMOOTH && f[3] == DAW_MOD_UNIPOLAR &&
          f[4] == DAW_MOD_RETRIG &&
          !strcmp(daw_ui_rack_mod_name(rack, 0, name, sizeof name), "Random 1"),
      "made random, synced (its fields kept): sync, the "
      "division, smooth, unipolar, retrig; \"Random 1\"");
  daw_ui_rack_mod_add(rack, 0, DAW_MOD_ENV);
  daw_ui_layout(&lo, &t->chain, 2, NULL, NULL, 0, 0);
  n = mod_knobs(&lo, rack, 0, f);
  DAW_TEST_ASSERT(
      n == 7 && f[0] == DAW_MOD_ATTACK && f[1] == DAW_MOD_A_SLOPE &&
          f[2] == DAW_MOD_DECAY && f[3] == DAW_MOD_D_SLOPE &&
          f[4] == DAW_MOD_SUSTAIN && f[5] == DAW_MOD_RELEASE &&
          f[6] == DAW_MOD_R_SLOPE &&
          !strcmp(daw_ui_rack_mod_name(rack, 0, name, sizeof name), "Env 1"),
      "an envelope: attack, decay, sustain, release, a slope "
      "after each segment; \"Env 1\"");
  daw_ui_rack_mod_add(rack, 0, DAW_MOD_RANDOM);
  /* who can move what */
  DAW_DEVICE *racks[4];
  DAW_TEST_ASSERT(
      daw_ui_mod_racks(p, clip, 0, racks, 4) == 1 && racks[0] == rack &&
          daw_ui_mod_racks(p, rack, DAW_RACK_MACRO(2), racks, 4) == 1 &&
          daw_ui_mod_racks(p, out, 0, racks, 4) == 0,
      "the racks reaching a knob: its rack; the rack's own macro "
      "its own; none outside");
  DAW_TEST_ASSERT(
      daw_ui_mod_reaches(p, rack, clip, 0) &&
          daw_ui_mod_reaches(p, rack, rack, DAW_RACK_MACRO(0)) &&
          !daw_ui_mod_reaches(p, rack, out, 0) &&
          !daw_ui_mod_reaches(p, rack, rack, DAW_RACK_MOD(1, DAW_MOD_KIND)),
      "a knob inside, the rack's macro; not outside, not a kind");
  /* a route, its sweep */
  const double norm =
      daw_param_to_norm(&clip->type->params[0], clip->params[0]);
  double lo_n = 0, hi_n = 0;
  DAW_TEST_ASSERT(!daw_ui_mod_sweep(p, clip, 0, norm, &lo_n, &hi_n) &&
                      daw_ui_mod_route(p, rack, 0, clip, 0, 0.25f) == 1 &&
                      daw_ui_mod_route(p, rack, 0, clip, 0, 0.25f) == 2 &&
                      !daw_ui_mod_route(p, rack, 0, out, 0, 0.25f),
                  "routed (again: its depth); not outside");
  daw_ui_mod_sweep(p, clip, 0, norm, &lo_n, &hi_n);
  const int bi =
      fabs(lo_n - (norm - 0.25)) < 1e-9 && fabs(hi_n - (norm + 0.25)) < 1e-9;
  rack->params[DAW_RACK_MOD(0, DAW_MOD_UNIPOLAR)] = 1.0f;
  daw_ui_mod_sweep(p, clip, 0, norm, &lo_n, &hi_n);
  const int uni = lo_n == norm && fabs(hi_n - (norm + 0.25)) < 1e-9;
  DAW_TEST_ASSERT(bi && uni, "its sweep: a quarter either way, unipolar up");
  float d = 0;
  DAW_TEST_ASSERT(daw_ui_depth_parse("+25 %", &d) && d == 0.25f &&
                      daw_ui_depth_parse("-40%", &d) && d == -0.4f &&
                      daw_ui_depth_parse("250", &d) && d == 1.0f &&
                      !daw_ui_depth_parse("deep", &d) &&
                      !daw_ui_depth_parse("10 dB", &d),
                  "depths typed: +25 %%, -40%%, 250 (clamped); not words");
  float y[16];
  daw_ui_rack_mod_add(rack, 1, DAW_MOD_LFO);
  rack->params[DAW_RACK_MOD(1, DAW_MOD_SHAPE)] = 2; /* saw up */
  daw_ui_rack_mod_shape(rack, 1, y, 16);
  /* alt+drag's route: the one picked last, else the first */
  DAW_DEVICE *by = NULL;
  daw_ui_mod_route(p, rack, 1, clip, 0, -0.5f);
  const DAW_MOD_ROUTE *first = daw_ui_mod_route_on(p, clip, 0, 0, -1, &by);
  const DAW_MOD_ROUTE *picked =
      daw_ui_mod_route_on(p, clip, 0, rack->id, 1, &by);
  const DAW_MOD_ROUTE *gone = daw_ui_mod_route_on(p, clip, 0, rack->id, 3, &by);
  DAW_TEST_ASSERT(first && first->mod == 0 && picked && picked->mod == 1 &&
                      by == rack && gone == first &&
                      !daw_ui_mod_route_on(p, clip, 1, 0, -1, &by),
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
                      !daw_ui_mod_sweep(p, clip, 0, norm, &lo_n, &hi_n) &&
                      daw_ui_rack_mod_free(rack) == 0,
                  "taken out: its routes gone, its slot the next free one");
  daw_project_free(p);
}

/* a search: the files under a folder by the words of a query */
static void test_browser_search(void) {
  char tmp[] = "/tmp/daw-search-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }
  char p[256];
  snprintf(p, sizeof p, "%s/Kicks", tmp);
  daw_os_mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/Song", tmp);
  daw_os_mkdir(p, 0755);
  static const char *const files[] = {"Kicks/Deep Kick 01.wav",
                                      "Kicks/snare.wav",
                                      "kick.flac",
                                      "notes.txt",
                                      "Song/project.json",
                                      "Song/inside kick.wav",
                                      ".hid kick.wav"};
  for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
    snprintf(p, sizeof p, "%s/%s", tmp, files[i]);
    FILE *f = fopen(p, "w");
    if (f) {
      fputs("{}", f);
      fclose(f);
    }
  }
  DAW_BROWSER b;
  daw_browser_init(&b);
  DAW_TEST_ASSERT(daw_browser_open(&b, tmp, NULL), "opened");
  DAW_TEST_ASSERT(daw_browser_search_begin(&b), "a folder can be searched");
  daw_browser_search(&b, "kick");
  const char *const roots[] = {tmp};
  DAW_BROWSER_INDEX *x = daw_browser_index(roots, 1, NULL);
  DAW_TEST_ASSERT(x && x->n == 3, "audio only, no hidden, no project: %zu",
                  x ? x->n : 0);
  daw_browser_search_index(&b, x);
  DAW_TEST_ASSERT(b.n == 3,
                  "the query typed meanwhile applied, folders match too: %zu",
                  b.n);
  daw_browser_search(&b, "KICK deep");
  DAW_TEST_ASSERT(b.n == 1 && !strcmp(b.e[0].name, "Kicks/Deep Kick 01.wav"),
                  "every word, any case, from the folder");
  char path[4096];
  DAW_TEST_ASSERT(daw_browser_selected(&b, path, sizeof path) ==
                          DAW_BROWSER_AUDIO &&
                      strstr(path, "/Kicks/Deep Kick 01.wav") && path[0] == '/',
                  "selected as a whole path");
  daw_browser_search(&b, "");
  DAW_TEST_ASSERT(b.n == 3, "no words: all of it");
  daw_browser_search_end(&b);
  DAW_TEST_ASSERT(!b.searching && !b.index && !strcmp(b.e[0].name, ".."),
                  "the folder's list back");
  daw_browser_free(&b);
}

/* the device picker (ui/picker.h): every built-in the picker offers in
 * a category of its own (none in Other), A-Z, ours before the plugins;
 * folds, a search, a VST3's category from its subcategories */
static void test_picker(void) {
  const DAW_DEVICE_TYPE *t[DAW_UI_PICK_MAX] = {0};
  int n = daw_ui_effects(t, DAW_UI_PICK_MAX);
  n += daw_ui_midi_effects(t + n, DAW_UI_PICK_MAX - n);
  n += daw_ui_instruments(t + n, DAW_UI_PICK_MAX - n);
  int other = 0;
  for (int i = 0; i < n; i++) {
    if (daw_pick_cat_of(t[i]) == DAW_PICK_OTHER) {
      printf("  %s: no category\n", t[i]->id);
      other++;
    }
  }
  DAW_TEST_ASSERT(n > 40 && !other, "every built-in has a category");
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
  DAW_PICKER pk;
  memset(&pk, 0, sizeof pk);
  for (int i = 0; i < n; i++) {
    daw_picker_add(&pk, t[i], NULL, daw_pick_cat_of(t[i]), 0);
  }
  daw_picker_add(&pk, &PLUG_B, "Vendor Z", DAW_PICK_DYNAMICS, 0);
  daw_picker_add(&pk, &PLUG_A, "Vendor A", DAW_PICK_DYNAMICS, 0);
  DAW_TEST_ASSERT(daw_picker_done(&pk, NULL), "the picker made");
  int sorted = 1;
  for (size_t i = 1; i < pk.n; i++) {
    const DAW_PICK_ENTRY *a = &pk.e[i - 1], *b = &pk.e[i];
    sorted &=
        a->cat < b->cat ||
        (a->cat == b->cat && (!a->vendor > !b->vendor ||
                              (!a->vendor == !b->vendor &&
                               strcasecmp(a->type->name, b->type->name) <= 0)));
    sorted &= a->cat <= b->cat;
  }
  DAW_TEST_ASSERT(sorted, "by category, ours first, A-Z ignoring case");
  int heads = 0;
  for (size_t r = 0; r < pk.n_rows; r++) {
    heads += pk.rows[r].kind == DAW_PICK_ROW_HEAD;
  }
  DAW_TEST_ASSERT(heads == (int)pk.n_rows && heads >= 10 && pk.sel == 0 &&
                      !daw_picker_current(&pk),
                  "all folded: the categories only, the cursor on the first");

  /* Dynamics unfolded: ours, a separator, the two plugins A-Z */
  daw_picker_fold(&pk, DAW_PICK_DYNAMICS, 1);
  const DAW_PICK_ROW *h = &pk.rows[pk.sel];
  DAW_TEST_ASSERT(h->kind == DAW_PICK_ROW_HEAD && h->cat == DAW_PICK_DYNAMICS &&
                      h->entry >= 10,
                  "unfolded: the cursor on its heading, its count");
  size_t sep = 0;
  for (size_t r = (size_t)pk.sel + 1;
       r < pk.n_rows && pk.rows[r].kind != DAW_PICK_ROW_HEAD; r++) {
    sep = pk.rows[r].kind == DAW_PICK_ROW_SEP ? r : sep;
  }
  DAW_TEST_ASSERT(sep && pk.e[pk.rows[sep + 1].entry].type == &PLUG_A &&
                      pk.e[pk.rows[sep + 2].entry].type == &PLUG_B &&
                      pk.e[pk.rows[sep - 1].entry].vendor == NULL,
                  "ours, then the plugins past a separator, A-Z");
  daw_picker_move(&pk, 1);
  const DAW_PICK_ENTRY *first = daw_picker_current(&pk);
  DAW_TEST_ASSERT(first && first->cat == DAW_PICK_DYNAMICS && !first->vendor,
                  "down: its first entry");
  pk.sel = (int)sep - 1;
  daw_picker_move(&pk, 1);
  DAW_TEST_ASSERT(pk.sel == (int)sep + 1, "the separator skipped");

  /* a search: under its categories, open; words in either order, the
   * vendor's too; the cursor on the first match */
  for (const char *c = "comp vendor"; *c; c++) {
    daw_picker_type(&pk, *c);
  }
  int items = 0;
  for (size_t r = 0; r < pk.n_rows; r++) {
    items += pk.rows[r].kind == DAW_PICK_ROW_ITEM;
  }
  DAW_TEST_ASSERT(items == 2 && daw_picker_current(&pk) &&
                      daw_picker_current(&pk)->type == &PLUG_A,
                  "a search: the two plugins, the cursor on the first");
  pk.search[0] = '\0';
  for (const char *c = "REVERB"; *c; c++) {
    daw_picker_type(&pk, *c);
  }
  DAW_TEST_ASSERT(daw_picker_current(&pk) &&
                      !strcmp(daw_picker_current(&pk)->type->id, "daw.reverb"),
                  "ignoring case, Space's category shown open");
  while (daw_picker_erase(&pk)) {
  }
  DAW_TEST_ASSERT(daw_picker_current(&pk) == NULL &&
                      pk.rows[pk.sel].cat == DAW_PICK_SPACE,
                  "the search gone: its category's heading (folded)");
  pk.search[0] = '\0';
  daw_picker_type(&pk, 'x');
  daw_picker_type(&pk, 'q');
  daw_picker_type(&pk, 'z');
  DAW_TEST_ASSERT(pk.n_rows == 0 && !daw_picker_current(&pk),
                  "nothing matches: no rows");
  daw_picker_move(&pk, 1);
  daw_picker_free(&pk);
}

/* the header bar (winframe.c): a 120-cell row, the buttons in its first 9
 * cells, the menus at [21, 55) */
static void test_winframe(void) {
  DAW_UI_FRAME f;
  daw_ui_frame_layout(&f, 120, 21, 55, 20, 0);
  DAW_TEST_ASSERT(f.title_col == 56 && f.title_w == 20 && f.meter_w == 0,
                  "the title centred, pushed right of the menus: %d+%d",
                  f.title_col, f.title_w);
  DAW_TEST_ASSERT(daw_ui_frame_hit(&f, 0) == DAW_UI_FRAME_CLOSE &&
                      daw_ui_frame_hit(&f, 2) == DAW_UI_FRAME_CLOSE &&
                      daw_ui_frame_hit(&f, 3) == DAW_UI_FRAME_MIN &&
                      daw_ui_frame_hit(&f, 6) == DAW_UI_FRAME_MAX &&
                      daw_ui_frame_hit(&f, 8) == DAW_UI_FRAME_MAX,
                  "close, minimize, maximize at the left: three cells each");
  DAW_TEST_ASSERT(daw_ui_frame_button_col(&f, DAW_UI_FRAME_CLOSE) == 0 &&
                      daw_ui_frame_button_col(&f, DAW_UI_FRAME_MIN) == 3 &&
                      daw_ui_frame_button_col(&f, DAW_UI_FRAME_MAX) == 6,
                  "the buttons' columns");
  DAW_TEST_ASSERT(daw_ui_frame_hit(&f, 9) == DAW_UI_FRAME_CAPTION &&
                      daw_ui_frame_hit(&f, 12) == DAW_UI_FRAME_CAPTION &&
                      daw_ui_frame_hit(&f, 21) == DAW_UI_FRAME_NONE &&
                      daw_ui_frame_hit(&f, 54) == DAW_UI_FRAME_NONE &&
                      daw_ui_frame_hit(&f, 55) == DAW_UI_FRAME_CAPTION &&
                      daw_ui_frame_hit(&f, 119) == DAW_UI_FRAME_CAPTION &&
                      daw_ui_frame_hit(&f, 120) == DAW_UI_FRAME_NONE &&
                      daw_ui_frame_hit(&f, -1) == DAW_UI_FRAME_NONE,
                  "the gap, the app's name and the rest move the window; the "
                  "menus don't");
  /* a long title: pushed right of the menus, cut at the row's end */
  daw_ui_frame_layout(&f, 120, 21, 55, 100, 0);
  DAW_TEST_ASSERT(f.title_col == 56 && f.title_w == 63,
                  "a long title from the menus' gap to the end: %d+%d",
                  f.title_col, f.title_w);
  daw_ui_frame_layout(&f, 59, 21, 55, 20, 0);
  DAW_TEST_ASSERT(f.title_w == 0, "no room: no title (%d)", f.title_w);
  /* the load meter: a cell before the row's end, the title left of it */
  daw_ui_frame_layout(&f, 120, 21, 55, 30, 9);
  DAW_TEST_ASSERT(f.meter_col == 110 && f.meter_w == 9 && f.title_col == 56 &&
                      f.title_w == 30 &&
                      daw_ui_frame_hit(&f, 112) == DAW_UI_FRAME_CAPTION,
                  "the meter at %d+%d, the title at %d+%d, the meter moves "
                  "the window",
                  f.meter_col, f.meter_w, f.title_col, f.title_w);
  daw_ui_frame_layout(&f, 120, 21, 55, 60, 9);
  DAW_TEST_ASSERT(f.title_col == 56 && f.title_w == 53,
                  "a long title cut before the meter: %d+%d", f.title_col,
                  f.title_w);
  daw_ui_frame_layout(&f, 160, 21, 55, 40, 9);
  DAW_TEST_ASSERT(f.title_col == 60 && f.meter_col == 150,
                  "room enough: the title centred on the window: %d",
                  f.title_col);
  daw_ui_frame_layout(&f, 71, 21, 55, 20, 9);
  DAW_TEST_ASSERT(f.meter_w == 9 && f.title_col == 56 && f.title_w == 4,
                  "the meter while a title's least fits: %d, %d+%d", f.meter_w,
                  f.title_col, f.title_w);
  daw_ui_frame_layout(&f, 70, 21, 55, 20, 9);
  DAW_TEST_ASSERT(f.meter_w == 0 && f.meter_col == 70 && f.title_w == 13,
                  "no room for both: the title, no meter (%d, %d)", f.meter_w,
                  f.title_w);
}

/* kitty's theme for our own window (io/kitty.c): 18 "#rrggbb" lines */
static void test_kitty_palette(void) {
  char out[18 * 8 + 1];
  for (int i = 0; i < 18; i++) {
    snprintf(out + i * 8, 9, "#%06x\n", i == 17 ? 0x161616 : i * 0x010101);
  }
  uint32_t pal[DAW_KITTY_COLOURS] = {0};
  DAW_TEST_ASSERT(daw_kitty_palette_parse(out, 18 * 8, pal) &&
                      pal[DAW_KITTY_BG] == 0x161616 && pal[5] == 0x050505,
                  "the background and an indexed colour: %06x %06x",
                  pal[DAW_KITTY_BG], pal[5]);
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
  char t[8] = "";
  daw_ui_text_type(t, sizeof t, 'C');
  daw_ui_text_type(t, sizeof t, 0xe9);
  daw_ui_text_type(t, sizeof t, 0x20ac);
  DAW_TEST_ASSERT(!strcmp(t, "C\xc3\xa9\xe2\x82\xac"), "typed in UTF-8");
  DAW_TEST_ASSERT(!daw_ui_text_type(t, sizeof t, 0x1f3b5) &&
                      !daw_ui_text_type(t, sizeof t, '\n') &&
                      !strcmp(t, "C\xc3\xa9\xe2\x82\xac"),
                  "past the buffer and a line feed: refused");
  daw_ui_text_back(t);
  DAW_TEST_ASSERT(!strcmp(t, "C\xc3\xa9"), "backspace: the whole euro sign");
  daw_ui_text_back(t);
  daw_ui_text_back(t);
  daw_ui_text_back(t);
  DAW_TEST_ASSERT(!t[0], "back to nothing, and past it");
  DAW_TEST_ASSERT(!strcmp(daw_ui_info_label(DAW_INFO_URL), "URL") &&
                      !daw_ui_info_label(DAW_INFO_FIELDS)[0],
                  "the labels");
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_HISTORY *h = daw_history_new(p, 16);
  daw_edit_begin(h, "Project info", 0);
  DAW_TEST_ASSERT(daw_ui_info_set(h, p, DAW_INFO_ARTIST, "  neuro.SYS "),
                  "set");
  daw_edit_end(h);
  daw_edit_begin(h, "Project info", 0);
  const int again = daw_ui_info_set(h, p, DAW_INFO_ARTIST, "neuro.SYS");
  DAW_TEST_ASSERT(!again && !daw_edit_end(h) && daw_history_undos(h) == 1 &&
                      !strcmp(p->info[DAW_INFO_ARTIST], "neuro.SYS"),
                  "trimmed; the same again: no step");
  daw_edit_begin(h, "Project info", 0);
  daw_ui_info_set(h, p, DAW_INFO_ARTIST, " ");
  daw_edit_end(h);
  DAW_TEST_ASSERT(!p->info[DAW_INFO_ARTIST], "blank: unset");
  daw_history_undo(h);
  DAW_TEST_ASSERT(p->info[DAW_INFO_ARTIST] &&
                      !strcmp(p->info[DAW_INFO_ARTIST], "neuro.SYS"),
                  "undone: back");
  daw_history_undo(h);
  DAW_TEST_ASSERT(!p->info[DAW_INFO_ARTIST], "undone again: none");
  daw_history_redo(h);
  DAW_TEST_ASSERT(p->info[DAW_INFO_ARTIST] &&
                      !strcmp(p->info[DAW_INFO_ARTIST], "neuro.SYS"),
                  "redone");
  daw_history_free(h);
  daw_project_free(p);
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
