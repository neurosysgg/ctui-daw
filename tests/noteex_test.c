/* Notes' expressions (MPE, the MIDI update's m7 e1, engine/noteex.c): the
 * model -- points by note key, dimension and tick, a jump's two at a tick,
 * values clamped (pitch +-48 semitones, pressure and timbre 0..1), a
 * curve's value between and past its points, the rest with none --, a
 * note's key made once, its curves copied with it (into another clip, into
 * its own), what deleted notes left pruned; the file (the notes' index in
 * "expr", a skipped note not shifting the rest, a file without them
 * unchanged); the edits that copy notes carrying them (a clip's copy, a
 * stretch of it, the roll's duplicate), a move keeping them, undone to the
 * byte. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/automation.h"
#include "engine/edit.h"
#include "import/project.h"
#include "ui/arrange/arrange.h"
#include "ui/roll.h"

#define RATE 48000

static void test_model(void) {
  DAW_CLIP clip = {0};
  daw_clip_note(&clip, 0, 960, 60, 0.5f);
  daw_clip_note(&clip, 960, 960, 64, 0.5f);
  const uint32_t idx = daw_note_ex_key(&clip, 1);

  DAW_TEST_ASSERT(idx == 1 && clip.notes[1].ex == 1 &&
                      daw_note_ex_key(&clip, 1) == 1 && clip.notes[0].ex == 0 &&
                      daw_note_ex_key(&clip, 0) == 2,
                  "a note's key: made once, the clip's highest + 1");
  daw_note_ex_add(&clip, idx, DAW_EXPR_PITCH, 480, 2.0f);
  daw_note_ex_add(&clip, idx, DAW_EXPR_PITCH, 0, 0.0f);
  daw_note_ex_add(&clip, idx, DAW_EXPR_TIMBRE, 0, 3.0f);    /* clamped: 1 */
  daw_note_ex_add(&clip, idx, DAW_EXPR_PITCH, 960, -99.0f); /* clamped: -48 */
  daw_note_ex_add(&clip, 2, DAW_EXPR_PRESSURE, 0, 0.25f);
  int sorted = clip.n_ex == 5;

  for (size_t i = 1; sorted && i < clip.n_ex; i++) {
    const DAW_NOTE_EXPR *a = &clip.ex[i - 1];
    const DAW_NOTE_EXPR *b = &clip.ex[i];

    sorted = a->note < b->note ||
             (a->note == b->note &&
              (a->dim < b->dim || (a->dim == b->dim && a->tick <= b->tick)));
  }

  DAW_TEST_ASSERT(sorted && daw_note_ex_add(&clip, idx, DAW_EXPRS, 0, 0) < 0 &&
                      daw_note_ex_add(&clip, 0, DAW_EXPR_PITCH, 0, 0) < 0,
                  "kept by key, dimension and tick; no dimension past the "
                  "last, no key 0");
  const DAW_NOTE *note = &clip.notes[1];

  DAW_TEST_ASSERT(
      daw_note_ex_value(&clip, note, DAW_EXPR_PITCH, 240) == 1.0 &&
          daw_note_ex_value(&clip, note, DAW_EXPR_PITCH, 480) == 2.0 &&
          daw_note_ex_value(&clip, note, DAW_EXPR_PITCH, 960) == -48.0 &&
          daw_note_ex_value(&clip, note, DAW_EXPR_PITCH, 5000) == -48.0 &&
          daw_note_ex_value(&clip, note, DAW_EXPR_TIMBRE, 100) == 1.0 &&
          daw_note_ex_value(&clip, note, DAW_EXPR_PRESSURE, 0) == 0.0 &&
          daw_note_ex_value(&clip, &clip.notes[0], DAW_EXPR_PRESSURE, 9) ==
              0.25,
      "the values: along a segment, held past the last, clamped, "
      "at rest with none");
  /* a jump: two at a tick, a third replacing the second */
  daw_note_ex_add(&clip, idx, DAW_EXPR_PITCH, 480, 5.0f);
  daw_note_ex_add(&clip, idx, DAW_EXPR_PITCH, 480, 7.0f);
  size_t first;
  DAW_TEST_ASSERT(daw_note_ex_lane(&clip, idx, DAW_EXPR_PITCH, &first) == 4 &&
                      daw_note_ex_value(&clip, note, DAW_EXPR_PITCH, 480) ==
                          7.0,
                  "a jump: two points at a tick, the third replaces the "
                  "second");

  /* copied: into its own clip (a new key, its points whole) */
  const size_t had = clip.n_ex;
  DAW_TEST_ASSERT(
      daw_clip_note_copy(&clip, &clip, clip.notes[1], 4000) &&
          clip.n_notes == 3 && clip.notes[2].ex == 3 && clip.n_ex == had + 5 &&
          daw_note_ex_value(&clip, &clip.notes[2], DAW_EXPR_PITCH, 480) == 7.0,
      "copied into its own clip: a new key, its curves whole");
  /* the copy's curves its own */
  daw_note_ex_add(&clip, 3, DAW_EXPR_PITCH, 100, 12.0f);
  DAW_TEST_ASSERT(
      daw_note_ex_value(&clip, &clip.notes[1], DAW_EXPR_PITCH, 100) !=
          daw_note_ex_value(&clip, &clip.notes[2], DAW_EXPR_PITCH, 100),
      "a copy's curve edited: the original's not");
  DAW_CLIP other_clip = {0};

  DAW_TEST_ASSERT(daw_clip_note_copy(&other_clip, &clip, clip.notes[0], 0) &&
                      other_clip.notes[0].ex == 1 && other_clip.n_ex == 1,
                  "into another clip: its key there");
  /* pruned: a deleted note's points */
  clip.notes[1] = clip.notes[2];
  clip.n_notes = 2;
  DAW_TEST_ASSERT(daw_note_ex_prune(&clip) == 5 && clip.n_ex == had + 1,
                  "pruned: the deleted note's points (%zu left)", clip.n_ex);
  free(clip.notes);
  free(clip.ex);
  free(other_clip.notes);
  free(other_clip.ex);
}

