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
  LANE l;
  l.p = daw_project_new(48000);
  l.t = daw_track_add(l.p, "t", DAW_TRACK_MIDI, -1);
  l.e = daw_env_get(l.t, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  l.h = daw_history_new(l.p, 16);
  daw_env_insert(l.e, 0, 0.0f);
  daw_env_insert(l.e, 3840, 1.0f);
  return l;
}

static void lane_free(LANE *l) {
  daw_history_free(l->h);
  daw_project_free(l->p);
}

static double at(const LANE *l, int64_t t) { return daw_env_at(l->e, t); }

/* the line outside [A, B) as the ramp left it */
static int outside_kept(const LANE *l) {
  int same = 1;
  for (int64_t t = 0; t <= 3840; t += 40) {
    if (t < A - 1 || t >= B) {
      same &= fabs(at(l, t) - (double)t / 3840.0) < 2e-3;
    }
  }
  return same;
}

static void test_cut(void) {
  LANE l = lane();
  daw_edit_begin(l.h, "x", 0);
  daw_env_insert(l.e, 1400, 0.9f);
  const double mid = 0.5 * (at(&l, A) + at(&l, B));
  DAW_TEST_ASSERT(daw_ui_env_cut(l.h, l.p, l.t, l.e, A, B), "cut");
  daw_edit_end(l.h);
  DAW_TEST_ASSERT(fabs(at(&l, 1440) - mid) < 2e-3,
                  "the line straight across, the point inside gone");
  lane_free(&l);
}

static void test_shape(void) {
  for (int k = 0; k < DAW_UI_SHAPES; k++) {
    LANE l = lane();
    daw_edit_begin(l.h, "x", 0);
    DAW_TEST_ASSERT(daw_ui_env_shape(l.h, l.p, l.t, l.e, A, B, (DAW_UI_SHAPE)k),
                    "%s", daw_ui_shape_name((DAW_UI_SHAPE)k));
    daw_edit_end(l.h);
    DAW_TEST_ASSERT(outside_kept(&l), "outside kept round %s",
                    daw_ui_shape_name((DAW_UI_SHAPE)k));
    int sorted = 1, twice = 1;
    for (size_t i = 1; i < l.e->n_points; i++) {
      sorted &= l.e->points[i - 1].tick <= l.e->points[i].tick;
      twice &= i < 2 || l.e->points[i - 2].tick != l.e->points[i].tick;
    }
    DAW_TEST_ASSERT(sorted && twice, "by tick, a tick two points at most");
    lane_free(&l);
  }
  LANE l = lane();
  daw_edit_begin(l.h, "x", 0);
  daw_ui_env_shape(l.h, l.p, l.t, l.e, A, B, DAW_UI_SHAPE_RAMP_UP);
  daw_edit_end(l.h);
  DAW_TEST_ASSERT(fabs(at(&l, A + 480) - 0.5) < 2e-3, "a ramp's middle");
  lane_free(&l);
}

static void test_trim(void) {
  LANE l = lane();
  const double was = at(&l, 1440);
  for (int i = 0; i < 5; i++) {
    daw_edit_begin(l.h, "x", 0);
    DAW_TEST_ASSERT(daw_ui_env_trim(l.h, l.p, l.t, l.e, A, B, 0.02f), "trim");
    daw_edit_end(l.h);
  }
  DAW_TEST_ASSERT(fabs(at(&l, 1440) - (was + 0.1)) < 2e-3,
                  "five steps add up, no drift");
  DAW_TEST_ASSERT(outside_kept(&l), "outside kept");
  size_t atb = 0;
  for (size_t i = 0; i < l.e->n_points; i++) {
    atb += l.e->points[i].tick == B;
  }
  DAW_TEST_ASSERT(atb == 2, "a jump back at its end, not five of them");
  lane_free(&l);
}

static void test_paste(void) {
  LANE l = lane();
  DAW_UI_ENV_BOARD b = {0};
  DAW_TEST_ASSERT(daw_ui_env_copy(l.p, l.t, l.e, A, B, &b) && b.length == B - A,
                  "copied");
  daw_edit_begin(l.h, "x", 0);
  daw_ui_env_paste(l.h, l.p, l.t, l.e, &b, 2400);
  daw_edit_end(l.h);
  DAW_TEST_ASSERT(fabs(at(&l, 2400) - 0.25) < 2e-3 &&
                      fabs(at(&l, 2400 + 480) - 0.375) < 2e-3,
                  "the stretch's line at its new place");
  DAW_TEST_ASSERT(fabs(at(&l, 3600) - 3600.0 / 3840.0) < 2e-3,
                  "the old line after it");
  daw_ui_env_board_free(&b);
  lane_free(&l);
}

static void test_undo(void) {
  LANE l = lane();
  daw_edit_begin(l.h, "x", 0);
  daw_ui_env_shape(l.h, l.p, l.t, l.e, A, B, DAW_UI_SHAPE_SQUARE);
  daw_edit_end(l.h);
  DAW_TEST_ASSERT(daw_history_undo(l.h) && l.e->n_points == 2 &&
                      outside_kept(&l),
                  "a shape undoes whole");
  lane_free(&l);
}

static void test_empty_lane(void) {
  LANE l = lane();
  daw_env_clear(l.e, 0, 10000);
  daw_edit_begin(l.h, "x", 0);
  DAW_TEST_ASSERT(daw_ui_env_shape(l.h, l.p, l.t, l.e, A, B, DAW_UI_SHAPE_SINE),
                  "a shape on an empty lane");
  daw_edit_end(l.h);
  DAW_TEST_ASSERT(l.e->n_points > 30, "its points in");
  lane_free(&l);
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
