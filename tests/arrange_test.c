/* The Arrangement view's logic (d3b, src/ui/arrange/arrange.c): the view's time
 * across columns, zoom and follow; the lanes with folded groups left
 * out; the adaptive grid and its snapping across tempo segments; the
 * ruler; what a cell hits; and the clips' and tracks' edits -- each one
 * undone gives back the project's text to the byte, redone what it
 * became, and still builds (the suite runs under ASan too: what the
 * history drops is freed once). */

#define _POSIX_C_SOURCE 200809L

#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/clips.h"
#include "engine/edit.h"
#include "engine/plan/plan.h"
#include "engine/render.h"
#include "import/project.h"
#include "ui/arrange/arrange.h"

#define RATE 48000
#define BEAT DAW_PPQN
#define BAR (4 * DAW_PPQN)

static char *text_of(const DAW_PROJECT *p) {
  char err[128];
  return daw_project_text(p, NULL, err, sizeof err);
}

static int builds(DAW_PROJECT *p) {
  char err[256];
  DAW_PLAN *pl = daw_plan_build(p, NULL, err, sizeof err);
  if (!pl) {
    printf("    (%s)\n", err);
  }
  daw_plan_free(pl);
  return pl != NULL;
}

/* a command's text before; then undone: before, redone: after */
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
  int ok_undo = label && undone && c->before && !strcmp(undone, c->before) &&
                builds(c->p);
  const char *again = daw_history_redo(c->h);
  char *redone = text_of(c->p);
  int ok_redo =
      again && redone && after && !strcmp(redone, after) && builds(c->p);
  DAW_TEST_ASSERT(changed && ok_undo && ok_redo,
                  "%s: undone as it was, redone as it became", what);
  free(after);
  free(undone);
  free(redone);
  free(c->before);
  c->before = NULL;
}

static int starts(const char *s, const char *prefix) {
  return !strncmp(s, prefix, strlen(prefix));
}

/* a track's clips as "start+length[pitch@start ...]" by start */
static const char *clips(const DAW_TRACK *t) {
  static char buf[1024];
  size_t o = 0;
  buf[0] = '\0';
  int64_t from = INT64_MIN;
  for (size_t k = 0; k < t->n_clips; k++) {
    const DAW_CLIP *best = NULL;
    for (size_t i = 0; i < t->n_clips; i++) {
      const DAW_CLIP *c = t->clips[i];
      if (c->start > from && (!best || c->start < best->start)) {
        best = c;
      }
    }
    if (!best) {
      break;
    }
    from = best->start;
    o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%lld+%lld[", k ? " " : "",
                          (long long)best->start, (long long)best->length);
    for (size_t n = 0; n < best->n_notes && o < sizeof buf; n++) {
      o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%u@%lld", n ? " " : "",
                            best->notes[n].pitch,
                            (long long)best->notes[n].start);
    }
    o += (size_t)snprintf(buf + o, sizeof buf - o, "]");
  }
  return buf;
}

/* A (a synth, a bar-long clip at bar 2 with three notes), G a group
 * holding G1 and G2, a group holding G21, then B (a synth, a 4-bar
 * clip from 0) */
static DAW_PROJECT *project(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *a = daw_track_add(p, "A", DAW_TRACK_MIDI, -1);
  daw_track_add(p, "G", DAW_TRACK_GROUP, -1);
  daw_track_add(p, "G1", DAW_TRACK_MIDI, 1);
  daw_track_add(p, "G2", DAW_TRACK_GROUP, 1);
  daw_track_add(p, "G21", DAW_TRACK_MIDI, 3);
  DAW_TRACK *b = daw_track_add(p, "B", DAW_TRACK_MIDI, -1);
  daw_chain_add(&a->chain, "daw.synth");
  daw_chain_add(&b->chain, "daw.synth");
  DAW_CLIP *c = daw_clip_add(a, BAR, BAR);
  daw_clip_note(c, 0, BEAT, 60, 0.5f);
  daw_clip_note(c, BEAT, 2 * BEAT, 62, 0.5f);
  daw_clip_note(c, 3 * BEAT, BEAT, 64, 0.5f);
  DAW_CLIP *d = daw_clip_add(b, 0, 4 * BAR);
  for (int i = 0; i < 4; i++) {
    daw_clip_note(d, i * BAR, BEAT, (uint8_t)(48 + i), 0.75f);
  }
  p->length = 4 * BAR;
  return p;
}

/* the wheel: a click as before (a lane's rows down, eight columns on), a
 * hi-res wheel's eighths and a touchpad's amounts their share, nothing lost
 * between them */
static void test_wheel(void) {
  DAW_ARR_VIEW v;
  DAW_ARR_WHEEL w = {0};
  daw_arr_view_init(&v);
  daw_arr_wheel(&v, &w, 0, DAW_ARR_CLICK);
  DAW_TEST_ASSERT(v.top == v.lane_h, "a click down: a lane's rows");
  daw_arr_wheel(&v, &w, DAW_ARR_CLICK, 0);
  DAW_TEST_ASSERT(v.left == DAW_ARR_WHEEL_COLS * v.zoom,
                  "a click right: eight columns on");
  daw_arr_wheel(&v, &w, -DAW_ARR_CLICK, -DAW_ARR_CLICK);
  DAW_TEST_ASSERT(v.top == 0 && v.left == 0, "and back, both at once");

  for (int i = 0; i < 8; i++) {
    daw_arr_wheel(&v, &w, 0, DAW_ARR_CLICK / 8);
  }
  DAW_TEST_ASSERT(v.top == v.lane_h && w.rows == 0,
                  "eight eighths: one click's rows, no rest");
  daw_arr_view_init(&v);
  daw_arr_wheel(&v, &w, 0, DAW_ARR_CLICK / v.lane_h - 1);
  DAW_TEST_ASSERT(v.top == 0, "short of a row: nothing yet");
  daw_arr_wheel(&v, &w, 0, 1);
  DAW_TEST_ASSERT(v.top == 1, "the rest made up: the row");
  daw_arr_wheel(&v, &w, 0, -1);
  DAW_TEST_ASSERT(v.top == 1 && w.rows < 0,
                  "turned round: the old way's rest dropped");

  daw_arr_view_init(&v);
  w = (DAW_ARR_WHEEL){0};
  daw_arr_wheel(&v, &w, 15, 0);
  DAW_TEST_ASSERT(v.left == v.zoom, "an eighth across: a column");
  daw_arr_wheel(&v, &w, 1, 0);
  DAW_TEST_ASSERT(v.left == v.zoom + DAW_ARR_WHEEL_COLS * v.zoom / 120,
                  "finer: its share of the ticks");
  daw_arr_wheel(&v, &w, -10 * DAW_ARR_CLICK, 0);
  DAW_TEST_ASSERT(v.left == 0 && w.ticks == 0,
                  "never before 0, no rest left there");

  DAW_TEST_ASSERT(daw_arr_wheel_clicks(&w, 60) == 0 &&
                      daw_arr_wheel_clicks(&w, 60) == 1 &&
                      daw_arr_wheel_clicks(&w, -3 * DAW_ARR_CLICK) == -3,
                  "whole clicks for the zooms: two halves one, three back");
}

/* the view drawn on its way: whole rows and columns, the rest in pixels */
static void test_shown(void) {
  DAW_ARR_VIEW v, o;
  int dx, dy;
  daw_arr_view_init(&v);
  v.top = 10;
  v.left = 40 * v.zoom;
  daw_arr_view_at(&v, 40.0 * 13, 10.0 * 27, 13, 27, &o, &dx, &dy);
  DAW_TEST_ASSERT(o.top == 10 && o.left == v.left && dx == 0 && dy == 0,
                  "there: the view itself, nothing to draw by");
  daw_arr_view_at(&v, 37.5 * 13, 8.0 * 27 + 20, 13, 27, &o, &dx, &dy);
  DAW_TEST_ASSERT(o.top == 8 && dy == 20 && o.left == 37 * v.zoom && dx == 6,
                  "on its way: 8 rows and 20 px down, 37 columns and 6 px "
                  "across (%d %d %lld %d)",
                  o.top, dy, (long long)(o.left / v.zoom), dx);
  v.left = 40 * v.zoom + v.zoom / 4;
  daw_arr_view_at(&v, (40.25 - 2.5) * 13, 0, 13, 27, &o, &dx, &dy);
  DAW_TEST_ASSERT(o.left == 37 * v.zoom + v.zoom / 4 && dx == 6,
                  "a column's ticks' phase kept: 3 columns back, half a "
                  "column across (%lld %d)",
                  (long long)(o.left - 37 * v.zoom), dx);
  daw_arr_view_at(&v, 0.1 * 13, 0, 13, 27, &o, &dx, &dy);
  DAW_TEST_ASSERT(o.left == 0 && dx == 1, "never before 0: from 0 by the rest");
  daw_arr_view_at(&v, 1e9, 1e9, 0, 0, &o, &dx, &dy);
  DAW_TEST_ASSERT(o.left == v.left && o.top == v.top && !dx && !dy,
                  "no cell size: the view");
}

static void test_view(void) {
  DAW_ARR_VIEW v;
  daw_arr_view_init(&v);
  DAW_TEST_ASSERT(v.zoom == BEAT / 4 && daw_arr_col_tick(&v, 4) == BEAT &&
                      daw_arr_tick_col(&v, BEAT + 1) == 4,
                  "a beat four columns: column 4 is beat 2, a tick on too");
  v.left = BEAT;
  DAW_TEST_ASSERT(daw_arr_tick_col(&v, BEAT - 1) == -1 &&
                      daw_arr_tick_col(&v, 0) == -4,
                  "left of the view: negative columns, floored");
  v.left = 0;
  daw_arr_zoom(&v, 1, 8); /* 2 beats under column 8 */
  DAW_TEST_ASSERT(v.zoom == BEAT / 8 && daw_arr_col_tick(&v, 8) == 2 * BEAT,
                  "zoomed in at column 8: half the ticks a column, its tick "
                  "stays under it (the edge can't go before 0)");
  daw_arr_zoom(&v, 10, 0);
  DAW_TEST_ASSERT(v.zoom == DAW_ARR_ZOOM_MIN, "zoom in stops at its least");
  daw_arr_zoom(&v, -30, 0);
  DAW_TEST_ASSERT(v.zoom == DAW_ARR_ZOOM_MAX, "... and out at its most");
  daw_arr_view_init(&v);
  v.left = 4 * BAR;
  daw_arr_zoom(&v, -1, 10);
  DAW_TEST_ASSERT(v.zoom == BEAT / 2 &&
                      daw_arr_col_tick(&v, 10) == 4 * BAR + 10 * BEAT / 4,
                  "zoomed out at column 10: its tick stays");

  daw_arr_view_init(&v);
  daw_arr_follow(&v, 50 * BEAT / 4, 40);
  DAW_TEST_ASSERT(v.left == 50 * BEAT / 4, "a playhead off the right: a page "
                                           "on, it at the left edge");
  daw_arr_follow(&v, 60 * BEAT / 4, 40);
  DAW_TEST_ASSERT(v.left == 50 * BEAT / 4, "... in view: nothing moves");
  daw_arr_view_init(&v);
  daw_arr_reveal(&v, 39 * BEAT / 4, 40, 4);
  DAW_TEST_ASSERT(daw_arr_tick_col(&v, 39 * BEAT / 4) == 35,
                  "a cursor near the right edge: just enough, 4 columns in");
  daw_arr_reveal(&v, 0, 40, 4);
  DAW_TEST_ASSERT(v.left == 0, "... back at the start: the edge stays at 0");
}

