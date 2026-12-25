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

static char *text_of(const DAW_PROJECT *project) {
  char err[128];
  return daw_project_text(project, NULL, err, sizeof err);
}

static int builds(DAW_PROJECT *project) {
  char err[256];
  DAW_PLAN *plan = daw_plan_build(project, NULL, err, sizeof err);

  if (!plan) {
    printf("    (%s)\n", err);
  }

  daw_plan_free(plan);
  return plan != NULL;
}

/* a command's text before; then undone: before, redone: after */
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
  int ok_undo = label && undone && checks->before &&
                !strcmp(undone, checks->before) && builds(checks->p);
  const char *again = daw_history_redo(checks->h);
  char *redone = text_of(checks->p);
  int ok_redo =
      again && redone && after && !strcmp(redone, after) && builds(checks->p);

  DAW_TEST_ASSERT(changed && ok_undo && ok_redo,
                  "%s: undone as it was, redone as it became", what);
  free(after);
  free(undone);
  free(redone);
  free(checks->before);
  checks->before = NULL;
}

static int starts(const char *text, const char *prefix) {
  return !strncmp(text, prefix, strlen(prefix));
}

/* a track's clips as "start+length[pitch@start ...]" by start */
static const char *clips(const DAW_TRACK *track) {
  static char buf[1024];
  size_t off = 0;
  buf[0] = '\0';
  int64_t from = INT64_MIN;

  for (size_t k = 0; k < track->n_clips; k++) {
    const DAW_CLIP *best = NULL;
    for (size_t i = 0; i < track->n_clips; i++) {
      const DAW_CLIP *clip = track->clips[i];
      if (clip->start > from && (!best || clip->start < best->start)) {
        best = clip;
      }
    }

    if (!best) {
      break;
    }

    from = best->start;
    off += (size_t)snprintf(buf + off, sizeof buf - off, "%s%lld+%lld[",
                            k ? " " : "", (long long)best->start,
                            (long long)best->length);

    for (size_t count = 0; count < best->n_notes && off < sizeof buf; count++) {
      off += (size_t)snprintf(buf + off, sizeof buf - off, "%s%u@%lld",
                              count ? " " : "", best->notes[count].pitch,
                              (long long)best->notes[count].start);
    }

    off += (size_t)snprintf(buf + off, sizeof buf - off, "]");
  }

  return buf;
}

/* A (a synth, a bar-long clip at bar 2 with three notes), G a group
 * holding G1 and G2, a group holding G21, then B (a synth, a 4-bar
 * clip from 0) */
static DAW_PROJECT *project(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track_a = daw_track_add(project, "A", DAW_TRACK_MIDI, -1);

  daw_track_add(project, "G", DAW_TRACK_GROUP, -1);
  daw_track_add(project, "G1", DAW_TRACK_MIDI, 1);
  daw_track_add(project, "G2", DAW_TRACK_GROUP, 1);
  daw_track_add(project, "G21", DAW_TRACK_MIDI, 3);
  DAW_TRACK *track_b = daw_track_add(project, "B", DAW_TRACK_MIDI, -1);

  daw_chain_add(&track_a->chain, "daw.synth");
  daw_chain_add(&track_b->chain, "daw.synth");
  DAW_CLIP *clip = daw_clip_add(track_a, BAR, BAR);

  daw_clip_note(clip, 0, BEAT, 60, 0.5f);
  daw_clip_note(clip, BEAT, 2 * BEAT, 62, 0.5f);
  daw_clip_note(clip, 3 * BEAT, BEAT, 64, 0.5f);
  DAW_CLIP *other_clip = daw_clip_add(track_b, 0, 4 * BAR);

  for (int i = 0; i < 4; i++) {
    daw_clip_note(other_clip, i * BAR, BEAT, (uint8_t)(48 + i), 0.75f);
  }

  project->length = 4 * BAR;
  return project;
}

/* the wheel: a click as before (a lane's rows down, eight columns on), a
 * hi-res wheel's eighths and a touchpad's amounts their share, nothing lost
 * between them */
static void test_wheel(void) {
  DAW_ARR_VIEW view;
  DAW_ARR_WHEEL w = {0};

  daw_arr_view_init(&view);
  daw_arr_wheel(&view, &w, 0, DAW_ARR_CLICK);
  DAW_TEST_ASSERT(view.top == view.lane_h, "a click down: a lane's rows");
  daw_arr_wheel(&view, &w, DAW_ARR_CLICK, 0);
  DAW_TEST_ASSERT(view.left == DAW_ARR_WHEEL_COLS * view.zoom,
                  "a click right: eight columns on");
  daw_arr_wheel(&view, &w, -DAW_ARR_CLICK, -DAW_ARR_CLICK);
  DAW_TEST_ASSERT(view.top == 0 && view.left == 0, "and back, both at once");

  for (int i = 0; i < 8; i++) {
    daw_arr_wheel(&view, &w, 0, DAW_ARR_CLICK / 8);
  }

  DAW_TEST_ASSERT(view.top == view.lane_h && w.rows == 0,
                  "eight eighths: one click's rows, no rest");
  daw_arr_view_init(&view);
  daw_arr_wheel(&view, &w, 0, DAW_ARR_CLICK / view.lane_h - 1);
  DAW_TEST_ASSERT(view.top == 0, "short of a row: nothing yet");
  daw_arr_wheel(&view, &w, 0, 1);
  DAW_TEST_ASSERT(view.top == 1, "the rest made up: the row");
  daw_arr_wheel(&view, &w, 0, -1);
  DAW_TEST_ASSERT(view.top == 1 && w.rows < 0,
                  "turned round: the old way's rest dropped");

  daw_arr_view_init(&view);
  w = (DAW_ARR_WHEEL){0};
  daw_arr_wheel(&view, &w, 15, 0);
  DAW_TEST_ASSERT(view.left == view.zoom, "an eighth across: a column");
  daw_arr_wheel(&view, &w, 1, 0);
  DAW_TEST_ASSERT(view.left == view.zoom + DAW_ARR_WHEEL_COLS * view.zoom / 120,
                  "finer: its share of the ticks");
  daw_arr_wheel(&view, &w, -10 * DAW_ARR_CLICK, 0);
  DAW_TEST_ASSERT(view.left == 0 && w.ticks == 0,
                  "never before 0, no rest left there");

  DAW_TEST_ASSERT(daw_arr_wheel_clicks(&w, 60) == 0 &&
                      daw_arr_wheel_clicks(&w, 60) == 1 &&
                      daw_arr_wheel_clicks(&w, -3 * DAW_ARR_CLICK) == -3,
                  "whole clicks for the zooms: two halves one, three back");
}

/* the view drawn on its way: whole rows and columns, the rest in pixels */
static void test_shown(void) {
  DAW_ARR_VIEW view;
  DAW_ARR_VIEW other_view;
  int dx;
  int dy;

  daw_arr_view_init(&view);
  view.top = 10;
  view.left = 40 * view.zoom;
  daw_arr_view_at(&view, 40.0 * 13, 10.0 * 27, 13, 27, &other_view, &dx, &dy);
  DAW_TEST_ASSERT(other_view.top == 10 && other_view.left == view.left &&
                      dx == 0 && dy == 0,
                  "there: the view itself, nothing to draw by");
  daw_arr_view_at(&view, 37.5 * 13, 8.0 * 27 + 20, 13, 27, &other_view, &dx,
                  &dy);
  DAW_TEST_ASSERT(other_view.top == 8 && dy == 20 &&
                      other_view.left == 37 * view.zoom && dx == 6,
                  "on its way: 8 rows and 20 px down, 37 columns and 6 px "
                  "across (%d %d %lld %d)",
                  other_view.top, dy, (long long)(other_view.left / view.zoom),
                  dx);
  view.left = 40 * view.zoom + view.zoom / 4;
  daw_arr_view_at(&view, (40.25 - 2.5) * 13, 0, 13, 27, &other_view, &dx, &dy);
  DAW_TEST_ASSERT(other_view.left == 37 * view.zoom + view.zoom / 4 && dx == 6,
                  "a column's ticks' phase kept: 3 columns back, half a "
                  "column across (%lld %d)",
                  (long long)(other_view.left - 37 * view.zoom), dx);
  daw_arr_view_at(&view, 0.1 * 13, 0, 13, 27, &other_view, &dx, &dy);
  DAW_TEST_ASSERT(other_view.left == 0 && dx == 1,
                  "never before 0: from 0 by the rest");
  daw_arr_view_at(&view, 1e9, 1e9, 0, 0, &other_view, &dx, &dy);
  DAW_TEST_ASSERT(other_view.left == view.left && other_view.top == view.top &&
                      !dx && !dy,
                  "no cell size: the view");
}

static void test_view(void) {
  DAW_ARR_VIEW view;
  daw_arr_view_init(&view);
  DAW_TEST_ASSERT(view.zoom == BEAT / 4 && daw_arr_col_tick(&view, 4) == BEAT &&
                      daw_arr_tick_col(&view, BEAT + 1) == 4,
                  "a beat four columns: column 4 is beat 2, a tick on too");
  view.left = BEAT;
  DAW_TEST_ASSERT(daw_arr_tick_col(&view, BEAT - 1) == -1 &&
                      daw_arr_tick_col(&view, 0) == -4,
                  "left of the view: negative columns, floored");
  view.left = 0;
  daw_arr_zoom(&view, 1, 8); /* 2 beats under column 8 */
  DAW_TEST_ASSERT(view.zoom == BEAT / 8 &&
                      daw_arr_col_tick(&view, 8) == 2 * BEAT,
                  "zoomed in at column 8: half the ticks a column, its tick "
                  "stays under it (the edge can't go before 0)");
  daw_arr_zoom(&view, 10, 0);
  DAW_TEST_ASSERT(view.zoom == DAW_ARR_ZOOM_MIN, "zoom in stops at its least");
  daw_arr_zoom(&view, -30, 0);
  DAW_TEST_ASSERT(view.zoom == DAW_ARR_ZOOM_MAX, "... and out at its most");
  daw_arr_view_init(&view);
  view.left = 4 * BAR;
  daw_arr_zoom(&view, -1, 10);
  DAW_TEST_ASSERT(view.zoom == BEAT / 2 &&
                      daw_arr_col_tick(&view, 10) == 4 * BAR + 10 * BEAT / 4,
                  "zoomed out at column 10: its tick stays");

  daw_arr_view_init(&view);
  daw_arr_follow(&view, 50 * BEAT / 4, 40);
  DAW_TEST_ASSERT(view.left == 50 * BEAT / 4,
                  "a playhead off the right: a page "
                  "on, it at the left edge");
  daw_arr_follow(&view, 60 * BEAT / 4, 40);
  DAW_TEST_ASSERT(view.left == 50 * BEAT / 4, "... in view: nothing moves");
  daw_arr_view_init(&view);
  daw_arr_reveal(&view, 39 * BEAT / 4, 40, 4);
  DAW_TEST_ASSERT(daw_arr_tick_col(&view, 39 * BEAT / 4) == 35,
                  "a cursor near the right edge: just enough, 4 columns in");
  daw_arr_reveal(&view, 0, 40, 4);
  DAW_TEST_ASSERT(view.left == 0, "... back at the start: the edge stays at 0");
}

