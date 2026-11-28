/* Undo (d3a, engine/edit.h): each command undone gives back the project
 * as it was -- its text (import/project.h) to the byte -- and redone,
 * as it became; a knob's turns joined into one; a command that changes
 * nothing not kept; a cancelled one gone; the redo side dropped by a
 * new edit; the oldest going past the limit; the saved state. Every
 * object taken out comes back as itself (its id), and what's no longer
 * wanted is freed (the suite runs under ASan: no leak, no use after). */

#define _POSIX_C_SOURCE 200809L

#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/control.h"
#include "engine/edit.h"
#include "engine/plan/plan.h"
#include "import/project.h"

#define RATE 48000

static char *text_of(const DAW_PROJECT *p) {
  char err[128];
  return daw_project_text(p, NULL, err, sizeof err);
}

/* the project still builds a song */
static int builds(DAW_PROJECT *p) {
  char err[256];
  DAW_PLAN *pl = daw_plan_build(p, NULL, err, sizeof err);
  if (!pl) {
    printf("    (%s)\n", err);
  }
  daw_plan_free(pl);
  return pl != NULL;
}

/* before -> the command -> after; undone: before, redone: after */
typedef struct {
  DAW_PROJECT *p;
  DAW_HISTORY *h;
  char *before;
} CHECK;

static void start(CHECK *c) { c->before = text_of(c->p); }

static void check(CHECK *c, const char *what) {
  char *after = text_of(c->p);
  int changed = after && c->before && strcmp(after, c->before);
  const char *label = daw_history_undo(c->h);
  char *undone = text_of(c->p);
  int ok_undo = label && undone && c->before && !strcmp(undone, c->before) &&
                builds(c->p);
  const char *again = daw_history_redo(c->h);
  char *redone = text_of(c->p);
  int ok_redo =
      again && redone && after && !strcmp(redone, after) && builds(c->p);
  DAW_TEST_ASSERT(changed && ok_undo && ok_redo,
                  "%s: undone, as it was; redone, as it became (\"%s\")", what,
                  label ? label : "-");
  free(after);
  free(undone);
  free(redone);
  free(c->before);
  c->before = NULL;
}

/* a synth track, a rack track (two chains, a macro on the synth's cutoff,
 * a compressor keyed by the first track), a group with a track in it */
static DAW_PROJECT *project(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *a = daw_track_add(p, "A", DAW_TRACK_MIDI, -1);
  DAW_TRACK *b = daw_track_add(p, "B", DAW_TRACK_MIDI, -1);
  DAW_TRACK *g = daw_track_add(p, "G", DAW_TRACK_GROUP, -1);
  daw_track_add(p, "G1", DAW_TRACK_MIDI, 2);
  daw_chain_add(&a->chain, "daw.synth");
  daw_chain_add(&a->chain, "daw.delay");
  DAW_DEVICE *rack = daw_chain_add(&b->chain, DAW_INSTRUMENT_RACK);
  DAW_DEVICE *syn = daw_chain_add(daw_rack_add_chain(rack, "one"), "daw.synth");
  daw_chain_add(daw_rack_add_chain(rack, "two"), "daw.synth");
  daw_macro_map(p, rack, 0, syn,
                (uint32_t)daw_param_index(syn->type, "cutoff"));
  DAW_DEVICE *comp = daw_chain_add(&b->chain, "daw.compressor");
  daw_device_route(comp, 1, a, DAW_TAP_POST_FX);
  daw_chain_add(&g->chain, "daw.reverb");
  DAW_CLIP *c = daw_clip_add(a, 0, 4 * DAW_PPQN);
  daw_clip_note(c, 0, DAW_PPQN, 60, 0.5f);
  return p;
}