static void test_lane_heights(void) {
  DAW_PROJECT *p = project();
  DAW_ARR_LANE l[16];
  p->tracks[1]->lane_rows = 7;
  int n = daw_arr_lanes(p, 2, -1, l, 16);
  DAW_TEST_ASSERT(l[1].h == 7 && l[0].h == 2 && l[2].row == l[1].row + 7 &&
                      daw_arr_lanes_rows(l, n) == 2 * 5 + 7,
                  "a track's own height, the others the view's");
  daw_arr_lanes(p, 2, 3, l, 16);
  DAW_TEST_ASSERT(l[3].h == DAW_ARR_LANE_ZOOM && l[1].h == 7 &&
                      l[4].row == l[3].row + DAW_ARR_LANE_ZOOM,
                  "the selected one enlarged");
  p->tracks[3]->lane_rows = DAW_ARR_LANE_ZOOM + 5;
  daw_arr_lanes(p, 2, 3, l, 16);
  DAW_TEST_ASSERT(l[3].h == DAW_ARR_LANE_ZOOM + 5,
                  "a track taller than that keeps its height");
  p->tracks[3]->lane_rows = 0;
  n = daw_arr_lanes(p, 4, -1, l, 16);
  DAW_TEST_ASSERT(l[1].h == 14 && l[0].h == 4 &&
                      daw_arr_lanes_rows(l, n) == 4 * 5 + 14 &&
                      daw_arr_lanes_height(p, 4, -1) == 4 * 5 + 14,
                  "zoomed in: its own height doubled with the others");
  daw_arr_lanes(p, 1, -1, l, 16);
  DAW_TEST_ASSERT(l[1].h == 4 && l[0].h == 1,
                  "zoomed out: halved (rounded up), the others a row");
  p->tracks[1]->lane_rows = 1;
  daw_arr_lanes(p, 1, -1, l, 16);
  DAW_TEST_ASSERT(l[1].h == 1, "never under a row");
  DAW_TEST_ASSERT(daw_arr_own_rows(14, 4) == 7 && daw_arr_own_rows(3, 1) == 6 &&
                      daw_arr_own_rows(0, 3) == 1 &&
                      daw_arr_own_rows(500, 1) == DAW_ARR_TRACK_MAX,
                  "rows shown back to an own height, within its range");
  daw_project_free(p);
}

static void test_lane_fit(void) {
  DAW_PROJECT *p = project(); /* six lanes */
  DAW_TEST_ASSERT(daw_arr_lane_fit(p, -1, 100) == DAW_ARR_LANE_MAX,
                  "room to spare: as tall as they go");
  DAW_TEST_ASSERT(daw_arr_lane_fit(p, -1, 18) == 3 &&
                      daw_arr_lanes_height(p, 3, -1) == 18,
                  "the tallest that fits, exactly");
  DAW_TEST_ASSERT(daw_arr_lane_fit(p, -1, 17) == 2, "a row short: lower");
  DAW_TEST_ASSERT(daw_arr_lane_fit(p, -1, 3) == 1, "none fits: a row each");
  DAW_TEST_ASSERT(daw_arr_lane_fit(p, 0, 15) == 1 &&
                      daw_arr_lanes_height(p, 1, 0) == DAW_ARR_LANE_ZOOM + 5,
                  "the enlarged track counted");
  daw_project_free(p);
}

static void test_lanes(void) {
  DAW_PROJECT *p = project();
  DAW_ARR_LANE l[16];
  int n = daw_arr_lanes(p, 2, -1, l, 16);
  DAW_TEST_ASSERT(n == 6 && l[2].track == 2 && l[2].depth == 1 &&
                      l[4].depth == 2 && l[5].row == 10,
                  "nothing folded: six lanes, two rows each, depths 1 and 2 "
                  "inside the groups");
  p->tracks[3]->folded = 1;
  n = daw_arr_lanes(p, 2, -1, l, 16);
  DAW_TEST_ASSERT(n == 6 && daw_arr_lane_of(l, n, 4) == -1 && l[4].slim &&
                      l[4].h == 1 && l[4].row == 8 && !l[3].slim &&
                      daw_arr_lane_of(l, n, 5) == 5 && l[5].row == 9 &&
                      daw_arr_hidden(p, 4) && daw_arr_shown(p, 4) == 3 &&
                      daw_arr_lanes_rows(l, n) == 11,
                  "G2 folded: G21 slim (a row, no lane of its own), G2 shown "
                  "for it");
  DAW_TEST_ASSERT(daw_arr_lane_at(p, l, n, 8) == 3 &&
                      daw_arr_lane_at(p, l, n, 7) == 3 &&
                      daw_arr_lane_at(p, l, n, 9) == 5 &&
                      daw_arr_lane_at(p, l, n, 10) == 5 &&
                      daw_arr_lane_at(p, l, n, 11) == -1 &&
                      daw_arr_lane_at(p, l, n, -1) == -1,
                  "rows to lanes: G21's slim row is G2's; past the end none");
  p->tracks[1]->folded = 1;
  n = daw_arr_lanes(p, 1, -1, l, 16);
  DAW_TEST_ASSERT(n == 6 && l[1].track == 1 && !l[1].slim && l[2].slim &&
                      l[3].slim && l[4].slim && l[5].track == 5 && !l[5].slim &&
                      l[5].row == 5 && daw_arr_shown(p, 4) == 1,
                  "G folded too: everything inside it slim, the outermost "
                  "fold shown for G21");
  DAW_TEST_ASSERT(daw_arr_lane_at(p, l, n, 4) == 1,
                  "... a click on G21's row is on G");
  DAW_TEST_ASSERT(daw_arr_step_track(p, 0, 1) == 1 &&
                      daw_arr_step_track(p, 1, 1) == 5 &&
                      daw_arr_step_track(p, 5, 1) == 5 &&
                      daw_arr_step_track(p, 4, -1) == 0 &&
                      daw_arr_step_track(p, 0, -1) == 0,
                  "↑ ↓ step over the folded tracks; a hidden one from its "
                  "fold; the ends stay");
  daw_project_free(p);
}

static void test_grid(void) {
  DAW_PROJECT *p = project();
  DAW_ARR_VIEW v;
  daw_arr_view_init(&v);
  char name[32];
  DAW_ARR_GRID g = daw_arr_grid(p, &v);
  daw_arr_grid_name(g, name, sizeof name);
  DAW_TEST_ASSERT(g.ticks == BEAT && !g.bars && !strcmp(name, "1/4"),
                  "a beat four columns: the grid is the beat (\"%s\")", name);
  v.zoom = 30;
  g = daw_arr_grid(p, &v);
  daw_arr_grid_name(g, name, sizeof name);
  DAW_TEST_ASSERT(g.ticks == BEAT / 8 && !strcmp(name, "1/32"),
                  "zoomed in: 1/32 (four columns)");
  v.zoom = 60;
  g = daw_arr_grid(p, &v);
  DAW_TEST_ASSERT(g.ticks == BEAT / 4, "a 32nd two columns: too fine, 1/16");
  v.zoom = BEAT;
  g = daw_arr_grid(p, &v);
  daw_arr_grid_name(g, name, sizeof name);
  DAW_TEST_ASSERT(g.bars == 1 && g.ticks == BAR && !strcmp(name, "1 Bar"),
                  "a beat a column: a bar");
  v.zoom = BAR;
  g = daw_arr_grid(p, &v);
  daw_arr_grid_name(g, name, sizeof name);
  DAW_TEST_ASSERT(g.bars == 4 && !strcmp(name, "4 Bars"),
                  "a bar a column: 4 bars (three columns at least)");

  g = (DAW_ARR_GRID){BEAT, 0};
  DAW_TEST_ASSERT(daw_arr_snap(p, g, 1000, 0) == BEAT &&
                      daw_arr_snap(p, g, 1500, 0) == 2 * BEAT &&
                      daw_arr_snap(p, g, 1440, 0) == BEAT &&
                      daw_arr_snap(p, g, -5, 0) == 0,
                  "the nearest beat (half way: the earlier); never before 0");
  DAW_TEST_ASSERT(daw_arr_snap(p, g, 1000, -1) == BEAT &&
                      daw_arr_snap(p, g, 1000, 1) == 2 * BEAT &&
                      daw_arr_snap(p, g, 2 * BEAT, 1) == 2 * BEAT,
                  "at or before, at or after (a line is its own)");
  DAW_TEST_ASSERT(daw_arr_step(p, g, BEAT, 1) == 2 * BEAT &&
                      daw_arr_step(p, g, BEAT, -1) == 0 &&
                      daw_arr_step(p, g, 1000, -1) == BEAT &&
                      daw_arr_step(p, g, 0, -1) == 0,
                  "a step: the line strictly after / before");

  /* 3/4 from beat 6 (a bar and a half into the song) */
  daw_tempo_map_set(&p->tempo, 6 * BEAT, daw_tempo_bpm(120000, RATE), 3);
  g = (DAW_ARR_GRID){BAR, 1};
  DAW_TEST_ASSERT(daw_arr_snap(p, g, 5000, -1) == BAR &&
                      daw_arr_snap(p, g, 5000, 1) == 6 * BEAT &&
                      daw_arr_snap(p, g, 7000, -1) == 6 * BEAT &&
                      daw_arr_snap(p, g, 7000, 1) == 9 * BEAT &&
                      daw_arr_bar_ticks(p, 7000) == 3 * BEAT,
                  "bars across a segment: its start is a line, 3/4 bars "
                  "after it");
  g = (DAW_ARR_GRID){2 * BEAT, 0};
  DAW_TEST_ASSERT(daw_arr_snap(p, g, 8 * BEAT + 10, 1) == 9 * BEAT &&
                      daw_arr_snap(p, g, 9 * BEAT + 10, -1) == 9 * BEAT &&
                      daw_arr_snap(p, g, 10 * BEAT + 500, 0) == 11 * BEAT,
                  "halves in 3/4: two beats, then one to the bar's line");
  daw_project_free(p);
}

