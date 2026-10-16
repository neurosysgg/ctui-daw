/* the screen's logic without a screen (src/ui/keys.c, layout.c): the
 * computer keyboard's notes, where a chain's panels and knobs go, what a
 * click hits, knob drags and steps */

#include <string.h>

#include "daw_test.h"
#include "engine/model.h"
#include "engine/synth.h"
#include "ui/keys.h"
#include "ui/layout.h"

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
  daw_ui_layout(&lo, &t->chain, 1, NULL, NULL, 0);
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
  daw_ui_layout(&lo, &t->chain, 2, NULL, NULL, 0);
  DAW_TEST_ASSERT(lo.panel[1].h == 2 + 2 * DAW_UI_SLOT_H &&
                      lo.panel[1].w == 2 + 2 * DAW_UI_SLOT_W &&
                      lo.slot[voice->n_params + 1].row == 1 + DAW_UI_SLOT_H,
                  "two knob rows: the SVF's three in two columns, down first");
  daw_ui_layout(&lo, &t->chain, 1, NULL, NULL, 0);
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
  daw_ui_layout(&lo, &r->chain, 1, shown_second, NULL, 0);
  const DAW_UI_PANEL *rp = &lo.panel[0];
  DAW_TEST_ASSERT(lo.n_panels == 4 && rp->shown == b && rp->chain == 1 &&
                      lo.panel[1].dev == b->devices[0] &&
                      lo.panel[2].dev == b->devices[1] &&
                      lo.panel[3].dev == r->chain.devices[1],
                  "the rack, the shown chain's two, then the delay after");
  DAW_TEST_ASSERT(lo.panel[1].row == 1 && lo.panel[1].col == rp->own_w + 1 &&
                      lo.panel[1].depth == 1 &&
                      lo.panel[2].col + lo.panel[2].w + 1 == rp->w &&
                      rp->h == lo.panel[2].h + 2 &&
                      lo.panel[3].col == rp->w + 1,
                  "inside its frame, the delay past it");
  DAW_TEST_ASSERT(lo.slot[0].panel == 0 && lo.slot[0].col == 1 + DAW_UI_LIST_W,
                  "the selector's knob beside the chain list");
  h = daw_ui_hit(&lo, 2, 3);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_CHAIN && h.panel == 0 && h.index == 1,
                  "the list's second row: Saw");
  h = daw_ui_hit(&lo, 1, DAW_UI_LIST_W - 3);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_MUTE && h.index == 0, "Sine's M");
  h = daw_ui_hit(&lo, 1, DAW_UI_LIST_W - 1);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_SOLO && h.index == 0, "Sine's S");
  h = daw_ui_hit(&lo, 1, lo.panel[2].col + 1);
  DAW_TEST_ASSERT(h.kind == DAW_UI_HIT_POWER && h.panel == 2,
                  "the inner SVF's on/off, not the rack's");
  daw_project_free(p);
}

static void test_mixer(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "udsp.svf");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 2, NULL, NULL, 1);
  const DAW_UI_PANEL *m = &lo.panel[1];
  DAW_TEST_ASSERT(lo.n_panels == 2 && !m->dev && m->mixer == &t->chain.mixer &&
                      m->col == lo.panel[0].w + 1 && lo.w == m->col + m->w,
                  "the mixer after the devices");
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

/* a device naming its groups (the synth): each from a column of its own,
 * the matrix's slots a column each at three rows, the knobs' short
 * names */
static void test_groups(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.synth");
  DAW_UI_LAYOUT lo;
  daw_ui_layout(&lo, &t->chain, 3, NULL, NULL, 0);
  const DAW_UI_PANEL *pn = &lo.panel[0];
  const DAW_DEVICE_TYPE *ty = d->type;
  int ok = pn->n_groups == (int)ty->n_groups, cols = 0;
  for (int g = 0; ok && g < pn->n_groups; g++) {
    ok &= pn->groups[g].group == (uint32_t)g &&
          pn->groups[g].col == 1 + cols * DAW_UI_SLOT_W &&
          pn->groups[g].w % DAW_UI_SLOT_W == 0;
    cols += pn->groups[g].w / DAW_UI_SLOT_W;
  }
  /* 2 4 2 5 5 4 5 5 12 5 knobs: 1+2+1+2+2+2+2+2+4+2 columns of three */
  DAW_TEST_ASSERT(ok && cols == 20 && pn->w == 2 + 20 * DAW_UI_SLOT_W,
                  "ten groups, each from its own column (%d columns)", cols);
  int src = -1;
  for (int i = 0; i < lo.n_slots; i++) {
    src = lo.slot[i].param == SYN_MOD2_SRC ? i : src;
  }
  DAW_TEST_ASSERT(src >= 0 && lo.slot[src + 1].col == lo.slot[src].col &&
                      lo.slot[src + 2].col == lo.slot[src].col &&
                      lo.slot[src + 2].row ==
                          lo.slot[src].row + 2 * DAW_UI_SLOT_H &&
                      lo.slot[src + 3].col == lo.slot[src].col + DAW_UI_SLOT_W,
                  "a matrix slot down a column: source, target, amount");
  DAW_TEST_ASSERT(lo.n_slots == SYN_PARAMS - 3,
                  "the MIDI controllers' parameters hidden");
  DAW_TEST_ASSERT(!strcmp(daw_ui_label(&ty->params[SYN_ENV2_A]), "attack") &&
                      !strcmp(daw_ui_label(&ty->params[SYN_CUTOFF]), "cutoff"),
                  "knobs show the short names");
  daw_project_free(p);
}

int main(void) {
  test_keys();
  test_layout();
  test_groups();
  test_mixer();
  test_knob_moves();
  return daw_test_summary();
}
