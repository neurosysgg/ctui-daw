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

static char *text_of(const DAW_PROJECT *project) {
  char err[128];
  return daw_project_text(project, NULL, err, sizeof err);
}

/* the project still builds a song */
static int builds(DAW_PROJECT *project) {
  char err[256];
  DAW_PLAN *plan = daw_plan_build(project, NULL, err, sizeof err);

  if (!plan) {
    printf("    (%s)\n", err);
  }

  daw_plan_free(plan);
  return plan != NULL;
}

/* before -> the command -> after; undone: before, redone: after */
typedef struct {
  DAW_PROJECT *p;
  DAW_HISTORY *h;
  char *before;
} CHECK;

static void start(CHECK *checks) { checks->before = text_of(checks->p); }

static void check(CHECK *checks, const char *what) {
  char *after = text_of(checks->p);
  int changed = after && checks->before && strcmp(after, checks->before);
  const char *label = daw_history_undo(checks->h);
  char *undone = text_of(checks->p);
  int ok_undo = label && undone && checks->before &&
                !strcmp(undone, checks->before) && builds(checks->p);
  const char *again = daw_history_redo(checks->h);
  char *redone = text_of(checks->p);
  int ok_redo =
      again && redone && after && !strcmp(redone, after) && builds(checks->p);

  DAW_TEST_ASSERT(changed && ok_undo && ok_redo,
                  "%s: undone, as it was; redone, as it became (\"%s\")", what,
                  label ? label : "-");
  free(after);
  free(undone);
  free(redone);
  free(checks->before);
  checks->before = NULL;
}

/* a synth track, a rack track (two chains, a macro on the synth's cutoff,
 * a compressor keyed by the first track), a group with a track in it */
