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

static char *text_of(const DAW_PROJECT *p) {
  char err[128];
  return daw_project_text(p, NULL, err, sizeof err);
}

typedef struct {
  DAW_PROJECT *p;
  DAW_HISTORY *h;
  char *before;
} CHECK;

static void start(CHECK *c, const char *label) {
  c->before = text_of(c->p);
  daw_edit_begin(c->h, label, 0);
}

static void check(CHECK *c, const char *what) {
  daw_edit_end(c->h);
  char *after = text_of(c->p);
  int changed = after && c->before && strcmp(after, c->before);
  const char *label = daw_history_undo(c->h);
  char *undone = text_of(c->p);
  int ok_undo = label && undone && c->before && !strcmp(undone, c->before);
  const char *again = daw_history_redo(c->h);
  char *redone = text_of(c->p);
  int ok_redo = again && redone && after && !strcmp(redone, after);
  DAW_TEST_ASSERT(changed && ok_undo && ok_redo,
                  "%s: undone as it was, redone as it became", what);
  free(after);
  free(undone);
  free(redone);
  free(c->before);
  c->before = NULL;
}

/* the notes as "pitch@start+length" in order, a * for the selected */
static const char *notes(const DAW_CLIP *c, const DAW_ROLL_SEL *s) {
  static char buf[1024];
  size_t o = 0;
  buf[0] = '\0';
  for (size_t i = 0; i < c->n_notes && o < sizeof buf; i++) {
    const DAW_NOTE *n = &c->notes[i];
    o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%s%u@%lld+%lld",
                          i ? " " : "", s && i < s->n && s->on[i] ? "*" : "",
                          n->pitch, (long long)n->start, (long long)n->length);
  }
  return buf;
}

/* a track, a bar-long clip at bar 2: C3 on the beat, E3 on beat 2 for
 * two, G3 on beat 4 */
static DAW_PROJECT *project(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "A", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "daw.synth");
  DAW_CLIP *c = daw_clip_add(t, BAR, BAR);
  daw_clip_note(c, 0, BEAT, 60, 0.5f);
  daw_clip_note(c, BEAT, 2 * BEAT, 64, 0.5f);
  daw_clip_note(c, 3 * BEAT, BEAT, 67, 0.5f);
  p->length = 2 * BAR;
  return p;
}

static void test_view(void) {
  DAW_PROJECT *p = project();
  const DAW_CLIP *c = p->tracks[0]->clips[0];
  DAW_ROLL_VIEW v;
  daw_roll_view_init(&v, c, 12, 64);
  DAW_TEST_ASSERT(c->length / v.time.zoom <= 64 &&
                      c->length / (v.time.zoom / 2) >= 64 && v.time.left == 0,
                  "the clip across the columns (zoom %lld)",
                  (long long)v.time.zoom);
  DAW_TEST_ASSERT(v.top == 70 && daw_roll_row_pitch(&v, 3) == 67 &&
                      daw_roll_pitch_row(&v, 60) == 10,
                  "its pitches (60..67) centred in 12 rows: G3 on row 3");
  char n[8];
  daw_roll_name(60, n, sizeof n);
  DAW_TEST_ASSERT(!strcmp(n, "C3"), "60 is C3 (Ableton's)");
  daw_roll_name(61, n, sizeof n);
  DAW_TEST_ASSERT(!strcmp(n, "C#3") && daw_roll_black(61) &&
                      !daw_roll_black(64),
                  "61 C#3, a black key; 64 white");
  daw_roll_name(0, n, sizeof n);
  DAW_TEST_ASSERT(!strcmp(n, "C-2"), "0 is C-2");
  daw_roll_reveal(&v, 80, 0, 12, 64);
  DAW_TEST_ASSERT(daw_roll_pitch_row(&v, 80) == 1, "80 revealed: a row in");
  daw_roll_reveal(&v, 0, 0, 12, 64);
  DAW_TEST_ASSERT(v.top == 11, "the bottom: the top stays a screen up");
  daw_roll_reveal(&v, 127, 0, 12, 64);
  DAW_TEST_ASSERT(v.top == 127, "the top: 127");
  DAW_CLIP empty = {.start = 0, .length = BAR};
  daw_roll_view_init(&v, &empty, 12, 32);
  DAW_TEST_ASSERT(v.top == 72, "an empty clip: C3's octave in view");
  daw_project_free(p);
}