static void test_data(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_DEVICE *syn = c.p->tracks[0]->chain.devices[0];
  const uint32_t cutoff = (uint32_t)daw_param_index(syn->type, "cutoff");

  start(&c);
  daw_edit_begin(c.h, "Change Cutoff", 7);
  daw_edit_touch_params(c.h, syn);
  daw_control_move(c.p, syn, cutoff, 300.0f, NULL, NULL);
  daw_edit_end(c.h);
  for (int i = 0; i < 5; i++) { /* the drag goes on */
    daw_edit_begin(c.h, "Change Cutoff", 7);
    daw_edit_touch_params(c.h, syn);
    daw_control_move(c.p, syn, cutoff, 400.0f + 100.0f * i, NULL, NULL);
    daw_edit_end(c.h);
  }
  DAW_TEST_ASSERT(daw_history_undos(c.h) == 1,
                  "six turns of one knob in one gesture: one command");
  check(&c, "a knob turned");

  /* the same knob again, another gesture: a command of its own */
  daw_edit_begin(c.h, "Change Cutoff", 8);
  daw_edit_touch_params(c.h, syn);
  daw_control_move(c.p, syn, cutoff, 999.0f, NULL, NULL);
  daw_edit_end(c.h);
  DAW_TEST_ASSERT(daw_history_undos(c.h) == 2, "another gesture: two");

  /* a rack's macro: the knobs it moves come back too */
  DAW_DEVICE *rack = c.p->tracks[1]->chain.devices[0];
  start(&c);
  daw_edit_begin(c.h, "Change Macro 1", 9);
  daw_edit_touch_params(c.h, rack);
  daw_control_move(c.p, rack, DAW_RACK_MACRO(0), 100.0f, NULL, NULL);
  daw_edit_end(c.h);
  check(&c, "a macro and the cutoff it moves");

  /* a mixer, a flag, a route */
  DAW_TRACK *a = c.p->tracks[0];
  DAW_DEVICE *comp = c.p->tracks[1]->chain.devices[1];
  start(&c);
  daw_edit_begin(c.h, "Mixer", 0);
  daw_edit_touch(c.h, &a->chain.mixer, sizeof a->chain.mixer);
  daw_edit_touch(c.h, &comp->bypass, sizeof comp->bypass);
  daw_edit_touch(c.h, &comp->input[1], sizeof comp->input[1]);
  a->chain.mixer.volume = 0.25f;
  a->chain.mixer.mute = 1;
  comp->bypass = 1;
  comp->input[1].tap = DAW_TAP_POST_MIXER;
  daw_edit_end(c.h);
  check(&c, "a mixer, a bypass, a sidechain's tap");

  /* the mappings and the learned controllers */
  start(&c);
  daw_edit_begin(c.h, "MIDI learn", 0);
  daw_edit_touch_mappings(c.h);
  DAW_MIDI_EVENT cc = {0, DAW_MIDI_CC, 0, 21, 0.0f, 0, 0, NULL};
  daw_learn_set(c.p, syn, cutoff, &cc, NULL);
  DAW_DEVICE *inner = rack->chains[1]->devices[0];
  daw_macro_map(c.p, rack, 3, inner, cutoff);
  daw_edit_end(c.h);
  check(&c, "a learned CC, a new macro mapping");

  /* a clip's notes */
  DAW_CLIP *clip = a->clips[0];
  start(&c);
  daw_edit_begin(c.h, "Notes", 0);
  daw_edit_touch_array(c.h, &clip->notes, &clip->n_notes, &clip->cap_notes,
                       sizeof *clip->notes);
  for (int i = 0; i < 20; i++) {
    daw_clip_note(clip, i * 96, 96, (uint8_t)(40 + i), 0.75f);
  }
  clip->notes[0].pitch = 61;
  daw_edit_end(c.h);
  check(&c, "twenty notes added, one moved");

  /* nothing changed: nothing kept */
  const size_t n = daw_history_undos(c.h);
  daw_edit_begin(c.h, "Nothing", 0);
  daw_edit_touch(c.h, &a->chain.mixer, sizeof a->chain.mixer);
  DAW_TEST_ASSERT(!daw_edit_end(c.h) && daw_history_undos(c.h) == n,
                  "a command that changed nothing isn't kept");
  daw_history_free(c.h);
  daw_project_free(c.p);
}