static void test_lane_heights(void) {
  DAW_PROJECT *song = project();
  DAW_ARR_LANE lanes[16];
  song->tracks[1]->lane_rows = 7;
  int count = daw_arr_lanes(song, 2, -1, lanes, 16);

  DAW_TEST_ASSERT(lanes[1].h == 7 && lanes[0].h == 2 &&
                      lanes[2].row == lanes[1].row + 7 &&
                      daw_arr_lanes_rows(lanes, count) == 2 * 5 + 7,
                  "a track's own height, the others the view's");
  daw_arr_lanes(song, 2, 3, lanes, 16);
  DAW_TEST_ASSERT(lanes[3].h == DAW_ARR_LANE_ZOOM && lanes[1].h == 7 &&
                      lanes[4].row == lanes[3].row + DAW_ARR_LANE_ZOOM,
                  "the selected one enlarged");
  song->tracks[3]->lane_rows = DAW_ARR_LANE_ZOOM + 5;
  daw_arr_lanes(song, 2, 3, lanes, 16);
  DAW_TEST_ASSERT(lanes[3].h == DAW_ARR_LANE_ZOOM + 5,
                  "a track taller than that keeps its height");
  song->tracks[3]->lane_rows = 0;
  count = daw_arr_lanes(song, 4, -1, lanes, 16);
  DAW_TEST_ASSERT(lanes[1].h == 14 && lanes[0].h == 4 &&
                      daw_arr_lanes_rows(lanes, count) == 4 * 5 + 14 &&
                      daw_arr_lanes_height(song, 4, -1) == 4 * 5 + 14,
                  "zoomed in: its own height doubled with the others");
  daw_arr_lanes(song, 1, -1, lanes, 16);
  DAW_TEST_ASSERT(lanes[1].h == 4 && lanes[0].h == 1,
                  "zoomed out: halved (rounded up), the others a row");
  song->tracks[1]->lane_rows = 1;
  daw_arr_lanes(song, 1, -1, lanes, 16);
  DAW_TEST_ASSERT(lanes[1].h == 1, "never under a row");
  DAW_TEST_ASSERT(daw_arr_own_rows(14, 4) == 7 && daw_arr_own_rows(3, 1) == 6 &&
                      daw_arr_own_rows(0, 3) == 1 &&
                      daw_arr_own_rows(500, 1) == DAW_ARR_TRACK_MAX,
                  "rows shown back to an own height, within its range");
  daw_project_free(song);
}

static void test_lane_fit(void) {
  DAW_PROJECT *song = project(); /* six lanes */
  DAW_TEST_ASSERT(daw_arr_lane_fit(song, -1, 100) == DAW_ARR_LANE_MAX,
                  "room to spare: as tall as they go");
  DAW_TEST_ASSERT(daw_arr_lane_fit(song, -1, 18) == 3 &&
                      daw_arr_lanes_height(song, 3, -1) == 18,
                  "the tallest that fits, exactly");
  DAW_TEST_ASSERT(daw_arr_lane_fit(song, -1, 17) == 2, "a row short: lower");
  DAW_TEST_ASSERT(daw_arr_lane_fit(song, -1, 3) == 1, "none fits: a row each");
  DAW_TEST_ASSERT(daw_arr_lane_fit(song, 0, 15) == 1 &&
                      daw_arr_lanes_height(song, 1, 0) == DAW_ARR_LANE_ZOOM + 5,
                  "the enlarged track counted");
  daw_project_free(song);
}

static void test_lanes(void) {
  DAW_PROJECT *song = project();
  DAW_ARR_LANE lanes[16];
  int count = daw_arr_lanes(song, 2, -1, lanes, 16);

  DAW_TEST_ASSERT(count == 6 && lanes[2].track == 2 && lanes[2].depth == 1 &&
                      lanes[4].depth == 2 && lanes[5].row == 10,
                  "nothing folded: six lanes, two rows each, depths 1 and 2 "
                  "inside the groups");
  song->tracks[3]->folded = 1;
  count = daw_arr_lanes(song, 2, -1, lanes, 16);
  DAW_TEST_ASSERT(count == 6 && daw_arr_lane_of(lanes, count, 4) == -1 &&
                      lanes[4].slim && lanes[4].h == 1 && lanes[4].row == 8 &&
                      !lanes[3].slim && daw_arr_lane_of(lanes, count, 5) == 5 &&
                      lanes[5].row == 9 && daw_arr_hidden(song, 4) &&
                      daw_arr_shown(song, 4) == 3 &&
                      daw_arr_lanes_rows(lanes, count) == 11,
                  "G2 folded: G21 slim (a row, no lane of its own), G2 shown "
                  "for it");
  DAW_TEST_ASSERT(daw_arr_lane_at(song, lanes, count, 8) == 3 &&
                      daw_arr_lane_at(song, lanes, count, 7) == 3 &&
                      daw_arr_lane_at(song, lanes, count, 9) == 5 &&
                      daw_arr_lane_at(song, lanes, count, 10) == 5 &&
                      daw_arr_lane_at(song, lanes, count, 11) == -1 &&
                      daw_arr_lane_at(song, lanes, count, -1) == -1,
                  "rows to lanes: G21's slim row is G2's; past the end none");
  song->tracks[1]->folded = 1;
  count = daw_arr_lanes(song, 1, -1, lanes, 16);
  DAW_TEST_ASSERT(count == 6 && lanes[1].track == 1 && !lanes[1].slim &&
                      lanes[2].slim && lanes[3].slim && lanes[4].slim &&
                      lanes[5].track == 5 && !lanes[5].slim &&
                      lanes[5].row == 5 && daw_arr_shown(song, 4) == 1,
                  "G folded too: everything inside it slim, the outermost "
                  "fold shown for G21");
  DAW_TEST_ASSERT(daw_arr_lane_at(song, lanes, count, 4) == 1,
                  "... a click on G21's row is on G");
  DAW_TEST_ASSERT(daw_arr_step_track(song, 0, 1) == 1 &&
                      daw_arr_step_track(song, 1, 1) == 5 &&
                      daw_arr_step_track(song, 5, 1) == 5 &&
                      daw_arr_step_track(song, 4, -1) == 0 &&
                      daw_arr_step_track(song, 0, -1) == 0,
                  "↑ ↓ step over the folded tracks; a hidden one from its "
                  "fold; the ends stay");
  daw_project_free(song);
}

static void test_grid(void) {
  DAW_PROJECT *song = project();
  DAW_ARR_VIEW view;
  daw_arr_view_init(&view);

  char name[32];
  DAW_ARR_GRID grid = daw_arr_grid(song, &view);

  daw_arr_grid_name(grid, name, sizeof name);
  DAW_TEST_ASSERT(grid.ticks == BEAT && !grid.bars && !strcmp(name, "1/4"),
                  "a beat four columns: the grid is the beat (\"%s\")", name);
  view.zoom = 30;
  grid = daw_arr_grid(song, &view);
  daw_arr_grid_name(grid, name, sizeof name);
  DAW_TEST_ASSERT(grid.ticks == BEAT / 8 && !strcmp(name, "1/32"),
                  "zoomed in: 1/32 (four columns)");
  view.zoom = 60;
  grid = daw_arr_grid(song, &view);
  DAW_TEST_ASSERT(grid.ticks == BEAT / 4, "a 32nd two columns: too fine, 1/16");
  view.zoom = BEAT;
  grid = daw_arr_grid(song, &view);
  daw_arr_grid_name(grid, name, sizeof name);
  DAW_TEST_ASSERT(grid.bars == 1 && grid.ticks == BAR && !strcmp(name, "1 Bar"),
                  "a beat a column: a bar");
  view.zoom = BAR;
  grid = daw_arr_grid(song, &view);
  daw_arr_grid_name(grid, name, sizeof name);
  DAW_TEST_ASSERT(grid.bars == 4 && !strcmp(name, "4 Bars"),
                  "a bar a column: 4 bars (three columns at least)");

  grid = (DAW_ARR_GRID){BEAT, 0};
  DAW_TEST_ASSERT(daw_arr_snap(song, grid, 1000, 0) == BEAT &&
                      daw_arr_snap(song, grid, 1500, 0) == 2 * BEAT &&
                      daw_arr_snap(song, grid, 1440, 0) == BEAT &&
                      daw_arr_snap(song, grid, -5, 0) == 0,
                  "the nearest beat (half way: the earlier); never before 0");
  DAW_TEST_ASSERT(daw_arr_snap(song, grid, 1000, -1) == BEAT &&
                      daw_arr_snap(song, grid, 1000, 1) == 2 * BEAT &&
                      daw_arr_snap(song, grid, 2 * BEAT, 1) == 2 * BEAT,
                  "at or before, at or after (a line is its own)");
  DAW_TEST_ASSERT(daw_arr_step(song, grid, BEAT, 1) == 2 * BEAT &&
                      daw_arr_step(song, grid, BEAT, -1) == 0 &&
                      daw_arr_step(song, grid, 1000, -1) == BEAT &&
                      daw_arr_step(song, grid, 0, -1) == 0,
                  "a step: the line strictly after / before");

  /* 3/4 from beat 6 (a bar and a half into the song) */
  daw_tempo_map_set(&song->tempo, 6 * BEAT, daw_tempo_bpm(120000, RATE), 3);
  grid = (DAW_ARR_GRID){BAR, 1};
  DAW_TEST_ASSERT(daw_arr_snap(song, grid, 5000, -1) == BAR &&
                      daw_arr_snap(song, grid, 5000, 1) == 6 * BEAT &&
                      daw_arr_snap(song, grid, 7000, -1) == 6 * BEAT &&
                      daw_arr_snap(song, grid, 7000, 1) == 9 * BEAT &&
                      daw_arr_bar_ticks(song, 7000) == 3 * BEAT,
                  "bars across a segment: its start is a line, 3/4 bars "
                  "after it");
  grid = (DAW_ARR_GRID){2 * BEAT, 0};
  DAW_TEST_ASSERT(daw_arr_snap(song, grid, 8 * BEAT + 10, 1) == 9 * BEAT &&
                      daw_arr_snap(song, grid, 9 * BEAT + 10, -1) == 9 * BEAT &&
                      daw_arr_snap(song, grid, 10 * BEAT + 500, 0) == 11 * BEAT,
                  "halves in 3/4: two beats, then one to the bar's line");
  daw_project_free(song);
}