static void test_hit(void) {
  DAW_PROJECT *p = project();
  const DAW_CLIP *c = p->tracks[0]->clips[0];
  DAW_ROLL_VIEW v;
  daw_roll_view_init(&v, c, 12, 64);
  v.time.zoom = BEAT / 4; /* a beat four columns */
  const int r64 = daw_roll_pitch_row(&v, 64);
  DAW_ROLL_HIT h = daw_roll_hit(c, &v, r64, 4);
  DAW_TEST_ASSERT(h.kind == DAW_ROLL_HIT_NOTE_START && h.note == 1 &&
                      h.pitch == 64,
                  "E3's first column: its start");
  h = daw_roll_hit(c, &v, r64, 11);
  DAW_TEST_ASSERT(h.kind == DAW_ROLL_HIT_NOTE_END, "its last: its end");
  h = daw_roll_hit(c, &v, r64, 7);
  DAW_TEST_ASSERT(h.kind == DAW_ROLL_HIT_NOTE && h.tick == 7 * BEAT / 4,
                  "inside: its body, the column's tick");
  h = daw_roll_hit(c, &v, r64, 12);
  DAW_TEST_ASSERT(h.kind == DAW_ROLL_HIT_EMPTY && h.note == -1,
                  "after it: empty");
  h = daw_roll_hit(c, &v, -1, 3);
  DAW_TEST_ASSERT(h.kind == DAW_ROLL_HIT_NONE, "above the grid: nothing");
  DAW_TEST_ASSERT(daw_roll_note_at(c, 64, 2 * BEAT) == 1 &&
                      daw_roll_note_at(c, 64, 3 * BEAT) == -1 &&
                      daw_roll_note_at(c, 60, 0) == 0,
                  "the note covering a tick (not its end)");
  daw_project_free(p);
}