static void test_structure(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *a = c.p->tracks[0], *b = c.p->tracks[1];
  DAW_DEVICE *syn = a->chain.devices[0];

  start(&c);
  daw_edit_begin(c.h, "Add Parametric EQ", 0);
  DAW_DEVICE *eq = daw_edit_insert(c.h, &a->chain, 1, "daw.eq8");
  daw_edit_end(c.h);
  check(&c, "an effect added");
  DAW_TEST_ASSERT(a->chain.devices[1] == eq, "redone: the same device back");

  /* removed with the mappings and the learned controller onto it */
  DAW_DEVICE *rack = b->chain.devices[0];
  DAW_DEVICE *inner = rack->chains[0]->devices[0];
  DAW_MIDI_EVENT cc = {0, DAW_MIDI_CC, 0, 22, 0.0f, 0, 0, NULL};
  daw_learn_set(c.p, inner, 3, &cc, NULL);
  const uint32_t id = rack->id;
  start(&c);
  daw_edit_begin(c.h, "Remove Layer Rack", 0);
  daw_edit_remove(c.h, &b->chain, 0);
  daw_edit_end(c.h);
  DAW_TEST_ASSERT(c.p->n_learn == 0 && !daw_project_device(c.p, id),
                  "a rack removed: the controller learned inside it pruned");
  check(&c, "a rack removed, then back with its mappings and controller");
  daw_history_undo(c.h);
  DAW_TEST_ASSERT(
      b->chain.devices[0] == rack && c.p->n_learn == 1 &&
          daw_macro_of(c.p, inner->id,
                       (uint32_t)daw_param_index(inner->type, "cutoff"), NULL),
      "undone: the same rack, its macro mapping, the controller");
  daw_history_redo(c.h);

  start(&c);
  daw_edit_begin(c.h, "Group Synth", 0);
  DAW_DEVICE *g = daw_edit_group(c.h, &a->chain, 0);
  daw_edit_end(c.h);
  DAW_TEST_ASSERT(g && g->chains[0]->devices[0] == syn,
                  "the synth grouped: in a rack of its own, kept as itself");
  check(&c, "a device grouped into a rack");

  /* a pad: a chain added, a sampler in it, its name */
  DAW_TRACK *drums = c.p->tracks[3];
  DAW_DEVICE *kit = daw_chain_add(&drums->chain, DAW_DRUM_RACK);
  start(&c);
  daw_edit_begin(c.h, "Load Kick", 0);
  DAW_CHAIN *pad = daw_rack_add_pad(kit, "pad", 36);
  daw_edit_chain_added(c.h, kit, 0);
  daw_chain_add(pad, "daw.sampler");
  daw_edit_inserted(c.h, pad, 0);
  daw_edit_name(c.h, &pad->name, "Kick");
  daw_edit_end(c.h);
  check(&c, "a pad added, a sampler in it, named");

  /* a track, with what's built on it */
  start(&c);
  daw_edit_begin(c.h, "Load Lead", 0);
  DAW_TRACK *t = daw_track_add(c.p, "Lead", DAW_TRACK_MIDI, -1);
  daw_edit_track_added(c.h, c.p->n_tracks - 1);
  daw_chain_add(&t->chain, "daw.synth");
  daw_chain_add(&t->chain, "daw.chorus");
  daw_edit_end(c.h);
  check(&c, "a track and its devices");

  /* a track out of the middle: the groups' indices follow */
  start(&c);
  daw_edit_begin(c.h, "Remove A", 0);
  DAW_TEST_ASSERT(!daw_edit_track_remove(c.h, 2),
                  "a group with a track in it isn't removed");
  daw_edit_track_remove(c.h, 0);
  daw_edit_end(c.h);
  DAW_TEST_ASSERT(c.p->tracks[2]->parent == 1 &&
                      b->chain.devices[1]->input[1].track == a->id,
                  "A removed: G1's group index follows; the compressor still "
                  "names A (a source gone: the bus inactive)");
  DAW_TEST_ASSERT(builds(c.p), "and it builds without its source");
  check(&c, "a track removed from the middle");

  /* clips */
  start(&c);
  daw_edit_begin(c.h, "Clips", 0);
  daw_clip_add(b, 8 * DAW_PPQN, DAW_PPQN);
  daw_edit_clip_added(c.h, b, b->n_clips - 1);
  daw_edit_clip_remove(c.h, a, 0);
  daw_edit_end(c.h);
  check(&c, "a clip added, another removed");

  /* undone all the way, then redone all the way */
  char *now = text_of(c.p);
  while (daw_history_undo(c.h)) {
  }
  char *first = text_of(c.p);
  while (daw_history_redo(c.h)) {
  }
  char *last = text_of(c.p);
  DAW_TEST_ASSERT(first && last && now && !strcmp(last, now) &&
                      daw_history_undos(c.h) == 7 && builds(c.p),
                  "every command undone, then redone: the same project");
  free(now);
  free(first);
  free(last);
  /* freed with commands on both sides (ASan: nothing leaks) */
  daw_history_undo(c.h);
  daw_history_undo(c.h);
  daw_history_undo(c.h);
  daw_history_free(c.h);
  daw_project_free(c.p);
}