static void test_grid_set(void) {
  DAW_PROJECT *song = project();
  DAW_ARR_VIEW view;
  daw_arr_view_init(&view);

  char name[32];
  DAW_TEST_ASSERT(!view.grid.fixed && view.grid.width == 2 && view.grid.snap &&
                      !view.grid.triplet &&
                      daw_arr_grid_cols(view.grid.width) == DAW_ARR_GRID_COLS,
                  "a view's grid: adaptive, medium, snapping");
  view.grid.triplet = 1;
  DAW_ARR_GRID grid = daw_arr_grid(song, &view);

  daw_arr_grid_name(grid, name, sizeof name);
  DAW_TEST_ASSERT(grid.ticks == BEAT * 4 / 3 && !strcmp(name, "1/3"),
                  "triplets, a beat four columns: a quarter triplet's under "
                  "three, a half's (\"%s\")",
                  name);
  view.zoom = 30;
  grid = daw_arr_grid(song, &view);
  daw_arr_grid_name(grid, name, sizeof name);
  DAW_TEST_ASSERT(grid.ticks == BEAT / 6 && !strcmp(name, "1/24"),
                  "zoomed in: a 16th triplet (\"%s\")", name);
  view.zoom = BEAT / 4;
  view.grid.triplet = 0;
  daw_arr_grid_narrow(&view.grid, -1);
  grid = daw_arr_grid(song, &view);
  DAW_TEST_ASSERT(view.grid.width == 1 && grid.ticks == BEAT / 2,
                  "narrower: 8ths two columns apart");
  daw_arr_grid_narrow(&view.grid, 1);
  daw_arr_grid_narrow(&view.grid, 1);
  daw_arr_grid_narrow(&view.grid, 1);
  daw_arr_grid_narrow(&view.grid, 1);
  grid = daw_arr_grid(song, &view);
  DAW_TEST_ASSERT(view.grid.width == DAW_ARR_WIDTHS - 1 && grid.bars == 1 &&
                      !strcmp(daw_arr_width_name(view.grid.width), "Widest"),
                  "widest: 12 columns at least, a bar");

  view.grid.fixed = 16;
  view.zoom = BAR; /* fixed: whatever the zoom */
  grid = daw_arr_grid(song, &view);
  daw_arr_grid_name(grid, name, sizeof name);
  DAW_TEST_ASSERT(grid.ticks == BEAT / 4 && !strcmp(name, "1/16"),
                  "fixed 1/16");
  view.grid.triplet = 1;
  grid = daw_arr_grid(song, &view);
  daw_arr_grid_name(grid, name, sizeof name);
  DAW_TEST_ASSERT(grid.ticks == BEAT / 6 && !strcmp(name, "1/24"),
                  "fixed 1/16, triplets: 1/24");
  view.grid.triplet = 0;
  view.grid.fixed = 2;
  grid = daw_arr_grid(song, &view);
  daw_arr_grid_name(grid, name, sizeof name);
  DAW_TEST_ASSERT(grid.ticks == 2 * BEAT && !strcmp(name, "1/2"), "fixed 1/2");
  view.grid.triplet = 1;
  grid = daw_arr_grid(song, &view);
  daw_arr_grid_name(grid, name, sizeof name);
  DAW_TEST_ASSERT(!strcmp(name, "1/3"), "a half's triplet is Ableton's 1/3");
  view.grid.triplet = 0;
  daw_arr_grid_narrow(&view.grid, -1);
  DAW_TEST_ASSERT(view.grid.fixed == 4, "narrower from 1/2: 1/4");
  view.grid.fixed = -1;
  daw_arr_grid_narrow(&view.grid, 1);
  daw_arr_grid_narrow(&view.grid, 1);
  daw_arr_grid_narrow(&view.grid, 1);
  daw_arr_grid_narrow(&view.grid, 1);
  grid = daw_arr_grid(song, &view);
  daw_arr_grid_name(grid, name, sizeof name);
  DAW_TEST_ASSERT(view.grid.fixed == -8 && grid.bars == 8 &&
                      grid.ticks == 8 * BAR && !strcmp(name, "8 Bars") &&
                      daw_arr_grid_len(song, grid, 0) == 8 * BAR,
                  "wider from a bar: 2, 4, 8 bars, no further");

  /* the lines: a beat four columns, 8ths fixed */
  daw_arr_view_init(&view);
  view.grid.fixed = 8;
  grid = daw_arr_grid(song, &view);
  uint8_t lines[40];

  daw_arr_grid_lines(song, &view, grid, 40, lines);
  DAW_TEST_ASSERT(lines[0] == 2 && lines[1] == 0 && lines[2] == 1 &&
                      lines[4] == 1 && lines[16] == 2 && lines[18] == 1,
                  "bars 2, 8ths 1, between 0");
  view.left = BEAT / 8; /* a line inside a column still marks it */
  daw_arr_grid_lines(song, &view, grid, 40, lines);
  DAW_TEST_ASSERT(lines[0] == 0 && lines[1] == 1 && lines[15] == 2,
                  "lines inside a column mark it");
  daw_project_free(song);
}

static void test_tempo_parse(void) {
  uint32_t bpm = 0;
  uint32_t b = 0;
  uint32_t bits = 0;

  DAW_TEST_ASSERT(
      daw_arr_tempo_parse("128", &bpm, &b, &bits) == 1 && bpm == 128000, "128");
  DAW_TEST_ASSERT(daw_arr_tempo_parse(" 6/8 ", &bpm, &b, &bits) == 2 &&
                      b == 6 && bits == 8,
                  "6/8");
  DAW_TEST_ASSERT(daw_arr_tempo_parse("3/4 97.5", &bpm, &b, &bits) == 3 &&
                      bpm == 97500 && b == 3 && bits == 4,
                  "a meter and a tempo, either order");
  DAW_TEST_ASSERT(daw_arr_tempo_parse("140bpm, 7/16", &bpm, &b, &bits) == 3 &&
                      bpm == 140000 && b == 7 && bits == 16,
                  "\"bpm\" and a comma");
  DAW_TEST_ASSERT(!daw_arr_tempo_parse("19", &bpm, &b, &bits) &&
                      !daw_arr_tempo_parse("1000", &bpm, &b, &bits) &&
                      !daw_arr_tempo_parse("3/5", &bpm, &b, &bits) &&
                      !daw_arr_tempo_parse("2.5/4", &bpm, &b, &bits) &&
                      !daw_arr_tempo_parse("120 130", &bpm, &b, &bits) &&
                      !daw_arr_tempo_parse("fast", &bpm, &b, &bits) &&
                      !daw_arr_tempo_parse("", &bpm, &b, &bits),
                  "no tempo past 20 .. 999, no 3/5, no two tempos, no words");
}

static void test_ruler(void) {
  DAW_PROJECT *song = project();
  DAW_ARR_VIEW view;
  daw_arr_view_init(&view);

  char buf[512];
  uint8_t lines[80];

  daw_arr_ruler(song, &view, 40, buf, sizeof buf, lines);
  DAW_TEST_ASSERT(starts(buf, "1   ·   ·   ·   2   ·   ·   ·   3") &&
                      lines[0] && lines[16] && lines[32] && !lines[4],
                  "a bar's number every 16 columns, beats dotted: \"%s\"", buf);
  view.left = BEAT;
  daw_arr_ruler(song, &view, 16, buf, sizeof buf, NULL);
  DAW_TEST_ASSERT(starts(buf, "·   ·   ·   2"),
                  "from beat 2: dots first: \"%s\"", buf);
  daw_arr_view_init(&view);
  view.zoom = BAR;
  daw_arr_ruler(song, &view, 40, buf, sizeof buf, lines);
  DAW_TEST_ASSERT(starts(buf, "1   5   9   13  17") && lines[4] && !lines[2],
                  "a bar a column: every 4th named, no dots: \"%s\"", buf);
  view.zoom = 2 * BAR;
  daw_arr_ruler(song, &view, 20, buf, sizeof buf, NULL);
  DAW_TEST_ASSERT(starts(buf, "1   9   17  25  33"),
                  "half a bar a column: every 8th: \"%s\"", buf);
  daw_project_free(song);
}

static void test_hit(void) {
  DAW_PROJECT *song = project();
  DAW_ARR_VIEW view;
  daw_arr_view_init(&view);

  DAW_ARR_LANE lanes[16];
  int count = daw_arr_lanes(song, view.lane_h, -1, lanes, 16);
  /* A's clip: bar 2, columns 16..31 */
  DAW_ARR_HIT hit = daw_arr_hit(song, &view, lanes, count, 0, 16);

  DAW_TEST_ASSERT(hit.kind == DAW_ARR_HIT_CLIP_START && hit.track == 0 &&
                      hit.clip == 0,
                  "a clip's first column: its start");
  hit = daw_arr_hit(song, &view, lanes, count, 1, 31);
  DAW_TEST_ASSERT(hit.kind == DAW_ARR_HIT_CLIP_END, "its last (either row): "
                                                    "its end");
  hit = daw_arr_hit(song, &view, lanes, count, 0, 20);
  DAW_TEST_ASSERT(hit.kind == DAW_ARR_HIT_CLIP && hit.tick == 5 * BEAT,
                  "inside: the clip, the column's tick");
  hit = daw_arr_hit(song, &view, lanes, count, 0, 3);
  DAW_TEST_ASSERT(hit.kind == DAW_ARR_HIT_LANE && hit.clip == -1 &&
                      hit.tick == 3 * BEAT / 4,
                  "before it: the lane");
  hit = daw_arr_hit(song, &view, lanes, count, 2, 3);
  DAW_TEST_ASSERT(hit.kind == DAW_ARR_HIT_LANE && hit.track == 1 &&
                      hit.lane == 1,
                  "the next two rows: G's lane");
  hit = daw_arr_hit(song, &view, lanes, count, 12, 3);
  DAW_TEST_ASSERT(hit.kind == DAW_ARR_HIT_NONE, "past the last lane: nothing");
  view.top = 10;
  hit = daw_arr_hit(song, &view, lanes, count, 0, 0);
  DAW_TEST_ASSERT(hit.kind == DAW_ARR_HIT_CLIP_START && hit.track == 5,
                  "scrolled ten rows: B's clip at the top");
  view.top = 0;
  view.zoom = BAR / 2; /* A's clip two columns: its last its end */
  hit = daw_arr_hit(song, &view, lanes, count, 0, 2);
  DAW_TEST_ASSERT(hit.kind == DAW_ARR_HIT_CLIP, "a narrow clip: its first "
                                                "column moves it");
  hit = daw_arr_hit(song, &view, lanes, count, 0, 3);
  DAW_TEST_ASSERT(hit.kind == DAW_ARR_HIT_CLIP_END, "... its last trims it");
  int lo = 0;
  int hi = 0;

  DAW_TEST_ASSERT(daw_arr_pitches(song->tracks[0]->clips[0], &lo, &hi) &&
                      lo == 60 && hi == 64,
                  "its notes span 60..64");
  DAW_TEST_ASSERT(daw_arr_clip_at(song->tracks[0], BAR) == 0 &&
                      daw_arr_clip_at(song->tracks[0], 2 * BAR) == -1 &&
                      daw_arr_clip_edge(song->tracks[0], 0, 1) == BAR &&
                      daw_arr_clip_edge(song->tracks[0], BAR, 1) == 2 * BAR &&
                      daw_arr_clip_edge(song->tracks[0], 3 * BAR, -1) ==
                          2 * BAR &&
                      daw_arr_clip_edge(song->tracks[0], BAR, -1) == BAR,
                  "the clip at a tick (its end isn't in it); edges either "
                  "way, none: where it was");
  daw_project_free(song);
}