static void test_grid_set(void) {
  DAW_PROJECT *p = project();
  DAW_ARR_VIEW v;
  daw_arr_view_init(&v);
  char name[32];
  DAW_TEST_ASSERT(!v.grid.fixed && v.grid.width == 2 && v.grid.snap &&
                      !v.grid.triplet &&
                      daw_arr_grid_cols(v.grid.width) == DAW_ARR_GRID_COLS,
                  "a view's grid: adaptive, medium, snapping");
  v.grid.triplet = 1;
  DAW_ARR_GRID g = daw_arr_grid(p, &v);
  daw_arr_grid_name(g, name, sizeof name);
  DAW_TEST_ASSERT(g.ticks == BEAT * 4 / 3 && !strcmp(name, "1/3"),
                  "triplets, a beat four columns: a quarter triplet's under "
                  "three, a half's (\"%s\")",
                  name);
  v.zoom = 30;
  g = daw_arr_grid(p, &v);
  daw_arr_grid_name(g, name, sizeof name);
  DAW_TEST_ASSERT(g.ticks == BEAT / 6 && !strcmp(name, "1/24"),
                  "zoomed in: a 16th triplet (\"%s\")", name);
  v.zoom = BEAT / 4;
  v.grid.triplet = 0;
  daw_arr_grid_narrow(&v.grid, -1);
  g = daw_arr_grid(p, &v);
  DAW_TEST_ASSERT(v.grid.width == 1 && g.ticks == BEAT / 2,
                  "narrower: 8ths two columns apart");
  daw_arr_grid_narrow(&v.grid, 1);
  daw_arr_grid_narrow(&v.grid, 1);
  daw_arr_grid_narrow(&v.grid, 1);
  daw_arr_grid_narrow(&v.grid, 1);
  g = daw_arr_grid(p, &v);
  DAW_TEST_ASSERT(v.grid.width == DAW_ARR_WIDTHS - 1 && g.bars == 1 &&
                      !strcmp(daw_arr_width_name(v.grid.width), "Widest"),
                  "widest: 12 columns at least, a bar");

  v.grid.fixed = 16;
  v.zoom = BAR; /* fixed: whatever the zoom */
  g = daw_arr_grid(p, &v);
  daw_arr_grid_name(g, name, sizeof name);
  DAW_TEST_ASSERT(g.ticks == BEAT / 4 && !strcmp(name, "1/16"), "fixed 1/16");
  v.grid.triplet = 1;
  g = daw_arr_grid(p, &v);
  daw_arr_grid_name(g, name, sizeof name);
  DAW_TEST_ASSERT(g.ticks == BEAT / 6 && !strcmp(name, "1/24"),
                  "fixed 1/16, triplets: 1/24");
  v.grid.triplet = 0;
  v.grid.fixed = 2;
  g = daw_arr_grid(p, &v);
  daw_arr_grid_name(g, name, sizeof name);
  DAW_TEST_ASSERT(g.ticks == 2 * BEAT && !strcmp(name, "1/2"), "fixed 1/2");
  v.grid.triplet = 1;
  g = daw_arr_grid(p, &v);
  daw_arr_grid_name(g, name, sizeof name);
  DAW_TEST_ASSERT(!strcmp(name, "1/3"), "a half's triplet is Ableton's 1/3");
  v.grid.triplet = 0;
  daw_arr_grid_narrow(&v.grid, -1);
  DAW_TEST_ASSERT(v.grid.fixed == 4, "narrower from 1/2: 1/4");
  v.grid.fixed = -1;
  daw_arr_grid_narrow(&v.grid, 1);
  daw_arr_grid_narrow(&v.grid, 1);
  daw_arr_grid_narrow(&v.grid, 1);
  daw_arr_grid_narrow(&v.grid, 1);
  g = daw_arr_grid(p, &v);
  daw_arr_grid_name(g, name, sizeof name);
  DAW_TEST_ASSERT(v.grid.fixed == -8 && g.bars == 8 && g.ticks == 8 * BAR &&
                      !strcmp(name, "8 Bars") &&
                      daw_arr_grid_len(p, g, 0) == 8 * BAR,
                  "wider from a bar: 2, 4, 8 bars, no further");

  /* the lines: a beat four columns, 8ths fixed */
  daw_arr_view_init(&v);
  v.grid.fixed = 8;
  g = daw_arr_grid(p, &v);
  uint8_t lines[40];
  daw_arr_grid_lines(p, &v, g, 40, lines);
  DAW_TEST_ASSERT(lines[0] == 2 && lines[1] == 0 && lines[2] == 1 &&
                      lines[4] == 1 && lines[16] == 2 && lines[18] == 1,
                  "bars 2, 8ths 1, between 0");
  v.left = BEAT / 8; /* a line inside a column still marks it */
  daw_arr_grid_lines(p, &v, g, 40, lines);
  DAW_TEST_ASSERT(lines[0] == 0 && lines[1] == 1 && lines[15] == 2,
                  "lines inside a column mark it");
  daw_project_free(p);
}

static void test_tempo_parse(void) {
  uint32_t bpm = 0, b = 0, u = 0;
  DAW_TEST_ASSERT(
      daw_arr_tempo_parse("128", &bpm, &b, &u) == 1 && bpm == 128000, "128");
  DAW_TEST_ASSERT(daw_arr_tempo_parse(" 6/8 ", &bpm, &b, &u) == 2 && b == 6 &&
                      u == 8,
                  "6/8");
  DAW_TEST_ASSERT(daw_arr_tempo_parse("3/4 97.5", &bpm, &b, &u) == 3 &&
                      bpm == 97500 && b == 3 && u == 4,
                  "a meter and a tempo, either order");
  DAW_TEST_ASSERT(daw_arr_tempo_parse("140bpm, 7/16", &bpm, &b, &u) == 3 &&
                      bpm == 140000 && b == 7 && u == 16,
                  "\"bpm\" and a comma");
  DAW_TEST_ASSERT(!daw_arr_tempo_parse("19", &bpm, &b, &u) &&
                      !daw_arr_tempo_parse("1000", &bpm, &b, &u) &&
                      !daw_arr_tempo_parse("3/5", &bpm, &b, &u) &&
                      !daw_arr_tempo_parse("2.5/4", &bpm, &b, &u) &&
                      !daw_arr_tempo_parse("120 130", &bpm, &b, &u) &&
                      !daw_arr_tempo_parse("fast", &bpm, &b, &u) &&
                      !daw_arr_tempo_parse("", &bpm, &b, &u),
                  "no tempo past 20 .. 999, no 3/5, no two tempos, no words");
}

static void test_ruler(void) {
  DAW_PROJECT *p = project();
  DAW_ARR_VIEW v;
  daw_arr_view_init(&v);
  char buf[512];
  uint8_t lines[80];
  daw_arr_ruler(p, &v, 40, buf, sizeof buf, lines);
  DAW_TEST_ASSERT(starts(buf, "1   ·   ·   ·   2   ·   ·   ·   3") &&
                      lines[0] && lines[16] && lines[32] && !lines[4],
                  "a bar's number every 16 columns, beats dotted: \"%s\"", buf);
  v.left = BEAT;
  daw_arr_ruler(p, &v, 16, buf, sizeof buf, NULL);
  DAW_TEST_ASSERT(starts(buf, "·   ·   ·   2"),
                  "from beat 2: dots first: \"%s\"", buf);
  daw_arr_view_init(&v);
  v.zoom = BAR;
  daw_arr_ruler(p, &v, 40, buf, sizeof buf, lines);
  DAW_TEST_ASSERT(starts(buf, "1   5   9   13  17") && lines[4] && !lines[2],
                  "a bar a column: every 4th named, no dots: \"%s\"", buf);
  v.zoom = 2 * BAR;
  daw_arr_ruler(p, &v, 20, buf, sizeof buf, NULL);
  DAW_TEST_ASSERT(starts(buf, "1   9   17  25  33"),
                  "half a bar a column: every 8th: \"%s\"", buf);
  daw_project_free(p);
}

static void test_hit(void) {
  DAW_PROJECT *p = project();
  DAW_ARR_VIEW v;
  daw_arr_view_init(&v);
  DAW_ARR_LANE l[16];
  int n = daw_arr_lanes(p, v.lane_h, -1, l, 16);
  /* A's clip: bar 2, columns 16..31 */
  DAW_ARR_HIT h = daw_arr_hit(p, &v, l, n, 0, 16);
  DAW_TEST_ASSERT(h.kind == DAW_ARR_HIT_CLIP_START && h.track == 0 &&
                      h.clip == 0,
                  "a clip's first column: its start");
  h = daw_arr_hit(p, &v, l, n, 1, 31);
  DAW_TEST_ASSERT(h.kind == DAW_ARR_HIT_CLIP_END, "its last (either row): "
                                                  "its end");
  h = daw_arr_hit(p, &v, l, n, 0, 20);
  DAW_TEST_ASSERT(h.kind == DAW_ARR_HIT_CLIP && h.tick == 5 * BEAT,
                  "inside: the clip, the column's tick");
  h = daw_arr_hit(p, &v, l, n, 0, 3);
  DAW_TEST_ASSERT(h.kind == DAW_ARR_HIT_LANE && h.clip == -1 &&
                      h.tick == 3 * BEAT / 4,
                  "before it: the lane");
  h = daw_arr_hit(p, &v, l, n, 2, 3);
  DAW_TEST_ASSERT(h.kind == DAW_ARR_HIT_LANE && h.track == 1 && h.lane == 1,
                  "the next two rows: G's lane");
  h = daw_arr_hit(p, &v, l, n, 12, 3);
  DAW_TEST_ASSERT(h.kind == DAW_ARR_HIT_NONE, "past the last lane: nothing");
  v.top = 10;
  h = daw_arr_hit(p, &v, l, n, 0, 0);
  DAW_TEST_ASSERT(h.kind == DAW_ARR_HIT_CLIP_START && h.track == 5,
                  "scrolled ten rows: B's clip at the top");
  v.top = 0;
  v.zoom = BAR / 2; /* A's clip two columns: its last its end */
  h = daw_arr_hit(p, &v, l, n, 0, 2);
  DAW_TEST_ASSERT(h.kind == DAW_ARR_HIT_CLIP, "a narrow clip: its first "
                                              "column moves it");
  h = daw_arr_hit(p, &v, l, n, 0, 3);
  DAW_TEST_ASSERT(h.kind == DAW_ARR_HIT_CLIP_END, "... its last trims it");
  int lo = 0, hi = 0;
  DAW_TEST_ASSERT(daw_arr_pitches(p->tracks[0]->clips[0], &lo, &hi) &&
                      lo == 60 && hi == 64,
                  "its notes span 60..64");
  DAW_TEST_ASSERT(daw_arr_clip_at(p->tracks[0], BAR) == 0 &&
                      daw_arr_clip_at(p->tracks[0], 2 * BAR) == -1 &&
                      daw_arr_clip_edge(p->tracks[0], 0, 1) == BAR &&
                      daw_arr_clip_edge(p->tracks[0], BAR, 1) == 2 * BAR &&
                      daw_arr_clip_edge(p->tracks[0], 3 * BAR, -1) == 2 * BAR &&
                      daw_arr_clip_edge(p->tracks[0], BAR, -1) == BAR,
                  "the clip at a tick (its end isn't in it); edges either "
                  "way, none: where it was");
  daw_project_free(p);
}