static DAW_PROJECT *project(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track_a = daw_track_add(project, "A", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_b = daw_track_add(project, "B", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track = daw_track_add(project, "G", DAW_TRACK_GROUP, -1);

  daw_track_add(project, "G1", DAW_TRACK_MIDI, 2);
  daw_chain_add(&track_a->chain, "daw.synth");
  daw_chain_add(&track_a->chain, "daw.delay");
  DAW_DEVICE *rack = daw_chain_add(&track_b->chain, DAW_INSTRUMENT_RACK);
  DAW_DEVICE *synth =
      daw_chain_add(daw_rack_add_chain(rack, "one"), "daw.synth");

  daw_chain_add(daw_rack_add_chain(rack, "two"), "daw.synth");
  daw_macro_map(project, rack, 0, synth,
                (uint32_t)daw_param_index(synth->type, "cutoff"));
  DAW_DEVICE *comp = daw_chain_add(&track_b->chain, "daw.compressor");

  daw_device_route(comp, 1, track_a, DAW_TAP_POST_FX);
  daw_chain_add(&track->chain, "daw.reverb");
  DAW_CLIP *clip = daw_clip_add(track_a, 0, 4 * DAW_PPQN);

  daw_clip_note(clip, 0, DAW_PPQN, 60, 0.5f);
  return project;
}

static void test_data(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_DEVICE *synth = checks.p->tracks[0]->chain.devices[0];
  const uint32_t cutoff = (uint32_t)daw_param_index(synth->type, "cutoff");

  start(&checks);
  daw_edit_begin(checks.h, "Change Cutoff", 7);
  daw_edit_touch_params(checks.h, synth);
  daw_control_move(checks.p, synth, cutoff, 300.0f, NULL, NULL);
  daw_edit_end(checks.h);

  for (int i = 0; i < 5; i++) {
    /* the drag goes on */
    daw_edit_begin(checks.h, "Change Cutoff", 7);
    daw_edit_touch_params(checks.h, synth);
    daw_control_move(checks.p, synth, cutoff, 400.0f + 100.0f * i, NULL, NULL);
    daw_edit_end(checks.h);
  }

  DAW_TEST_ASSERT(daw_history_undos(checks.h) == 1,
                  "six turns of one knob in one gesture: one command");
  check(&checks, "a knob turned");

  /* the same knob again, another gesture: a command of its own */
  daw_edit_begin(checks.h, "Change Cutoff", 8);
  daw_edit_touch_params(checks.h, synth);
  daw_control_move(checks.p, synth, cutoff, 999.0f, NULL, NULL);
  daw_edit_end(checks.h);
  DAW_TEST_ASSERT(daw_history_undos(checks.h) == 2, "another gesture: two");

  /* a rack's macro: the knobs it moves come back too */
  DAW_DEVICE *rack = checks.p->tracks[1]->chain.devices[0];
  start(&checks);
  daw_edit_begin(checks.h, "Change Macro 1", 9);
  daw_edit_touch_params(checks.h, rack);
  daw_control_move(checks.p, rack, DAW_RACK_MACRO(0), 100.0f, NULL, NULL);
  daw_edit_end(checks.h);
  check(&checks, "a macro and the cutoff it moves");

  /* a mixer, a flag, a route */
  DAW_TRACK *track = checks.p->tracks[0];
  DAW_DEVICE *comp = checks.p->tracks[1]->chain.devices[1];

  start(&checks);
  daw_edit_begin(checks.h, "Mixer", 0);
  daw_edit_touch(checks.h, &track->chain.mixer, sizeof track->chain.mixer);
  daw_edit_touch(checks.h, &comp->bypass, sizeof comp->bypass);
  daw_edit_touch(checks.h, &comp->input[1], sizeof comp->input[1]);
  track->chain.mixer.volume = 0.25f;
  track->chain.mixer.mute = 1;
  comp->bypass = 1;
  comp->input[1].tap = DAW_TAP_POST_MIXER;
  daw_edit_end(checks.h);
  check(&checks, "a mixer, a bypass, a sidechain's tap");

  /* the mappings and the learned controllers */
  start(&checks);
  daw_edit_begin(checks.h, "MIDI learn", 0);
  daw_edit_touch_mappings(checks.h);
  DAW_MIDI_EVENT cc = {0, DAW_MIDI_CC, 0, 21, 0.0f, 0, 0, NULL};
  daw_learn_set(checks.p, synth, cutoff, &cc, NULL);
  DAW_DEVICE *inner = rack->chains[1]->devices[0];

  daw_macro_map(checks.p, rack, 3, inner, cutoff);
  daw_edit_end(checks.h);
  check(&checks, "a learned CC, a new macro mapping");

  /* a clip's notes */
  DAW_CLIP *clip = track->clips[0];
  start(&checks);
  daw_edit_begin(checks.h, "Notes", 0);
  daw_edit_touch_array(checks.h, &clip->notes, &clip->n_notes, &clip->cap_notes,
                       sizeof *clip->notes);

  for (int i = 0; i < 20; i++) {
    daw_clip_note(clip, i * 96, 96, (uint8_t)(40 + i), 0.75f);
  }

  clip->notes[0].pitch = 61;
  daw_edit_end(checks.h);
  check(&checks, "twenty notes added, one moved");

  /* nothing changed: nothing kept */
  const size_t len = daw_history_undos(checks.h);
  daw_edit_begin(checks.h, "Nothing", 0);
  daw_edit_touch(checks.h, &track->chain.mixer, sizeof track->chain.mixer);
  DAW_TEST_ASSERT(!daw_edit_end(checks.h) && daw_history_undos(checks.h) == len,
                  "a command that changed nothing isn't kept");
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

static void test_structure(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *track_a = checks.p->tracks[0];
  DAW_TRACK *track_b = checks.p->tracks[1];
  DAW_DEVICE *synth = track_a->chain.devices[0];

  start(&checks);
  daw_edit_begin(checks.h, "Add Parametric EQ", 0);
  DAW_DEVICE *eq = daw_edit_insert(checks.h, &track_a->chain, 1, "daw.eq8");

  daw_edit_end(checks.h);
  check(&checks, "an effect added");
  DAW_TEST_ASSERT(track_a->chain.devices[1] == eq,
                  "redone: the same device back");

  /* removed with the mappings and the learned controller onto it */
  DAW_DEVICE *rack = track_b->chain.devices[0];
  DAW_DEVICE *inner = rack->chains[0]->devices[0];
  DAW_MIDI_EVENT cc = {0, DAW_MIDI_CC, 0, 22, 0.0f, 0, 0, NULL};
  daw_learn_set(checks.p, inner, 3, &cc, NULL);
  const uint32_t id = rack->id;

  start(&checks);
  daw_edit_begin(checks.h, "Remove Layer Rack", 0);
  daw_edit_remove(checks.h, &track_b->chain, 0);
  daw_edit_end(checks.h);
  DAW_TEST_ASSERT(checks.p->n_learn == 0 && !daw_project_device(checks.p, id),
                  "a rack removed: the controller learned inside it pruned");
  check(&checks, "a rack removed, then back with its mappings and controller");
  daw_history_undo(checks.h);
  DAW_TEST_ASSERT(
      track_b->chain.devices[0] == rack && checks.p->n_learn == 1 &&
          daw_macro_of(checks.p, inner->id,
                       (uint32_t)daw_param_index(inner->type, "cutoff"), NULL),
      "undone: the same rack, its macro mapping, the controller");
  daw_history_redo(checks.h);

  start(&checks);
  daw_edit_begin(checks.h, "Group Synth", 0);
  DAW_DEVICE *device = daw_edit_group(checks.h, &track_a->chain, 0);

  daw_edit_end(checks.h);
  DAW_TEST_ASSERT(device && device->chains[0]->devices[0] == synth,
                  "the synth grouped: in a rack of its own, kept as itself");
  check(&checks, "a device grouped into a rack");

  /* a pad: a chain added, a sampler in it, its name */
  DAW_TRACK *drums = checks.p->tracks[3];
  DAW_DEVICE *kit = daw_chain_add(&drums->chain, DAW_DRUM_RACK);

  start(&checks);
  daw_edit_begin(checks.h, "Load Kick", 0);
  DAW_CHAIN *pad_chain = daw_rack_add_pad(kit, "pad", 36);

  daw_edit_chain_added(checks.h, kit, 0);
  daw_chain_add(pad_chain, "daw.sampler");
  daw_edit_inserted(checks.h, pad_chain, 0);
  daw_edit_name(checks.h, &pad_chain->name, "Kick");
  daw_edit_end(checks.h);
  check(&checks, "a pad added, a sampler in it, named");

  /* a track, with what's built on it */
  start(&checks);
  daw_edit_begin(checks.h, "Load Lead", 0);
  DAW_TRACK *lead_track = daw_track_add(checks.p, "Lead", DAW_TRACK_MIDI, -1);

  daw_edit_track_added(checks.h, checks.p->n_tracks - 1);
  daw_chain_add(&lead_track->chain, "daw.synth");
  daw_chain_add(&lead_track->chain, "daw.chorus");
  daw_edit_end(checks.h);
  check(&checks, "a track and its devices");

  /* a track out of the middle: the groups' indices follow */
  start(&checks);
  daw_edit_begin(checks.h, "Remove A", 0);
  DAW_TEST_ASSERT(!daw_edit_track_remove(checks.h, 2),
                  "a group with a track in it isn't removed");
  daw_edit_track_remove(checks.h, 0);
  daw_edit_end(checks.h);
  DAW_TEST_ASSERT(checks.p->tracks[2]->parent == 1 &&
                      track_b->chain.devices[1]->input[1].track == track_a->id,
                  "A removed: G1's group index follows; the compressor still "
                  "names A (a source gone: the bus inactive)");
  DAW_TEST_ASSERT(builds(checks.p), "and it builds without its source");
  check(&checks, "a track removed from the middle");

  /* clips */
  start(&checks);
  daw_edit_begin(checks.h, "Clips", 0);
  daw_clip_add(track_b, 8 * DAW_PPQN, DAW_PPQN);
  daw_edit_clip_added(checks.h, track_b, track_b->n_clips - 1);
  daw_edit_clip_remove(checks.h, track_a, 0);
  daw_edit_end(checks.h);
  check(&checks, "a clip added, another removed");

  /* undone all the way, then redone all the way */
  char *now = text_of(checks.p);
  while (daw_history_undo(checks.h)) {
  }

  char *first = text_of(checks.p);
  while (daw_history_redo(checks.h)) {
  }

  char *last = text_of(checks.p);
  DAW_TEST_ASSERT(first && last && now && !strcmp(last, now) &&
                      daw_history_undos(checks.h) == 7 && builds(checks.p),
                  "every command undone, then redone: the same project");
  free(now);
  free(first);
  free(last);
  /* freed with commands on both sides (ASan: nothing leaks) */
  daw_history_undo(checks.h);
  daw_history_undo(checks.h);
  daw_history_undo(checks.h);
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

/* d10d: an effect rack's split set, a chain taken out, each undone */
static void test_split(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *track = checks.p->tracks[0];
  DAW_DEVICE *rack = daw_chain_add(&track->chain, DAW_EFFECT_RACK);

  daw_chain_add(daw_rack_add_chain(rack, "one"), "daw.chorus");
  daw_rack_add_chain(rack, "two");

  start(&checks);
  daw_edit_begin(checks.h, "Split mid / side", 0);
  daw_edit_touch(checks.h, &rack->split, sizeof rack->split);
  rack->split = DAW_RACK_MID_SIDE;
  daw_edit_end(checks.h);
  check(&checks, "a rack split");

  start(&checks);
  daw_edit_begin(checks.h, "Delete a chain", 0);
  const int took = daw_edit_chain_remove(checks.h, rack, 0);

  daw_edit_end(checks.h);
  DAW_TEST_ASSERT(took && rack->n_chains == 1 &&
                      !strcmp(rack->chains[0]->name, "two") &&
                      !daw_edit_chain_remove(checks.h, rack, 1),
                  "a chain taken out (none past them)");
  check(&checks, "a chain taken out, then back with its devices");
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

static void test_history(void) {
  DAW_PROJECT *song = project();
  DAW_HISTORY *history = daw_history_new(song, 3);
  DAW_TRACK *track = song->tracks[0];

  DAW_TEST_ASSERT(!daw_history_dirty(history) && !daw_history_undo(history) &&
                      !daw_history_redo(history),
                  "a new history: clean, nothing to undo or redo");
  for (int i = 0; i < 5; i++) {
    char label[16];
    snprintf(label, sizeof label, "Add %d", i);
    daw_edit_begin(history, label, 0);
    daw_edit_insert(history, &track->chain, track->chain.n_devices, "daw.gate");
    daw_edit_end(history);
  }

  DAW_TEST_ASSERT(daw_history_undos(history) == 3 &&
                      !strcmp(daw_history_next_undo(history), "Add 4") &&
                      track->chain.n_devices == 7,
                  "five commands, a limit of three: the last three kept");
  daw_history_saved(history);
  daw_history_undo(history);
  DAW_TEST_ASSERT(daw_history_dirty(history) &&
                      daw_history_redos(history) == 1 &&
                      !strcmp(daw_history_next_redo(history), "Add 4"),
                  "saved, then undone: unsaved changes, one to redo");
  daw_history_redo(history);
  DAW_TEST_ASSERT(!daw_history_dirty(history), "redone: as saved again");
  daw_history_undo(history);
  daw_history_undo(history);
  /* a new edit drops the redo side (its devices freed) */
  daw_edit_begin(history, "Mute", 0);
  daw_edit_touch(history, &track->chain.mixer.mute, sizeof(int));
  track->chain.mixer.mute = 1;
  daw_edit_end(history);
  DAW_TEST_ASSERT(daw_history_redos(history) == 0 &&
                      track->chain.n_devices == 5 && daw_history_dirty(history),
                  "a new edit after two undos: nothing to redo");
  /* cancelled: as if it never was */
  char *before = text_of(song);

  daw_edit_begin(history, "Half", 0);
  daw_edit_touch(history, &track->chain.mixer.volume, sizeof(float));
  track->chain.mixer.volume = 0.1f;
  daw_edit_insert(history, &track->chain, 0, "daw.limiter");
  daw_track_add(song, "half", DAW_TRACK_MIDI, -1);
  daw_edit_track_added(history, song->n_tracks - 1);
  daw_edit_cancel(history);
  char *after = text_of(song);

  DAW_TEST_ASSERT(before && after && !strcmp(before, after) &&
                      daw_history_undos(history) == 2,
                  "a command cancelled half way: nothing of it left");
  free(before);
  free(after);
  daw_history_free(history);
  daw_project_free(song);
}

int main(void) {
  test_data();
  test_structure();
  test_split();
  test_history();

  return daw_test_summary();
}