static void test_clips(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *track_a = checks.p->tracks[0];
  DAW_TRACK *track_b = checks.p->tracks[5];
  DAW_TRACK *g1 = checks.p->tracks[2];

  start(&checks, "Move");
  DAW_CLIP *clip = daw_arr_move(checks.h, checks.p, track_a, track_a->clips[0],
                                track_a, 2 * BAR);

  DAW_TEST_ASSERT(clip == track_a->clips[0] &&
                      !strcmp(clips(track_a), "7680+3840[60@0 62@960 64@2880]"),
                  "moved on its track: the same clip, its notes with it");
  check(&checks, "a move along the track");
  daw_history_undo(checks.h);

  start(&checks, "Move");
  clip =
      daw_arr_move(checks.h, checks.p, track_a, track_a->clips[0], g1, 6 * BAR);
  DAW_TEST_ASSERT(clip && !track_a->n_clips && g1->n_clips == 1 &&
                      clip == g1->clips[0] &&
                      !strcmp(clips(g1), "23040+3840[60@0 62@960 64@2880]") &&
                      checks.p->length == 7 * BAR,
                  "to G1: a copy there, A empty; the song now 7 bars long");
  check(&checks, "a move to another track");
  daw_history_undo(checks.h); /* back on A */

  start(&checks, "Move");
  DAW_TEST_ASSERT(!daw_arr_move(checks.h, checks.p, track_a, track_a->clips[0],
                                checks.p->tracks[1], 0),
                  "onto a group track: refused");
  daw_edit_cancel(checks.h);
  free(checks.before);

  /* A's bar onto the middle of B's 4 bars: B's split around it */
  start(&checks, "Move");
  clip = daw_arr_move(checks.h, checks.p, track_a, track_a->clips[0], track_b,
                      BAR + BEAT);
  DAW_TEST_ASSERT(clip &&
                      !strcmp(clips(track_b), "0+4800[48@0 49@3840] "
                                              "4800+3840[60@0 62@960 64@2880] "
                                              "8640+6720[51@2880]"),
                  "onto B's clip: cut before it, its tail after it from where "
                  "the moved one ends (B's note in the covered part gone): %s",
                  clips(track_b));
  check(&checks, "a move onto a clip");
  daw_history_undo(checks.h);

  /* trims: the start in and out again, the notes kept */
  DAW_CLIP *ac = track_a->clips[0];
  start(&checks, "Trim");
  DAW_TEST_ASSERT(
      daw_arr_trim_start(checks.h, checks.p, track_a, ac, BAR + BEAT) &&
          !strcmp(clips(track_a), "4800+2880[60@-960 62@0 64@1920]"),
      "its start a beat in: the first note hidden, the rest "
      "where they were: %s",
      clips(track_a));
  int lo;
  int hi;
  daw_arr_pitches(ac, &lo, &hi);
  DAW_TEST_ASSERT(lo == 62, "the hidden note isn't among its pitches");
  check(&checks, "a start trimmed in");
  start(&checks, "Trim");
  daw_arr_trim_start(checks.h, checks.p, track_a, ac, BAR);
  DAW_TEST_ASSERT(!strcmp(clips(track_a), "3840+3840[60@0 62@960 64@2880]"),
                  "... out again: the note's back");
  check(&checks, "a start trimmed out");
  start(&checks, "Trim");
  DAW_TEST_ASSERT(
      daw_arr_trim_end(checks.h, checks.p, track_a, ac, BAR + 2 * BEAT) &&
          ac->length == 2 * BEAT && ac->n_notes == 3,
      "its end two beats in: shorter, the notes kept (cut there "
      "as it plays)");
  check(&checks, "an end trimmed in");
  DAW_TEST_ASSERT(
      !daw_arr_trim_end(checks.h, checks.p, track_a, ac, BAR + 2 * BEAT),
      "trimmed to where it is: nothing to do");
  start(&checks, "Trim");
  daw_arr_trim_end(checks.h, checks.p, track_a, ac, -50);
  DAW_TEST_ASSERT(ac->length == 1, "past its start: a tick long at least");
  daw_edit_end(checks.h);
  free(checks.before);
  daw_history_undo(checks.h);
  daw_history_undo(checks.h); /* a bar long again */

  /* B's end over a clip after it: that one's start trimmed */
  DAW_CLIP *b2 = daw_clip_add(track_b, 5 * BAR, BAR);
  daw_clip_note(b2, 0, BEAT, 70, 1.0f);
  daw_clip_note(b2, 2 * BEAT, BEAT, 71, 1.0f);
  start(&checks, "Trim");
  daw_arr_trim_end(checks.h, checks.p, track_b, track_b->clips[0],
                   5 * BAR + BEAT);
  DAW_TEST_ASSERT(!strcmp(clips(track_b),
                          "0+20160[48@0 49@3840 50@7680 51@11520] "
                          "20160+2880[70@-960 71@960]") &&
                      checks.p->length == 6 * BAR,
                  "an end grown over the next clip: its start trimmed; "
                  "the song 6 bars: %s",
                  clips(track_b));
  check(&checks, "an end grown over a clip");

  start(&checks, "Split");
  DAW_CLIP *tail = daw_arr_split(checks.h, checks.p, track_b, track_b->clips[0],
                                 2 * BAR + BEAT);

  DAW_TEST_ASSERT(tail &&
                      !strcmp(clips(track_b), "0+8640[48@0 49@3840 50@7680] "
                                              "8640+11520[51@2880] "
                                              "20160+2880[70@-960 71@960]"),
                  "split a beat into bar 3: the note at bar 3 stays before "
                  "the cut (it plays to it): %s",
                  clips(track_b));
  check(&checks, "a split");
  DAW_TEST_ASSERT(
      !daw_arr_split(checks.h, checks.p, track_b, track_b->clips[0], 0),
      "at its start: no split");

  start(&checks, "Duplicate");
  DAW_CLIP *dup = daw_arr_duplicate(checks.h, checks.p, track_a, ac);

  DAW_TEST_ASSERT(dup && dup->start == 2 * BAR && dup->n_notes == 3 &&
                      track_a->n_clips == 2,
                  "duplicated: a copy right after it");
  check(&checks, "a duplicate");

  /* copied (the clipboard: out of every track), pasted on G1 */
  DAW_CLIP *board = daw_arr_clip_copy(ac);
  start(&checks, "Paste");
  DAW_CLIP *pc = daw_arr_paste(checks.h, checks.p, g1, board, 3 * BAR);

  DAW_TEST_ASSERT(pc && pc != board && g1->n_clips == 1 &&
                      !strcmp(clips(g1), "11520+3840[60@0 62@960 64@2880]") &&
                      board->n_notes == 3 && board->notes != pc->notes,
                  "the clipboard pasted at bar 4 of G1: a clip of its own");
  check(&checks, "a paste");
  DAW_TEST_ASSERT(
      !daw_arr_paste(checks.h, checks.p, checks.p->tracks[1], board, 0),
      "onto a group: none");
  daw_clip_free(board);
  daw_history_undo(checks.h);

  start(&checks, "Insert");
  DAW_CLIP *nc = daw_arr_new_clip(checks.h, checks.p, track_a, BAR + BEAT, BAR);

  DAW_TEST_ASSERT(nc && !nc->n_notes &&
                      !strcmp(clips(track_a),
                              "3840+960[60@0 62@960 64@2880] "
                              "4800+3840[] "
                              "8640+2880[60@-960 62@0 64@1920]"),
                  "a new clip over the two: the first's end cut back, the "
                  "copy's start (their notes hidden, not gone): %s",
                  clips(track_a));
  check(&checks, "a new clip");
  DAW_TEST_ASSERT(
      !daw_arr_new_clip(checks.h, checks.p, checks.p->tracks[1], 0, BAR),
      "on a group: none");

  start(&checks, "Delete");
  DAW_TEST_ASSERT(daw_arr_delete(checks.h, track_a, nc) &&
                      track_a->n_clips == 2,
                  "deleted");
  check(&checks, "a delete");

  /* clear: a clip inside the range out, one around it split */
  start(&checks, "Clear");
  daw_arr_clear(checks.h, checks.p, track_b, BAR, 3 * BAR, NULL);
  DAW_TEST_ASSERT(!strcmp(clips(track_b), "0+3840[48@0 49@3840 50@7680] "
                                          "11520+8640[51@0] "
                                          "20160+2880[70@-960 71@960]"),
                  "bars 2-3 of B cleared: %s", clips(track_b));
  check(&checks, "a range cleared");
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

static void test_tracks(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_PROJECT *project = checks.p;

  start(&checks, "Insert MIDI Track");
  int at = daw_arr_track_new(checks.h, project, 0, DAW_TRACK_MIDI);

  DAW_TEST_ASSERT(at == 1 && !strcmp(project->tracks[1]->name, "2 MIDI") &&
                      project->tracks[1]->parent == -1 &&
                      project->tracks[3]->parent == 2,
                  "after A: at 1, \"2 MIDI\", G's tracks follow their group");
  check(&checks, "a track inserted");
  daw_history_undo(checks.h);

  start(&checks, "Insert MIDI Track");
  at = daw_arr_track_new(checks.h, project, 1, DAW_TRACK_MIDI);
  DAW_TEST_ASSERT(at == 5 && project->tracks[5]->parent == -1 &&
                      !strcmp(project->tracks[6]->name, "B"),
                  "after G (a group): after everything in it, beside it");
  check(&checks, "a track after a group");
  daw_history_undo(checks.h);

  start(&checks, "Insert MIDI Track");
  at = daw_arr_track_new(checks.h, project, 2, DAW_TRACK_AUDIO);
  DAW_TEST_ASSERT(at == 3 && project->tracks[3]->parent == 1 &&
                      project->tracks[5]->parent == 4 &&
                      project->tracks[3]->kind == DAW_TRACK_AUDIO &&
                      !strcmp(project->tracks[3]->name, "4 Audio"),
                  "an audio track after G1: inside G, \"4 Audio\", G2's "
                  "track after it following");
  check(&checks, "a track inside a group");
  daw_history_undo(checks.h);

  start(&checks, "Group Tracks");
  at = daw_arr_group(checks.h, project, 0, 5);
  DAW_TEST_ASSERT(
      at == 0 && project->tracks[0]->kind == DAW_TRACK_GROUP &&
          project->tracks[1]->parent == 0 && project->tracks[2]->parent == 0 &&
          project->tracks[3]->parent == 2 && project->tracks[5]->parent == 4 &&
          project->tracks[6]->parent == 0,
      "A..B grouped: a group first, the top ones in it, the "
      "groups inside keep theirs");
  check(&checks, "tracks grouped");
  daw_history_undo(checks.h);

  start(&checks, "Group Tracks");
  at = daw_arr_group(checks.h, project, 2, 3);
  DAW_TEST_ASSERT(at == 2 && project->tracks[2]->parent == 1 &&
                      project->tracks[3]->parent == 2 &&
                      project->tracks[4]->parent == 2 &&
                      project->tracks[5]->parent == 4,
                  "G1 and G2 (with G21) into a group inside G");
  check(&checks, "tracks grouped inside a group");
  daw_history_undo(checks.h);

  start(&checks, "Group Tracks");
  DAW_TEST_ASSERT(daw_arr_group(checks.h, project, 2, 5) == -1,
                  "G1 with B: not one group's tracks, refused");
  daw_edit_cancel(checks.h);
  free(checks.before);

  start(&checks, "Delete Tracks");
  DAW_TEST_ASSERT(daw_arr_track_delete(checks.h, project, 1, 1) == 4 &&
                      project->n_tracks == 2 &&
                      !strcmp(project->tracks[1]->name, "B"),
                  "G deleted with everything in it");
  check(&checks, "a group deleted");

  project->tracks[0]->folded = 1; /* not a group: not saved */
  daw_track_add(project, "H", DAW_TRACK_GROUP, -1)->folded = 1;
  char *text = text_of(project);
  char err[256];
  DAW_PROJECT *reloaded =
      text ? daw_project_parse(text, NULL, 0, err, sizeof err, NULL, 0) : NULL;

  DAW_TEST_ASSERT(reloaded && !reloaded->tracks[0]->folded &&
                      reloaded->tracks[2]->folded,
                  "a folded group saved and read back folded; a track "
                  "that isn't a group isn't");
  free(text);
  daw_project_free(reloaded);
  daw_history_free(checks.h);
  daw_project_free(project);
}

/* --- audio clips -----------------------------------------------------------
 */

/* the whole render, no tail */
static float *render_all(DAW_PROJECT *project, size_t *count) {
  DAW_RENDER render;
  char err[128];

  *count = 0;
  if (!daw_render_open(&render, project, 0, err, sizeof err)) {
    return NULL;
  }

  float *x = malloc((size_t)RATE * 40 * 2 * sizeof(float));
  size_t got;

  while (x && (got = daw_render_next(&render, x + 2 * *count, 1024)) > 0) {
    *count += got;
  }

  daw_render_close(&render);
  return x;
}

/* Au and Au2 audio tracks, M a MIDI one; on Au a bar-long clip at bar 2
 * playing a 4-second sample from its frame 1000 (25 frames a tick) */
static DAW_PROJECT *audio_project(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  float *x = malloc((size_t)RATE * 4 * sizeof(float));

  for (int i = 0; i < RATE * 4; i++) {
    x[i] = (float)((i % 997) - 498) / 500.0f;
  }

  DAW_SAMPLE *sample =
      daw_sample_add(project, "/x/take.wav", x, RATE * 4, RATE, 1);
  sample->total = RATE * 4;
  DAW_TRACK *audio_track = daw_track_add(project, "Au", DAW_TRACK_AUDIO, -1);

  daw_track_add(project, "Au2", DAW_TRACK_AUDIO, -1);
  daw_track_add(project, "M", DAW_TRACK_MIDI, -1);
  daw_clip_add_audio(audio_track, BAR, BAR, sample, 1000, RATE);
  project->length = 4 * BAR;

  return project;
}

/* frames [a, b) of `sample` (mono) as a sample of their own, turned around */
static DAW_SAMPLE *cut_of(DAW_PROJECT *project, const DAW_SAMPLE *sample,
                          int64_t a, int64_t b) {
  float *x = malloc((size_t)(b - a) * sizeof(float));
  for (int64_t i = a; i < b; i++) {
    x[i - a] = sample->frames[i];
  }

  DAW_SAMPLE *other_sample =
      daw_sample_add(project, "/x/cut.wav", x, (uint32_t)(b - a), RATE, 1);
  other_sample->total = (uint64_t)(b - a);
  other_sample->peak = sample->peak;

  return other_sample;
}

/* se2: the sample's start and end edited, the file cropped */
static void test_clip_span(void) {
  CHECK checks = {audio_project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *audio_track = checks.p->tracks[0];
  DAW_CLIP *clip = audio_track->clips[0];
  int64_t a;
  int64_t b;
  daw_arr_clip_span(checks.p, clip, &a, &b);
  DAW_TEST_ASSERT(a == 1000 && b == 1000 + 96000,
                  "its span: its offset to its end's frame (%lld, %lld)",
                  (long long)a, (long long)b);

  start(&checks, "Start");
  int ok = daw_arr_clip_start(checks.h, checks.p, audio_track, clip, 5000);

  daw_arr_clip_span(checks.p, clip, &a, &b);
  DAW_TEST_ASSERT(ok && clip->start == BAR && a == 5000 && b == 97000 &&
                      clip->length == (97000 - 5000) / 25,
                  "start later: the clip where it was, its last frame kept, "
                  "shorter (%lld ticks)",
                  (long long)clip->length);
  check(&checks, "a later start");
  start(&checks, "Start");
  ok = daw_arr_clip_start(checks.h, checks.p, audio_track, clip, -50);
  daw_arr_clip_span(checks.p, clip, &a, &b);
  DAW_TEST_ASSERT(ok && clip->start == BAR && a == 0 && b == 97000 &&
                      clip->length == 97000 / 25,
                  "start before the file: held to its first frame, longer");
  check(&checks, "an earlier start");
  DAW_TEST_ASSERT(!daw_arr_clip_start(checks.h, checks.p, audio_track, clip, 0),
                  "the same start again: nothing to do");

  start(&checks, "End");
  ok = daw_arr_clip_stop(checks.h, checks.p, audio_track, clip, 50000);
  daw_arr_clip_span(checks.p, clip, &a, &b);
  DAW_TEST_ASSERT(ok && a == 0 && b == 50000 && clip->length == 50000 / 25,
                  "end earlier: on its frame (%lld)", (long long)b);
  check(&checks, "an earlier end");
  start(&checks, "End");
  ok = daw_arr_clip_stop(checks.h, checks.p, audio_track, clip, RATE * 9);
  daw_arr_clip_span(checks.p, clip, &a, &b);
  DAW_TEST_ASSERT(ok && b == RATE * 4,
                  "end past the file: held to its last frame");
  check(&checks, "an end at the file's");

  /* cropped: the clip on a file of just its frames, the same bits */
  daw_arr_clip_start(checks.h, checks.p, audio_track, clip, 3000);
  daw_arr_clip_stop(checks.h, checks.p, audio_track, clip, 60000);
  clip->fade_in = 500;
  clip->fade_out = 700;
  clip->curve_in = 0.4f;
  daw_arr_clip_span(checks.p, clip, &a, &b);
  size_t n0;
  size_t n1;
  float *before = render_all(checks.p, &n0);
  const DAW_SAMPLE *old = clip->sample;
  DAW_SAMPLE *cut = cut_of(checks.p, old, a, b);

  start(&checks, "Crop");
  ok = daw_arr_clip_crop(checks.h, checks.p, clip, cut, a);
  DAW_TEST_ASSERT(ok && clip->sample == cut && clip->offset == 0,
                  "cropped: on the new file from its first frame");
  float *after = render_all(checks.p, &n1);

  DAW_TEST_ASSERT(before && after && n0 == n1 &&
                      !memcmp(before, after, n0 * 2 * sizeof(float)),
                  "cropped: the same bits");
  free(before);
  free(after);
  check(&checks, "a crop");
  daw_history_undo(checks.h);
  DAW_TEST_ASSERT(clip->sample == old && clip->offset == a,
                  "the crop undone: the old file, its offset");

  /* reversed: the span is the mirror's, the file's frames the other end */
  daw_arr_clip_reverse(checks.h, checks.p, clip);
  daw_arr_clip_span(checks.p, clip, &a, &b);
  before = render_all(checks.p, &n0);
  const int64_t total = (int64_t)old->total;

  cut = cut_of(checks.p, old, total - b, total - a);
  ok = daw_arr_clip_crop(checks.h, checks.p, clip, cut, a);
  after = render_all(checks.p, &n1);
  DAW_TEST_ASSERT(ok && before && after && n0 == n1 &&
                      !memcmp(before, after, n0 * 2 * sizeof(float)),
                  "reversed and cropped: the same bits");
  free(before);
  free(after);

  /* warped with markers: they slide with its audio, then shift with the
   * crop */
  daw_history_undo(checks.h);
  daw_arr_clip_reverse(checks.h, checks.p, clip);
  clip->warp = 1;
  clip->bpm_milli = 120000;
  daw_arr_marker_add(checks.h, checks.p, clip, clip->start + DAW_PPQN);
  daw_arr_marker_move(checks.h, checks.p, clip, 0,
                      clip->start + DAW_PPQN + 120);
  const int64_t frame = clip->markers[0].frame;
  const int64_t tick = clip->markers[0].tick;

  daw_arr_clip_span(checks.p, clip, &a, &b);
  ok = daw_arr_clip_start(checks.h, checks.p, audio_track, clip, a + 24000);
  int64_t a2;
  int64_t b2;
  daw_arr_clip_span(checks.p, clip, &a2, &b2);
  DAW_TEST_ASSERT(
      ok && clip->markers[0].frame == frame && clip->markers[0].tick < tick &&
          llabs(a2 - (a + 24000)) < 50,
      "warped with a marker: the audio slid under it, the marker "
      "with it (%lld -> %lld ticks; start %lld)",
      (long long)tick, (long long)clip->markers[0].tick, (long long)a2);
  cut = cut_of(checks.p, old, a2, b2);
  daw_arr_clip_crop(checks.h, checks.p, clip, cut, a2);
  DAW_TEST_ASSERT(clip->markers[0].frame == frame - a2,
                  "cropped: its marker's frame back by as many");

  /* a warped clip starting before its file (a marker moved: silence
   * first) steps on from there, not to the file's first frame */
  daw_arr_marker_move(checks.h, checks.p, clip, 0,
                      clip->start + clip->markers[0].tick + 960);
  daw_arr_clip_span(checks.p, clip, &a, &b);
  ok = a < 0 &&
       daw_arr_clip_start(checks.h, checks.p, audio_track, clip, a + 480);
  daw_arr_clip_span(checks.p, clip, &a2, &b2);
  DAW_TEST_ASSERT(ok && a2 < 0 && a2 > a && a2 - a < 480 + 25,
                  "a start before the file, stepped: from there (%lld -> "
                  "%lld)",
                  (long long)a, (long long)a2);
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

static void test_audio_clips(void) {
  CHECK checks = {audio_project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *audio_track = checks.p->tracks[0];
  DAW_TRACK *au2 = checks.p->tracks[1];
  DAW_TRACK *track = checks.p->tracks[2];
  const int64_t click = RATE * DAW_CLIP_FADE_MS / 1000;

  audio_track->clips[0]->curve_in = 0.3f;
  audio_track->clips[0]->curve_out = -0.4f;
  start(&checks, "Split");
  DAW_CLIP *tail = daw_arr_split(checks.h, checks.p, audio_track,
                                 audio_track->clips[0], BAR + BEAT);
  DAW_CLIP *head = audio_track->clips[0];

  DAW_TEST_ASSERT(tail && tail->sample == head->sample &&
                      tail->offset == 1000 + 24000 && head->offset == 1000 &&
                      head->fade_out == click && tail->fade_in == click,
                  "split a beat in: the tail from frame 25000, a declick "
                  "either side of the cut");
  DAW_TEST_ASSERT(tail && head->curve_in == 0.3f && head->curve_out == 0.0f &&
                      tail->curve_in == 0.0f && tail->curve_out == -0.4f,
                  "split: the outer fades keep their curves, the declicks "
                  "linear");
  check(&checks, "an audio split");
  daw_history_undo(checks.h);
  DAW_TEST_ASSERT(audio_track->clips[0]->curve_out == -0.4f,
                  "split undone: the fade out's curve back");
  audio_track->clips[0]->curve_in = audio_track->clips[0]->curve_out = 0.0f;

  /* the cut's fades taken off, the halves play on as the whole did */
  DAW_CLIP *clip = audio_track->clips[0];
  clip->fade_in = clip->fade_out = 0;
  size_t n0;
  size_t n1;
  float *before = render_all(checks.p, &n0);

  daw_edit_begin(checks.h, "Split", 0);
  tail = daw_arr_split(checks.h, checks.p, audio_track, clip, BAR + BEAT + 7);
  daw_edit_end(checks.h);
  clip->fade_out = 0;

  if (tail) {
    tail->fade_in = 0;
  }

  float *after = render_all(checks.p, &n1);
  DAW_TEST_ASSERT(before && after && n0 == n1 &&
                      !memcmp(before, after, n0 * 2 * sizeof(float)),
                  "split off the grid, its fades off: the same bits as one "
                  "clip");
  free(before);
  free(after);
  daw_history_undo(checks.h);
  daw_history_undo(checks.h); /* the fades too: they weren't a command */
  clip = audio_track->clips[0];
  clip->fade_in = clip->fade_out = click;

  start(&checks, "Trim");
  DAW_TEST_ASSERT(
      daw_arr_trim_start(checks.h, checks.p, audio_track, clip, 0) &&
          clip->start == BAR - 40 && clip->offset == 0 &&
          clip->length == BAR + 40,
      "its start pulled out to 0: stopped at the sample's first "
      "frame (%lld)",
      (long long)clip->start);
  check(&checks, "an audio trim of the start");
  daw_history_undo(checks.h);

  start(&checks, "Trim");
  const int64_t last = BAR + (RATE * 4 - 1000) / 25;

  DAW_TEST_ASSERT(
      daw_arr_trim_end(checks.h, checks.p, audio_track, clip, 20 * BAR) &&
          daw_clip_end(clip) == last,
      "its end pulled out: stopped at the sample's last frame");
  check(&checks, "an audio trim of the end");
  daw_history_undo(checks.h);

  start(&checks, "Move");
  DAW_TEST_ASSERT(
      !daw_arr_move(checks.h, checks.p, audio_track, clip, track, 0) &&
          !daw_arr_paste(checks.h, checks.p, track, clip, 0),
      "onto a MIDI track: refused, moved or pasted");
  daw_edit_cancel(checks.h);
  free(checks.before);
  checks.before = NULL;

  start(&checks, "Move");
  DAW_CLIP *moved =
      daw_arr_move(checks.h, checks.p, audio_track, clip, au2, 2 * BAR);

  DAW_TEST_ASSERT(moved && !audio_track->n_clips && moved->offset == 1000 &&
                      moved->sample == clip->sample,
                  "to another audio track: its sample and offset with it");
  check(&checks, "an audio move");
  daw_history_undo(checks.h);
  clip = audio_track->clips[0];

  start(&checks, "Paste");
  DAW_CLIP *copy = daw_arr_clip_copy(clip);
  copy->length = BEAT;
  DAW_CLIP *in =
      daw_arr_paste(checks.h, checks.p, audio_track, copy, BAR + BEAT / 2);
  const DAW_CLIP *rest = NULL;

  for (size_t i = 0; i < audio_track->n_clips; i++) {
    rest = audio_track->clips[i]->start == BAR + BEAT * 3 / 2
               ? audio_track->clips[i]
               : rest;
  }

  DAW_TEST_ASSERT(in && audio_track->n_clips == 3 && clip->length == BEAT / 2 &&
                      clip->fade_out == click && rest &&
                      rest->offset == 1000 + 36000 && rest->fade_in == click,
                  "a clip pasted into its middle: cut around it, the rest "
                  "playing on from frame 37000");
  check(&checks, "an audio clip over another");
  daw_history_undo(checks.h);

  start(&checks, "Insert Audio Clip");
  DAW_CLIP *whole =
      daw_arr_new_audio(checks.h, checks.p, au2, BAR / 2, clip->sample);

  DAW_TEST_ASSERT(
      whole && whole->offset == 0 && whole->length == RATE * 4 / 25 &&
          whole->fade_in == click &&
          !daw_arr_new_audio(checks.h, checks.p, track, 0, clip->sample),
      "a whole sample as a clip: 4 seconds long (2 bars); not "
      "on a MIDI track");
  DAW_TEST_ASSERT(whole && whole->warp && whole->bpm_milli == 120000,
                  "a loop's length: warped, 2 bars at 120 BPM guessed (d7)");
  check(&checks, "an audio clip made");
  daw_history_undo(checks.h);

  /* warped at 60 BPM (read twice as fast): split a beat in, the tail
   * from two beats of the sample on; its halves, their fades off, play
   * as the whole did */
  clip = audio_track->clips[0];
  clip->warp = 1;
  clip->bpm_milli = 60000;
  clip->fade_in = clip->fade_out = 0;
  float *wb = render_all(checks.p, &n0);

  daw_edit_begin(checks.h, "Split", 0);
  tail = daw_arr_split(checks.h, checks.p, audio_track, clip, BAR + BEAT);
  daw_edit_end(checks.h);
  DAW_TEST_ASSERT(tail && tail->offset == 1000 + 2 * 24000 && tail->warp &&
                      tail->bpm_milli == 60000,
                  "a warped clip split a beat in: its tail from two beats of "
                  "the sample on, warped alike (%lld)",
                  tail ? (long long)tail->offset : -1);
  clip->fade_out = 0;

  if (tail) {
    tail->fade_in = 0;
  }

  float *wa = render_all(checks.p, &n1);
  DAW_TEST_ASSERT(wb && wa && n0 == n1 &&
                      !memcmp(wb, wa, n0 * 2 * sizeof(float)),
                  "its halves, their fades off: the same bits as one");
  free(wb);
  free(wa);
  daw_history_undo(checks.h);

  /* reversed: the same stretch end to end, in the mirror; its markers
   * with it; back, where it was; undone exactly */
  {
    DAW_CLIP *other_clip = daw_arr_clip_copy(clip);
    daw_clip_marker_add(other_clip, BEAT, 1000 + 2 * 24000);
    daw_clip_marker_add(other_clip, 3 * BEAT, 1000 + 6 * 24000);
    const DAW_SAMPLE *zs = other_clip->sample;
    DAW_SAMPLE big = *zs;

    big.total = 1000000;
    other_clip->sample = &big;
    DAW_HISTORY *zh = daw_history_new(checks.p, 10);
    const int64_t was = other_clip->offset;
    const int64_t tail_at = daw_clip_offset_at(other_clip, &checks.p->tempo,
                                               daw_clip_end(other_clip));
    daw_edit_begin(zh, "Rev", 0);
    const int ok = daw_arr_clip_reverse(zh, checks.p, other_clip);

    daw_edit_end(zh);
    DAW_TEST_ASSERT(
        ok && (other_clip->fx & DAW_CLIP_REVERSE) &&
            other_clip->offset == 1000000 - tail_at &&
            other_clip->markers[0].tick == other_clip->length - 3 * BEAT &&
            other_clip->markers[0].frame == 1000000 - (1000 + 6 * 24000) &&
            other_clip->markers[1].tick == other_clip->length - BEAT,
        "reversed: offset and markers in the mirror");
    daw_history_undo(zh);
    DAW_TEST_ASSERT(!(other_clip->fx & DAW_CLIP_REVERSE) &&
                        other_clip->offset == was &&
                        other_clip->markers[0].tick == BEAT,
                    "undone: where it was");
    daw_edit_begin(zh, "Rev", 0);
    daw_arr_clip_reverse(zh, checks.p, other_clip);
    daw_arr_clip_reverse(zh, checks.p, other_clip);
    daw_edit_end(zh);
    DAW_TEST_ASSERT(!(other_clip->fx & DAW_CLIP_REVERSE) &&
                        llabs(other_clip->offset - was) <= 1 &&
                        other_clip->markers[0].tick == BEAT &&
                        other_clip->markers[0].frame == 1000 + 2 * 24000,
                    "reversed back: where it was");
    daw_history_free(zh);
    other_clip->sample = zs;
    daw_clip_free(other_clip);
  }

  /* warp markers (d7b): one added changes nothing, moved the sound
   * changes, undone it's back; split, the tail's shift with it */
  clip = audio_track->clips[0];
  float *m0 = render_all(checks.p, &n0);
  daw_edit_begin(checks.h, "Add Warp Marker", 0);
  int idx = daw_arr_marker_add(checks.h, checks.p, clip, BAR + BEAT);
  int k2 = daw_arr_marker_add(checks.h, checks.p, clip, BAR + 3 * BEAT);
  daw_edit_end(checks.h);
  float *m1 = render_all(checks.p, &n1);

  DAW_TEST_ASSERT(idx == 0 && k2 == 1 && clip->n_markers == 2 &&
                      clip->markers[0].tick == BEAT &&
                      clip->markers[0].frame == 1000 + 2 * 24000 && m1 &&
                      n0 == n1 && !memcmp(m0, m1, n0 * 2 * sizeof(float)),
                  "markers added a beat and three in: pinned where they "
                  "play, the same bits");
  free(m1);
  daw_edit_begin(checks.h, "Move Warp Marker", 0);
  const int64_t went =
      daw_arr_marker_move(checks.h, checks.p, clip, 0, BAR + 4 * BEAT);
  daw_edit_end(checks.h);
  const int64_t held = BAR + 3 * BEAT - 1;

  m1 = render_all(checks.p, &n1);
  DAW_TEST_ASSERT(went == held && clip->markers[0].frame == 1000 + 2 * 24000 &&
                      m1 && memcmp(m0, m1, n0 * 2 * sizeof(float)),
                  "moved past the next: held a tick before it, its frame "
                  "kept, the sound changed");
  free(m1);
  daw_history_undo(checks.h);
  m1 = render_all(checks.p, &n1);
  DAW_TEST_ASSERT(clip->markers[0].tick == BEAT && m1 &&
                      !memcmp(m0, m1, n0 * 2 * sizeof(float)),
                  "undone: where it was, the same bits");
  free(m1);
  daw_edit_begin(checks.h, "Split", 0);
  tail = daw_arr_split(checks.h, checks.p, audio_track, clip, BAR + 2 * BEAT);
  daw_edit_end(checks.h);
  DAW_TEST_ASSERT(tail && tail->n_markers == 2 &&
                      tail->markers[1].tick == BEAT &&
                      tail->markers[1].frame == clip->markers[1].frame,
                  "split: the tail's markers where they were on the timeline");
  daw_history_undo(checks.h);
  daw_edit_begin(checks.h, "Delete Warp Marker", 0);
  DAW_TEST_ASSERT(daw_arr_marker_delete(checks.h, checks.p, clip, 1) &&
                      clip->n_markers == 1 &&
                      !daw_arr_marker_delete(checks.h, checks.p, clip, 5),
                  "a marker taken out; none past the last");
  daw_edit_end(checks.h);
  free(m0);
  daw_clip_free(copy);
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

/* take lanes (d4d): made, shown under their track, hit; comped into the
 * track (audio where it played, declicked on the cuts; notes), what the
 * comp plays lit; a lane deleted -- each one undo */
static void test_takes(void) {
  CHECK checks = {audio_project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *audio_track = checks.p->tracks[0];
  const DAW_SAMPLE *sample = audio_track->clips[0]->sample;
  const int64_t click = RATE * DAW_CLIP_FADE_MS / 1000;

  start(&checks, "Takes");
  DAW_TRACK *l1 = daw_arr_take_new(checks.h, audio_track);
  DAW_TRACK *l2 = daw_arr_take_new(checks.h, audio_track);
  DAW_CLIP *k1 =
      l1 ? daw_clip_add_audio(l1, BAR, BAR, sample, 1000, RATE) : NULL;
  daw_edit_clip_added(checks.h, l1, 0);
  DAW_CLIP *k2 =
      l2 ? daw_clip_add_audio(l2, BAR, BAR, sample, 50000, RATE) : NULL;

  daw_edit_clip_added(checks.h, l2, 0);
  audio_track->takes_shown = 1;
  DAW_TEST_ASSERT(
      l1 && l2 && !strcmp(l1->name, "Take 1") && !strcmp(l2->name, "Take 2") &&
          l2->kind == audio_track->kind && audio_track->n_takes == 2,
      "two take lanes, Take 1 and 2, the track's kind");
  check(&checks, "two take lanes");

  DAW_ARR_LANE lanes[16];
  int count = daw_arr_lanes(checks.p, 2, -1, lanes, 16);

  DAW_TEST_ASSERT(count == 5 && lanes[0].take == -1 && lanes[1].take == 0 &&
                      lanes[2].take == 1 && lanes[2].track == 0 &&
                      lanes[2].row == 4 && lanes[3].track == 1 &&
                      lanes[3].take == -1,
                  "the lanes: the track, its two takes under it, then on");
  DAW_TEST_ASSERT(daw_arr_lane_find(lanes, count, 0, 1) == 2 &&
                      daw_arr_lane_of(lanes, count, 0) == 0 &&
                      daw_arr_lane_track(checks.p, &lanes[2]) == l2,
                  "found by track and take; its clips the lane's");
  DAW_ARR_VIEW view;
  daw_arr_view_init(&view);

  DAW_ARR_HIT hit = daw_arr_hit(checks.p, &view, lanes, count, 4,
                                daw_arr_tick_col(&view, BAR) + 2);
  DAW_TEST_ASSERT(hit.track == 0 && hit.take == 1 && hit.clip == 0 &&
                      hit.kind == DAW_ARR_HIT_CLIP,
                  "a hit on Take 2's clip");
  audio_track->takes_shown = 0;
  DAW_TEST_ASSERT(daw_arr_lanes(checks.p, 2, -1, lanes, 16) == 3,
                  "folded: none shown");
  audio_track->takes_shown = 1;

  DAW_TEST_ASSERT(daw_arr_take_used(checks.p, audio_track, k1, BAR + BEAT) &&
                      !daw_arr_take_used(checks.p, audio_track, k2, BAR + BEAT),
                  "the track plays Take 1 (the same audio, in place)");
  start(&checks, "Comp");
  DAW_TEST_ASSERT(daw_arr_comp(checks.h, checks.p, audio_track, l2, BAR + BEAT,
                               BAR + 2 * BEAT),
                  "Take 2's second beat comped");
  int at = daw_arr_clip_at(audio_track, BAR);
  int found_at = daw_arr_clip_at(audio_track, BAR + BEAT);
  int i2 = daw_arr_clip_at(audio_track, BAR + 2 * BEAT);
  const DAW_CLIP *clip_a = at >= 0 ? audio_track->clips[at] : NULL;
  const DAW_CLIP *clip_b = found_at >= 0 ? audio_track->clips[found_at] : NULL;
  const DAW_CLIP *clip = i2 >= 0 ? audio_track->clips[i2] : NULL;

  DAW_TEST_ASSERT(audio_track->n_clips == 3 && clip_a && clip_b && clip &&
                      clip_a->length == BEAT && clip_a->offset == 1000 &&
                      clip_a->fade_out == click &&
                      clip_b->start == BAR + BEAT && clip_b->length == BEAT &&
                      clip_b->offset == 50000 + 24000 &&
                      clip_b->fade_in == click && clip_b->fade_out == click &&
                      clip->offset == 1000 + 48000 && clip->fade_in == click,
                  "the track: Take 1's first beat, Take 2's second (from "
                  "where it played), Take 1 again; declicked at the cuts");
  check(&checks, "a comp");
  DAW_TEST_ASSERT(
      daw_arr_take_used(checks.p, audio_track, k2, BAR + BEAT) &&
          !daw_arr_take_used(checks.p, audio_track, k1, BAR + BEAT) &&
          daw_arr_take_used(checks.p, audio_track, k1, BAR) &&
          !daw_arr_take_used(checks.p, audio_track, k2, BAR),
      "what's lit follows the comp");

  start(&checks, "Comp");
  daw_arr_comp(checks.h, checks.p, audio_track, l2, 2 * BAR - BEAT,
               2 * BAR + BEAT);
  DAW_TEST_ASSERT(daw_arr_clip_at(audio_track, 2 * BAR) < 0 &&
                      daw_arr_clip_at(audio_track, 2 * BAR - 1) >= 0,
                  "a comp past the take's end: silence there");
  check(&checks, "a comp over an empty stretch");

  start(&checks, "Delete lane");
  daw_arr_take_delete(checks.h, audio_track, 0);
  DAW_TEST_ASSERT(audio_track->n_takes == 1 && audio_track->takes[0] == l2,
                  "Take 1 deleted: Take 2 left");
  check(&checks, "a lane deleted");
  start(&checks, "Lane");
  DAW_TRACK *l3 = daw_arr_take_new(checks.h, audio_track);

  DAW_TEST_ASSERT(l3 && !strcmp(l3->name, "Take 3"),
                  "the next lane after Take 2: Take 3");
  check(&checks, "a lane added");
  daw_history_free(checks.h);
  daw_project_free(checks.p);

  /* notes: a MIDI take's second half comped over A's clip */
  checks = (CHECK){project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *track = checks.p->tracks[0];
  start(&checks, "Take");
  DAW_TRACK *lm = daw_arr_take_new(checks.h, track);
  DAW_CLIP *km = daw_clip_add(lm, BAR, BAR);

  daw_edit_clip_added(checks.h, lm, 0);
  daw_clip_note(km, 0, BEAT, 72, 0.5f);
  daw_clip_note(km, 2 * BEAT, BEAT, 74, 0.5f);
  daw_clip_note(km, 3 * BEAT, BEAT, 64, 0.5f);
  check(&checks, "a MIDI take lane");
  start(&checks, "Comp");
  daw_arr_comp(checks.h, checks.p, track, lm, BAR + 2 * BEAT, 2 * BAR);
  DAW_TEST_ASSERT(!strcmp(clips(track), "3840+1920[60@0 62@960 64@2880] "
                                        "5760+1920[74@0 64@960]"),
                  "the clip cut there (its last note hidden past its end), "
                  "the take's notes after (%s)",
                  clips(track));
  check(&checks, "a MIDI comp");
  DAW_TEST_ASSERT(daw_arr_take_used(checks.p, track, km, BAR + 3 * BEAT) &&
                      !daw_arr_take_used(checks.p, track, km, BAR),
                  "the take's notes played where they were comped, not "
                  "before");
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

/* a time selection: its stretches copied out, pasted elsewhere (what
 * was there and the selection's silence cleared), the other kind left
 * out; deleted (cleared); an audio clip's cut edges declicked */
static void test_range(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *track_a = checks.p->tracks[0];
  DAW_TRACK *track_b = checks.p->tracks[5];
  const int64_t row0 = BAR + BEAT;
  const int64_t row1 = 3 * BAR;
  const int64_t len = row1 - row0;

  DAW_CLIP **pa;
  DAW_CLIP **pb;
  size_t count_a;
  size_t count_b;

  DAW_TEST_ASSERT(
      daw_arr_range_copy(checks.p, track_a, row0, row1, &pa, &count_a) &&
          count_a == 1 && pa[0]->start == 0 && pa[0]->length == 3 * BEAT &&
          pa[0]->n_notes == 2 && pa[0]->notes[0].start == 0 &&
          pa[0]->notes[0].pitch == 62 && pa[0]->notes[1].start == 2 * BEAT,
      "A's clip from its second beat: one piece at the range's "
      "start, the notes starting inside");
  DAW_TEST_ASSERT(
      daw_arr_range_copy(checks.p, track_b, row0, row1, &pb, &count_b) &&
          count_b == 1 && pb[0]->length == len && pb[0]->n_notes == 1 &&
          pb[0]->notes[0].start == 3 * BEAT && pb[0]->notes[0].pitch == 50,
      "B's long clip: the range's stretch, its bar-3 note");
  DAW_CLIP **none;
  size_t number;
  DAW_TEST_ASSERT(
      daw_arr_range_copy(checks.p, track_a, 3 * BAR, 4 * BAR, &none, &number) &&
          !none && !number,
      "an empty stretch: nothing");

  start(&checks, "Paste");
  DAW_TEST_ASSERT(daw_arr_range_paste(checks.h, checks.p, track_a, pa, count_a,
                                      len, 3 * BAR),
                  "pasted");
  DAW_TEST_ASSERT(!strcmp(clips(track_a), "3840+3840[60@0 62@960 64@2880] "
                                          "11520+2880[62@0 64@1920]"),
                  "A's piece at bar 4 (%s)", clips(track_a));
  check(&checks, "a range pasted");

  start(&checks, "Paste");
  daw_arr_range_paste(checks.h, checks.p, track_b, pa, count_a, len, BAR);
  DAW_TEST_ASSERT(!strcmp(clips(track_b),
                          "0+3840[48@0] 3840+2880[62@0 64@1920] "
                          "10560+4800[51@960]"),
                  "over B: the selection's span cleared, the piece in it "
                  "(%s)",
                  clips(track_b));
  check(&checks, "a range pasted over a clip");
  daw_history_undo(checks.h);

  start(&checks, "Delete");
  daw_arr_clear(checks.h, checks.p, track_b, row0, row1, NULL);
  DAW_TEST_ASSERT(
      !strcmp(clips(track_b), "0+4800[48@0 49@3840] 11520+3840[51@0]"),
      "the range deleted from B: its two ends left (%s)", clips(track_b));
  check(&checks, "a range deleted");
  daw_arr_range_free(pa, count_a);
  daw_arr_range_free(pb, count_b);
  daw_history_free(checks.h);
  daw_project_free(checks.p);

  checks = (CHECK){audio_project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_TRACK *audio_track = checks.p->tracks[0];
  DAW_TRACK *au2 = checks.p->tracks[1];
  DAW_TRACK *track = checks.p->tracks[2];
  const int64_t click = RATE * DAW_CLIP_FADE_MS / 1000;
  DAW_CLIP **pc;
  size_t clip_count;
  DAW_TEST_ASSERT(daw_arr_range_copy(checks.p, audio_track, BAR + BEAT,
                                     BAR + 2 * BEAT, &pc, &clip_count) &&
                      clip_count == 1 && pc[0]->offset == 1000 + 24000 &&
                      pc[0]->fade_in == click && pc[0]->fade_out == click &&
                      pc[0]->length == BEAT,
                  "the clip's second beat: from frame 25000, declicked");
  start(&checks, "Paste");
  daw_arr_range_paste(checks.h, checks.p, au2, pc, clip_count, BEAT, 0);
  daw_arr_range_paste(checks.h, checks.p, track, pc, clip_count, BEAT, 0);
  DAW_TEST_ASSERT(au2->n_clips == 1 && au2->clips[0]->offset == 25000 &&
                      au2->clips[0]->start == 0 && !track->n_clips,
                  "onto the other audio track; the MIDI track left alone");
  check(&checks, "audio pasted");
  daw_arr_range_free(pc, clip_count);
  daw_history_free(checks.h);
  daw_project_free(checks.p);
}

/* d5b: return tracks made and deleted (the sends after one moving
 * down), kept after every other track */
static void test_returns(void) {
  CHECK checks = {project(), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_PROJECT *project = checks.p;
  start(&checks, "Insert Return Track");
  int ra = daw_arr_return_new(checks.h, project);

  DAW_TEST_ASSERT(ra == 6 && project->tracks[6]->kind == DAW_TRACK_RETURN,
                  "a return after everything");
  check(&checks, "a return made");
  start(&checks, "Insert Return Track");
  int rb = daw_arr_return_new(checks.h, project);

  daw_edit_end(checks.h);
  free(checks.before);
  project->tracks[0]->chain.mixer.send[0] = 0.25f;
  project->tracks[0]->chain.mixer.send[1] = 0.5f;
  project->tracks[6]->chain.mixer.send[1] = 0.75f;
  start(&checks, "Insert MIDI Track");
  int at = daw_arr_track_new(checks.h, project, rb, DAW_TRACK_MIDI);

  DAW_TEST_ASSERT(at == 6 && daw_project_first_return(project) == 7,
                  "a track made after a return: before the returns");
  check(&checks, "a track before the returns");
  daw_history_undo(checks.h);
  start(&checks, "Group Tracks");
  DAW_TEST_ASSERT(daw_arr_group(checks.h, project, 5, 6) < 0,
                  "a return isn't grouped");
  daw_edit_end(checks.h);
  free(checks.before);
  start(&checks, "Delete Track");
  int gone = daw_arr_track_delete(checks.h, project, 6, 6);

  DAW_TEST_ASSERT(gone == 1 && daw_project_returns(project) == 1 &&
                      project->tracks[0]->chain.mixer.send[0] == 0.5f &&
                      project->tracks[0]->chain.mixer.send[1] == 0.0f &&
                      project->tracks[6]->chain.mixer.send[0] == 0.0f,
                  "A gone: the sends to B now B's, A's own gone");
  check(&checks, "a return deleted");
  DAW_TEST_ASSERT(builds(project), "it builds");
  free(checks.before);
  daw_history_free(checks.h);
  daw_project_free(project);
}

/* tracks moved: a block with its insides, in and out of groups, undone;
 * a device along its own part of a chain */
static void names(const DAW_PROJECT *project, char *out, size_t cap) {
  size_t len = 0;
  for (size_t i = 0; i < project->n_tracks && len + 8 < cap; i++) {
    const int up = project->tracks[i]->parent;
    len += (size_t)snprintf(out + len, cap - len, "%s%s/",
                            project->tracks[i]->name,
                            up >= 0 ? project->tracks[up]->name : "");
  }
}

static void test_moves(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_HISTORY *history = daw_history_new(project, 16);
  DAW_TRACK *track = daw_track_add(project, "a", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_g = daw_track_add(project, "g", DAW_TRACK_GROUP, -1);

  daw_track_add(project, "b", DAW_TRACK_MIDI, 1);
  daw_track_add(project, "c", DAW_TRACK_MIDI, 1);
  daw_track_add(project, "d", DAW_TRACK_MIDI, -1);
  daw_track_add(project, "r", DAW_TRACK_RETURN, -1);

  if (!track || !track_g) {
    DAW_TEST_ASSERT(0, "made");
    return;
  }

  char text[128] = "";
#define MOVE(call, want, note)                                                 \
  do {                                                                         \
    daw_edit_begin(history, "m", 0);                                           \
    call;                                                                      \
    daw_edit_end(history);                                                     \
    names(project, text, sizeof text);                                         \
    DAW_TEST_ASSERT(!strcmp(text, want), note ": %s", text);                   \
  } while (0)
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_step(history, project, 0, 0, 1) == 3,
                       "at 3"),
       "g/bg/cg/a/d/r/", "a past the group, whole");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_step(history, project, 3, 3, -1) == 0,
                       "at 0"),
       "a/g/bg/cg/d/r/", "and back over it");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_step(history, project, 2, 2, -1) == 1,
                       "out"),
       "a/b/g/cg/d/r/", "off a group's top: out of it");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_move(history, project, 1, 1, 3, 2) == 2,
                       "in"),
       "a/g/bg/cg/d/r/", "into a group");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_step(history, project, 3, 3, 1) == 3,
                       "out, down"),
       "a/g/bg/c/d/r/", "off its bottom: out of it");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_move(history, project, 1, 1, 5, -1) == 3,
                       "g"),
       "a/c/d/g/bg/r/", "a group's block to the end, the returns after it");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_move(history, project, 0, 0, 6, -1) == -1,
                       "r"),
       "a/c/d/g/bg/r/", "not past a return");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_move(history, project, 3, 3, 4, 3) == -1,
                       "self"),
       "a/c/d/g/bg/r/", "not into itself");
  MOVE(DAW_TEST_ASSERT(daw_arr_tracks_move(history, project, 5, 5, 0, -1) == -1,
                       "ret"),
       "a/c/d/g/bg/r/", "a return stays");
  daw_history_undo(history);

  while (daw_history_undo(history)) {
  }

  names(project, text, sizeof text);
  DAW_TEST_ASSERT(!strcmp(text, "a/g/bg/cg/d/r/"), "all undone: %s", text);
