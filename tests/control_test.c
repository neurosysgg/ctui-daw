/* Macros and MIDI learn (d2g, control.h): a mapping's sweep, a rack's
 * macros moving the model through nested racks, the plan doing the same
 * on the realtime side (under rt_guard) to the same values, learned CCs
 * (7-bit, 14-bit pairs) and notes, the engine giving a learned
 * controller to its mapping alone, grouping and pruning. */

#include <math.h>
#include <string.h>

#include "daw_test.h"
#include "engine/control.h"
#include "engine/engine.h"
#include "engine/plan/plan.h"
#include "rt_guard.h"

#define RATE 48000

static DAW_MIDI_EVENT ev(DAW_MIDI_KIND kind, uint8_t ch, uint8_t d1, float v) {
  return (DAW_MIDI_EVENT){0, (uint8_t)kind, ch, d1, v, 0, 0, NULL};
}

static int near(double a, double b) { return fabs(a - b) < 1e-3 * fabs(b); }

/* a track holding an instrument rack: a synth in its one chain, and an
 * inner effect rack with an EQ after it */
typedef struct {
  DAW_PROJECT *p;
  DAW_TRACK *t;
  DAW_DEVICE *rack, *synth, *inner, *eq;
  uint32_t cutoff, res, gain;
} RIG;