static void test_clips(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *a = c.p->tracks[0], *b = c.p->tracks[5], *g1 = c.p->tracks[2];

  start(&c, "Move");
  DAW_CLIP *m = daw_arr_move(c.h, c.p, a, a->clips[0], a, 2 * BAR);
  DAW_TEST_ASSERT(m == a->clips[0] &&
                      !strcmp(clips(a), "7680+3840[60@0 62@960 64@2880]"),
                  "moved on its track: the same clip, its notes with it");
  check(&c, "a move along the track");
  daw_history_undo(c.h);

  start(&c, "Move");
  m = daw_arr_move(c.h, c.p, a, a->clips[0], g1, 6 * BAR);
  DAW_TEST_ASSERT(m && !a->n_clips && g1->n_clips == 1 && m == g1->clips[0] &&
                      !strcmp(clips(g1), "23040+3840[60@0 62@960 64@2880]") &&
                      c.p->length == 7 * BAR,
                  "to G1: a copy there, A empty; the song now 7 bars long");
  check(&c, "a move to another track");
  daw_history_undo(c.h); /* back on A */

  start(&c, "Move");
  DAW_TEST_ASSERT(!daw_arr_move(c.h, c.p, a, a->clips[0], c.p->tracks[1], 0),
                  "onto a group track: refused");
  daw_edit_cancel(c.h);
  free(c.before);

  /* A's bar onto the middle of B's 4 bars: B's split around it */
  start(&c, "Move");
  m = daw_arr_move(c.h, c.p, a, a->clips[0], b, BAR + BEAT);
  DAW_TEST_ASSERT(m && !strcmp(clips(b), "0+4800[48@0 49@3840] "
                                         "4800+3840[60@0 62@960 64@2880] "
                                         "8640+6720[51@2880]"),
                  "onto B's clip: cut before it, its tail after it from where "
                  "the moved one ends (B's note in the covered part gone): %s",
                  clips(b));
  check(&c, "a move onto a clip");
  daw_history_undo(c.h);

  /* trims: the start in and out again, the notes kept */
  DAW_CLIP *ac = a->clips[0];
  start(&c, "Trim");
  DAW_TEST_ASSERT(daw_arr_trim_start(c.h, c.p, a, ac, BAR + BEAT) &&
                      !strcmp(clips(a), "4800+2880[60@-960 62@0 64@1920]"),
                  "its start a beat in: the first note hidden, the rest "
                  "where they were: %s",
                  clips(a));
  int lo, hi;
  daw_arr_pitches(ac, &lo, &hi);
  DAW_TEST_ASSERT(lo == 62, "the hidden note isn't among its pitches");
  check(&c, "a start trimmed in");
  start(&c, "Trim");
  daw_arr_trim_start(c.h, c.p, a, ac, BAR);
  DAW_TEST_ASSERT(!strcmp(clips(a), "3840+3840[60@0 62@960 64@2880]"),
                  "... out again: the note's back");
  check(&c, "a start trimmed out");
  start(&c, "Trim");
  DAW_TEST_ASSERT(daw_arr_trim_end(c.h, c.p, a, ac, BAR + 2 * BEAT) &&
                      ac->length == 2 * BEAT && ac->n_notes == 3,
                  "its end two beats in: shorter, the notes kept (cut there "
                  "as it plays)");
  check(&c, "an end trimmed in");
  DAW_TEST_ASSERT(!daw_arr_trim_end(c.h, c.p, a, ac, BAR + 2 * BEAT),
                  "trimmed to where it is: nothing to do");
  start(&c, "Trim");
  daw_arr_trim_end(c.h, c.p, a, ac, -50);
  DAW_TEST_ASSERT(ac->length == 1, "past its start: a tick long at least");
  daw_edit_end(c.h);
  free(c.before);
  daw_history_undo(c.h);
  daw_history_undo(c.h); /* a bar long again */

  /* B's end over a clip after it: that one's start trimmed */
  DAW_CLIP *b2 = daw_clip_add(b, 5 * BAR, BAR);
  daw_clip_note(b2, 0, BEAT, 70, 1.0f);
  daw_clip_note(b2, 2 * BEAT, BEAT, 71, 1.0f);
  start(&c, "Trim");
  daw_arr_trim_end(c.h, c.p, b, b->clips[0], 5 * BAR + BEAT);
  DAW_TEST_ASSERT(!strcmp(clips(b), "0+20160[48@0 49@3840 50@7680 51@11520] "
                                    "20160+2880[70@-960 71@960]") &&
                      c.p->length == 6 * BAR,
                  "an end grown over the next clip: its start trimmed; "
                  "the song 6 bars: %s",
                  clips(b));
  check(&c, "an end grown over a clip");

  start(&c, "Split");
  DAW_CLIP *tail = daw_arr_split(c.h, c.p, b, b->clips[0], 2 * BAR + BEAT);
  DAW_TEST_ASSERT(tail && !strcmp(clips(b), "0+8640[48@0 49@3840 50@7680] "
                                            "8640+11520[51@2880] "
                                            "20160+2880[70@-960 71@960]"),
                  "split a beat into bar 3: the note at bar 3 stays before "
                  "the cut (it plays to it): %s",
                  clips(b));
  check(&c, "a split");
  DAW_TEST_ASSERT(!daw_arr_split(c.h, c.p, b, b->clips[0], 0),
                  "at its start: no split");

  start(&c, "Duplicate");
  DAW_CLIP *dup = daw_arr_duplicate(c.h, c.p, a, ac);
  DAW_TEST_ASSERT(dup && dup->start == 2 * BAR && dup->n_notes == 3 &&
                      a->n_clips == 2,
                  "duplicated: a copy right after it");
  check(&c, "a duplicate");

  /* copied (the clipboard: out of every track), pasted on G1 */
  DAW_CLIP *board = daw_arr_clip_copy(ac);
  start(&c, "Paste");
  DAW_CLIP *pc = daw_arr_paste(c.h, c.p, g1, board, 3 * BAR);
  DAW_TEST_ASSERT(pc && pc != board && g1->n_clips == 1 &&
                      !strcmp(clips(g1), "11520+3840[60@0 62@960 64@2880]") &&
                      board->n_notes == 3 && board->notes != pc->notes,
                  "the clipboard pasted at bar 4 of G1: a clip of its own");
  check(&c, "a paste");
  DAW_TEST_ASSERT(!daw_arr_paste(c.h, c.p, c.p->tracks[1], board, 0),
                  "onto a group: none");
  daw_clip_free(board);
  daw_history_undo(c.h);

  start(&c, "Insert");
  DAW_CLIP *nc = daw_arr_new_clip(c.h, c.p, a, BAR + BEAT, BAR);
  DAW_TEST_ASSERT(nc && !nc->n_notes &&
                      !strcmp(clips(a), "3840+960[60@0 62@960 64@2880] "
                                        "4800+3840[] "
                                        "8640+2880[60@-960 62@0 64@1920]"),
                  "a new clip over the two: the first's end cut back, the "
                  "copy's start (their notes hidden, not gone): %s",
                  clips(a));
  check(&c, "a new clip");
  DAW_TEST_ASSERT(!daw_arr_new_clip(c.h, c.p, c.p->tracks[1], 0, BAR),
                  "on a group: none");

  start(&c, "Delete");
  DAW_TEST_ASSERT(daw_arr_delete(c.h, a, nc) && a->n_clips == 2, "deleted");
  check(&c, "a delete");

  /* clear: a clip inside the range out, one around it split */
  start(&c, "Clear");
  daw_arr_clear(c.h, c.p, b, BAR, 3 * BAR, NULL);
  DAW_TEST_ASSERT(!strcmp(clips(b), "0+3840[48@0 49@3840 50@7680] "
                                    "11520+8640[51@0] "
                                    "20160+2880[70@-960 71@960]"),
                  "bars 2-3 of B cleared: %s", clips(b));
  check(&c, "a range cleared");
  daw_history_free(c.h);
  daw_project_free(c.p);
}

static void test_tracks(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_PROJECT *p = c.p;

  start(&c, "Insert MIDI Track");
  int at = daw_arr_track_new(c.h, p, 0, DAW_TRACK_MIDI);
  DAW_TEST_ASSERT(at == 1 && !strcmp(p->tracks[1]->name, "2 MIDI") &&
                      p->tracks[1]->parent == -1 && p->tracks[3]->parent == 2,
                  "after A: at 1, \"2 MIDI\", G's tracks follow their group");
  check(&c, "a track inserted");
  daw_history_undo(c.h);

  start(&c, "Insert MIDI Track");
  at = daw_arr_track_new(c.h, p, 1, DAW_TRACK_MIDI);
  DAW_TEST_ASSERT(at == 5 && p->tracks[5]->parent == -1 &&
                      !strcmp(p->tracks[6]->name, "B"),
                  "after G (a group): after everything in it, beside it");
  check(&c, "a track after a group");
  daw_history_undo(c.h);

  start(&c, "Insert MIDI Track");
  at = daw_arr_track_new(c.h, p, 2, DAW_TRACK_AUDIO);
  DAW_TEST_ASSERT(at == 3 && p->tracks[3]->parent == 1 &&
                      p->tracks[5]->parent == 4 &&
                      p->tracks[3]->kind == DAW_TRACK_AUDIO &&
                      !strcmp(p->tracks[3]->name, "4 Audio"),
                  "an audio track after G1: inside G, \"4 Audio\", G2's "
                  "track after it following");
  check(&c, "a track inside a group");
  daw_history_undo(c.h);

  start(&c, "Group Tracks");
  at = daw_arr_group(c.h, p, 0, 5);
  DAW_TEST_ASSERT(at == 0 && p->tracks[0]->kind == DAW_TRACK_GROUP &&
                      p->tracks[1]->parent == 0 && p->tracks[2]->parent == 0 &&
                      p->tracks[3]->parent == 2 && p->tracks[5]->parent == 4 &&
                      p->tracks[6]->parent == 0,
                  "A..B grouped: a group first, the top ones in it, the "
                  "groups inside keep theirs");
  check(&c, "tracks grouped");
  daw_history_undo(c.h);

  start(&c, "Group Tracks");
  at = daw_arr_group(c.h, p, 2, 3);
  DAW_TEST_ASSERT(at == 2 && p->tracks[2]->parent == 1 &&
                      p->tracks[3]->parent == 2 && p->tracks[4]->parent == 2 &&
                      p->tracks[5]->parent == 4,
                  "G1 and G2 (with G21) into a group inside G");
  check(&c, "tracks grouped inside a group");
  daw_history_undo(c.h);

  start(&c, "Group Tracks");
  DAW_TEST_ASSERT(daw_arr_group(c.h, p, 2, 5) == -1,
                  "G1 with B: not one group's tracks, refused");
  daw_edit_cancel(c.h);
  free(c.before);

  start(&c, "Delete Tracks");
  DAW_TEST_ASSERT(daw_arr_track_delete(c.h, p, 1, 1) == 4 && p->n_tracks == 2 &&
                      !strcmp(p->tracks[1]->name, "B"),
                  "G deleted with everything in it");
  check(&c, "a group deleted");

  p->tracks[0]->folded = 1; /* not a group: not saved */
  daw_track_add(p, "H", DAW_TRACK_GROUP, -1)->folded = 1;
  char *text = text_of(p);
  char err[256];
  DAW_PROJECT *q =
      text ? daw_project_parse(text, NULL, 0, err, sizeof err, NULL, 0) : NULL;
  DAW_TEST_ASSERT(q && !q->tracks[0]->folded && q->tracks[2]->folded,
                  "a folded group saved and read back folded; a track "
                  "that isn't a group isn't");
  free(text);
  daw_project_free(q);
  daw_history_free(c.h);
  daw_project_free(p);
}

