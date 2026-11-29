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
  DAW_CLIP c = {0};
  daw_clip_note(&c, 0, 960, 60, 0.5f);
  daw_clip_note(&c, 960, 960, 64, 0.5f);
  const uint32_t k = daw_note_ex_key(&c, 1);
  DAW_TEST_ASSERT(k == 1 && c.notes[1].ex == 1 && daw_note_ex_key(&c, 1) == 1 &&
                      c.notes[0].ex == 0 && daw_note_ex_key(&c, 0) == 2,
                  "a note's key: made once, the clip's highest + 1");
  daw_note_ex_add(&c, k, DAW_EXPR_PITCH, 480, 2.0f);
  daw_note_ex_add(&c, k, DAW_EXPR_PITCH, 0, 0.0f);
  daw_note_ex_add(&c, k, DAW_EXPR_TIMBRE, 0, 3.0f);    /* clamped: 1 */
  daw_note_ex_add(&c, k, DAW_EXPR_PITCH, 960, -99.0f); /* clamped: -48 */
  daw_note_ex_add(&c, 2, DAW_EXPR_PRESSURE, 0, 0.25f);
  int sorted = c.n_ex == 5;
  for (size_t i = 1; sorted && i < c.n_ex; i++) {
    const DAW_NOTE_EXPR *a = &c.ex[i - 1], *b = &c.ex[i];
    sorted = a->note < b->note ||
             (a->note == b->note &&
              (a->dim < b->dim || (a->dim == b->dim && a->tick <= b->tick)));
  }
  DAW_TEST_ASSERT(sorted && daw_note_ex_add(&c, k, DAW_EXPRS, 0, 0) < 0 &&
                      daw_note_ex_add(&c, 0, DAW_EXPR_PITCH, 0, 0) < 0,
                  "kept by key, dimension and tick; no dimension past the "
                  "last, no key 0");
  const DAW_NOTE *n = &c.notes[1];
  DAW_TEST_ASSERT(
      daw_note_ex_value(&c, n, DAW_EXPR_PITCH, 240) == 1.0 &&
          daw_note_ex_value(&c, n, DAW_EXPR_PITCH, 480) == 2.0 &&
          daw_note_ex_value(&c, n, DAW_EXPR_PITCH, 960) == -48.0 &&
          daw_note_ex_value(&c, n, DAW_EXPR_PITCH, 5000) == -48.0 &&
          daw_note_ex_value(&c, n, DAW_EXPR_TIMBRE, 100) == 1.0 &&
          daw_note_ex_value(&c, n, DAW_EXPR_PRESSURE, 0) == 0.0 &&
          daw_note_ex_value(&c, &c.notes[0], DAW_EXPR_PRESSURE, 9) == 0.25,
      "the values: along a segment, held past the last, clamped, "
      "at rest with none");
  /* a jump: two at a tick, a third replacing the second */
  daw_note_ex_add(&c, k, DAW_EXPR_PITCH, 480, 5.0f);
  daw_note_ex_add(&c, k, DAW_EXPR_PITCH, 480, 7.0f);
  size_t first;
  DAW_TEST_ASSERT(daw_note_ex_lane(&c, k, DAW_EXPR_PITCH, &first) == 4 &&
                      daw_note_ex_value(&c, n, DAW_EXPR_PITCH, 480) == 7.0,
                  "a jump: two points at a tick, the third replaces the "
                  "second");
  /* copied: into its own clip (a new key, its points whole) */
  const size_t had = c.n_ex;
  DAW_TEST_ASSERT(
      daw_clip_note_copy(&c, &c, c.notes[1], 4000) && c.n_notes == 3 &&
          c.notes[2].ex == 3 && c.n_ex == had + 5 &&
          daw_note_ex_value(&c, &c.notes[2], DAW_EXPR_PITCH, 480) == 7.0,
      "copied into its own clip: a new key, its curves whole");
  /* the copy's curves its own */
  daw_note_ex_add(&c, 3, DAW_EXPR_PITCH, 100, 12.0f);
  DAW_TEST_ASSERT(daw_note_ex_value(&c, &c.notes[1], DAW_EXPR_PITCH, 100) !=
                      daw_note_ex_value(&c, &c.notes[2], DAW_EXPR_PITCH, 100),
                  "a copy's curve edited: the original's not");
  DAW_CLIP d = {0};
  DAW_TEST_ASSERT(daw_clip_note_copy(&d, &c, c.notes[0], 0) &&
                      d.notes[0].ex == 1 && d.n_ex == 1,
                  "into another clip: its key there");
  /* pruned: a deleted note's points */
  c.notes[1] = c.notes[2];
  c.n_notes = 2;
  DAW_TEST_ASSERT(daw_note_ex_prune(&c) == 5 && c.n_ex == had + 1,
                  "pruned: the deleted note's points (%zu left)", c.n_ex);
  free(c.notes);
  free(c.ex);
  free(d.notes);
  free(d.ex);
}