static RIG rig(void) {
  RIG r = {0};
  r.p = daw_project_new(RATE);
  r.t = daw_track_add(r.p, "t", DAW_TRACK_MIDI, -1);
  r.rack = daw_chain_add(&r.t->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *c = daw_rack_add_chain(r.rack, "one");
  r.synth = daw_chain_add(c, "daw.synth");
  r.inner = daw_chain_add(c, DAW_EFFECT_RACK);
  r.eq = daw_chain_add(daw_rack_add_chain(r.inner, "eq"), "daw.eq8");
  r.cutoff = (uint32_t)daw_param_index(r.synth->type, "cutoff");
  r.res = (uint32_t)daw_param_index(r.synth->type, "res");
  r.gain = (uint32_t)daw_param_index(r.eq->type, "output");
  return r;
}

static void test_value(void) {
  const DAW_DEVICE_TYPE *t = daw_device_type("daw.synth");
  const DAW_PARAM_INFO *cut = &t->params[daw_param_index(t, "cutoff")];
  const DAW_PARAM_INFO *res = &t->params[daw_param_index(t, "res")];
  DAW_TEST_ASSERT(daw_map_value(cut, 100.0f, 10000.0f, 0.0) == 100.0f &&
                      daw_map_value(cut, 100.0f, 10000.0f, 1.0) == 10000.0f &&
                      near(daw_map_value(cut, 100.0f, 10000.0f, 0.5), 1000.0),
                  "a log target sweeps geometrically: 100 Hz .. 10 kHz is 1 "
                  "kHz half way");
  DAW_TEST_ASSERT(
      near(daw_map_value(res, 0.2f, 0.6f, 0.25), 0.3) &&
          near(daw_map_value(res, 0.6f, 0.2f, 0.25), 0.5) &&
          daw_map_value(res, 0.2f, 0.6f, 7.0) ==
              daw_map_value(res, 0.2f, 0.6f, 1.0),
      "a linear one in a line; min > max inverts; the travel clamped");
}

static float got_cut, got_gain;
static int moves;

static void moved(void *user, DAW_DEVICE *d, uint32_t index, float v) {
  const RIG *r = user;
  moves++;
  if (d == r->synth && index == r->cutoff) {
    got_cut = v;
  } else if (d == r->eq && index == r->gain) {
    got_gain = v;
  }
}

static void test_macros_model(void) {
  RIG r = rig();
  DAW_MACRO_MAP *m = daw_macro_map(r.p, r.rack, 0, r.synth, r.cutoff);
  DAW_TEST_ASSERT(m && m->min == 20.0f && m->max == 20000.0f,
                  "a macro onto the synth's cutoff, its whole range");
  if (m) {
    m->min = 200.0f;
    m->max = 2000.0f;
  }
  /* macro 2 of the outer rack onto macro 1 of the inner, that one onto
   * the EQ's output gain */
  DAW_TEST_ASSERT(daw_macro_map(r.p, r.rack, 1, r.inner, DAW_RACK_MACRO(0)) &&
                      daw_macro_map(r.p, r.inner, 0, r.eq, r.gain),
                  "a macro onto an inner rack's macro, that one onto the EQ");
  DAW_TEST_ASSERT(!daw_macro_map(r.p, r.inner, 0, r.synth, r.cutoff) &&
                      !daw_macro_map(r.p, r.rack, 9, r.synth, r.res),
                  "refused: a device outside the rack, a macro past 8");
  moves = 0;
  daw_control_move(r.p, r.rack, DAW_RACK_MACRO(0), 63.5f, moved, &r);
  DAW_TEST_ASSERT(moves == 2 && near(got_cut, sqrt(200.0 * 2000.0)) &&
                      r.synth->params[r.cutoff] == got_cut &&
                      r.rack->params[DAW_RACK_MACRO(0)] == 63.5f,
                  "macro 1 half way: the macro and the cutoff (632 Hz) moved "
                  "in the model, both told");
  moves = 0;
  daw_control_move(r.p, r.rack, DAW_RACK_MACRO(1), 127.0f, moved, &r);
  const DAW_PARAM_INFO *g = &r.eq->type->params[r.gain];
  DAW_TEST_ASSERT(moves == 3 && got_gain == g->max &&
                      r.inner->params[DAW_RACK_MACRO(0)] == 127.0f,
                  "macro 2 at the top: the inner macro, then the EQ at its "
                  "most (three moves)");
  /* the cutoff onto macro 3 instead: one macro a parameter */
  daw_macro_map(r.p, r.rack, 2, r.synth, r.cutoff);
  DAW_DEVICE *in;
  DAW_MACRO_MAP *now = daw_macro_of(r.p, r.synth->id, r.cutoff, &in);
  DAW_TEST_ASSERT(now && now->macro == 2 && in == r.rack && r.rack->n_maps == 2,
                  "mapped again: macro 3's now, macro 1's gone");
  /* the selector, the rack's own */
  DAW_TEST_ASSERT(daw_macro_map(r.p, r.rack, 3, r.rack, DAW_RACK_SELECTOR) &&
                      !daw_macro_map(r.p, r.rack, 3, r.rack, DAW_RACK_MACRO(1)),
                  "a macro onto its own rack's selector, not onto a macro");
  daw_control_move(r.p, r.rack, DAW_RACK_MACRO(3), 127.0f, NULL, NULL);
  DAW_TEST_ASSERT(r.rack->params[DAW_RACK_SELECTOR] == 127.0f,
                  "which it moves");
  daw_project_free(r.p);
}

/* the realtime side's values against the model's after the same move */
static void test_macros_plan(void) {
  RIG r = rig();
  DAW_MACRO_MAP *m = daw_macro_map(r.p, r.rack, 0, r.synth, r.cutoff);
  m->min = 5000.0f;
  m->max = 50.0f; /* inverted */
  daw_macro_map(r.p, r.rack, 1, r.inner, DAW_RACK_MACRO(0));
  daw_macro_map(r.p, r.inner, 0, r.eq, r.gain);
  char err[128];
  DAW_PLAN *pl = daw_plan_build(r.p, NULL, err, sizeof err);
  daw_rt_guarded = 1;
  int ok = daw_plan_param(pl, r.rack->id, DAW_RACK_MACRO(0), 30.0f) &&
           daw_plan_param(pl, r.rack->id, DAW_RACK_MACRO(1), 100.0f);
  daw_rt_guarded = 0;
  daw_control_move(r.p, r.rack, DAW_RACK_MACRO(0), 30.0f, NULL, NULL);
  daw_control_move(r.p, r.rack, DAW_RACK_MACRO(1), 100.0f, NULL, NULL);
  float cut, gain, inner;
  DAW_TEST_ASSERT(
      ok && daw_plan_value(pl, r.synth->id, r.cutoff, &cut) &&
          daw_plan_value(pl, r.eq->id, r.gain, &gain) &&
          daw_plan_value(pl, r.inner->id, DAW_RACK_MACRO(0), &inner) &&
          cut == r.synth->params[r.cutoff] && gain == r.eq->params[r.gain] &&
          inner == r.inner->params[DAW_RACK_MACRO(0)],
      "the plan's fan-out gives what the model's does, to the "
      "bit: the cutoff, the inner macro, the EQ");
  DAW_TEST_ASSERT(daw_rt_violations == 0, "the fan-out allocates nothing");
  daw_plan_free(pl);
  daw_project_free(r.p);
}

static void test_learn(void) {
  RIG r = rig();
  DAW_MIDI_EVENT cc1 = ev(DAW_MIDI_CC, 0, 1, 0.5f);
  DAW_MIDI_EVENT cc33 = ev(DAW_MIDI_CC, 0, 33, 0.0f);
  int pair;
  DAW_LEARN *l = daw_learn_set(r.p, r.synth, r.res, &cc1, &pair);
  DAW_TEST_ASSERT(l && l->kind == DAW_LEARN_CC && !pair && l->number == 1,
                  "CC 1 learned onto the resonance");
  l = daw_learn_set(r.p, r.synth, r.res, &cc33, &pair);
  char name[32];
  daw_learn_name(l, name, sizeof name);
  DAW_TEST_ASSERT(l && l->kind == DAW_LEARN_CC14 && pair && r.p->n_learn == 1 &&
                      !strcmp(name, "CC 1/33"),
                  "CC 33 right after: a 14-bit pair, \"%s\"", name);
  const DAW_PARAM_INFO *pi = &r.synth->type->params[r.res];
  DAW_MIDI_EVENT msb = ev(DAW_MIDI_CC, 0, 1, 64 / 127.0f);
  DAW_MIDI_EVENT lsb = ev(DAW_MIDI_CC, 0, 33, 1 / 127.0f);
  DAW_TEST_ASSERT(
      daw_learn_apply(r.p, &msb, NULL, NULL) &&
          daw_learn_apply(r.p, &lsb, NULL, NULL) &&
          near(r.synth->params[r.res],
               daw_map_value(pi, pi->min, pi->max, (64 * 128 + 1) / 16383.0)),
      "MSB 64 then LSB 1: 8193 of 16383 of the travel");
  DAW_MIDI_EVENT other = ev(DAW_MIDI_CC, 1, 1, 0.0f);
  DAW_TEST_ASSERT(!daw_learn_apply(r.p, &other, NULL, NULL),
                  "the same CC on another channel isn't it");
  /* a note toggling the synth's cutoff between two values */
  DAW_MIDI_EVENT on = ev(DAW_MIDI_NOTE_ON, 0, 36, 1.0f);
  DAW_MIDI_EVENT off = ev(DAW_MIDI_NOTE_OFF, 0, 36, 0.0f);
  l = daw_learn_set(r.p, r.synth, r.cutoff, &on, NULL);
  l->min = 300.0f;
  l->max = 3000.0f;
  daw_learn_name(l, name, sizeof name);
  daw_learn_apply(r.p, &on, NULL, NULL);
  const float a = r.synth->params[r.cutoff];
  daw_learn_apply(r.p, &off, NULL, NULL);
  const float b = r.synth->params[r.cutoff];
  daw_learn_apply(r.p, &on, NULL, NULL);
  DAW_TEST_ASSERT(!strcmp(name, "Note C1") && a == 300.0f && b == a &&
                      r.synth->params[r.cutoff] == 3000.0f,
                  "%s toggles it: from 2 kHz to the far end (300 Hz), the off "
                  "nothing, then 3 kHz",
                  name);
  /* a macro's parameter can't be learned; mapping one drops its learn */
  daw_macro_map(r.p, r.rack, 0, r.synth, r.cutoff);
  DAW_TEST_ASSERT(!daw_learn_of(r.p, r.synth->id, r.cutoff) &&
                      !daw_learn_set(r.p, r.synth, r.cutoff, &on, NULL),
                  "a macro mapped onto it drops its learn, and refuses one");
  DAW_MIDI_EVENT sus = ev(DAW_MIDI_CC, 0, 123, 0.0f);
  DAW_TEST_ASSERT(!daw_learn_set(r.p, r.synth, r.res, &sus, NULL) &&
                      !daw_learn_set(r.p, r.synth, r.res, &off, NULL),
                  "channel mode messages and note offs aren't learned");
  daw_project_free(r.p);
}

static void test_learn_plan(void) {
  RIG r = rig();
  DAW_MIDI_EVENT cc = ev(DAW_MIDI_CC, 0, 74, 0.25f);
  DAW_MIDI_EVENT on = ev(DAW_MIDI_NOTE_ON, 0, 40, 1.0f);
  daw_learn_set(r.p, r.synth, r.res, &cc, NULL);
  daw_learn_set(r.p, r.rack, DAW_RACK_MACRO(1), &on, NULL);
  daw_macro_map(r.p, r.rack, 1, r.inner, DAW_RACK_MACRO(0));
  daw_macro_map(r.p, r.inner, 0, r.eq, r.gain);
  char err[128];
  DAW_PLAN *pl = daw_plan_build(r.p, NULL, err, sizeof err);
  DAW_MIDI_EVENT none = ev(DAW_MIDI_CC, 0, 75, 0.25f);
  daw_rt_guarded = 1;
  int took = daw_plan_learn(pl, &cc) && daw_plan_learn(pl, &on) &&
             !daw_plan_learn(pl, &none);
  daw_rt_guarded = 0;
  daw_learn_apply(r.p, &cc, NULL, NULL);
  daw_learn_apply(r.p, &on, NULL, NULL);
  float res, gain;
  DAW_TEST_ASSERT(took && daw_plan_value(pl, r.synth->id, r.res, &res) &&
                      daw_plan_value(pl, r.eq->id, r.gain, &gain) &&
                      res == r.synth->params[r.res] &&
                      gain == r.eq->params[r.gain] &&
                      gain == r.eq->type->params[r.gain].max,
                  "the plan's learned CC and note (a macro, fanned out) give "
                  "the model's values; CC 75 isn't theirs");
  DAW_TEST_ASSERT(daw_rt_violations == 0, "allocating nothing");
  daw_plan_free(pl);
  daw_project_free(r.p);
}

/* the engine: a learned CC 1 moves the cutoff and not the synth's mod
 * wheel -- the same bits as the cutoff set by a command */
static void test_engine(void) {
  static float x[4096 * 2], y[4096 * 2], z[4096 * 2];
  float *out[3] = {x, y, z};
  for (int k = 0; k < 3; k++) {
    RIG r = rig();
    /* the wheel matters: the matrix's second slot (its source) at full */
    daw_device_set(r.synth, "mod2 amount", 1.0f);
    DAW_MIDI_EVENT cc = ev(DAW_MIDI_CC, 0, 1, 1.0f);
    if (k == 0) {
      daw_learn_set(r.p, r.synth, r.cutoff, &cc, NULL);
    }
    char err[128];
    DAW_ENGINE *e = daw_engine_new(RATE);
    daw_engine_install(e, r.p, err, sizeof err);
    daw_engine_midi_track(e, r.t->id);
    daw_engine_note(e, r.t->id, (DAW_NOTE_EVENT){1, 48, 1.0f, 0});
    daw_rt_guarded = 1;
    daw_engine_process(e, out[k], 512);
    daw_rt_guarded = 0;
    if (k != 1) {
      daw_rt_guarded = 1;
      daw_engine_midi(e, &cc, 1);
      daw_rt_guarded = 0;
    } else {
      daw_engine_param(e, r.synth->id, r.cutoff, 20000.0f);
    }
    daw_rt_guarded = 1;
    daw_engine_process(e, out[k] + 512 * 2, 4096 - 512);
    daw_rt_guarded = 0;
    daw_engine_free(e);
    daw_project_free(r.p);
  }
  DAW_TEST_ASSERT(!memcmp(x, y, sizeof x),
                  "a learned CC 1: the cutoff opened, as by a command, the "
                  "mod wheel untouched (the same bits)");
  DAW_TEST_ASSERT(memcmp(y, z, sizeof y),
                  "(unlearned, CC 1 is the wheel: another sound)");
  DAW_TEST_ASSERT(daw_rt_violations == 0, "under rt_guard");
}

static void test_group_and_prune(void) {
  RIG r = rig();
  DAW_DEVICE *sat = daw_chain_add(&r.t->chain, "daw.saturator");
  const uint32_t id = sat->id;
  DAW_DEVICE *g = daw_chain_group(&r.t->chain, 1);
  DAW_TEST_ASSERT(g && r.t->chain.devices[1] == g &&
                      !strcmp(g->type->id, DAW_EFFECT_RACK) &&
                      g->n_chains == 1 && g->chains[0]->devices[0] == sat &&
                      sat->id == id &&
                      !strcmp(g->chains[0]->name, "Saturation"),
                  "an effect grouped: an effect rack in its place, it inside "
                  "with its id, the chain named after it");
  DAW_DEVICE *g2 = daw_chain_group(&r.t->chain, 0);
  DAW_TEST_ASSERT(g2 && !strcmp(g2->type->id, DAW_INSTRUMENT_RACK) &&
                      g2->chains[0]->devices[0] == r.rack,
                  "an instrument rack grouped: in an instrument rack");
  DAW_MIDI_EVENT cc = ev(DAW_MIDI_CC, 0, 7, 0.0f);
  daw_macro_map(r.p, r.rack, 0, r.synth, r.cutoff);
  daw_learn_set(r.p, r.synth, r.res, &cc, NULL);
  daw_learn_set(r.p, sat, 0, &cc, NULL);
  daw_chain_remove(r.rack->chains[0], 0); /* the synth */
  daw_project_prune(r.p);
  DAW_TEST_ASSERT(r.rack->n_maps == 0 && r.p->n_learn == 1 &&
                      r.p->learn[0].device == id,
                  "the synth removed, pruned: its macro mapping and learn "
                  "gone, the saturator's kept");
  daw_project_free(r.p);
}

int main(void) {
  test_value();
  test_macros_model();
  test_macros_plan();
  test_learn();
  test_learn_plan();
  test_engine();
  test_group_and_prune();
  return daw_test_summary();
}
