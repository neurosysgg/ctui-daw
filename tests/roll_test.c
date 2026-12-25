/* The piano roll's logic (d3c, src/ui/roll.c): the view, names, what a
 * cell hits, the selection, and the notes' edits -- each undone gives
 * back the project's text to the byte, redone what it became; Ableton's
 * rule for a pitch (what a note lands on gives way) kept by every one. */

#define _POSIX_C_SOURCE 200809L

#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/automation.h"
#include "engine/edit.h"
#include "import/project.h"
#include "ui/envelope.h"
#include "ui/roll.h"

#define RATE 48000
#define BEAT DAW_PPQN
#define BAR (4 * DAW_PPQN)

static char *text_of(const DAW_PROJECT *project) {
  char err[128];
  return daw_project_text(project, NULL, err, sizeof err);
}

typedef struct {
  DAW_PROJECT *p;
  DAW_HISTORY *h;
  char *before;
} CHECK;

static void start(CHECK *checks, const char *label) {
  checks->before = text_of(checks->p);
  daw_edit_begin(checks->h, label, 0);
}

static void check(CHECK *checks, const char *what) {
  daw_edit_end(checks->h);
  char *after = text_of(checks->p);
  int changed = after && checks->before && strcmp(after, checks->before);
  const char *label = daw_history_undo(checks->h);
  char *undone = text_of(checks->p);
  int ok_undo =
      label && undone && checks->before && !strcmp(undone, checks->before);
  const char *again = daw_history_redo(checks->h);
  char *redone = text_of(checks->p);
  int ok_redo = again && redone && after && !strcmp(redone, after);

  DAW_TEST_ASSERT(changed && ok_undo && ok_redo,
                  "%s: undone as it was, redone as it became", what);
  free(after);
  free(undone);
  free(redone);
  free(checks->before);
  checks->before = NULL;
}

/* the notes as "pitch@start+length" in order, a * for the selected */
static const char *notes(const DAW_CLIP *clip, const DAW_ROLL_SEL *sel) {
  static char buf[1024];
  size_t off = 0;

  buf[0] = '\0';
  for (size_t i = 0; i < clip->n_notes && off < sizeof buf; i++) {
    const DAW_NOTE *note = &clip->notes[i];
    off += (size_t)snprintf(
        buf + off, sizeof buf - off, "%s%s%u@%lld+%lld", i ? " " : "",
        sel && i < sel->n && sel->on[i] ? "*" : "", note->pitch,
        (long long)note->start, (long long)note->length);
  }

  return buf;
}

/* a track, a bar-long clip at bar 2: C3 on the beat, E3 on beat 2 for
 * two, G3 on beat 4 */
static DAW_PROJECT *project(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "A", DAW_TRACK_MIDI, -1);
  daw_chain_add(&track->chain, "daw.synth");
  DAW_CLIP *clip = daw_clip_add(track, BAR, BAR);

  daw_clip_note(clip, 0, BEAT, 60, 0.5f);
  daw_clip_note(clip, BEAT, 2 * BEAT, 64, 0.5f);
  daw_clip_note(clip, 3 * BEAT, BEAT, 67, 0.5f);
  project->length = 2 * BAR;

  return project;
}

static void test_view(void) {
  DAW_PROJECT *song = project();
  const DAW_CLIP *clip = song->tracks[0]->clips[0];
  DAW_ROLL_VIEW view;
  daw_roll_view_init(&view, clip, 12, 64);
  DAW_TEST_ASSERT(
      clip->length / view.time.zoom <= 64 &&
          clip->length / (view.time.zoom / 2) >= 64 && view.time.left == 0,
      "the clip across the columns (zoom %lld)", (long long)view.time.zoom);
  DAW_TEST_ASSERT(view.top == 70 && daw_roll_row_pitch(&view, 3) == 67 &&
                      daw_roll_pitch_row(&view, 60) == 10,
                  "its pitches (60..67) centred in 12 rows: G3 on row 3");
  char name[8];

  daw_roll_name(60, name, sizeof name);
  DAW_TEST_ASSERT(!strcmp(name, "C3"), "60 is C3 (Ableton's)");
  daw_roll_name(61, name, sizeof name);
  DAW_TEST_ASSERT(!strcmp(name, "C#3") && daw_roll_black(61) &&
                      !daw_roll_black(64),
                  "61 C#3, a black key; 64 white");
  daw_roll_name(0, name, sizeof name);
  DAW_TEST_ASSERT(!strcmp(name, "C-2"), "0 is C-2");
  daw_roll_reveal(&view, 80, 0, 12, 64);
  DAW_TEST_ASSERT(daw_roll_pitch_row(&view, 80) == 1, "80 revealed: a row in");
  daw_roll_reveal(&view, 0, 0, 12, 64);
  DAW_TEST_ASSERT(view.top == 11, "the bottom: the top stays a screen up");
  daw_roll_reveal(&view, 127, 0, 12, 64);
  DAW_TEST_ASSERT(view.top == 127, "the top: 127");
  DAW_CLIP empty = {.start = 0, .length = BAR};

  daw_roll_view_init(&view, &empty, 12, 32);
  DAW_TEST_ASSERT(view.top == 72, "an empty clip: C3's octave in view");
  daw_project_free(song);
}