#undef MOVE
  DAW_CHAIN *chain = &track->chain;
  const char *ids[] = {"daw.arpeggiator", "daw.synth", "daw.eq8", "daw.delay"};

  for (size_t i = 0; i < 4; i++) {
    DAW_TEST_ASSERT(daw_chain_add(chain, ids[i]) != NULL, "%s added", ids[i]);
  }

  if (chain->n_devices == 4) {
    size_t lo;
    size_t hi;
    size_t lo2;
    size_t hi2;

    daw_edit_device_range(chain, 3, &lo, &hi);
    daw_edit_device_range(chain, 1, &lo2, &hi2);
    DAW_TEST_ASSERT(lo == 2 && hi == 3 && lo2 == 1 && hi2 == 1,
                    "the effects' part, the instrument's own");
    daw_edit_begin(history, "d", 0);
    DAW_TEST_ASSERT(daw_edit_device_move(history, chain, 3, 2) &&
                        !strcmp(chain->devices[2]->type->id, "daw.delay"),
                    "effects swap");
    DAW_TEST_ASSERT(!daw_edit_device_move(history, chain, 2, 1) &&
                        !daw_edit_device_move(history, chain, 0, 2),
                    "not past the instrument");
    daw_edit_end(history);
    daw_history_undo(history);
    DAW_TEST_ASSERT(!strcmp(chain->devices[3]->type->id, "daw.delay"),
                    "undone");
  }

  daw_history_free(history);
  daw_project_free(project);
}