static DAW_PROJECT *song(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = p ? daw_track_add(p, "T", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *c = t ? daw_clip_add(t, 0, 3840) : NULL;
  if (!c) {
    daw_project_free(p);
    return NULL;
  }
  p->length = 3840;
  daw_clip_note(c, 0, 960, 60, 0.5f);
  daw_clip_note(c, 960, 960, 62, 0.5f);
  daw_clip_note(c, 1920, 960, 64, 0.5f);
  const uint32_t k = daw_note_ex_key(c, 1);
  daw_note_ex_add(c, k, DAW_EXPR_PITCH, 0, 0.0f);
  const int i = daw_note_ex_add(c, k, DAW_EXPR_PITCH, 480, -2.5f);
  c->ex[i].shape = DAW_AUTO_HOLD;
  daw_note_ex_add(c, k, DAW_EXPR_TIMBRE, 100, 0.75f);
  daw_note_ex_add(c, daw_note_ex_key(c, 2), DAW_EXPR_PRESSURE, 0, 1.0f);
  return p;
}

static void test_file(void) {
  DAW_PROJECT *p = song();
  char err[256], warn[256];
  char *text = p ? daw_project_text(p, NULL, err, sizeof err) : NULL;
  DAW_PROJECT *q = text ? daw_project_parse(text, NULL, 0, err, sizeof err,
                                            warn, sizeof warn)
                        : NULL;
  char *again = q ? daw_project_text(q, NULL, err, sizeof err) : NULL;
  const DAW_CLIP *c = q ? q->tracks[0]->clips[0] : NULL;
  DAW_TEST_ASSERT(
      text && strstr(text, "\"expr\": [") &&
          strstr(text, "[1, \"pitch\", 480, -2.5, 0, \"hold\"]") && again &&
          !strcmp(text, again) && c && c->n_ex == 4 &&
          daw_note_ex_value(c, &c->notes[1], DAW_EXPR_PITCH, 900) == -2.5 &&
          daw_note_ex_value(c, &c->notes[2], DAW_EXPR_PRESSURE, 0) == 1.0 &&
          !daw_note_ex_has(c, &c->notes[0]),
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
  DAW_PROJECT *r =
      at ? daw_project_parse(bad, NULL, 0, err, sizeof err, warn, sizeof warn)
         : NULL;
  c = r ? r->tracks[0]->clips[0] : NULL;
  DAW_TEST_ASSERT(
      c && c->n_notes == 2 && c->notes[0].pitch == 62 &&
          daw_note_ex_value(c, &c->notes[0], DAW_EXPR_PITCH, 900) == -2.5 &&
          daw_note_ex_value(c, &c->notes[1], DAW_EXPR_PRESSURE, 0) == 1.0,
      "a note skipped (pitch 999): the others keep theirs");
  daw_project_free(r);
  free(bad);
  /* none: no "expr" written */
  DAW_PROJECT *plain = daw_project_new(RATE);
  DAW_TRACK *t = plain ? daw_track_add(plain, "T", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *pc = t ? daw_clip_add(t, 0, 960) : NULL;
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
  daw_project_free(q);
  daw_project_free(p);
}

static void test_edits(void) {
  DAW_PROJECT *p = song();
  char err[256];
  if (!p) {
    DAW_TEST_ASSERT(0, "made");
    return;
  }
  DAW_CLIP *c = p->tracks[0]->clips[0];
  /* a clip's copy; a split at beat 2: the second half's notes from 0 */
  DAW_CLIP *d = daw_arr_clip_copy(c);
  DAW_TEST_ASSERT(
      d && d->n_ex == 4 &&
          daw_note_ex_value(d, &d->notes[1], DAW_EXPR_TIMBRE, 100) == 0.75,
      "a clip copied: the curves with the notes");
  daw_clip_free(d);
  DAW_HISTORY *hs = daw_history_new(p, 10);
  daw_edit_begin(hs, "Split", 0);
  DAW_CLIP *e = daw_arr_split(hs, p, p->tracks[0], c, 960);
  daw_edit_end(hs);
  DAW_TEST_ASSERT(
      e && e->n_notes == 2 && e->notes[0].start == 0 &&
          daw_note_ex_value(e, &e->notes[0], DAW_EXPR_PITCH, 900) == -2.5 &&
          daw_note_ex_value(e, &e->notes[1], DAW_EXPR_PRESSURE, 0) == 1.0,
      "split: the second half's notes keep their curves");
  daw_history_undo(hs);
  daw_history_free(hs);
  c = p->tracks[0]->clips[0];
  /* the roll: notes 1 and 2 duplicated, all moved up a tone; undone */
  char *before = daw_project_text(p, NULL, err, sizeof err);
  DAW_HISTORY *h = daw_history_new(p, 10);
  DAW_ROLL_SEL sel = {0};
  daw_roll_sel_fit(&sel, c->n_notes);
  sel.on[1] = sel.on[2] = 1;
  daw_edit_begin(h, "Duplicate", 0);
  daw_roll_duplicate(h, c, &sel);
  daw_edit_end(h);
  int found = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    found += c->notes[i].pitch == 62 &&
             daw_note_ex_value(c, &c->notes[i], DAW_EXPR_PITCH, 900) == -2.5;
  }
  daw_roll_sel_fit(&sel, c->n_notes);
  memset(sel.on, 1, sel.n);
  daw_edit_begin(h, "Move", 0);
  daw_roll_move(h, c, &sel, 0, 2);
  daw_edit_end(h);
  int moved = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    moved += c->notes[i].pitch == 64 &&
             daw_note_ex_value(c, &c->notes[i], DAW_EXPR_PITCH, 900) == -2.5;
  }
  DAW_TEST_ASSERT(found == 2 && moved == 2,
                  "the roll's duplicate: both bend; moved up, they still do");
  daw_history_undo(h);
  daw_history_undo(h);
  char *undone = daw_project_text(p, NULL, err, sizeof err);
  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone),
                  "undone twice: the text to the byte");
  free(undone);
  free(before);
  daw_roll_sel_free(&sel);
  daw_history_free(h);
  daw_project_free(p);
}

int main(void) {
  test_model();
  test_file();
  test_edits();
  return daw_test_summary();
}