static void test_hit(void) {
  DAW_PROJECT *song = project();
  const DAW_CLIP *clip = song->tracks[0]->clips[0];
  DAW_ROLL_VIEW view;
  daw_roll_view_init(&view, clip, 12, 64);
  view.time.zoom = BEAT / 4; /* a beat four columns */
  const int r64 = daw_roll_pitch_row(&view, 64);
  DAW_ROLL_HIT hit = daw_roll_hit(clip, &view, r64, 4);

  DAW_TEST_ASSERT(hit.kind == DAW_ROLL_HIT_NOTE_START && hit.note == 1 &&
                      hit.pitch == 64,
                  "E3's first column: its start");
  hit = daw_roll_hit(clip, &view, r64, 11);
  DAW_TEST_ASSERT(hit.kind == DAW_ROLL_HIT_NOTE_END, "its last: its end");
  hit = daw_roll_hit(clip, &view, r64, 7);
  DAW_TEST_ASSERT(hit.kind == DAW_ROLL_HIT_NOTE && hit.tick == 7 * BEAT / 4,
                  "inside: its body, the column's tick");
  hit = daw_roll_hit(clip, &view, r64, 12);
  DAW_TEST_ASSERT(hit.kind == DAW_ROLL_HIT_EMPTY && hit.note == -1,
                  "after it: empty");
  hit = daw_roll_hit(clip, &view, -1, 3);
  DAW_TEST_ASSERT(hit.kind == DAW_ROLL_HIT_NONE, "above the grid: nothing");
  DAW_TEST_ASSERT(daw_roll_note_at(clip, 64, 2 * BEAT) == 1 &&
                      daw_roll_note_at(clip, 64, 3 * BEAT) == -1 &&
                      daw_roll_note_at(clip, 60, 0) == 0,
                  "the note covering a tick (not its end)");
  daw_project_free(song);
}