/* --- audio clips -----------------------------------------------------------
 */

/* the whole render, no tail */
static float *render_all(DAW_PROJECT *p, size_t *n) {
  DAW_RENDER r;
  char err[128];
  *n = 0;
  if (!daw_render_open(&r, p, 0, err, sizeof err)) {
    return NULL;
  }
  float *x = malloc((size_t)RATE * 40 * 2 * sizeof(float));
  size_t got;
  while (x && (got = daw_render_next(&r, x + 2 * *n, 1024)) > 0) {
    *n += got;
  }
  daw_render_close(&r);
  return x;
}

/* Au and Au2 audio tracks, M a MIDI one; on Au a bar-long clip at bar 2
 * playing a 4-second sample from its frame 1000 (25 frames a tick) */
static DAW_PROJECT *audio_project(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  float *x = malloc((size_t)RATE * 4 * sizeof(float));
  for (int i = 0; i < RATE * 4; i++) {
    x[i] = (float)((i % 997) - 498) / 500.0f;
  }
  DAW_SAMPLE *s = daw_sample_add(p, "/x/take.wav", x, RATE * 4, RATE, 1);
  s->total = RATE * 4;
  DAW_TRACK *au = daw_track_add(p, "Au", DAW_TRACK_AUDIO, -1);
  daw_track_add(p, "Au2", DAW_TRACK_AUDIO, -1);
  daw_track_add(p, "M", DAW_TRACK_MIDI, -1);
  daw_clip_add_audio(au, BAR, BAR, s, 1000, RATE);
  p->length = 4 * BAR;
  return p;
}

/* frames [a, b) of s (mono) as a sample of their own, turned around */
static DAW_SAMPLE *cut_of(DAW_PROJECT *p, const DAW_SAMPLE *s, int64_t a,
                          int64_t b) {
  float *x = malloc((size_t)(b - a) * sizeof(float));
  for (int64_t i = a; i < b; i++) {
    x[i - a] = s->frames[i];
  }
  DAW_SAMPLE *d =
      daw_sample_add(p, "/x/cut.wav", x, (uint32_t)(b - a), RATE, 1);
  d->total = (uint64_t)(b - a);
  d->peak = s->peak;
  return d;
}