static void test_edits(void) {
  CHECK k = {project(), NULL, NULL};
  k.h = daw_history_new(k.p, 100);
  DAW_CLIP *c = k.p->tracks[0]->clips[0];
  DAW_ROLL_SEL s = {0};

  start(&k, "Add note");
  int at = daw_roll_add(k.h, c, &s, 2 * BEAT, BEAT, 62, 0.8f, 1);
  DAW_TEST_ASSERT(at == 3 && !strcmp(notes(c, &s), "60@0+960 64@960+1920 "
                                                   "67@2880+960 *62@1920+960"),
                  "a D3 added on beat 3, selected: %s", notes(c, &s));
  check(&k, "a note added");

  /* onto E3 (it starts inside the new one: out) and over G3's start */
  start(&k, "Add note");
  at = daw_roll_add(k.h, c, &s, BEAT / 2, 3 * BEAT, 64, 1.0f, 0);
  DAW_TEST_ASSERT(at >= 0 && !strcmp(notes(c, &s), "60@0+960 67@2880+960 "
                                                   "62@1920+960 64@480+2880"),
                  "an E3 over E3: the old one (starting inside) gone, "
                  "nothing selected: %s",
                  notes(c, &s));
  check(&k, "a note over another");
  daw_history_undo(k.h);
  daw_roll_sel_fit(&s, c->n_notes);
  daw_roll_sel_clear(&s);

  /* C3 and E3 selected, moved a beat on and up two */
  s.on[0] = s.on[1] = 1;
  start(&k, "Move notes");
  DAW_TEST_ASSERT(daw_roll_move(k.h, c, &s, BEAT, 2) &&
                      !strcmp(notes(c, &s), "*62@960+960 *66@1920+1920 "
                                            "67@2880+960 62@1920+960"),
                  "C3 and E3 a beat on, up two (the D3 on beat 3 after the "
                  "moved C3's end: kept): %s",
                  notes(c, &s));
  check(&k, "notes moved");
  start(&k, "Move notes");
  DAW_TEST_ASSERT(daw_roll_move(k.h, c, &s, -10 * BEAT, 200) &&
                      !strcmp(notes(c, &s), "*123@0+960 *127@960+1920 "
                                            "67@2880+960 62@1920+960"),
                  "too far: stopped as a block at the clip's start and 127: %s",
                  notes(c, &s));
  check(&k, "notes moved to the edges");
  DAW_TEST_ASSERT(!daw_roll_move(k.h, c, &s, -BEAT, 5),
                  "against both edges: nothing moves");
  daw_history_undo(k.h);
  daw_history_undo(k.h);
  daw_roll_sel_fit(&s, c->n_notes);

  start(&k, "Resize notes");
  DAW_TEST_ASSERT(daw_roll_resize(k.h, c, &s, -BEAT, BEAT / 4) &&
                      !strcmp(notes(c, &s), "*60@0+240 *64@960+960 "
                                            "67@2880+960 62@1920+960"),
                  "a beat shorter, a 16th at least: %s", notes(c, &s));
  check(&k, "notes shorter");
  start(&k, "Resize notes");
  DAW_TEST_ASSERT(daw_roll_resize(k.h, c, &s, 4 * BEAT, 1) &&
                      !strcmp(notes(c, &s), "*60@0+4080 *64@960+4800 "
                                            "67@2880+960 62@1920+960"),
                  "four beats longer: G3 isn't their pitch, stays: %s",
                  notes(c, &s));
  check(&k, "notes longer");
  daw_history_undo(k.h);
  daw_history_undo(k.h);

  start(&k, "Trim notes");
  DAW_TEST_ASSERT(daw_roll_trim(k.h, c, &s, BEAT / 2, BEAT / 4) &&
                      !strcmp(notes(c, &s), "*60@480+480 *64@1440+1440 "
                                            "67@2880+960 62@1920+960"),
                  "starts half a beat later, the ends kept: %s", notes(c, &s));
  check(&k, "notes trimmed");
  daw_history_undo(k.h);

  start(&k, "Velocity");
  DAW_TEST_ASSERT(daw_roll_velocity(k.h, c, &s, 0.25f, 1) &&
                      c->notes[0].velocity == 0.75f &&
                      c->notes[2].velocity == 0.5f,
                  "a quarter louder, the selected only");
  check(&k, "velocities");
  start(&k, "Velocity");
  DAW_TEST_ASSERT(daw_roll_velocity(k.h, c, &s, 2.0f, 0) &&
                      c->notes[0].velocity == 1.0f,
                  "set past the top: 1");
  check(&k, "velocities set");
  daw_history_undo(k.h);
  daw_history_undo(k.h);

  start(&k, "Duplicate notes");
  DAW_TEST_ASSERT(daw_roll_duplicate(k.h, c, &s) &&
                      !strcmp(notes(c, &s), "60@0+960 64@960+1920 "
                                            "67@2880+960 62@1920+960 "
                                            "*60@2880+960 *64@3840+1920"),
                  "copies after their span (3 beats on), selected: %s",
                  notes(c, &s));
  check(&k, "notes duplicated");
  daw_history_undo(k.h);
  daw_roll_sel_fit(&s, c->n_notes);
  daw_roll_sel_clear(&s);
  s.on[0] = s.on[1] = 1;

  /* off the grid, quantized to 16ths of the song (the clip at bar 2) */
  start(&k, "Move notes");
  daw_roll_move(k.h, c, &s, 100, 0);
  daw_edit_end(k.h);
  free(k.before);
  start(&k, "Quantize");
  DAW_TEST_ASSERT(daw_roll_quantize(k.h, c, &s, BEAT / 4) &&
                      c->notes[0].start == 0 && c->notes[1].start == BEAT,
                  "100 ticks off: back on the 16ths");
  check(&k, "quantized");

  start(&k, "Delete notes");
  DAW_TEST_ASSERT(daw_roll_remove(k.h, c, &s) &&
                      !strcmp(notes(c, &s), "67@2880+960 62@1920+960") &&
                      !daw_roll_sel_count(&s),
                  "the two deleted, G3 and D3 left");
  check(&k, "notes deleted");
  DAW_TEST_ASSERT(!daw_roll_remove(k.h, c, &s), "none selected: nothing");

  daw_roll_sel_free(&s);
  daw_history_free(k.h);
  daw_project_free(k.p);
}