static void test_edits(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_CLIP *clip = checks.p->tracks[0]->clips[0];
  DAW_ROLL_SEL sel = {0};

  start(&checks, "Add note");
  int at = daw_roll_add(checks.h, clip, &sel, 2 * BEAT, BEAT, 62, 0.8f, 1);

  DAW_TEST_ASSERT(at == 3 &&
                      !strcmp(notes(clip, &sel), "60@0+960 64@960+1920 "
                                                 "67@2880+960 *62@1920+960"),
                  "a D3 added on beat 3, selected: %s", notes(clip, &sel));
  check(&checks, "a note added");

  /* onto E3 (it starts inside the new one: out) and over G3's start */
  start(&checks, "Add note");
  at = daw_roll_add(checks.h, clip, &sel, BEAT / 2, 3 * BEAT, 64, 1.0f, 0);
  DAW_TEST_ASSERT(at >= 0 &&
                      !strcmp(notes(clip, &sel), "60@0+960 67@2880+960 "
                                                 "62@1920+960 64@480+2880"),
                  "an E3 over E3: the old one (starting inside) gone, "
                  "nothing selected: %s",
                  notes(clip, &sel));
  check(&checks, "a note over another");
  daw_history_undo(checks.h);
  daw_roll_sel_fit(&sel, clip->n_notes);
  daw_roll_sel_clear(&sel);

  /* C3 and E3 selected, moved a beat on and up two */
  sel.on[0] = sel.on[1] = 1;
  start(&checks, "Move notes");
  DAW_TEST_ASSERT(daw_roll_move(checks.h, clip, &sel, BEAT, 2) &&
                      !strcmp(notes(clip, &sel), "*62@960+960 *66@1920+1920 "
                                                 "67@2880+960 62@1920+960"),
                  "C3 and E3 a beat on, up two (the D3 on beat 3 after the "
                  "moved C3's end: kept): %s",
                  notes(clip, &sel));
  check(&checks, "notes moved");
  start(&checks, "Move notes");
  DAW_TEST_ASSERT(daw_roll_move(checks.h, clip, &sel, -10 * BEAT, 200) &&
                      !strcmp(notes(clip, &sel), "*123@0+960 *127@960+1920 "
                                                 "67@2880+960 62@1920+960"),
                  "too far: stopped as a block at the clip's start and 127: %s",
                  notes(clip, &sel));
  check(&checks, "notes moved to the edges");
  DAW_TEST_ASSERT(!daw_roll_move(checks.h, clip, &sel, -BEAT, 5),
                  "against both edges: nothing moves");
  daw_history_undo(checks.h);
  daw_history_undo(checks.h);
  daw_roll_sel_fit(&sel, clip->n_notes);

  start(&checks, "Resize notes");
  DAW_TEST_ASSERT(daw_roll_resize(checks.h, clip, &sel, -BEAT, BEAT / 4) &&
                      !strcmp(notes(clip, &sel), "*60@0+240 *64@960+960 "
                                                 "67@2880+960 62@1920+960"),
                  "a beat shorter, a 16th at least: %s", notes(clip, &sel));
  check(&checks, "notes shorter");
  start(&checks, "Resize notes");
  DAW_TEST_ASSERT(daw_roll_resize(checks.h, clip, &sel, 4 * BEAT, 1) &&
                      !strcmp(notes(clip, &sel), "*60@0+4080 *64@960+4800 "
                                                 "67@2880+960 62@1920+960"),
                  "four beats longer: G3 isn't their pitch, stays: %s",
                  notes(clip, &sel));
  check(&checks, "notes longer");
  daw_history_undo(checks.h);
  daw_history_undo(checks.h);

  start(&checks, "Trim notes");
  DAW_TEST_ASSERT(daw_roll_trim(checks.h, clip, &sel, BEAT / 2, BEAT / 4) &&
                      !strcmp(notes(clip, &sel), "*60@480+480 *64@1440+1440 "
                                                 "67@2880+960 62@1920+960"),
                  "starts half a beat later, the ends kept: %s",
                  notes(clip, &sel));
  check(&checks, "notes trimmed");
  daw_history_undo(checks.h);

  start(&checks, "Velocity");
  DAW_TEST_ASSERT(daw_roll_velocity(checks.h, clip, &sel, 0.25f, 1) &&
                      clip->notes[0].velocity == 0.75f &&
                      clip->notes[2].velocity == 0.5f,
                  "a quarter louder, the selected only");
  check(&checks, "velocities");
  start(&checks, "Velocity");
  DAW_TEST_ASSERT(daw_roll_velocity(checks.h, clip, &sel, 2.0f, 0) &&
                      clip->notes[0].velocity == 1.0f,
                  "set past the top: 1");
  check(&checks, "velocities set");
  daw_history_undo(checks.h);
  daw_history_undo(checks.h);

  start(&checks, "Duplicate notes");
  DAW_TEST_ASSERT(daw_roll_duplicate(checks.h, clip, &sel) &&
                      !strcmp(notes(clip, &sel), "60@0+960 64@960+1920 "
                                                 "67@2880+960 62@1920+960 "
                                                 "*60@2880+960 *64@3840+1920"),
                  "copies after their span (3 beats on), selected: %s",
                  notes(clip, &sel));
  check(&checks, "notes duplicated");
  daw_history_undo(checks.h);
  daw_roll_sel_fit(&sel, clip->n_notes);
  daw_roll_sel_clear(&sel);
  sel.on[0] = sel.on[1] = 1;

  /* off the grid, quantized to 16ths of the song (the clip at bar 2) */
  start(&checks, "Move notes");
  daw_roll_move(checks.h, clip, &sel, 100, 0);
  daw_edit_end(checks.h);
  free(checks.before);
  start(&checks, "Quantize");
  DAW_TEST_ASSERT(daw_roll_quantize(checks.h, clip, &sel, BEAT / 4) &&
                      clip->notes[0].start == 0 && clip->notes[1].start == BEAT,
                  "100 ticks off: back on the 16ths");
  check(&checks, "quantized");

  start(&checks, "Delete notes");
  DAW_TEST_ASSERT(daw_roll_remove(checks.h, clip, &sel) &&
                      !strcmp(notes(clip, &sel), "67@2880+960 62@1920+960") &&
                      !daw_roll_sel_count(&sel),
                  "the two deleted, G3 and D3 left");
  check(&checks, "notes deleted");
  DAW_TEST_ASSERT(!daw_roll_remove(checks.h, clip, &sel),
                  "none selected: nothing");

  daw_roll_sel_free(&sel);
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

static void test_key(void) {
  const int major = daw_scale_find("major");
  const int minor = daw_scale_find("Minor");

  DAW_TEST_ASSERT(major == 1 && minor == 2 && daw_scale_find("nope") < 0 &&
                      !strcmp(daw_key_name(9), "A") &&
                      !strcmp(daw_key_name(-1), "B"),
                  "scales by name (any case), roots' names");
  DAW_TEST_ASSERT(daw_scale_in(0, major, 64) && !daw_scale_in(0, major, 61) &&
                      daw_scale_in(9, minor, 60) &&
                      !daw_scale_in(9, minor, 61) && daw_scale_in(0, 0, 61),
                  "C major has E, not C#; A minor C; no scale has all");
  DAW_TEST_ASSERT(daw_scale_snap(0, major, 61, 0) == 60 &&
                      daw_scale_snap(0, major, 61, 1) == 62 &&
                      daw_scale_snap(0, major, 66, 0) == 65 &&
                      daw_scale_snap(0, major, 64, -1) == 64 &&
                      daw_scale_snap(1, major, 127, 1) == -1,
                  "snapped into C major: C# down to C (a tie), up to D");
  DAW_TEST_ASSERT(daw_scale_step(0, major, 60, 2) == 64 &&
                      daw_scale_step(0, major, 64, 1) == 65 &&
                      daw_scale_step(0, major, 61, 1) == 62 &&
                      daw_scale_step(0, major, 61, -1) == 60 &&
                      daw_scale_step(0, major, 60, -7) == 48 &&
                      daw_scale_step(0, major, 127, 1) == -1,
                  "degrees: C up two is E, E up one F, C# a step to D or C, "
                  "down an octave is 7");

  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_CLIP *clip = checks.p->tracks[0]->clips[0];
  DAW_ROLL_SEL sel = {0};

  daw_roll_sel_fit(&sel, clip->n_notes);
  memset(sel.on, 1, clip->n_notes);
  start(&checks, "Transpose notes");
  DAW_TEST_ASSERT(daw_roll_move_key(checks.h, clip, &sel, 0, 1, 0, major) &&
                      !strcmp(notes(clip, &sel), "*62@0+960 *65@960+1920 "
                                                 "*69@2880+960"),
                  "C, E, G a degree up in C major: D, F, A (%s)",
                  notes(clip, &sel));
  check(&checks, "a transpose in key");
  start(&checks, "Transpose notes");
  DAW_TEST_ASSERT(!daw_roll_move_key(checks.h, clip, &sel, 0, 60, 0, major),
                  "past 127: nothing moves");
  daw_edit_end(checks.h);
  free(checks.before);

  /* C#, F# in D major stay; G# goes to G (a tie: below) */
  sel.on[0] = sel.on[1] = sel.on[2] = 0;
  clip->notes[0].pitch = 61;
  clip->notes[1].pitch = 66;
  clip->notes[2].pitch = 68;
  sel.on[0] = sel.on[1] = sel.on[2] = 1;
  start(&checks, "Fit to key");
  DAW_TEST_ASSERT(daw_roll_fit_key(checks.h, clip, &sel, 2, major) == 1 &&
                      clip->notes[2].pitch == 67 && clip->notes[0].pitch == 61,
                  "fit to D major: only G# moves, to G");
  check(&checks, "notes fitted to a key");
  daw_roll_sel_free(&sel);
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

/* a rubber band over notes, and notes copied from one clip to another */
static void test_band(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *track =
      project ? daw_track_add(project, "t", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *clip = track ? daw_clip_add(track, 0, 8 * DAW_PPQN) : NULL;
  DAW_CLIP *other_clip =
      track ? daw_clip_add(track, 8 * DAW_PPQN, 8 * DAW_PPQN) : NULL;
  DAW_HISTORY *history = project ? daw_history_new(project, 8) : NULL;

  if (!clip || !other_clip || !history) {
    DAW_TEST_ASSERT(0, "made");
    daw_history_free(history);
    daw_project_free(project);

    return;
  }

  daw_clip_note(clip, 0, DAW_PPQN, 60, 0.5f);
  daw_clip_note(clip, DAW_PPQN, DAW_PPQN, 64, 0.6f);
  daw_clip_note(clip, 2 * DAW_PPQN, DAW_PPQN, 72, 0.7f);
  DAW_ROLL_SEL sel = {0};
  DAW_ROLL_SEL base = {0};
  DAW_ROLL_SEL to = {0};

  DAW_TEST_ASSERT(daw_roll_band(clip, &sel, NULL, DAW_PPQN / 2, DAW_PPQN + 1,
                                66, 59) == 2 &&
                      sel.on[0] && sel.on[1] && !sel.on[2],
                  "overlapping, the corners either way round");
  DAW_TEST_ASSERT(
      daw_roll_band(clip, &sel, NULL, DAW_PPQN, 2 * DAW_PPQN, 60, 64) == 1 &&
          sel.on[1],
      "a note ending at the band's edge isn't in it");
  daw_roll_sel_fit(&base, clip->n_notes);
  base.on[2] = 1;
  DAW_TEST_ASSERT(daw_roll_band(clip, &sel, &base, 0, 1, 60, 60) == 2 &&
                      sel.on[0] && sel.on[2],
                  "over what was selected");
  DAW_CLIP *board = daw_roll_copy(clip, &sel);

  DAW_TEST_ASSERT(board && board->n_notes == 2 && board->notes[0].start == 0 &&
                      board->notes[1].start == 2 * DAW_PPQN &&
                      board->notes[1].pitch == 72,
                  "a copy, from the first note's start");
  daw_edit_begin(history, "Paste", 0);
  daw_roll_sel_fit(&to, other_clip->n_notes);
  DAW_TEST_ASSERT(daw_roll_paste(history, other_clip, &to, board, DAW_PPQN) &&
                      other_clip->n_notes == 2 &&
                      daw_roll_sel_count(&to) == 2 &&
                      other_clip->notes[0].start == DAW_PPQN &&
                      other_clip->notes[1].start == 3 * DAW_PPQN,
                  "pasted into another clip at a tick, selected");
  daw_edit_end(history);
  daw_history_undo(history);
  DAW_TEST_ASSERT(other_clip->n_notes == 0, "undone");
  daw_clip_free(board);
  daw_roll_sel_free(&sel);
  daw_roll_sel_free(&base);
  daw_roll_sel_free(&to);
  daw_history_free(history);
  daw_project_free(project);
}

/* m2: a clip's controller lanes in the roll -- listed in the clip's order,
 * named, their values as sent, the new-lane menu; edited as an envelope
 * with no history of its own, stored back as one undo step */
static void test_lanes(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_CLIP *clip = daw_clip_add(track, 0, 4 * DAW_PPQN);

  daw_clip_ctl_add(clip, DAW_EV_BEND, 0, 0, 0.5f);
  daw_clip_ctl_add(clip, DAW_EV_CC, 74, 0, 0.0f);
  daw_clip_ctl_add(clip, DAW_EV_CC, 74, 960, 1.0f);
  DAW_ROLL_LANE ls[8];
  const int count = daw_roll_lanes(clip, ls, 8);
  DAW_TEST_ASSERT(count == 2 && ls[0].kind == DAW_EV_CC && ls[0].number == 74 &&
                      ls[1].kind == DAW_EV_BEND,
                  "two lanes, in the clip's order (the CCs first)");
  char name_a[48];
  char name_b[48];
  char value[16];
  char w[16];

  daw_roll_lane_name(ls[0], 0, name_a, sizeof name_a);
  daw_roll_lane_name(ls[0], 1, name_b, sizeof name_b);
  DAW_TEST_ASSERT(!strcmp(name_a, "CC 74 Cutoff") && !strcmp(name_b, "CC74"),
                  "named: \"%s\", briefly \"%s\"", name_a, name_b);
  daw_roll_lane_name((DAW_ROLL_LANE){DAW_EV_CC, 20}, 0, name_a, sizeof name_a);
  DAW_TEST_ASSERT(!strcmp(name_a, "CC 20"), "an unnamed CC its number (%s)",
                  name_a);
  daw_roll_lane_text(ls[1], 0.5, value, sizeof value);
  daw_roll_lane_text(ls[1], 0.0, w, sizeof w);
  daw_roll_lane_text(ls[0], 1.0, name_a, sizeof name_a);
  DAW_TEST_ASSERT(!strcmp(value, "+0") && !strcmp(w, "-8192") &&
                      !strcmp(name_a, "127"),
                  "values as sent: a bend at rest +0, its low end -8192, a "
                  "CC's top 127");
  /* RPN / NRPN lanes: named by number (an NRPN's MSB:LSB too), their
   * values the data entry's MSB, the LSB after it where there is one */
  daw_roll_lane_name((DAW_ROLL_LANE){DAW_EV_RPN, 0}, 0, name_a, sizeof name_a);
  daw_roll_lane_name((DAW_ROLL_LANE){DAW_EV_NRPN, 1234}, 0, name_b,
                     sizeof name_b);
  daw_roll_lane_text((DAW_ROLL_LANE){DAW_EV_RPN, 0}, 1536.0 / 16383.0, value,
                     sizeof value);
  daw_roll_lane_text((DAW_ROLL_LANE){DAW_EV_NRPN, 1234}, 8197.0 / 16383.0, w,
                     sizeof w);
  DAW_TEST_ASSERT(!strcmp(name_a, "RPN 0 Bend range") &&
                      !strcmp(name_b, "NRPN 1234 (9:82)") &&
                      !strcmp(value, "12") && !strcmp(w, "64:5"),
                  "\"%s\", \"%s\": values \"%s\", \"%s\"", name_a, name_b,
                  value, w);
  DAW_ROLL_LANE typed[6];
  const char *const TYPED[6] = {"74",    "cc 74",     " CC14 1 ",
                                "rpn 0", "nrpn 9:82", "NRPN 1234"};
  int parsed = 1;

  for (int i = 0; i < 6; i++) {
    parsed &= daw_roll_lane_parse(TYPED[i], &typed[i]);
  }

  DAW_ROLL_LANE no;
  DAW_TEST_ASSERT(
      parsed && typed[0].kind == DAW_EV_CC && typed[0].number == 74 &&
          typed[1].number == 74 && typed[2].kind == DAW_EV_CC14 &&
          typed[2].number == 1 && typed[3].kind == DAW_EV_RPN &&
          typed[3].number == 0 && typed[4].kind == DAW_EV_NRPN &&
          typed[4].number == 1234 && typed[5].number == 1234 &&
          !daw_roll_lane_parse("128", &no) &&
          !daw_roll_lane_parse("cc14 32", &no) &&
          !daw_roll_lane_parse("nrpn 16384", &no) &&
          !daw_roll_lane_parse("nrpn 128:0", &no) &&
          !daw_roll_lane_parse("cc 74:1", &no) &&
          !daw_roll_lane_parse("rpn", &no) && !daw_roll_lane_parse("", &no),
      "typed: a CC, cc14, rpn, nrpn by number or MSB:LSB; "
      "past their ranges refused");

  int menu_len;
  const DAW_ROLL_LANE *menu = daw_roll_lane_menu(&menu_len);

  DAW_TEST_ASSERT(menu_len > 3 && menu[0].kind == DAW_EV_BEND &&
                      menu[2].kind == DAW_EV_PROGRAM &&
                      menu[3].kind == DAW_EV_SYSEX &&
                      menu[4].kind == DAW_EV_EXPR && menu[4].number == 0 &&
                      menu[4 + DAW_EXPRS].kind == DAW_EV_CC &&
                      menu[4 + DAW_EXPRS].number == 1,
                  "the menu: bend, pressure, program, SysEx, a note's "
                  "curves, then the CCs from the mod wheel");
  DAW_TEST_ASSERT(daw_roll_lane_rest(ls[1]) == 0.5f &&
                      daw_roll_lane_rest(ls[0]) == 0.0f,
                  "a new bend at rest, a CC at 0");
  DAW_HISTORY *history = daw_history_new(project, 8);
  DAW_ENVELOPE env;
  DAW_TEST_ASSERT(daw_roll_lane_env(clip, ls[0], &env) && env.n_points == 2 &&
                      env.points[1].tick == 960 && env.points[1].value == 1.0f,
                  "the lane as an envelope: its two points");
  daw_ui_env_add(NULL, &env, 480, 0.25f);
  daw_ui_env_set_shape(NULL, &env, 0, DAW_AUTO_HOLD);
  daw_edit_begin(history, "Lane point", 0);
  const int stored = daw_roll_lane_store(history, clip, ls[0], &env);

  daw_edit_end(history);
  free(env.points);
  size_t first;
  DAW_TEST_ASSERT(stored &&
                      daw_clip_ctl_lane(clip, DAW_EV_CC, 74, &first) == 3 &&
                      clip->ctls[first + 1].tick == 480 &&
                      clip->ctls[first].shape == DAW_AUTO_HOLD &&
                      clip->n_ctls == 4 && clip->ctls[3].kind == DAW_EV_BEND,
                  "stored back: three points, the hold, the bend's lane "
                  "untouched");
  daw_history_undo(history);
  DAW_TEST_ASSERT(daw_clip_ctl_lane(clip, DAW_EV_CC, 74, &first) == 2 &&
                      clip->n_ctls == 3 &&
                      clip->ctls[0].shape == DAW_AUTO_CURVE,
                  "undone: one step, the lane as it was");
  DAW_ENVELOPE none;
  daw_roll_lane_env(clip, (DAW_ROLL_LANE){DAW_EV_PRESSURE, 0}, &none);
  daw_ui_env_add(NULL, &none, 0, 1.0f);
  daw_edit_begin(history, "Lane point", 0);
  daw_roll_lane_store(history, clip, (DAW_ROLL_LANE){DAW_EV_PRESSURE, 0},
                      &none);
  daw_edit_end(history);
  free(none.points);
  DAW_TEST_ASSERT(clip->n_ctls == 4 && clip->ctls[3].kind == DAW_EV_PRESSURE &&
                      clip->ctls[2].kind == DAW_EV_BEND,
                  "a new lane where its kind goes (after the bend)");
  daw_history_free(history);
  daw_project_free(project);
}

/* m7 e4: a note's curves in the roll -- the note the lane shows, its
 * curve as an envelope (the clip's ticks, values 0..1) stored back as one
 * undo step and kept to the note, the pitch's span, the clipboard carrying
 * them, a deleted note's going with it */
static void test_expr(void) {
  DAW_PROJECT *song = project(); /* C3 @0+1, E3 @1+2, G3 @3+1 (beats) */
  DAW_HISTORY *history = daw_history_new(song, 16);
  DAW_CLIP *clip = song->tracks[0]->clips[0];
  DAW_TRACK *track = song->tracks[0];
  DAW_CLIP *other_clip = daw_clip_add(track, 4 * BAR, BAR);
  DAW_ROLL_SEL sel = {0};
  DAW_ROLL_SEL to = {0};

  daw_roll_sel_fit(&sel, clip->n_notes);
  DAW_TEST_ASSERT(daw_roll_expr_note(clip, &sel, 64, BEAT + 10) == 1 &&
                      daw_roll_expr_note(clip, &sel, 64, 10) == -1,
                  "nothing selected: the note at the cursor, or none");
  sel.on[0] = 1;
  DAW_TEST_ASSERT(daw_roll_expr_note(clip, &sel, 64, BEAT + 10) == 0,
                  "one selected: it, wherever the cursor is");
  sel.on[2] = 1;
  DAW_TEST_ASSERT(daw_roll_expr_note(clip, &sel, 64, BEAT + 10) == 1,
                  "two: the cursor's again");
  daw_roll_sel_clear(&sel);

  DAW_ENVELOPE env;
  DAW_TEST_ASSERT(daw_roll_expr_env(clip, 1, DAW_EXPR_PITCH, &env) &&
                      !env.n_points &&
                      daw_roll_expr_at(clip, 1, DAW_EXPR_PITCH, BEAT) == 0.5,
                  "an empty curve: no points, at rest (a pitch's middle)");
  daw_ui_env_add(NULL, &env, BEAT, 1.0f);           /* its start, +12 */
  daw_ui_env_add(NULL, &env, 3 * BEAT + 100, 0.5f); /* past its end, 0 */
  CHECK checks = {song, history, NULL};

  start(&checks, "Curve");
  DAW_TEST_ASSERT(daw_roll_expr_store(history, clip, 1, DAW_EXPR_PITCH, &env),
                  "stored");
  check(&checks, "a curve stored");
  free(env.points);
  size_t first;
  const size_t len =
      daw_note_ex_lane(clip, clip->notes[1].ex, DAW_EXPR_PITCH, &first);
  DAW_TEST_ASSERT(clip->notes[1].ex && len == 2 && clip->ex[first].tick == 0 &&
                      clip->ex[first].value == 12.0f &&
                      clip->ex[first + 1].tick == 2 * BEAT &&
                      clip->ex[first + 1].value == 0.0f,
                  "from the note's start: +12 at it, 0 at its end (kept to "
                  "it)");
  char value[16];

  daw_roll_expr_text(clip, 1, DAW_EXPR_PITCH, BEAT, value, sizeof value);
  DAW_TEST_ASSERT(
      daw_roll_expr_at(clip, 1, DAW_EXPR_PITCH, BEAT) == 1.0 &&
          !strcmp(value, "+12.0") &&
          daw_roll_expr_step(clip, 1, DAW_EXPR_PITCH, 0) == 1.0f / 24.0f,
      "+-12 across: +12 the top (\"%s\"), a semitone a 24th", value);
  daw_note_ex_add(clip, clip->notes[1].ex, DAW_EXPR_PITCH, BEAT, 24.0f);
  DAW_TEST_ASSERT(daw_roll_expr_at(clip, 1, DAW_EXPR_PITCH, 2 * BEAT) == 0.75 &&
                      daw_roll_expr_step(clip, 1, DAW_EXPR_PITCH, 1) ==
                          0.125f / 96.0f,
                  "a point past 12: +-48 across");
  daw_note_ex_add(clip, clip->notes[1].ex, DAW_EXPR_PRESSURE, 0, 0.5f);
  daw_roll_expr_text(clip, 1, DAW_EXPR_PRESSURE, BEAT, value, sizeof value);
  DAW_TEST_ASSERT(!strcmp(value, "50%") &&
                      daw_roll_expr_at(clip, 1, DAW_EXPR_PRESSURE, BEAT) == 0.5,
                  "a pressure as it is (\"%s\")", value);
  DAW_ROLL_LANE ls[8];
  char name_a[32];
  char name_b[32];
  const int nl = daw_roll_lanes(clip, ls, 8);

  daw_roll_lane_name(ls[0], 0, name_a, sizeof name_a);
  daw_roll_lane_name(ls[1], 1, name_b, sizeof name_b);
  DAW_TEST_ASSERT(
      nl == 2 && ls[0].kind == DAW_EV_EXPR && ls[0].number == DAW_EXPR_PITCH &&
          ls[1].number == DAW_EXPR_PRESSURE && !strcmp(name_a, "Note pitch") &&
          !strcmp(name_b, "NPrs"),
      "listed by the dimensions any note has (\"%s\", \"%s\")", name_a, name_b);

  sel.on[1] = 1;
  DAW_CLIP *board = daw_roll_copy(clip, &sel);

  daw_edit_begin(history, "Paste", 0);
  daw_roll_sel_fit(&to, other_clip->n_notes);
  const int pasted =
      board && daw_roll_paste(history, other_clip, &to, board, BEAT);

  daw_edit_end(history);
  DAW_TEST_ASSERT(pasted && board->n_ex == 4 && other_clip->n_notes == 1 &&
                      other_clip->n_ex == 4 && other_clip->notes[0].ex &&
                      daw_note_ex_value(other_clip, &other_clip->notes[0],
                                        DAW_EXPR_PITCH, 0) == 12.0 &&
                      daw_note_ex_value(other_clip, &other_clip->notes[0],
                                        DAW_EXPR_PRESSURE, 0) == 0.5,
                  "copied and pasted with its curves");
  daw_clip_free(board);

  start(&checks, "Delete");
  daw_roll_remove(history, clip, &sel);
  check(&checks, "a note with curves deleted");
  DAW_TEST_ASSERT(clip->n_notes == 2 && clip->n_ex == 0,
                  "its curves gone with it");
  daw_history_undo(history);
  DAW_TEST_ASSERT(clip->n_notes == 3 && clip->n_ex == 4 && clip->notes[1].ex,
                  "undone: back with them");
  daw_roll_sel_free(&sel);
  daw_roll_sel_free(&to);
  daw_history_free(history);
  daw_project_free(song);
}

int main(void) {
  test_expr();
  test_lanes();
  test_band();
  test_view();
  test_key();
  test_hit();
  test_edits();

  return daw_test_summary();
}
