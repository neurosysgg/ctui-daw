/* A stretch of an automation lane (ui/envelope.h): shapes, trims, cuts and
 * paste over a time selection leave the line outside it to the tick. */

#include <math.h>
#include <stdlib.h>

#include "daw_test.h"

#include "engine/automation.h"
#include "engine/edit.h"
#include "engine/model.h"
#include "ui/envelope.h"

#define A 960
#define B 1920

typedef struct {
  DAW_PROJECT *p;
  DAW_TRACK *t;
  DAW_ENVELOPE *e;
  DAW_HISTORY *h;
} LANE;

/* a ramp 0..1 over [0, 3840) */
static LANE lane(void) {
  LANE lane;
  lane.p = daw_project_new(48000);
  lane.t = daw_track_add(lane.p, "t", DAW_TRACK_MIDI, -1);
  lane.e = daw_env_get(lane.t, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  lane.h = daw_history_new(lane.p, 16);
  daw_env_insert(lane.e, 0, 0.0f);
  daw_env_insert(lane.e, 3840, 1.0f);

  return lane;
}

static void lane_free(LANE *lane) {
  daw_history_free(lane->h);
  daw_project_free(lane->p);
}

static double at(const LANE *lane, int64_t tick) {
  return daw_env_at(lane->e, tick);
}

/* the line outside [A, B) as the ramp left it */
static int outside_kept(const LANE *lane) {
  int same = 1;
  for (int64_t tick = 0; tick <= 3840; tick += 40) {
    if (tick < A - 1 || tick >= B) {
      same &= fabs(at(lane, tick) - (double)tick / 3840.0) < 2e-3;
    }
  }

  return same;
}

static void test_cut(void) {
  LANE the_lane = lane();
  daw_edit_begin(the_lane.h, "x", 0);
  daw_env_insert(the_lane.e, 1400, 0.9f);
  const double mid = 0.5 * (at(&the_lane, A) + at(&the_lane, B));

  DAW_TEST_ASSERT(
      daw_ui_env_cut(the_lane.h, the_lane.p, the_lane.t, the_lane.e, A, B),
      "cut");
  daw_edit_end(the_lane.h);
  DAW_TEST_ASSERT(fabs(at(&the_lane, 1440) - mid) < 2e-3,
                  "the line straight across, the point inside gone");
  lane_free(&the_lane);
}

static void test_shape(void) {
  for (int k = 0; k < DAW_UI_SHAPES; k++) {
    LANE the_lane = lane();
    daw_edit_begin(the_lane.h, "x", 0);
    DAW_TEST_ASSERT(daw_ui_env_shape(the_lane.h, the_lane.p, the_lane.t,
                                     the_lane.e, A, B, (DAW_UI_SHAPE)k),
                    "%s", daw_ui_shape_name((DAW_UI_SHAPE)k));
    daw_edit_end(the_lane.h);
    DAW_TEST_ASSERT(outside_kept(&the_lane), "outside kept round %s",
                    daw_ui_shape_name((DAW_UI_SHAPE)k));
    int sorted = 1;
    int twice = 1;

    for (size_t i = 1; i < the_lane.e->n_points; i++) {
      sorted &= the_lane.e->points[i - 1].tick <= the_lane.e->points[i].tick;
      twice &=
          i < 2 || the_lane.e->points[i - 2].tick != the_lane.e->points[i].tick;
    }

    DAW_TEST_ASSERT(sorted && twice, "by tick, a tick two points at most");
    lane_free(&the_lane);
  }

  LANE the_lane = lane();
  daw_edit_begin(the_lane.h, "x", 0);
  daw_ui_env_shape(the_lane.h, the_lane.p, the_lane.t, the_lane.e, A, B,
                   DAW_UI_SHAPE_RAMP_UP);
  daw_edit_end(the_lane.h);
  DAW_TEST_ASSERT(fabs(at(&the_lane, A + 480) - 0.5) < 2e-3, "a ramp's middle");
  lane_free(&the_lane);
}

static void test_trim(void) {
  LANE the_lane = lane();
  const double was = at(&the_lane, 1440);

  for (int i = 0; i < 5; i++) {
    daw_edit_begin(the_lane.h, "x", 0);
    DAW_TEST_ASSERT(daw_ui_env_trim(the_lane.h, the_lane.p, the_lane.t,
                                    the_lane.e, A, B, 0.02f),
                    "trim");
    daw_edit_end(the_lane.h);
  }

  DAW_TEST_ASSERT(fabs(at(&the_lane, 1440) - (was + 0.1)) < 2e-3,
                  "five steps add up, no drift");
  DAW_TEST_ASSERT(outside_kept(&the_lane), "outside kept");
  size_t atb = 0;

  for (size_t i = 0; i < the_lane.e->n_points; i++) {
    atb += the_lane.e->points[i].tick == B;
  }

  DAW_TEST_ASSERT(atb == 2, "a jump back at its end, not five of them");
  lane_free(&the_lane);
}

static void test_paste(void) {
  LANE the_lane = lane();
  DAW_UI_ENV_BOARD board = {0};

  DAW_TEST_ASSERT(
      daw_ui_env_copy(the_lane.p, the_lane.t, the_lane.e, A, B, &board) &&
          board.length == B - A,
      "copied");
  daw_edit_begin(the_lane.h, "x", 0);
  daw_ui_env_paste(the_lane.h, the_lane.p, the_lane.t, the_lane.e, &board,
                   2400);
  daw_edit_end(the_lane.h);
  DAW_TEST_ASSERT(fabs(at(&the_lane, 2400) - 0.25) < 2e-3 &&
                      fabs(at(&the_lane, 2400 + 480) - 0.375) < 2e-3,
                  "the stretch's line at its new place");
  DAW_TEST_ASSERT(fabs(at(&the_lane, 3600) - 3600.0 / 3840.0) < 2e-3,
                  "the old line after it");
  daw_ui_env_board_free(&board);
  lane_free(&the_lane);
}

static void test_undo(void) {
  LANE the_lane = lane();
  daw_edit_begin(the_lane.h, "x", 0);
  daw_ui_env_shape(the_lane.h, the_lane.p, the_lane.t, the_lane.e, A, B,
                   DAW_UI_SHAPE_SQUARE);
  daw_edit_end(the_lane.h);
  DAW_TEST_ASSERT(daw_history_undo(the_lane.h) && the_lane.e->n_points == 2 &&
                      outside_kept(&the_lane),
                  "a shape undoes whole");
  lane_free(&the_lane);
}

static void test_empty_lane(void) {
  LANE the_lane = lane();
  daw_env_clear(the_lane.e, 0, 10000);
  daw_edit_begin(the_lane.h, "x", 0);
  DAW_TEST_ASSERT(daw_ui_env_shape(the_lane.h, the_lane.p, the_lane.t,
                                   the_lane.e, A, B, DAW_UI_SHAPE_SINE),
                  "a shape on an empty lane");
  daw_edit_end(the_lane.h);
  DAW_TEST_ASSERT(the_lane.e->n_points > 30, "its points in");
  lane_free(&the_lane);
}

int main(void) {
  test_cut();
  test_shape();
  test_trim();
  test_paste();
  test_undo();
  test_empty_lane();

  return daw_test_summary();
}