static void test_key(void) {
  const int major = daw_scale_find("major"), minor = daw_scale_find("Minor");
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

  CHECK k = {project(), NULL, NULL};
  k.h = daw_history_new(k.p, 100);
  DAW_CLIP *c = k.p->tracks[0]->clips[0];
  DAW_ROLL_SEL s = {0};
  daw_roll_sel_fit(&s, c->n_notes);
  memset(s.on, 1, c->n_notes);
  start(&k, "Transpose notes");
  DAW_TEST_ASSERT(daw_roll_move_key(k.h, c, &s, 0, 1, 0, major) &&
                      !strcmp(notes(c, &s), "*62@0+960 *65@960+1920 "
                                            "*69@2880+960"),
                  "C, E, G a degree up in C major: D, F, A (%s)", notes(c, &s));
  check(&k, "a transpose in key");
  start(&k, "Transpose notes");
  DAW_TEST_ASSERT(!daw_roll_move_key(k.h, c, &s, 0, 60, 0, major),
                  "past 127: nothing moves");
  daw_edit_end(k.h);
  free(k.before);

  /* C#, F# in D major stay; G# goes to G (a tie: below) */
  s.on[0] = s.on[1] = s.on[2] = 0;
  c->notes[0].pitch = 61;
  c->notes[1].pitch = 66;
  c->notes[2].pitch = 68;
  s.on[0] = s.on[1] = s.on[2] = 1;
  start(&k, "Fit to key");
  DAW_TEST_ASSERT(daw_roll_fit_key(k.h, c, &s, 2, major) == 1 &&
                      c->notes[2].pitch == 67 && c->notes[0].pitch == 61,
                  "fit to D major: only G# moves, to G");
  check(&k, "notes fitted to a key");
  daw_roll_sel_free(&s);
  daw_history_free(k.h);
  daw_project_free(k.p);
}

