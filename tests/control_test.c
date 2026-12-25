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

static DAW_MIDI_EVENT ev(DAW_MIDI_KIND kind, uint8_t ch, uint8_t data1,
                         float value) {
  return (DAW_MIDI_EVENT){0, (uint8_t)kind, ch, data1, value, 0, 0, NULL};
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
  RIG rig = {0};
  rig.p = daw_project_new(RATE);
  rig.t = daw_track_add(rig.p, "t", DAW_TRACK_MIDI, -1);
  rig.rack = daw_chain_add(&rig.t->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *the_chain = daw_rack_add_chain(rig.rack, "one");

  rig.synth = daw_chain_add(the_chain, "daw.synth");
  rig.inner = daw_chain_add(the_chain, DAW_EFFECT_RACK);
  rig.eq = daw_chain_add(daw_rack_add_chain(rig.inner, "eq"), "daw.eq8");
  rig.cutoff = (uint32_t)daw_param_index(rig.synth->type, "cutoff");
  rig.res = (uint32_t)daw_param_index(rig.synth->type, "res");
  rig.gain = (uint32_t)daw_param_index(rig.eq->type, "output");

  return rig;
}

static void test_value(void) {
  const DAW_DEVICE_TYPE *type = daw_device_type("daw.synth");
  const DAW_PARAM_INFO *cut = &type->params[daw_param_index(type, "cutoff")];
  const DAW_PARAM_INFO *res = &type->params[daw_param_index(type, "res")];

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

static void moved(void *user, DAW_DEVICE *device, uint32_t index, float value) {
  const RIG *rig = user;
  moves++;

  if (device == rig->synth && index == rig->cutoff) {
    got_cut = value;
  }

  else if (device == rig->eq && index == rig->gain) {
    got_gain = value;
  }
}

static void test_macros_model(void) {
  RIG the_rig = rig();
  DAW_MACRO_MAP *mapped =
      daw_macro_map(the_rig.p, the_rig.rack, 0, the_rig.synth, the_rig.cutoff);

  DAW_TEST_ASSERT(mapped && mapped->min == 20.0f && mapped->max == 20000.0f,
                  "a macro onto the synth's cutoff, its whole range");
  if (mapped) {
    mapped->min = 200.0f;
    mapped->max = 2000.0f;
  }

  /* macro 2 of the outer rack onto macro 1 of the inner, that one onto
   * the EQ's output gain */
  DAW_TEST_ASSERT(
      daw_macro_map(the_rig.p, the_rig.rack, 1, the_rig.inner,
                    DAW_RACK_MACRO(0)) &&
          daw_macro_map(the_rig.p, the_rig.inner, 0, the_rig.eq, the_rig.gain),
      "a macro onto an inner rack's macro, that one onto the EQ");
  DAW_TEST_ASSERT(!daw_macro_map(the_rig.p, the_rig.inner, 0, the_rig.synth,
                                 the_rig.cutoff) &&
                      !daw_macro_map(the_rig.p, the_rig.rack, 9, the_rig.synth,
                                     the_rig.res),
                  "refused: a device outside the rack, a macro past 8");
  moves = 0;
  daw_control_move(the_rig.p, the_rig.rack, DAW_RACK_MACRO(0), 63.5f, moved,
                   &the_rig);
  DAW_TEST_ASSERT(moves == 2 && near(got_cut, sqrt(200.0 * 2000.0)) &&
                      the_rig.synth->params[the_rig.cutoff] == got_cut &&
                      the_rig.rack->params[DAW_RACK_MACRO(0)] == 63.5f,
                  "macro 1 half way: the macro and the cutoff (632 Hz) moved "
                  "in the model, both told");
  moves = 0;
  daw_control_move(the_rig.p, the_rig.rack, DAW_RACK_MACRO(1), 127.0f, moved,
                   &the_rig);
  const DAW_PARAM_INFO *info = &the_rig.eq->type->params[the_rig.gain];

  DAW_TEST_ASSERT(moves == 3 && got_gain == info->max &&
                      the_rig.inner->params[DAW_RACK_MACRO(0)] == 127.0f,
                  "macro 2 at the top: the inner macro, then the EQ at its "
                  "most (three moves)");
  /* the cutoff onto macro 3 instead: one macro a parameter */
  daw_macro_map(the_rig.p, the_rig.rack, 2, the_rig.synth, the_rig.cutoff);
  DAW_DEVICE *in;
  DAW_MACRO_MAP *now =
      daw_macro_of(the_rig.p, the_rig.synth->id, the_rig.cutoff, &in);

  DAW_TEST_ASSERT(now && now->macro == 2 && in == the_rig.rack &&
                      the_rig.rack->n_maps == 2,
                  "mapped again: macro 3's now, macro 1's gone");
  /* the selector, the rack's own */
  DAW_TEST_ASSERT(daw_macro_map(the_rig.p, the_rig.rack, 3, the_rig.rack,
                                DAW_RACK_SELECTOR) &&
                      !daw_macro_map(the_rig.p, the_rig.rack, 3, the_rig.rack,
                                     DAW_RACK_MACRO(1)),
                  "a macro onto its own rack's selector, not onto a macro");
  daw_control_move(the_rig.p, the_rig.rack, DAW_RACK_MACRO(3), 127.0f, NULL,
                   NULL);
  DAW_TEST_ASSERT(the_rig.rack->params[DAW_RACK_SELECTOR] == 127.0f,
                  "which it moves");
  daw_project_free(the_rig.p);
}

/* the realtime side's values against the model's after the same move */
static void test_macros_plan(void) {
  RIG the_rig = rig();
  DAW_MACRO_MAP *mapped =
      daw_macro_map(the_rig.p, the_rig.rack, 0, the_rig.synth, the_rig.cutoff);

  mapped->min = 5000.0f;
  mapped->max = 50.0f; /* inverted */
  daw_macro_map(the_rig.p, the_rig.rack, 1, the_rig.inner, DAW_RACK_MACRO(0));
  daw_macro_map(the_rig.p, the_rig.inner, 0, the_rig.eq, the_rig.gain);
  char err[128];
  DAW_PLAN *plan = daw_plan_build(the_rig.p, NULL, err, sizeof err);
  daw_rt_guarded = 1;
  int ok = daw_plan_param(plan, the_rig.rack->id, DAW_RACK_MACRO(0), 30.0f) &&
           daw_plan_param(plan, the_rig.rack->id, DAW_RACK_MACRO(1), 100.0f);

  daw_rt_guarded = 0;
  daw_control_move(the_rig.p, the_rig.rack, DAW_RACK_MACRO(0), 30.0f, NULL,
                   NULL);
  daw_control_move(the_rig.p, the_rig.rack, DAW_RACK_MACRO(1), 100.0f, NULL,
                   NULL);
  float cut;
  float gain;
  float inner;
  DAW_TEST_ASSERT(
      ok && daw_plan_value(plan, the_rig.synth->id, the_rig.cutoff, &cut) &&
          daw_plan_value(plan, the_rig.eq->id, the_rig.gain, &gain) &&
          daw_plan_value(plan, the_rig.inner->id, DAW_RACK_MACRO(0), &inner) &&
          cut == the_rig.synth->params[the_rig.cutoff] &&
          gain == the_rig.eq->params[the_rig.gain] &&
          inner == the_rig.inner->params[DAW_RACK_MACRO(0)],
      "the plan's fan-out gives what the model's does, to the "
      "bit: the cutoff, the inner macro, the EQ");
  DAW_TEST_ASSERT(daw_rt_violations == 0, "the fan-out allocates nothing");
  daw_plan_free(plan);
  daw_project_free(the_rig.p);
}

static void test_learn(void) {
  RIG the_rig = rig();
  DAW_MIDI_EVENT cc1 = ev(DAW_MIDI_CC, 0, 1, 0.5f);
  DAW_MIDI_EVENT cc33 = ev(DAW_MIDI_CC, 0, 33, 0.0f);
  int pair;
  DAW_LEARN *learn =
      daw_learn_set(the_rig.p, the_rig.synth, the_rig.res, &cc1, &pair);

  DAW_TEST_ASSERT(learn && learn->kind == DAW_LEARN_CC && !pair &&
                      learn->number == 1,
                  "CC 1 learned onto the resonance");
  learn = daw_learn_set(the_rig.p, the_rig.synth, the_rig.res, &cc33, &pair);
  char name[32];

  daw_learn_name(learn, name, sizeof name);
  DAW_TEST_ASSERT(learn && learn->kind == DAW_LEARN_CC14 && pair &&
                      the_rig.p->n_learn == 1 && !strcmp(name, "CC 1/33"),
                  "CC 33 right after: a 14-bit pair, \"%s\"", name);
  const DAW_PARAM_INFO *info = &the_rig.synth->type->params[the_rig.res];
  DAW_MIDI_EVENT msb = ev(DAW_MIDI_CC, 0, 1, 64 / 127.0f);
  DAW_MIDI_EVENT lsb = ev(DAW_MIDI_CC, 0, 33, 1 / 127.0f);
  DAW_TEST_ASSERT(daw_learn_apply(the_rig.p, &msb, NULL, NULL) &&
                      daw_learn_apply(the_rig.p, &lsb, NULL, NULL) &&
                      near(the_rig.synth->params[the_rig.res],
                           daw_map_value(info, info->min, info->max,
                                         (64 * 128 + 1) / 16383.0)),
                  "MSB 64 then LSB 1: 8193 of 16383 of the travel");
  DAW_MIDI_EVENT other = ev(DAW_MIDI_CC, 1, 1, 0.0f);
  DAW_TEST_ASSERT(!daw_learn_apply(the_rig.p, &other, NULL, NULL),
                  "the same CC on another channel isn't it");
  /* a note toggling the synth's cutoff between two values */
  DAW_MIDI_EVENT on = ev(DAW_MIDI_NOTE_ON, 0, 36, 1.0f);
  DAW_MIDI_EVENT off = ev(DAW_MIDI_NOTE_OFF, 0, 36, 0.0f);

  learn = daw_learn_set(the_rig.p, the_rig.synth, the_rig.cutoff, &on, NULL);
  learn->min = 300.0f;
  learn->max = 3000.0f;
  daw_learn_name(learn, name, sizeof name);
  daw_learn_apply(the_rig.p, &on, NULL, NULL);
  const float a = the_rig.synth->params[the_rig.cutoff];
  daw_learn_apply(the_rig.p, &off, NULL, NULL);
  const float b = the_rig.synth->params[the_rig.cutoff];

  daw_learn_apply(the_rig.p, &on, NULL, NULL);
  DAW_TEST_ASSERT(!strcmp(name, "Note C1") && a == 300.0f && b == a &&
                      the_rig.synth->params[the_rig.cutoff] == 3000.0f,
                  "%s toggles it: from 2 kHz to the far end (300 Hz), the off "
                  "nothing, then 3 kHz",
                  name);
  /* a macro's parameter can't be learned; mapping one drops its learn */
  daw_macro_map(the_rig.p, the_rig.rack, 0, the_rig.synth, the_rig.cutoff);
  DAW_TEST_ASSERT(
      !daw_learn_of(the_rig.p, the_rig.synth->id, the_rig.cutoff) &&
          !daw_learn_set(the_rig.p, the_rig.synth, the_rig.cutoff, &on, NULL),
      "a macro mapped onto it drops its learn, and refuses one");
  DAW_MIDI_EVENT sus = ev(DAW_MIDI_CC, 0, 123, 0.0f);

  DAW_TEST_ASSERT(
      !daw_learn_set(the_rig.p, the_rig.synth, the_rig.res, &sus, NULL) &&
          !daw_learn_set(the_rig.p, the_rig.synth, the_rig.res, &off, NULL),
      "channel mode messages and note offs aren't learned");
  daw_project_free(the_rig.p);
}

static void test_learn_plan(void) {
  RIG the_rig = rig();
  DAW_MIDI_EVENT cc = ev(DAW_MIDI_CC, 0, 74, 0.25f);
  DAW_MIDI_EVENT on = ev(DAW_MIDI_NOTE_ON, 0, 40, 1.0f);

  daw_learn_set(the_rig.p, the_rig.synth, the_rig.res, &cc, NULL);
  daw_learn_set(the_rig.p, the_rig.rack, DAW_RACK_MACRO(1), &on, NULL);
  daw_macro_map(the_rig.p, the_rig.rack, 1, the_rig.inner, DAW_RACK_MACRO(0));
  daw_macro_map(the_rig.p, the_rig.inner, 0, the_rig.eq, the_rig.gain);
  char err[128];
  DAW_PLAN *plan = daw_plan_build(the_rig.p, NULL, err, sizeof err);
  DAW_MIDI_EVENT none = ev(DAW_MIDI_CC, 0, 75, 0.25f);
  daw_rt_guarded = 1;
  int took = daw_plan_learn(plan, &cc) && daw_plan_learn(plan, &on) &&
             !daw_plan_learn(plan, &none);

  daw_rt_guarded = 0;
  daw_learn_apply(the_rig.p, &cc, NULL, NULL);
  daw_learn_apply(the_rig.p, &on, NULL, NULL);
  float res;
  float gain;
  DAW_TEST_ASSERT(
      took && daw_plan_value(plan, the_rig.synth->id, the_rig.res, &res) &&
          daw_plan_value(plan, the_rig.eq->id, the_rig.gain, &gain) &&
          res == the_rig.synth->params[the_rig.res] &&
          gain == the_rig.eq->params[the_rig.gain] &&
          gain == the_rig.eq->type->params[the_rig.gain].max,
      "the plan's learned CC and note (a macro, fanned out) give "
      "the model's values; CC 75 isn't theirs");
  DAW_TEST_ASSERT(daw_rt_violations == 0, "allocating nothing");
  daw_plan_free(plan);
  daw_project_free(the_rig.p);
}

/* the engine: a learned CC 1 moves the cutoff and not the synth's mod
 * wheel -- the same bits as the cutoff set by a command */
static void test_engine(void) {
  static float x[4096 * 2];
  static float y[4096 * 2];
  static float silence[4096 * 2];
  float *out[3] = {x, y, silence};

  for (int k = 0; k < 3; k++) {
    RIG the_rig = rig();
    /* the wheel matters: the matrix's second slot (its source) at full */
    daw_device_set(the_rig.synth, "mod2 amount", 1.0f);
    DAW_MIDI_EVENT cc = ev(DAW_MIDI_CC, 0, 1, 1.0f);

    if (k == 0) {
      daw_learn_set(the_rig.p, the_rig.synth, the_rig.cutoff, &cc, NULL);
    }

    char err[128];
    DAW_ENGINE *engine = daw_engine_new(RATE);

    daw_engine_install(engine, the_rig.p, err, sizeof err);
    daw_engine_midi_track(engine, the_rig.t->id);
    daw_engine_note(engine, the_rig.t->id, (DAW_NOTE_EVENT){1, 48, 1.0f, 0});
    daw_rt_guarded = 1;
    daw_engine_process(engine, out[k], 512);
    daw_rt_guarded = 0;

    if (k != 1) {
      daw_rt_guarded = 1;
      daw_engine_midi(engine, &cc, 1);
      daw_rt_guarded = 0;
    }

    else {
      daw_engine_param(engine, the_rig.synth->id, the_rig.cutoff, 20000.0f);
    }

    daw_rt_guarded = 1;
    daw_engine_process(engine, out[k] + 512 * 2, 4096 - 512);
    daw_rt_guarded = 0;
    daw_engine_free(engine);
    daw_project_free(the_rig.p);
  }

  DAW_TEST_ASSERT(!memcmp(x, y, sizeof x),
                  "a learned CC 1: the cutoff opened, as by a command, the "
                  "mod wheel untouched (the same bits)");
  DAW_TEST_ASSERT(memcmp(y, silence, sizeof y),
                  "(unlearned, CC 1 is the wheel: another sound)");
  DAW_TEST_ASSERT(daw_rt_violations == 0, "under rt_guard");
}

static void test_group_and_prune(void) {
  RIG the_rig = rig();
  DAW_DEVICE *saturator = daw_chain_add(&the_rig.t->chain, "daw.saturator");
  const uint32_t id = saturator->id;
  DAW_DEVICE *device = daw_chain_group(&the_rig.t->chain, 1);
  DAW_TEST_ASSERT(
      device && the_rig.t->chain.devices[1] == device &&
          !strcmp(device->type->id, DAW_EFFECT_RACK) && device->n_chains == 1 &&
          device->chains[0]->devices[0] == saturator && saturator->id == id &&
          !strcmp(device->chains[0]->name, "Saturation"),
      "an effect grouped: an effect rack in its place, it inside "
      "with its id, the chain named after it");
  DAW_DEVICE *g2 = daw_chain_group(&the_rig.t->chain, 0);
  DAW_TEST_ASSERT(g2 && !strcmp(g2->type->id, DAW_INSTRUMENT_RACK) &&
                      g2->chains[0]->devices[0] == the_rig.rack,
                  "an instrument rack grouped: in an instrument rack");
  DAW_MIDI_EVENT cc = ev(DAW_MIDI_CC, 0, 7, 0.0f);

  daw_macro_map(the_rig.p, the_rig.rack, 0, the_rig.synth, the_rig.cutoff);
  daw_learn_set(the_rig.p, the_rig.synth, the_rig.res, &cc, NULL);
  daw_learn_set(the_rig.p, saturator, 0, &cc, NULL);
  daw_chain_remove(the_rig.rack->chains[0], 0); /* the synth */
  daw_project_prune(the_rig.p);
  DAW_TEST_ASSERT(the_rig.rack->n_maps == 0 && the_rig.p->n_learn == 1 &&
                      the_rig.p->learn[0].device == id,
                  "the synth removed, pruned: its macro mapping and learn "
                  "gone, the saturator's kept");
  daw_project_free(the_rig.p);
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