static DAW_PROJECT *song(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track =
      project ? daw_track_add(project, "T", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *clip = track ? daw_clip_add(track, 0, 3840) : NULL;

  if (!clip) {
    daw_project_free(project);
    return NULL;
  }

  project->length = 3840;
  daw_clip_note(clip, 0, 960, 60, 0.5f);
  daw_clip_note(clip, 960, 960, 62, 0.5f);
  daw_clip_note(clip, 1920, 960, 64, 0.5f);
  const uint32_t idx = daw_note_ex_key(clip, 1);
  daw_note_ex_add(clip, idx, DAW_EXPR_PITCH, 0, 0.0f);
  const int i = daw_note_ex_add(clip, idx, DAW_EXPR_PITCH, 480, -2.5f);

  clip->ex[i].shape = DAW_AUTO_HOLD;
  daw_note_ex_add(clip, idx, DAW_EXPR_TIMBRE, 100, 0.75f);
  daw_note_ex_add(clip, daw_note_ex_key(clip, 2), DAW_EXPR_PRESSURE, 0, 1.0f);

  return project;
}

static void test_file(void) {
  DAW_PROJECT *project = song();
  char err[256];
  char warn[256];
  char *text =
      project ? daw_project_text(project, NULL, err, sizeof err) : NULL;
  DAW_PROJECT *reloaded =
      text
          ? daw_project_parse(text, NULL, 0, err, sizeof err, warn, sizeof warn)
          : NULL;
  char *again =
      reloaded ? daw_project_text(reloaded, NULL, err, sizeof err) : NULL;
  const DAW_CLIP *clip = reloaded ? reloaded->tracks[0]->clips[0] : NULL;
  DAW_TEST_ASSERT(text && strstr(text, "\"expr\": [") &&
                      strstr(text, "[1, \"pitch\", 480, -2.5, 0, \"hold\"]") &&
                      again && !strcmp(text, again) && clip &&
                      clip->n_ex == 4 &&
                      daw_note_ex_value(clip, &clip->notes[1], DAW_EXPR_PITCH,
                                        900) == -2.5 &&
                      daw_note_ex_value(clip, &clip->notes[2],
                                        DAW_EXPR_PRESSURE, 0) == 1.0 &&
                      !daw_note_ex_has(clip, &clip->notes[0]),
                  "saved and read back: the same text, the curves on their "
                  "notes");
  /* a note the reader skips: the next keeps its curves */
  char *bad = text ? malloc(strlen(text) + 64) : NULL;
  const char *at = bad ? strstr(text, "[0, 960, 60,") : NULL;

  if (at) {
    const size_t pre = (size_t)(at - text);
    memcpy(bad, text, pre);
    strcpy(bad + pre, "[0, 960, 999,");
    strcat(bad, at + strlen("[0, 960, 60,"));
  }

  DAW_PROJECT *other =
      at ? daw_project_parse(bad, NULL, 0, err, sizeof err, warn, sizeof warn)
         : NULL;
  clip = other ? other->tracks[0]->clips[0] : NULL;
  DAW_TEST_ASSERT(
      clip && clip->n_notes == 2 && clip->notes[0].pitch == 62 &&
          daw_note_ex_value(clip, &clip->notes[0], DAW_EXPR_PITCH, 900) ==
              -2.5 &&
          daw_note_ex_value(clip, &clip->notes[1], DAW_EXPR_PRESSURE, 0) == 1.0,
      "a note skipped (pitch 999): the others keep theirs");
  daw_project_free(other);
  free(bad);
  /* none: no "expr" written */
  DAW_PROJECT *plain = daw_project_new(RATE);
  DAW_TRACK *track =
      plain ? daw_track_add(plain, "T", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *pc = track ? daw_clip_add(track, 0, 960) : NULL;

  if (pc) {
    daw_clip_note(pc, 0, 960, 60, 0.5f);
    daw_note_ex_key(pc, 0); /* a key, no points */
  }

  char *pt = pc ? daw_project_text(plain, NULL, err, sizeof err) : NULL;
  DAW_TEST_ASSERT(pt && !strstr(pt, "expr"), "no curves: no \"expr\"");
  free(pt);
  daw_project_free(plain);
  free(again);
  free(text);
  daw_project_free(reloaded);
  daw_project_free(project);
}

static void test_edits(void) {
  DAW_PROJECT *project = song();
  char err[256];

  if (!project) {
    DAW_TEST_ASSERT(0, "made");
    return;
  }

  DAW_CLIP *clip = project->tracks[0]->clips[0];
  /* a clip's copy; a split at beat 2: the second half's notes from 0 */
  DAW_CLIP *other_clip = daw_arr_clip_copy(clip);

  DAW_TEST_ASSERT(other_clip && other_clip->n_ex == 4 &&
                      daw_note_ex_value(other_clip, &other_clip->notes[1],
                                        DAW_EXPR_TIMBRE, 100) == 0.75,
                  "a clip copied: the curves with the notes");
  daw_clip_free(other_clip);
  DAW_HISTORY *history = daw_history_new(project, 10);
  daw_edit_begin(history, "Split", 0);
  DAW_CLIP *this_clip =
      daw_arr_split(history, project, project->tracks[0], clip, 960);

  daw_edit_end(history);
  DAW_TEST_ASSERT(this_clip && this_clip->n_notes == 2 &&
                      this_clip->notes[0].start == 0 &&
                      daw_note_ex_value(this_clip, &this_clip->notes[0],
                                        DAW_EXPR_PITCH, 900) == -2.5 &&
                      daw_note_ex_value(this_clip, &this_clip->notes[1],
                                        DAW_EXPR_PRESSURE, 0) == 1.0,
                  "split: the second half's notes keep their curves");
  daw_history_undo(history);
  daw_history_free(history);
  clip = project->tracks[0]->clips[0];
  /* the roll: notes 1 and 2 duplicated, all moved up a tone; undone */
  char *before = daw_project_text(project, NULL, err, sizeof err);
  DAW_HISTORY *undo_log = daw_history_new(project, 10);
  DAW_ROLL_SEL sel = {0};

  daw_roll_sel_fit(&sel, clip->n_notes);
  sel.on[1] = sel.on[2] = 1;
  daw_edit_begin(undo_log, "Duplicate", 0);
  daw_roll_duplicate(undo_log, clip, &sel);
  daw_edit_end(undo_log);
  int found = 0;

  for (size_t i = 0; i < clip->n_notes; i++) {
    found +=
        clip->notes[i].pitch == 62 &&
        daw_note_ex_value(clip, &clip->notes[i], DAW_EXPR_PITCH, 900) == -2.5;
  }

  daw_roll_sel_fit(&sel, clip->n_notes);
  memset(sel.on, 1, sel.n);
  daw_edit_begin(undo_log, "Move", 0);
  daw_roll_move(undo_log, clip, &sel, 0, 2);
  daw_edit_end(undo_log);
  int moved = 0;

  for (size_t i = 0; i < clip->n_notes; i++) {
    moved +=
        clip->notes[i].pitch == 64 &&
        daw_note_ex_value(clip, &clip->notes[i], DAW_EXPR_PITCH, 900) == -2.5;
  }

  DAW_TEST_ASSERT(found == 2 && moved == 2,
                  "the roll's duplicate: both bend; moved up, they still do");
  daw_history_undo(undo_log);
  daw_history_undo(undo_log);
  char *undone = daw_project_text(project, NULL, err, sizeof err);

  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone),
                  "undone twice: the text to the byte");
  free(undone);
  free(before);
  daw_roll_sel_free(&sel);
  daw_history_free(undo_log);
  daw_project_free(project);
}

int main(void) {
  test_model();
  test_file();
  test_edits();

  return daw_test_summary();
}