/* se2: the sample's start and end edited, the file cropped */
static void test_clip_span(void) {
  CHECK c = {audio_project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *au = c.p->tracks[0];
  DAW_CLIP *k = au->clips[0];
  int64_t a, b;
  daw_arr_clip_span(c.p, k, &a, &b);
  DAW_TEST_ASSERT(a == 1000 && b == 1000 + 96000,
                  "its span: its offset to its end's frame (%lld, %lld)",
                  (long long)a, (long long)b);

  start(&c, "Start");
  int ok = daw_arr_clip_start(c.h, c.p, au, k, 5000);
  daw_arr_clip_span(c.p, k, &a, &b);
  DAW_TEST_ASSERT(ok && k->start == BAR && a == 5000 && b == 97000 &&
                      k->length == (97000 - 5000) / 25,
                  "start later: the clip where it was, its last frame kept, "
                  "shorter (%lld ticks)",
                  (long long)k->length);
  check(&c, "a later start");
  start(&c, "Start");
  ok = daw_arr_clip_start(c.h, c.p, au, k, -50);
  daw_arr_clip_span(c.p, k, &a, &b);
  DAW_TEST_ASSERT(ok && k->start == BAR && a == 0 && b == 97000 &&
                      k->length == 97000 / 25,
                  "start before the file: held to its first frame, longer");
  check(&c, "an earlier start");
  DAW_TEST_ASSERT(!daw_arr_clip_start(c.h, c.p, au, k, 0),
                  "the same start again: nothing to do");

  start(&c, "End");
  ok = daw_arr_clip_stop(c.h, c.p, au, k, 50000);
  daw_arr_clip_span(c.p, k, &a, &b);
  DAW_TEST_ASSERT(ok && a == 0 && b == 50000 && k->length == 50000 / 25,
                  "end earlier: on its frame (%lld)", (long long)b);
  check(&c, "an earlier end");
  start(&c, "End");
  ok = daw_arr_clip_stop(c.h, c.p, au, k, RATE * 9);
  daw_arr_clip_span(c.p, k, &a, &b);
  DAW_TEST_ASSERT(ok && b == RATE * 4,
                  "end past the file: held to its last frame");
  check(&c, "an end at the file's");

  /* cropped: the clip on a file of just its frames, the same bits */
  daw_arr_clip_start(c.h, c.p, au, k, 3000);
  daw_arr_clip_stop(c.h, c.p, au, k, 60000);
  k->fade_in = 500;
  k->fade_out = 700;
  k->curve_in = 0.4f;
  daw_arr_clip_span(c.p, k, &a, &b);
  size_t n0, n1;
  float *before = render_all(c.p, &n0);
  const DAW_SAMPLE *old = k->sample;
  DAW_SAMPLE *cut = cut_of(c.p, old, a, b);
  start(&c, "Crop");
  ok = daw_arr_clip_crop(c.h, c.p, k, cut, a);
  DAW_TEST_ASSERT(ok && k->sample == cut && k->offset == 0,
                  "cropped: on the new file from its first frame");
  float *after = render_all(c.p, &n1);
  DAW_TEST_ASSERT(before && after && n0 == n1 &&
                      !memcmp(before, after, n0 * 2 * sizeof(float)),
                  "cropped: the same bits");
  free(before);
  free(after);
  check(&c, "a crop");
  daw_history_undo(c.h);
  DAW_TEST_ASSERT(k->sample == old && k->offset == a,
                  "the crop undone: the old file, its offset");

  /* reversed: the span is the mirror's, the file's frames the other end */
  daw_arr_clip_reverse(c.h, c.p, k);
  daw_arr_clip_span(c.p, k, &a, &b);
  before = render_all(c.p, &n0);
  const int64_t total = (int64_t)old->total;
  cut = cut_of(c.p, old, total - b, total - a);
  ok = daw_arr_clip_crop(c.h, c.p, k, cut, a);
  after = render_all(c.p, &n1);
  DAW_TEST_ASSERT(ok && before && after && n0 == n1 &&
                      !memcmp(before, after, n0 * 2 * sizeof(float)),
                  "reversed and cropped: the same bits");
  free(before);
  free(after);

  /* warped with markers: they slide with its audio, then shift with the
   * crop */
  daw_history_undo(c.h);
  daw_arr_clip_reverse(c.h, c.p, k);
  k->warp = 1;
  k->bpm_milli = 120000;
  daw_arr_marker_add(c.h, c.p, k, k->start + DAW_PPQN);
  daw_arr_marker_move(c.h, c.p, k, 0, k->start + DAW_PPQN + 120);
  const int64_t mf = k->markers[0].frame, mt = k->markers[0].tick;
  daw_arr_clip_span(c.p, k, &a, &b);
  ok = daw_arr_clip_start(c.h, c.p, au, k, a + 24000);
  int64_t a2, b2;
  daw_arr_clip_span(c.p, k, &a2, &b2);
  DAW_TEST_ASSERT(ok && k->markers[0].frame == mf && k->markers[0].tick < mt &&
                      llabs(a2 - (a + 24000)) < 50,
                  "warped with a marker: the audio slid under it, the marker "
                  "with it (%lld -> %lld ticks; start %lld)",
                  (long long)mt, (long long)k->markers[0].tick, (long long)a2);
  cut = cut_of(c.p, old, a2, b2);
  daw_arr_clip_crop(c.h, c.p, k, cut, a2);
  DAW_TEST_ASSERT(k->markers[0].frame == mf - a2,
                  "cropped: its marker's frame back by as many");

  /* a warped clip starting before its file (a marker moved: silence
   * first) steps on from there, not to the file's first frame */
  daw_arr_marker_move(c.h, c.p, k, 0, k->start + k->markers[0].tick + 960);
  daw_arr_clip_span(c.p, k, &a, &b);
  ok = a < 0 && daw_arr_clip_start(c.h, c.p, au, k, a + 480);
  daw_arr_clip_span(c.p, k, &a2, &b2);
  DAW_TEST_ASSERT(ok && a2 < 0 && a2 > a && a2 - a < 480 + 25,
                  "a start before the file, stepped: from there (%lld -> "
                  "%lld)",
                  (long long)a, (long long)a2);
  daw_history_free(c.h);
  daw_project_free(c.p);
}

static void test_audio_clips(void) {
  CHECK c = {audio_project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *au = c.p->tracks[0], *au2 = c.p->tracks[1], *m = c.p->tracks[2];
  const int64_t click = RATE * DAW_CLIP_FADE_MS / 1000;

  au->clips[0]->curve_in = 0.3f;
  au->clips[0]->curve_out = -0.4f;
  start(&c, "Split");
  DAW_CLIP *tail = daw_arr_split(c.h, c.p, au, au->clips[0], BAR + BEAT);
  DAW_CLIP *head = au->clips[0];
  DAW_TEST_ASSERT(tail && tail->sample == head->sample &&
                      tail->offset == 1000 + 24000 && head->offset == 1000 &&
                      head->fade_out == click && tail->fade_in == click,
                  "split a beat in: the tail from frame 25000, a declick "
                  "either side of the cut");
  DAW_TEST_ASSERT(tail && head->curve_in == 0.3f && head->curve_out == 0.0f &&
                      tail->curve_in == 0.0f && tail->curve_out == -0.4f,
                  "split: the outer fades keep their curves, the declicks "
                  "linear");
  check(&c, "an audio split");
  daw_history_undo(c.h);
  DAW_TEST_ASSERT(au->clips[0]->curve_out == -0.4f,
                  "split undone: the fade out's curve back");
  au->clips[0]->curve_in = au->clips[0]->curve_out = 0.0f;

  /* the cut's fades taken off, the halves play on as the whole did */
  DAW_CLIP *w = au->clips[0];
  w->fade_in = w->fade_out = 0;
  size_t n0, n1;
  float *before = render_all(c.p, &n0);
  daw_edit_begin(c.h, "Split", 0);
  tail = daw_arr_split(c.h, c.p, au, w, BAR + BEAT + 7);
  daw_edit_end(c.h);
  w->fade_out = 0;
  if (tail) {
    tail->fade_in = 0;
  }
  float *after = render_all(c.p, &n1);
  DAW_TEST_ASSERT(before && after && n0 == n1 &&
                      !memcmp(before, after, n0 * 2 * sizeof(float)),
                  "split off the grid, its fades off: the same bits as one "
                  "clip");
  free(before);
  free(after);
  daw_history_undo(c.h);
  daw_history_undo(c.h); /* the fades too: they weren't a command */
  w = au->clips[0];
  w->fade_in = w->fade_out = click;

  start(&c, "Trim");
  DAW_TEST_ASSERT(daw_arr_trim_start(c.h, c.p, au, w, 0) &&
                      w->start == BAR - 40 && w->offset == 0 &&
                      w->length == BAR + 40,
                  "its start pulled out to 0: stopped at the sample's first "
                  "frame (%lld)",
                  (long long)w->start);
  check(&c, "an audio trim of the start");
  daw_history_undo(c.h);

  start(&c, "Trim");
  const int64_t last = BAR + (RATE * 4 - 1000) / 25;
  DAW_TEST_ASSERT(daw_arr_trim_end(c.h, c.p, au, w, 20 * BAR) &&
                      daw_clip_end(w) == last,
                  "its end pulled out: stopped at the sample's last frame");
  check(&c, "an audio trim of the end");
  daw_history_undo(c.h);

  start(&c, "Move");
  DAW_TEST_ASSERT(!daw_arr_move(c.h, c.p, au, w, m, 0) &&
                      !daw_arr_paste(c.h, c.p, m, w, 0),
                  "onto a MIDI track: refused, moved or pasted");
  daw_edit_cancel(c.h);
  free(c.before);
  c.before = NULL;

  start(&c, "Move");
  DAW_CLIP *moved = daw_arr_move(c.h, c.p, au, w, au2, 2 * BAR);
  DAW_TEST_ASSERT(moved && !au->n_clips && moved->offset == 1000 &&
                      moved->sample == w->sample,
                  "to another audio track: its sample and offset with it");
  check(&c, "an audio move");
  daw_history_undo(c.h);
  w = au->clips[0];

  start(&c, "Paste");
  DAW_CLIP *copy = daw_arr_clip_copy(w);
  copy->length = BEAT;
  DAW_CLIP *in = daw_arr_paste(c.h, c.p, au, copy, BAR + BEAT / 2);
  const DAW_CLIP *rest = NULL;
  for (size_t i = 0; i < au->n_clips; i++) {
    rest = au->clips[i]->start == BAR + BEAT * 3 / 2 ? au->clips[i] : rest;
  }
  DAW_TEST_ASSERT(in && au->n_clips == 3 && w->length == BEAT / 2 &&
                      w->fade_out == click && rest &&
                      rest->offset == 1000 + 36000 && rest->fade_in == click,
                  "a clip pasted into its middle: cut around it, the rest "
                  "playing on from frame 37000");
  check(&c, "an audio clip over another");
  daw_history_undo(c.h);

  start(&c, "Insert Audio Clip");
  DAW_CLIP *whole = daw_arr_new_audio(c.h, c.p, au2, BAR / 2, w->sample);
  DAW_TEST_ASSERT(whole && whole->offset == 0 &&
                      whole->length == RATE * 4 / 25 &&
                      whole->fade_in == click &&
                      !daw_arr_new_audio(c.h, c.p, m, 0, w->sample),
                  "a whole sample as a clip: 4 seconds long (2 bars); not "
                  "on a MIDI track");
  DAW_TEST_ASSERT(whole && whole->warp && whole->bpm_milli == 120000,
                  "a loop's length: warped, 2 bars at 120 BPM guessed (d7)");
  check(&c, "an audio clip made");
  daw_history_undo(c.h);

  /* warped at 60 BPM (read twice as fast): split a beat in, the tail
   * from two beats of the sample on; its halves, their fades off, play
   * as the whole did */
  w = au->clips[0];
  w->warp = 1;
  w->bpm_milli = 60000;
  w->fade_in = w->fade_out = 0;
  float *wb = render_all(c.p, &n0);
  daw_edit_begin(c.h, "Split", 0);
  tail = daw_arr_split(c.h, c.p, au, w, BAR + BEAT);
  daw_edit_end(c.h);
  DAW_TEST_ASSERT(tail && tail->offset == 1000 + 2 * 24000 && tail->warp &&
                      tail->bpm_milli == 60000,
                  "a warped clip split a beat in: its tail from two beats of "
                  "the sample on, warped alike (%lld)",
                  tail ? (long long)tail->offset : -1);
  w->fade_out = 0;
  if (tail) {
    tail->fade_in = 0;
  }
  float *wa = render_all(c.p, &n1);
  DAW_TEST_ASSERT(wb && wa && n0 == n1 &&
                      !memcmp(wb, wa, n0 * 2 * sizeof(float)),
                  "its halves, their fades off: the same bits as one");
  free(wb);
  free(wa);
  daw_history_undo(c.h);

  /* reversed: the same stretch end to end, in the mirror; its markers
   * with it; back, where it was; undone exactly */
  {
    DAW_CLIP *z = daw_arr_clip_copy(w);
    daw_clip_marker_add(z, BEAT, 1000 + 2 * 24000);
    daw_clip_marker_add(z, 3 * BEAT, 1000 + 6 * 24000);
    const DAW_SAMPLE *zs = z->sample;
    DAW_SAMPLE big = *zs;
    big.total = 1000000;
    z->sample = &big;
    DAW_HISTORY *zh = daw_history_new(c.p, 10);
    const int64_t was = z->offset;
    const int64_t tail_at = daw_clip_offset_at(z, &c.p->tempo, daw_clip_end(z));
    daw_edit_begin(zh, "Rev", 0);
    const int ok = daw_arr_clip_reverse(zh, c.p, z);
    daw_edit_end(zh);
    DAW_TEST_ASSERT(ok && (z->fx & DAW_CLIP_REVERSE) &&
                        z->offset == 1000000 - tail_at &&
                        z->markers[0].tick == z->length - 3 * BEAT &&
                        z->markers[0].frame == 1000000 - (1000 + 6 * 24000) &&
                        z->markers[1].tick == z->length - BEAT,
                    "reversed: offset and markers in the mirror");
    daw_history_undo(zh);
    DAW_TEST_ASSERT(!(z->fx & DAW_CLIP_REVERSE) && z->offset == was &&
                        z->markers[0].tick == BEAT,
                    "undone: where it was");
    daw_edit_begin(zh, "Rev", 0);
    daw_arr_clip_reverse(zh, c.p, z);
    daw_arr_clip_reverse(zh, c.p, z);
    daw_edit_end(zh);
    DAW_TEST_ASSERT(!(z->fx & DAW_CLIP_REVERSE) &&
                        llabs(z->offset - was) <= 1 &&
                        z->markers[0].tick == BEAT &&
                        z->markers[0].frame == 1000 + 2 * 24000,
                    "reversed back: where it was");
    daw_history_free(zh);
    z->sample = zs;
    daw_clip_free(z);
  }

  /* warp markers (d7b): one added changes nothing, moved the sound
   * changes, undone it's back; split, the tail's shift with it */
  w = au->clips[0];
  float *m0 = render_all(c.p, &n0);
  daw_edit_begin(c.h, "Add Warp Marker", 0);
  int k = daw_arr_marker_add(c.h, c.p, w, BAR + BEAT);
  int k2 = daw_arr_marker_add(c.h, c.p, w, BAR + 3 * BEAT);
  daw_edit_end(c.h);
  float *m1 = render_all(c.p, &n1);
  DAW_TEST_ASSERT(k == 0 && k2 == 1 && w->n_markers == 2 &&
                      w->markers[0].tick == BEAT &&
                      w->markers[0].frame == 1000 + 2 * 24000 && m1 &&
                      n0 == n1 && !memcmp(m0, m1, n0 * 2 * sizeof(float)),
                  "markers added a beat and three in: pinned where they "
                  "play, the same bits");
  free(m1);
  daw_edit_begin(c.h, "Move Warp Marker", 0);
  const int64_t went = daw_arr_marker_move(c.h, c.p, w, 0, BAR + 4 * BEAT);
  daw_edit_end(c.h);
  const int64_t held = BAR + 3 * BEAT - 1;
  m1 = render_all(c.p, &n1);
  DAW_TEST_ASSERT(went == held && w->markers[0].frame == 1000 + 2 * 24000 &&
                      m1 && memcmp(m0, m1, n0 * 2 * sizeof(float)),
                  "moved past the next: held a tick before it, its frame "
                  "kept, the sound changed");
  free(m1);
  daw_history_undo(c.h);
  m1 = render_all(c.p, &n1);
  DAW_TEST_ASSERT(w->markers[0].tick == BEAT && m1 &&
                      !memcmp(m0, m1, n0 * 2 * sizeof(float)),
                  "undone: where it was, the same bits");
  free(m1);
  daw_edit_begin(c.h, "Split", 0);
  tail = daw_arr_split(c.h, c.p, au, w, BAR + 2 * BEAT);
  daw_edit_end(c.h);
  DAW_TEST_ASSERT(tail && tail->n_markers == 2 &&
                      tail->markers[1].tick == BEAT &&
                      tail->markers[1].frame == w->markers[1].frame,
                  "split: the tail's markers where they were on the timeline");
  daw_history_undo(c.h);
  daw_edit_begin(c.h, "Delete Warp Marker", 0);
  DAW_TEST_ASSERT(daw_arr_marker_delete(c.h, c.p, w, 1) && w->n_markers == 1 &&
                      !daw_arr_marker_delete(c.h, c.p, w, 5),
                  "a marker taken out; none past the last");
  daw_edit_end(c.h);
  free(m0);
  daw_clip_free(copy);
  daw_history_free(c.h);
  daw_project_free(c.p);
}

/* take lanes (d4d): made, shown under their track, hit; comped into the
 * track (audio where it played, declicked on the cuts; notes), what the
 * comp plays lit; a lane deleted -- each one undo */
static void test_takes(void) {
  CHECK c = {audio_project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *au = c.p->tracks[0];
  const DAW_SAMPLE *s = au->clips[0]->sample;
  const int64_t click = RATE * DAW_CLIP_FADE_MS / 1000;

  start(&c, "Takes");
  DAW_TRACK *l1 = daw_arr_take_new(c.h, au);
  DAW_TRACK *l2 = daw_arr_take_new(c.h, au);
  DAW_CLIP *k1 = l1 ? daw_clip_add_audio(l1, BAR, BAR, s, 1000, RATE) : NULL;
  daw_edit_clip_added(c.h, l1, 0);
  DAW_CLIP *k2 = l2 ? daw_clip_add_audio(l2, BAR, BAR, s, 50000, RATE) : NULL;
  daw_edit_clip_added(c.h, l2, 0);
  au->takes_shown = 1;
  DAW_TEST_ASSERT(l1 && l2 && !strcmp(l1->name, "Take 1") &&
                      !strcmp(l2->name, "Take 2") && l2->kind == au->kind &&
                      au->n_takes == 2,
                  "two take lanes, Take 1 and 2, the track's kind");
  check(&c, "two take lanes");

  DAW_ARR_LANE ln[16];
  int n = daw_arr_lanes(c.p, 2, -1, ln, 16);
  DAW_TEST_ASSERT(n == 5 && ln[0].take == -1 && ln[1].take == 0 &&
                      ln[2].take == 1 && ln[2].track == 0 && ln[2].row == 4 &&
                      ln[3].track == 1 && ln[3].take == -1,
                  "the lanes: the track, its two takes under it, then on");
  DAW_TEST_ASSERT(daw_arr_lane_find(ln, n, 0, 1) == 2 &&
                      daw_arr_lane_of(ln, n, 0) == 0 &&
                      daw_arr_lane_track(c.p, &ln[2]) == l2,
                  "found by track and take; its clips the lane's");
  DAW_ARR_VIEW v;
  daw_arr_view_init(&v);
  DAW_ARR_HIT h = daw_arr_hit(c.p, &v, ln, n, 4, daw_arr_tick_col(&v, BAR) + 2);
  DAW_TEST_ASSERT(h.track == 0 && h.take == 1 && h.clip == 0 &&
                      h.kind == DAW_ARR_HIT_CLIP,
                  "a hit on Take 2's clip");
  au->takes_shown = 0;
  DAW_TEST_ASSERT(daw_arr_lanes(c.p, 2, -1, ln, 16) == 3, "folded: none shown");
  au->takes_shown = 1;

  DAW_TEST_ASSERT(daw_arr_take_used(c.p, au, k1, BAR + BEAT) &&
                      !daw_arr_take_used(c.p, au, k2, BAR + BEAT),
                  "the track plays Take 1 (the same audio, in place)");
  start(&c, "Comp");
  DAW_TEST_ASSERT(daw_arr_comp(c.h, c.p, au, l2, BAR + BEAT, BAR + 2 * BEAT),
                  "Take 2's second beat comped");
  int i0 = daw_arr_clip_at(au, BAR), i1 = daw_arr_clip_at(au, BAR + BEAT),
      i2 = daw_arr_clip_at(au, BAR + 2 * BEAT);
  const DAW_CLIP *a = i0 >= 0 ? au->clips[i0] : NULL;
  const DAW_CLIP *b = i1 >= 0 ? au->clips[i1] : NULL;
  const DAW_CLIP *d = i2 >= 0 ? au->clips[i2] : NULL;
  DAW_TEST_ASSERT(au->n_clips == 3 && a && b && d && a->length == BEAT &&
                      a->offset == 1000 && a->fade_out == click &&
                      b->start == BAR + BEAT && b->length == BEAT &&
                      b->offset == 50000 + 24000 && b->fade_in == click &&
                      b->fade_out == click && d->offset == 1000 + 48000 &&
                      d->fade_in == click,
                  "the track: Take 1's first beat, Take 2's second (from "
                  "where it played), Take 1 again; declicked at the cuts");
  check(&c, "a comp");
  DAW_TEST_ASSERT(daw_arr_take_used(c.p, au, k2, BAR + BEAT) &&
                      !daw_arr_take_used(c.p, au, k1, BAR + BEAT) &&
                      daw_arr_take_used(c.p, au, k1, BAR) &&
                      !daw_arr_take_used(c.p, au, k2, BAR),
                  "what's lit follows the comp");

  start(&c, "Comp");
  daw_arr_comp(c.h, c.p, au, l2, 2 * BAR - BEAT, 2 * BAR + BEAT);
  DAW_TEST_ASSERT(daw_arr_clip_at(au, 2 * BAR) < 0 &&
                      daw_arr_clip_at(au, 2 * BAR - 1) >= 0,
                  "a comp past the take's end: silence there");
  check(&c, "a comp over an empty stretch");

  start(&c, "Delete lane");
  daw_arr_take_delete(c.h, au, 0);
  DAW_TEST_ASSERT(au->n_takes == 1 && au->takes[0] == l2,
                  "Take 1 deleted: Take 2 left");
  check(&c, "a lane deleted");
  start(&c, "Lane");
  DAW_TRACK *l3 = daw_arr_take_new(c.h, au);
  DAW_TEST_ASSERT(l3 && !strcmp(l3->name, "Take 3"),
                  "the next lane after Take 2: Take 3");
  check(&c, "a lane added");
  daw_history_free(c.h);
  daw_project_free(c.p);

  /* notes: a MIDI take's second half comped over A's clip */
  c = (CHECK){project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *ta = c.p->tracks[0];
  start(&c, "Take");
  DAW_TRACK *lm = daw_arr_take_new(c.h, ta);
  DAW_CLIP *km = daw_clip_add(lm, BAR, BAR);
  daw_edit_clip_added(c.h, lm, 0);
  daw_clip_note(km, 0, BEAT, 72, 0.5f);
  daw_clip_note(km, 2 * BEAT, BEAT, 74, 0.5f);
  daw_clip_note(km, 3 * BEAT, BEAT, 64, 0.5f);
  check(&c, "a MIDI take lane");
  start(&c, "Comp");
  daw_arr_comp(c.h, c.p, ta, lm, BAR + 2 * BEAT, 2 * BAR);
  DAW_TEST_ASSERT(!strcmp(clips(ta), "3840+1920[60@0 62@960 64@2880] "
                                     "5760+1920[74@0 64@960]"),
                  "the clip cut there (its last note hidden past its end), "
                  "the take's notes after (%s)",
                  clips(ta));
  check(&c, "a MIDI comp");
  DAW_TEST_ASSERT(daw_arr_take_used(c.p, ta, km, BAR + 3 * BEAT) &&
                      !daw_arr_take_used(c.p, ta, km, BAR),
                  "the take's notes played where they were comped, not "
                  "before");
  daw_history_free(c.h);
  daw_project_free(c.p);
}

/* a time selection: its stretches copied out, pasted elsewhere (what
 * was there and the selection's silence cleared), the other kind left
 * out; deleted (cleared); an audio clip's cut edges declicked */
static void test_range(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *a = c.p->tracks[0], *b = c.p->tracks[5];
  const int64_t r0 = BAR + BEAT, r1 = 3 * BAR, len = r1 - r0;

  DAW_CLIP **pa, **pb;
  size_t na, nb;
  DAW_TEST_ASSERT(daw_arr_range_copy(c.p, a, r0, r1, &pa, &na) && na == 1 &&
                      pa[0]->start == 0 && pa[0]->length == 3 * BEAT &&
                      pa[0]->n_notes == 2 && pa[0]->notes[0].start == 0 &&
                      pa[0]->notes[0].pitch == 62 &&
                      pa[0]->notes[1].start == 2 * BEAT,
                  "A's clip from its second beat: one piece at the range's "
                  "start, the notes starting inside");
  DAW_TEST_ASSERT(daw_arr_range_copy(c.p, b, r0, r1, &pb, &nb) && nb == 1 &&
                      pb[0]->length == len && pb[0]->n_notes == 1 &&
                      pb[0]->notes[0].start == 3 * BEAT &&
                      pb[0]->notes[0].pitch == 50,
                  "B's long clip: the range's stretch, its bar-3 note");
  DAW_CLIP **none;
  size_t nn;
  DAW_TEST_ASSERT(daw_arr_range_copy(c.p, a, 3 * BAR, 4 * BAR, &none, &nn) &&
                      !none && !nn,
                  "an empty stretch: nothing");

  start(&c, "Paste");
  DAW_TEST_ASSERT(daw_arr_range_paste(c.h, c.p, a, pa, na, len, 3 * BAR),
                  "pasted");
  DAW_TEST_ASSERT(!strcmp(clips(a), "3840+3840[60@0 62@960 64@2880] "
                                    "11520+2880[62@0 64@1920]"),
                  "A's piece at bar 4 (%s)", clips(a));
  check(&c, "a range pasted");

  start(&c, "Paste");
  daw_arr_range_paste(c.h, c.p, b, pa, na, len, BAR);
  DAW_TEST_ASSERT(!strcmp(clips(b), "0+3840[48@0] 3840+2880[62@0 64@1920] "
                                    "10560+4800[51@960]"),
                  "over B: the selection's span cleared, the piece in it "
                  "(%s)",
                  clips(b));
  check(&c, "a range pasted over a clip");
  daw_history_undo(c.h);

  start(&c, "Delete");
  daw_arr_clear(c.h, c.p, b, r0, r1, NULL);
  DAW_TEST_ASSERT(!strcmp(clips(b), "0+4800[48@0 49@3840] 11520+3840[51@0]"),
                  "the range deleted from B: its two ends left (%s)", clips(b));
  check(&c, "a range deleted");
  daw_arr_range_free(pa, na);
  daw_arr_range_free(pb, nb);
  daw_history_free(c.h);
  daw_project_free(c.p);

  c = (CHECK){audio_project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_TRACK *au = c.p->tracks[0], *au2 = c.p->tracks[1], *m = c.p->tracks[2];
  const int64_t click = RATE * DAW_CLIP_FADE_MS / 1000;
  DAW_CLIP **pc;
  size_t nc;
  DAW_TEST_ASSERT(
      daw_arr_range_copy(c.p, au, BAR + BEAT, BAR + 2 * BEAT, &pc, &nc) &&
          nc == 1 && pc[0]->offset == 1000 + 24000 && pc[0]->fade_in == click &&
          pc[0]->fade_out == click && pc[0]->length == BEAT,
      "the clip's second beat: from frame 25000, declicked");
  start(&c, "Paste");
  daw_arr_range_paste(c.h, c.p, au2, pc, nc, BEAT, 0);
  daw_arr_range_paste(c.h, c.p, m, pc, nc, BEAT, 0);
  DAW_TEST_ASSERT(au2->n_clips == 1 && au2->clips[0]->offset == 25000 &&
                      au2->clips[0]->start == 0 && !m->n_clips,
                  "onto the other audio track; the MIDI track left alone");
  check(&c, "audio pasted");
  daw_arr_range_free(pc, nc);
  daw_history_free(c.h);
  daw_project_free(c.p);
}

/* d5b: return tracks made and deleted (the sends after one moving
 * down), kept after every other track */
static void test_returns(void) {
  CHECK c = {project(), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_PROJECT *p = c.p;
  start(&c, "Insert Return Track");
  int ra = daw_arr_return_new(c.h, p);
  DAW_TEST_ASSERT(ra == 6 && p->tracks[6]->kind == DAW_TRACK_RETURN,
                  "a return after everything");
  check(&c, "a return made");
  start(&c, "Insert Return Track");
  int rb = daw_arr_return_new(c.h, p);
  daw_edit_end(c.h);
  free(c.before);
  p->tracks[0]->chain.mixer.send[0] = 0.25f;
  p->tracks[0]->chain.mixer.send[1] = 0.5f;
  p->tracks[6]->chain.mixer.send[1] = 0.75f;
  start(&c, "Insert MIDI Track");
  int at = daw_arr_track_new(c.h, p, rb, DAW_TRACK_MIDI);
  DAW_TEST_ASSERT(at == 6 && daw_project_first_return(p) == 7,
                  "a track made after a return: before the returns");
  check(&c, "a track before the returns");
  daw_history_undo(c.h);
  start(&c, "Group Tracks");
  DAW_TEST_ASSERT(daw_arr_group(c.h, p, 5, 6) < 0, "a return isn't grouped");
  daw_edit_end(c.h);
  free(c.before);
  start(&c, "Delete Track");
  int gone = daw_arr_track_delete(c.h, p, 6, 6);
  DAW_TEST_ASSERT(gone == 1 && daw_project_returns(p) == 1 &&
                      p->tracks[0]->chain.mixer.send[0] == 0.5f &&
                      p->tracks[0]->chain.mixer.send[1] == 0.0f &&
                      p->tracks[6]->chain.mixer.send[0] == 0.0f,
                  "A gone: the sends to B now B's, A's own gone");
  check(&c, "a return deleted");
  DAW_TEST_ASSERT(builds(p), "it builds");
  free(c.before);
  daw_history_free(c.h);
  daw_project_free(p);
}

/* tracks moved: a block with its insides, in and out of groups, undone;
 * a device along its own part of a chain */
static void names(const DAW_PROJECT *p, char *out, size_t cap) {
  size_t n = 0;
  for (size_t i = 0; i < p->n_tracks && n + 8 < cap; i++) {
    const int up = p->tracks[i]->parent;
    n += (size_t)snprintf(out + n, cap - n, "%s%s/", p->tracks[i]->name,
                          up >= 0 ? p->tracks[up]->name : "");
  }
}

static void test_moves(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_HISTORY *h = daw_history_new(p, 16);
  DAW_TRACK *a = daw_track_add(p, "a", DAW_TRACK_MIDI, -1);
  DAW_TRACK *g = daw_track_add(p, "g", DAW_TRACK_GROUP, -1);
  daw_track_add(p, "b", DAW_TRACK_MIDI, 1);
  daw_track_add(p, "c", DAW_TRACK_MIDI, 1);
  daw_track_add(p, "d", DAW_TRACK_MIDI, -1);
  daw_track_add(p, "r", DAW_TRACK_RETURN, -1);
  if (!a || !g) {
    DAW_TEST_ASSERT(0, "made");
    return;
  }
  char s[128] = "";
#define MOVE(call, want, note)                                                 \
  do {                                                                         \
    daw_edit_begin(h, "m", 0);                                                 \
    call;                                                                      \
    daw_edit_end(h);                                                           \
    names(p, s, sizeof s);                                                     \
    DAW_TEST_ASSERT(!strcmp(s, want), note ": %s", s);                         \
  } while (0)
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_step(h, p, 0, 0, 1) == 3, "at 3"),
       "g/bg/cg/a/d/r/", "a past the group, whole");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_step(h, p, 3, 3, -1) == 0, "at 0"),
       "a/g/bg/cg/d/r/", "and back over it");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_step(h, p, 2, 2, -1) == 1, "out"),
       "a/b/g/cg/d/r/", "off a group's top: out of it");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_move(h, p, 1, 1, 3, 2) == 2, "in"),
       "a/g/bg/cg/d/r/", "into a group");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_step(h, p, 3, 3, 1) == 3, "out, down"),
       "a/g/bg/c/d/r/", "off its bottom: out of it");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_move(h, p, 1, 1, 5, -1) == 3, "g"),
       "a/c/d/g/bg/r/", "a group's block to the end, the returns after it");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_move(h, p, 0, 0, 6, -1) == -1, "r"),
       "a/c/d/g/bg/r/", "not past a return");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_move(h, p, 3, 3, 4, 3) == -1, "self"),
       "a/c/d/g/bg/r/", "not into itself");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_move(h, p, 5, 5, 0, -1) == -1, "ret"),
       "a/c/d/g/bg/r/", "a return stays");
  daw_history_undo(h);
  while (daw_history_undo(h)) {
  }
  names(p, s, sizeof s);
  DAW_TEST_ASSERT(!strcmp(s, "a/g/bg/cg/d/r/"), "all undone: %s", s);