/* tracks picked apart brought together, and grouped: one undo step */
static void test_gather(void) {
  CHECK checks = {daw_project_new(48000), NULL, NULL};
  checks.h = daw_history_new(checks.p, 100);
  DAW_PROJECT *project = checks.p;

  daw_track_add(project, "a", DAW_TRACK_MIDI, -1);
  daw_track_add(project, "b", DAW_TRACK_MIDI, -1);
  daw_track_add(project, "c", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track = daw_track_add(project, "G", DAW_TRACK_GROUP, -1);

  (void)track;
  daw_track_add(project, "g1", DAW_TRACK_MIDI, 3);
  daw_track_add(project, "d", DAW_TRACK_MIDI, -1);
  const int inside[] = {0, 4};
  const int along[] = {3, 4};
  const int apart[] = {0, 2, 3};
  DAW_TEST_ASSERT(!daw_arr_tracks_siblings(project, inside, 2) &&
                      daw_arr_tracks_siblings(project, along, 2) &&
                      daw_arr_tracks_siblings(project, apart, 3),
                  "one level: a group's own tracks go along with it");
  DAW_PROJECT *other = daw_project_new(48000);

  daw_track_add(other, "a", DAW_TRACK_MIDI, -1);
  daw_track_add(other, "R", DAW_TRACK_RETURN, -1);
  const int with_return[] = {0, 1};

  DAW_TEST_ASSERT(!daw_arr_tracks_siblings(other, with_return, 2) &&
                      !daw_arr_tracks_siblings(other, with_return + 1, 1),
                  "a return isn't grouped");
  daw_project_free(other);
  int first = -1;
  int last = -1;

  start(&checks, "Group Tracks");
  DAW_TEST_ASSERT(
      !daw_arr_tracks_gather(checks.h, project, inside, 2, &first, &last),
      "two levels aren't gathered");
  DAW_TEST_ASSERT(
      daw_arr_tracks_gather(checks.h, project, apart, 3, &first, &last) &&
          first == 0 && last == 2 && !strcmp(project->tracks[1]->name, "c") &&
          !strcmp(project->tracks[2]->name, "G") &&
          !strcmp(project->tracks[3]->name, "g1") &&
          project->tracks[3]->parent == 2 &&
          !strcmp(project->tracks[4]->name, "b"),
      "side by side, the group's own with it (%d..%d)", first, last);
  check(&checks, "gathered");
  daw_history_undo(checks.h);

  start(&checks, "Group Tracks");
  const int at = daw_arr_tracks_group(checks.h, project, apart, 3);

  DAW_TEST_ASSERT(at == 0 && project->tracks[1]->parent == 0 &&
                      !strcmp(project->tracks[1]->name, "a") &&
                      !strcmp(project->tracks[2]->name, "c") &&
                      project->tracks[2]->parent == 0 &&
                      project->tracks[3]->parent == 0 &&
                      project->tracks[4]->parent == 3 &&
                      !strcmp(project->tracks[5]->name, "b") &&
                      project->tracks[5]->parent == -1,
                  "grouped in their order; b stays out");
  check(&checks, "grouped from apart");
  daw_history_undo(checks.h);
  daw_history_free(checks.h);
  daw_project_free(project);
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