/* a rubber band over notes, and notes copied from one clip to another */
static void test_band(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = p ? daw_track_add(p, "t", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *c = t ? daw_clip_add(t, 0, 8 * DAW_PPQN) : NULL;
  DAW_CLIP *d = t ? daw_clip_add(t, 8 * DAW_PPQN, 8 * DAW_PPQN) : NULL;
  DAW_HISTORY *h = p ? daw_history_new(p, 8) : NULL;
  if (!c || !d || !h) {
    DAW_TEST_ASSERT(0, "made");
    daw_history_free(h);
    daw_project_free(p);
    return;
  }
  daw_clip_note(c, 0, DAW_PPQN, 60, 0.5f);
  daw_clip_note(c, DAW_PPQN, DAW_PPQN, 64, 0.6f);
  daw_clip_note(c, 2 * DAW_PPQN, DAW_PPQN, 72, 0.7f);
  DAW_ROLL_SEL sel = {0}, base = {0}, to = {0};
  DAW_TEST_ASSERT(
      daw_roll_band(c, &sel, NULL, DAW_PPQN / 2, DAW_PPQN + 1, 66, 59) == 2 &&
          sel.on[0] && sel.on[1] && !sel.on[2],
      "overlapping, the corners either way round");
  DAW_TEST_ASSERT(
      daw_roll_band(c, &sel, NULL, DAW_PPQN, 2 * DAW_PPQN, 60, 64) == 1 &&
          sel.on[1],
      "a note ending at the band's edge isn't in it");
  daw_roll_sel_fit(&base, c->n_notes);
  base.on[2] = 1;
  DAW_TEST_ASSERT(daw_roll_band(c, &sel, &base, 0, 1, 60, 60) == 2 &&
                      sel.on[0] && sel.on[2],
                  "over what was selected");
  DAW_CLIP *board = daw_roll_copy(c, &sel);
  DAW_TEST_ASSERT(board && board->n_notes == 2 && board->notes[0].start == 0 &&
                      board->notes[1].start == 2 * DAW_PPQN &&
                      board->notes[1].pitch == 72,
                  "a copy, from the first note's start");
  daw_edit_begin(h, "Paste", 0);
  daw_roll_sel_fit(&to, d->n_notes);
  DAW_TEST_ASSERT(daw_roll_paste(h, d, &to, board, DAW_PPQN) &&
                      d->n_notes == 2 && daw_roll_sel_count(&to) == 2 &&
                      d->notes[0].start == DAW_PPQN &&
                      d->notes[1].start == 3 * DAW_PPQN,
                  "pasted into another clip at a tick, selected");
  daw_edit_end(h);
  daw_history_undo(h);
  DAW_TEST_ASSERT(d->n_notes == 0, "undone");
  daw_clip_free(board);
  daw_roll_sel_free(&sel);
  daw_roll_sel_free(&base);
  daw_roll_sel_free(&to);
  daw_history_free(h);
  daw_project_free(p);
}

/* m2: a clip's controller lanes in the roll -- listed in the clip's order,
 * named, their values as sent, the new-lane menu; edited as an envelope
 * with no history of its own, stored back as one undo step */
static void test_lanes(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  DAW_CLIP *c = daw_clip_add(t, 0, 4 * DAW_PPQN);
  daw_clip_ctl_add(c, DAW_EV_BEND, 0, 0, 0.5f);
  daw_clip_ctl_add(c, DAW_EV_CC, 74, 0, 0.0f);
  daw_clip_ctl_add(c, DAW_EV_CC, 74, 960, 1.0f);
  DAW_ROLL_LANE ls[8];
  const int n = daw_roll_lanes(c, ls, 8);
  DAW_TEST_ASSERT(n == 2 && ls[0].kind == DAW_EV_CC && ls[0].number == 74 &&
                      ls[1].kind == DAW_EV_BEND,
                  "two lanes, in the clip's order (the CCs first)");
  char a[48], b[48], v[16], w[16];
  daw_roll_lane_name(ls[0], 0, a, sizeof a);
  daw_roll_lane_name(ls[0], 1, b, sizeof b);
  DAW_TEST_ASSERT(!strcmp(a, "CC 74 Cutoff") && !strcmp(b, "CC74"),
                  "named: \"%s\", briefly \"%s\"", a, b);
  daw_roll_lane_name((DAW_ROLL_LANE){DAW_EV_CC, 20}, 0, a, sizeof a);
  DAW_TEST_ASSERT(!strcmp(a, "CC 20"), "an unnamed CC its number (%s)", a);
  daw_roll_lane_text(ls[1], 0.5, v, sizeof v);
  daw_roll_lane_text(ls[1], 0.0, w, sizeof w);
  daw_roll_lane_text(ls[0], 1.0, a, sizeof a);
  DAW_TEST_ASSERT(!strcmp(v, "+0") && !strcmp(w, "-8192") && !strcmp(a, "127"),
                  "values as sent: a bend at rest +0, its low end -8192, a "
                  "CC's top 127");
  /* RPN / NRPN lanes: named by number (an NRPN's MSB:LSB too), their
   * values the data entry's MSB, the LSB after it where there is one */
  daw_roll_lane_name((DAW_ROLL_LANE){DAW_EV_RPN, 0}, 0, a, sizeof a);
  daw_roll_lane_name((DAW_ROLL_LANE){DAW_EV_NRPN, 1234}, 0, b, sizeof b);
  daw_roll_lane_text((DAW_ROLL_LANE){DAW_EV_RPN, 0}, 1536.0 / 16383.0, v,
                     sizeof v);
  daw_roll_lane_text((DAW_ROLL_LANE){DAW_EV_NRPN, 1234}, 8197.0 / 16383.0, w,
                     sizeof w);
  DAW_TEST_ASSERT(!strcmp(a, "RPN 0 Bend range") &&
                      !strcmp(b, "NRPN 1234 (9:82)") && !strcmp(v, "12") &&
                      !strcmp(w, "64:5"),
                  "\"%s\", \"%s\": values \"%s\", \"%s\"", a, b, v, w);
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
  int m;
  const DAW_ROLL_LANE *menu = daw_roll_lane_menu(&m);
  DAW_TEST_ASSERT(
      m > 3 && menu[0].kind == DAW_EV_BEND && menu[2].kind == DAW_EV_PROGRAM &&
          menu[3].kind == DAW_EV_SYSEX && menu[4].kind == DAW_EV_EXPR &&
          menu[4].number == 0 && menu[4 + DAW_EXPRS].kind == DAW_EV_CC &&
          menu[4 + DAW_EXPRS].number == 1,
      "the menu: bend, pressure, program, SysEx, a note's "
      "curves, then the CCs from the mod wheel");
  DAW_TEST_ASSERT(daw_roll_lane_rest(ls[1]) == 0.5f &&
                      daw_roll_lane_rest(ls[0]) == 0.0f,
                  "a new bend at rest, a CC at 0");
  DAW_HISTORY *h = daw_history_new(p, 8);
  DAW_ENVELOPE e;
  DAW_TEST_ASSERT(daw_roll_lane_env(c, ls[0], &e) && e.n_points == 2 &&
                      e.points[1].tick == 960 && e.points[1].value == 1.0f,
                  "the lane as an envelope: its two points");
  daw_ui_env_add(NULL, &e, 480, 0.25f);
  daw_ui_env_set_shape(NULL, &e, 0, DAW_AUTO_HOLD);
  daw_edit_begin(h, "Lane point", 0);
  const int stored = daw_roll_lane_store(h, c, ls[0], &e);
  daw_edit_end(h);
  free(e.points);
  size_t first;
  DAW_TEST_ASSERT(stored && daw_clip_ctl_lane(c, DAW_EV_CC, 74, &first) == 3 &&
                      c->ctls[first + 1].tick == 480 &&
                      c->ctls[first].shape == DAW_AUTO_HOLD && c->n_ctls == 4 &&
                      c->ctls[3].kind == DAW_EV_BEND,
                  "stored back: three points, the hold, the bend's lane "
                  "untouched");
  daw_history_undo(h);
  DAW_TEST_ASSERT(daw_clip_ctl_lane(c, DAW_EV_CC, 74, &first) == 2 &&
                      c->n_ctls == 3 && c->ctls[0].shape == DAW_AUTO_CURVE,
                  "undone: one step, the lane as it was");
  DAW_ENVELOPE none;
  daw_roll_lane_env(c, (DAW_ROLL_LANE){DAW_EV_PRESSURE, 0}, &none);
  daw_ui_env_add(NULL, &none, 0, 1.0f);
  daw_edit_begin(h, "Lane point", 0);
  daw_roll_lane_store(h, c, (DAW_ROLL_LANE){DAW_EV_PRESSURE, 0}, &none);
  daw_edit_end(h);
  free(none.points);
  DAW_TEST_ASSERT(c->n_ctls == 4 && c->ctls[3].kind == DAW_EV_PRESSURE &&
                      c->ctls[2].kind == DAW_EV_BEND,
                  "a new lane where its kind goes (after the bend)");
  daw_history_free(h);
  daw_project_free(p);
}

/* m7 e4: a note's curves in the roll -- the note the lane shows, its
 * curve as an envelope (the clip's ticks, values 0..1) stored back as one
 * undo step and kept to the note, the pitch's span, the clipboard carrying
 * them, a deleted note's going with it */
static void test_expr(void) {
  DAW_PROJECT *p = project(); /* C3 @0+1, E3 @1+2, G3 @3+1 (beats) */
  DAW_HISTORY *h = daw_history_new(p, 16);
  DAW_CLIP *c = p->tracks[0]->clips[0];
  DAW_TRACK *t = p->tracks[0];
  DAW_CLIP *d = daw_clip_add(t, 4 * BAR, BAR);
  DAW_ROLL_SEL sel = {0}, to = {0};
  daw_roll_sel_fit(&sel, c->n_notes);
  DAW_TEST_ASSERT(daw_roll_expr_note(c, &sel, 64, BEAT + 10) == 1 &&
                      daw_roll_expr_note(c, &sel, 64, 10) == -1,
                  "nothing selected: the note at the cursor, or none");
  sel.on[0] = 1;
  DAW_TEST_ASSERT(daw_roll_expr_note(c, &sel, 64, BEAT + 10) == 0,
                  "one selected: it, wherever the cursor is");
  sel.on[2] = 1;
  DAW_TEST_ASSERT(daw_roll_expr_note(c, &sel, 64, BEAT + 10) == 1,
                  "two: the cursor's again");
  daw_roll_sel_clear(&sel);

  DAW_ENVELOPE e;
  DAW_TEST_ASSERT(daw_roll_expr_env(c, 1, DAW_EXPR_PITCH, &e) && !e.n_points &&
                      daw_roll_expr_at(c, 1, DAW_EXPR_PITCH, BEAT) == 0.5,
                  "an empty curve: no points, at rest (a pitch's middle)");
  daw_ui_env_add(NULL, &e, BEAT, 1.0f);           /* its start, +12 */
  daw_ui_env_add(NULL, &e, 3 * BEAT + 100, 0.5f); /* past its end, 0 */
  CHECK k = {p, h, NULL};
  start(&k, "Curve");
  DAW_TEST_ASSERT(daw_roll_expr_store(h, c, 1, DAW_EXPR_PITCH, &e), "stored");
  check(&k, "a curve stored");
  free(e.points);
  size_t first;
  const size_t n = daw_note_ex_lane(c, c->notes[1].ex, DAW_EXPR_PITCH, &first);
  DAW_TEST_ASSERT(c->notes[1].ex && n == 2 && c->ex[first].tick == 0 &&
                      c->ex[first].value == 12.0f &&
                      c->ex[first + 1].tick == 2 * BEAT &&
                      c->ex[first + 1].value == 0.0f,
                  "from the note's start: +12 at it, 0 at its end (kept to "
                  "it)");
  char v[16];
  daw_roll_expr_text(c, 1, DAW_EXPR_PITCH, BEAT, v, sizeof v);
  DAW_TEST_ASSERT(daw_roll_expr_at(c, 1, DAW_EXPR_PITCH, BEAT) == 1.0 &&
                      !strcmp(v, "+12.0") &&
                      daw_roll_expr_step(c, 1, DAW_EXPR_PITCH, 0) ==
                          1.0f / 24.0f,
                  "+-12 across: +12 the top (\"%s\"), a semitone a 24th", v);
  daw_note_ex_add(c, c->notes[1].ex, DAW_EXPR_PITCH, BEAT, 24.0f);
  DAW_TEST_ASSERT(daw_roll_expr_at(c, 1, DAW_EXPR_PITCH, 2 * BEAT) == 0.75 &&
                      daw_roll_expr_step(c, 1, DAW_EXPR_PITCH, 1) ==
                          0.125f / 96.0f,
                  "a point past 12: +-48 across");
  daw_note_ex_add(c, c->notes[1].ex, DAW_EXPR_PRESSURE, 0, 0.5f);
  daw_roll_expr_text(c, 1, DAW_EXPR_PRESSURE, BEAT, v, sizeof v);
  DAW_TEST_ASSERT(!strcmp(v, "50%") &&
                      daw_roll_expr_at(c, 1, DAW_EXPR_PRESSURE, BEAT) == 0.5,
                  "a pressure as it is (\"%s\")", v);
  DAW_ROLL_LANE ls[8];
  char a[32], b[32];
  const int nl = daw_roll_lanes(c, ls, 8);
  daw_roll_lane_name(ls[0], 0, a, sizeof a);
  daw_roll_lane_name(ls[1], 1, b, sizeof b);
  DAW_TEST_ASSERT(
      nl == 2 && ls[0].kind == DAW_EV_EXPR && ls[0].number == DAW_EXPR_PITCH &&
          ls[1].number == DAW_EXPR_PRESSURE && !strcmp(a, "Note pitch") &&
          !strcmp(b, "NPrs"),
      "listed by the dimensions any note has (\"%s\", \"%s\")", a, b);

  sel.on[1] = 1;
  DAW_CLIP *board = daw_roll_copy(c, &sel);
  daw_edit_begin(h, "Paste", 0);
  daw_roll_sel_fit(&to, d->n_notes);
  const int pasted = board && daw_roll_paste(h, d, &to, board, BEAT);
  daw_edit_end(h);
  DAW_TEST_ASSERT(
      pasted && board->n_ex == 4 && d->n_notes == 1 && d->n_ex == 4 &&
          d->notes[0].ex &&
          daw_note_ex_value(d, &d->notes[0], DAW_EXPR_PITCH, 0) == 12.0 &&
          daw_note_ex_value(d, &d->notes[0], DAW_EXPR_PRESSURE, 0) == 0.5,
      "copied and pasted with its curves");
  daw_clip_free(board);

  start(&k, "Delete");
  daw_roll_remove(h, c, &sel);
  check(&k, "a note with curves deleted");
  DAW_TEST_ASSERT(c->n_notes == 2 && c->n_ex == 0, "its curves gone with it");
  daw_history_undo(h);
  DAW_TEST_ASSERT(c->n_notes == 3 && c->n_ex == 4 && c->notes[1].ex,
                  "undone: back with them");
  daw_roll_sel_free(&sel);
  daw_roll_sel_free(&to);
  daw_history_free(h);
  daw_project_free(p);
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