#undef MOVE
  DAW_CHAIN *c = &a->chain;
  const char *ids[] = {"daw.arpeggiator", "daw.synth", "daw.eq8", "daw.delay"};
  for (size_t i = 0; i < 4; i++) {
    DAW_TEST_ASSERT(daw_chain_add(c, ids[i]) != NULL, "%s added", ids[i]);
  }
  if (c->n_devices == 4) {
    size_t lo, hi, lo2, hi2;
    daw_edit_device_range(c, 3, &lo, &hi);
    daw_edit_device_range(c, 1, &lo2, &hi2);
    DAW_TEST_ASSERT(lo == 2 && hi == 3 && lo2 == 1 && hi2 == 1,
                    "the effects' part, the instrument's own");
    daw_edit_begin(h, "d", 0);
    DAW_TEST_ASSERT(daw_edit_device_move(h, c, 3, 2) &&
                        !strcmp(c->devices[2]->type->id, "daw.delay"),
                    "effects swap");
    DAW_TEST_ASSERT(!daw_edit_device_move(h, c, 2, 1) &&
                        !daw_edit_device_move(h, c, 0, 2),
                    "not past the instrument");
    daw_edit_end(h);
    daw_history_undo(h);
    DAW_TEST_ASSERT(!strcmp(c->devices[3]->type->id, "daw.delay"), "undone");
  }
  daw_history_free(h);
  daw_project_free(p);
}