/* d10d: an effect rack's split set, a chain taken out, each undone */
static void test_split(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *a = c.p->tracks[0];
  DAW_DEVICE *rack = daw_chain_add(&a->chain, DAW_EFFECT_RACK);
  daw_chain_add(daw_rack_add_chain(rack, "one"), "daw.chorus");
  daw_rack_add_chain(rack, "two");

  start(&c);
  daw_edit_begin(c.h, "Split mid / side", 0);
  daw_edit_touch(c.h, &rack->split, sizeof rack->split);
  rack->split = DAW_RACK_MID_SIDE;
  daw_edit_end(c.h);
  check(&c, "a rack split");

  start(&c);
  daw_edit_begin(c.h, "Delete a chain", 0);
  const int took = daw_edit_chain_remove(c.h, rack, 0);
  daw_edit_end(c.h);
  DAW_TEST_ASSERT(took && rack->n_chains == 1 &&
                      !strcmp(rack->chains[0]->name, "two") &&
                      !daw_edit_chain_remove(c.h, rack, 1),
                  "a chain taken out (none past them)");
  check(&c, "a chain taken out, then back with its devices");
  daw_history_free(c.h);
  daw_project_free(c.p);
}

static void test_history(void) {
  DAW_PROJECT *p = project();
  DAW_HISTORY *h = daw_history_new(p, 3);
  DAW_TRACK *a = p->tracks[0];
  DAW_TEST_ASSERT(!daw_history_dirty(h) && !daw_history_undo(h) &&
                      !daw_history_redo(h),
                  "a new history: clean, nothing to undo or redo");
  for (int i = 0; i < 5; i++) {
    char label[16];
    snprintf(label, sizeof label, "Add %d", i);
    daw_edit_begin(h, label, 0);
    daw_edit_insert(h, &a->chain, a->chain.n_devices, "daw.gate");
    daw_edit_end(h);
  }
  DAW_TEST_ASSERT(daw_history_undos(h) == 3 &&
                      !strcmp(daw_history_next_undo(h), "Add 4") &&
                      a->chain.n_devices == 7,
                  "five commands, a limit of three: the last three kept");
  daw_history_saved(h);
  daw_history_undo(h);
  DAW_TEST_ASSERT(daw_history_dirty(h) && daw_history_redos(h) == 1 &&
                      !strcmp(daw_history_next_redo(h), "Add 4"),
                  "saved, then undone: unsaved changes, one to redo");
  daw_history_redo(h);
  DAW_TEST_ASSERT(!daw_history_dirty(h), "redone: as saved again");
  daw_history_undo(h);
  daw_history_undo(h);
  /* a new edit drops the redo side (its devices freed) */
  daw_edit_begin(h, "Mute", 0);
  daw_edit_touch(h, &a->chain.mixer.mute, sizeof(int));
  a->chain.mixer.mute = 1;
  daw_edit_end(h);
  DAW_TEST_ASSERT(daw_history_redos(h) == 0 && a->chain.n_devices == 5 &&
                      daw_history_dirty(h),
                  "a new edit after two undos: nothing to redo");
  /* cancelled: as if it never was */
  char *before = text_of(p);
  daw_edit_begin(h, "Half", 0);
  daw_edit_touch(h, &a->chain.mixer.volume, sizeof(float));
  a->chain.mixer.volume = 0.1f;
  daw_edit_insert(h, &a->chain, 0, "daw.limiter");
  daw_track_add(p, "half", DAW_TRACK_MIDI, -1);
  daw_edit_track_added(h, p->n_tracks - 1);
  daw_edit_cancel(h);
  char *after = text_of(p);
  DAW_TEST_ASSERT(before && after && !strcmp(before, after) &&
                      daw_history_undos(h) == 2,
                  "a command cancelled half way: nothing of it left");
  free(before);
  free(after);
  daw_history_free(h);
  daw_project_free(p);
}

int main(void) {
  test_data();
  test_structure();
  test_split();
  test_history();
  return daw_test_summary();
}