/* tracks picked apart brought together, and grouped: one undo step */
static void test_gather(void) {
  CHECK c = {daw_project_new(48000), NULL, NULL};
  c.h = daw_history_new(c.p, 100);
  DAW_PROJECT *p = c.p;
  daw_track_add(p, "a", DAW_TRACK_MIDI, -1);
  daw_track_add(p, "b", DAW_TRACK_MIDI, -1);
  daw_track_add(p, "c", DAW_TRACK_MIDI, -1);
  DAW_TRACK *g = daw_track_add(p, "G", DAW_TRACK_GROUP, -1);
  (void)g;
  daw_track_add(p, "g1", DAW_TRACK_MIDI, 3);
  daw_track_add(p, "d", DAW_TRACK_MIDI, -1);
  const int inside[] = {0, 4}, along[] = {3, 4}, apart[] = {0, 2, 3};
  DAW_TEST_ASSERT(!daw_arr_tracks_siblings(p, inside, 2) &&
                      daw_arr_tracks_siblings(p, along, 2) &&
                      daw_arr_tracks_siblings(p, apart, 3),
                  "one level: a group's own tracks go along with it");
  DAW_PROJECT *q = daw_project_new(48000);
  daw_track_add(q, "a", DAW_TRACK_MIDI, -1);
  daw_track_add(q, "R", DAW_TRACK_RETURN, -1);
  const int with_return[] = {0, 1};
  DAW_TEST_ASSERT(!daw_arr_tracks_siblings(q, with_return, 2) &&
                      !daw_arr_tracks_siblings(q, with_return + 1, 1),
                  "a return isn't grouped");
  daw_project_free(q);
  int first = -1, last = -1;
  start(&c, "Group Tracks");
  DAW_TEST_ASSERT(!daw_arr_tracks_gather(c.h, p, inside, 2, &first, &last),
                  "two levels aren't gathered");
  DAW_TEST_ASSERT(
      daw_arr_tracks_gather(c.h, p, apart, 3, &first, &last) && first == 0 &&
          last == 2 && !strcmp(p->tracks[1]->name, "c") &&
          !strcmp(p->tracks[2]->name, "G") &&
          !strcmp(p->tracks[3]->name, "g1") && p->tracks[3]->parent == 2 &&
          !strcmp(p->tracks[4]->name, "b"),
      "side by side, the group's own with it (%d..%d)", first, last);
  check(&c, "gathered");
  daw_history_undo(c.h);

  start(&c, "Group Tracks");
  const int at = daw_arr_tracks_group(c.h, p, apart, 3);
  DAW_TEST_ASSERT(
      at == 0 && p->tracks[1]->parent == 0 &&
          !strcmp(p->tracks[1]->name, "a") &&
          !strcmp(p->tracks[2]->name, "c") && p->tracks[2]->parent == 0 &&
          p->tracks[3]->parent == 0 && p->tracks[4]->parent == 3 &&
          !strcmp(p->tracks[5]->name, "b") && p->tracks[5]->parent == -1,
      "grouped in their order; b stays out");
  check(&c, "grouped from apart");
  daw_history_undo(c.h);
  daw_history_free(c.h);
  daw_project_free(p);
}

int main(void) {
  test_gather();
  test_moves();
  test_returns();
  test_audio_clips();
  test_takes();
  test_view();
  test_wheel();
  test_shown();
  test_lanes();
  test_lane_heights();
  test_lane_fit();
  test_grid();
  test_grid_set();
  test_tempo_parse();
  test_ruler();
  test_hit();
  test_clips();
  test_clip_span();
  test_range();
  test_tracks();
  return daw_test_summary();
}
