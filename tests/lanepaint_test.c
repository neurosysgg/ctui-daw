/* The Arrangement's lanes in pixels (ui/lanepaint.h): ticks and pixels back
 * and forth, an automation line that loses nothing narrower than a pixel,
 * points told apart by pixels, the waveform's colours by its bands. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"

#include "engine/automation.h"
#include "engine/model.h"
#include "import/audio_clip.h"
#include "ui/detailpaint.h"
#include "ui/lanepaint.h"

#define W 400
#define H 60
#define CW 10
#define CH 30

static const DAW_ARR_VIEW VIEW = {.left = 960, .zoom = 240};

static const uint8_t *at(const unsigned char *rgba, int x, int y) {
  return rgba + ((size_t)y * W + (size_t)x) * 4;
}

static void test_ticks_and_pixels(void) {
  int same = 1;
  for (int x = 0; x < W; x++) {
    same &= daw_lane_tick_px(&VIEW, CW, daw_lane_px_tick(&VIEW, CW, x)) == x;
  }

  DAW_TEST_ASSERT(same, "a pixel's tick lands back on that pixel");
  DAW_TEST_ASSERT(daw_lane_px_tick(&VIEW, CW, 0) == 960, "pixel 0: the left");
  DAW_TEST_ASSERT(daw_lane_tick_px(&VIEW, CW, 960 + 240) == CW,
                  "a column is cw pixels");
  /* an odd ratio too */
  const DAW_ARR_VIEW odd = {.left = 0, .zoom = 30};

  same = 1;
  for (int x = 0; x < 3000; x++) {
    same &= daw_lane_tick_px(&odd, 14, daw_lane_px_tick(&odd, 14, x)) == x;
  }

  DAW_TEST_ASSERT(same, "the same at 30 ticks over 14 px");
}

static void test_values_and_pixels(void) {
  int same = 1;
  for (int y = 0; y < H; y++) {
    same &= daw_lane_value_y(daw_lane_y_value(y, H), H) == y;
  }

  DAW_TEST_ASSERT(same, "every row of a 2-row lane is a value of its own");
  DAW_TEST_ASSERT(daw_lane_value_y(1.0, H) == 0, "1 the top");
  DAW_TEST_ASSERT(daw_lane_value_y(0.0, H) == H - 1, "0 the bottom");
}

static void test_points_by_pixels(void) {
  DAW_AUTO_POINT pts[2] = {{.tick = 960 + 24 * 40, .value = 0.5f},
                           {.tick = 960 + 24 * 43, .value = 0.5f}};
  DAW_ENVELOPE env = {.points = pts, .n_points = 2};
  const int y = daw_lane_value_y(0.5, H);

  /* 3 px apart, in one 10 px column */
  DAW_TEST_ASSERT(daw_lane_point_at(&env, &VIEW, CW, H, 40, y, 7) == 0,
                  "the point under the pointer");
  DAW_TEST_ASSERT(daw_lane_point_at(&env, &VIEW, CW, H, 43, y, 7) == 1,
                  "its neighbour 3 px on, the same column");
  DAW_TEST_ASSERT(daw_lane_point_at(&env, &VIEW, CW, H, 60, y, 7) == -1,
                  "nothing past the radius");
}

/* the handles: one on a wide segment, under the pointer; none on one too
 * narrow for it */
static void test_handles_by_pixels(void) {
  DAW_AUTO_POINT pts[3] = {{.tick = 960 + 24 * 40, .value = 0.0f},
                           {.tick = 960 + 24 * 80, .value = 1.0f},
                           {.tick = 960 + 24 * 90, .value = 0.0f}};
  DAW_ENVELOPE env = {.points = pts, .n_points = 3};
  int x = 0;
  int y = 0;
  const int wide = daw_lane_handle_px(&env, 0, &VIEW, CW, H, &x, &y);

  DAW_TEST_ASSERT(wide && x == 60 && y == daw_lane_value_y(0.5, H),
                  "a 40 px rise's handle halfway, on its line (%d, %d)", x, y);
  DAW_TEST_ASSERT(!daw_lane_handle_px(&env, 1, &VIEW, CW, H, &x, &y) &&
                      !daw_lane_handle_px(&env, 2, &VIEW, CW, H, &x, &y),
                  "none on a 10 px segment, none after the last point");
  DAW_TEST_ASSERT(daw_lane_handle_at(&env, &VIEW, CW, H, 62,
                                     daw_lane_value_y(0.5, H) + 2, 7) == 0 &&
                      daw_lane_handle_at(&env, &VIEW, CW, H, 85,
                                         daw_lane_value_y(0.5, H), 7) == -1,
                  "grabbed near it; nothing where it isn't");
}

static DAW_PROJECT *one_track(DAW_ARR_LANE *lane) {
  DAW_PROJECT *project = daw_project_new(48000);
  daw_track_add(project, "t", DAW_TRACK_AUDIO, -1);
  *lane = (DAW_ARR_LANE){.track = 0, .take = -1, .h = 2};

  return project;
}

static void paint_base(DAW_LANE_PAINT *paint, DAW_PROJECT *project,
                       const DAW_ARR_LANE *lane, const uint8_t *lines) {
  *paint = (DAW_LANE_PAINT){.p = project,
                            .view = &VIEW,
                            .lane = lane,
                            .w = W,
                            .h = H,
                            .cw = CW,
                            .ch = CH,
                            .vis_h = H,
                            .lines = lines,
                            .ink = {{200, 0, 0}, {50, 0, 0}, {255, 0, 0}},
                            .line_bar = {255, 255, 255, 255},
                            .line_fine = {255, 255, 255, 128}};
}

static void test_spike_kept(void) {
  DAW_ARR_LANE lane;
  DAW_PROJECT *project = one_track(&lane);
  /* up and down inside a single pixel (a pixel is 24 ticks) */
  const int64_t tick = 960 + 24 * 100;
  DAW_AUTO_POINT pts[4] = {{.tick = tick + 2, .value = 0.0f},
                           {.tick = tick + 3, .value = 1.0f},
                           {.tick = tick + 4, .value = 1.0f},
                           {.tick = tick + 5, .value = 0.0f}};
  DAW_ENVELOPE env = {.points = pts, .n_points = 4};
  uint8_t lines[W] = {0};
  DAW_LANE_PAINT paint;
  paint_base(&paint, project, &lane, lines);
  paint.env = &env;
  paint.env_track = project->tracks[0];
  memcpy(paint.env_ink, (uint8_t[3]){1, 2, 3}, 3);
  unsigned char *rgba = malloc((size_t)W * H * 4);
  daw_lane_paint(&paint, rgba);
  int top = 0;

  for (int x = 96; x <= 104; x++) {
    top |= at(rgba, x, 0)[0] == 1;
  }

  DAW_TEST_ASSERT(top, "a spike under a pixel wide reaches the lane's top");
  DAW_TEST_ASSERT(at(rgba, 300, H - 1)[3] == 255 &&
                      at(rgba, 300, H - 1)[0] == 1,
                  "the line after it, on the bottom");
  free(rgba);
  daw_project_free(project);
}

static void test_key(void) {
  DAW_ARR_LANE lane;
  DAW_PROJECT *project = one_track(&lane);
  uint8_t lines[W] = {0};
  DAW_AUTO_POINT pts[1] = {{.tick = 2000, .value = 0.5f}};
  DAW_ENVELOPE env = {.points = pts, .n_points = 1};
  DAW_LANE_PAINT paint;
  paint_base(&paint, project, &lane, lines);
  paint.env = &env;
  paint.env_track = project->tracks[0];
  const uint64_t idx = daw_lane_key(&paint, 1);

  DAW_TEST_ASSERT(daw_lane_key(&paint, 1) == idx,
                  "the same lane, the same key");
  pts[0].value = 0.51f;
  DAW_TEST_ASSERT(daw_lane_key(&paint, 1) != idx, "a point moved: another");
  pts[0].value = 0.5f;
  paint.tint[0] = (DAW_LANE_TINT){0, 100, {1, 1, 1, 1}};
  DAW_TEST_ASSERT(daw_lane_key(&paint, 1) != idx, "a tint: another");
  daw_project_free(project);
}

static void test_grid_px(void) {
  DAW_ARR_LANE lane;
  DAW_PROJECT *project = one_track(&lane);
  uint8_t cols[40] = {0};
  uint8_t out[W];
  cols[10] = 1;
  const DAW_ARR_GRID grid = {.ticks = 247, .bars = 0};
  daw_lane_grid_px(project, &VIEW, grid, cols, 40, CW, W, out);
  int count = 0;

  for (int x = 0; x < W; x++) {
    count += out[x] != 0;
  }

  DAW_TEST_ASSERT(count == 1, "one line for a column's one");
  daw_project_free(project);
}

static void test_column(void) {
  DAW_PEAKS peaks = {0};
  float values[2 * 4] = {-0.5f, 0.5f, -0.25f, 0.25f, -1.0f, 0.0f, 0.0f, 0.25f};
  float en[3 * 4] = {0};

  en[0] = 64.0f; /* all lows */
  en[5] = 64.0f; /* all highs */
  peaks.v[0] = values;
  peaks.e[0] = en;
  peaks.n[0] = 4;
  DAW_SAMPLE sample = {.peaks = &peaks, .total = 256};
  DAW_LANE_COLUMN lane_column;
  DAW_TEST_ASSERT(daw_lane_column(&sample, 0, 64, &lane_column),
                  "a column of a bin");
  DAW_TEST_ASSERT(fabsf(lane_column.rms - 1.0f) < 1e-6f &&
                      lane_column.band[0] == 1.0f,
                  "its RMS, all of it low");
  uint8_t out[3];
  uint8_t in[3];

  daw_lane_column_rgb(&lane_column, out, in);
  DAW_TEST_ASSERT(out[2] == 255 && out[0] == 80, "lows are blue");
  DAW_TEST_ASSERT(in[2] == 255 && in[0] > out[0], "the core brighter");
  DAW_TEST_ASSERT(daw_lane_column(&sample, 64, 128, &lane_column), "the next");
  daw_lane_column_rgb(&lane_column, out, in);
  DAW_TEST_ASSERT(out[0] == 255 && out[2] == 80, "highs are red");
  DAW_TEST_ASSERT(daw_lane_column(&sample, 0, 128, &lane_column), "both bins");
  DAW_TEST_ASSERT(lane_column.band[0] == 0.5f && lane_column.band[2] == 0.5f &&
                      lane_column.lo == -0.5f,
                  "their shares, their extent");
  DAW_TEST_ASSERT(!daw_lane_column(&sample, 256, 300, &lane_column),
                  "none past the end");
}

/* a Tonal or transposed clip drawn from its render once that has its
 * waveform (engine/tonal.h), its sample's meanwhile; the lane's key moves
 * when it comes */
static void test_render_drawn(void) {
  enum { N = 96000 }; /* 2 s: 3840 ticks at 120 BPM, 160 px */
  DAW_ARR_LANE lane;
  DAW_PROJECT *project = one_track(&lane);
  static float quiet[N];
  static float loud[N];

  for (int i = 0; i < N; i++) {
    loud[i] = i & 1 ? -0.8f : 0.8f;
  }

  DAW_SAMPLE sample = {
      .frames = quiet, .total = N, .rate = 48000, .channels = 1};
  DAW_SAMPLE rnd = {.frames = loud, .total = N, .rate = 48000, .channels = 1};
  sample.peaks = daw_peaks_of(quiet, N, 1, 48000);
  DAW_CLIP *clip = daw_clip_add(project->tracks[0], 960, 3840);

  clip->sample = &sample;
  clip->transpose = 700;
  uint8_t lines[W] = {0};
  DAW_LANE_PAINT paint;
  paint_base(&paint, project, &lane, lines);

  const uint64_t k0 = daw_lane_key(&paint, 1);
  DAW_LANE_COLUMN col;
  DAW_TEST_ASSERT(
      daw_lane_clip_column_at(clip, &project->tempo, 1200, 1224, &col) &&
          col.hi == 0.0f,
      "no render: the sample's (silent)");
  clip->render = &rnd;
  DAW_TEST_ASSERT(
      daw_lane_clip_column_at(clip, &project->tempo, 1200, 1224, &col) &&
          col.hi == 0.0f,
      "a render without its waveform: still the sample's");
  const uint64_t k1 = daw_lane_key(&paint, 1);

  rnd.peaks = daw_peaks_of(loud, N, 1, 48000);
  DAW_TEST_ASSERT(daw_lane_key(&paint, 1) != k1 && k1 != k0,
                  "the render, then its waveform: another key each");
  DAW_TEST_ASSERT(
      daw_lane_clip_column_at(clip, &project->tempo, 1200, 1224, &col) &&
          col.hi == 0.8f && col.lo == -0.8f,
      "with it: the render's");
  clip->fx |= DAW_CLIP_REVERSE | DAW_CLIP_INVERT;
  float lo = 0.0f;
  float hi = 0.0f;

  DAW_TEST_ASSERT(daw_lane_clip_range_at(clip, &project->tempo, 960 + 3800,
                                         960 + 3840, &lo, &hi) &&
                      hi == 0.8f,
                  "reversed, read forwards (it's reversed already)");
  DAW_TEST_ASSERT(!daw_lane_clip_range_at(clip, &project->tempo, 960 + 3840,
                                          960 + 3900, &lo, &hi),
                  "nothing past its end");
  clip->fx = 0;
  clip->render = NULL;
  daw_peaks_free(rnd.peaks);
  daw_peaks_free(sample.peaks);
  daw_project_free(project);
}

/* a fade drawn over the clip as its curve: from the bottom at its start to
 * the top where it ends; a cut's few frames of declick not at all */
static int ink_in_column(const unsigned char *rgba, int x, int y0, int y1) {
  for (int y = y0; y <= y1; y++) {
    if (at(rgba, x, y)[0] > 150 && at(rgba, x, y)[1] == 0) {
      return 1;
    }
  }

  return 0;
}

static void test_fades_drawn(void) {
  enum { N = 96000 };
  DAW_ARR_LANE lane;
  DAW_PROJECT *project = one_track(&lane);
  static float quiet[N];
  DAW_SAMPLE sample = {
      .frames = quiet, .total = N, .rate = 48000, .channels = 1};
  sample.peaks = daw_peaks_of(quiet, N, 1, 48000);
  DAW_CLIP *clip = daw_clip_add(project->tracks[0], 960, 3840);
  clip->sample = &sample;
  uint8_t lines[W] = {0};
  DAW_LANE_PAINT paint;
  paint_base(&paint, project, &lane, lines);

  unsigned char *rgba = malloc((size_t)W * H * 4);
  /* the body rows 31..58 (28 px): a quarter in, a linear fade's line at
   * 0.25 up from the bottom (~row 51) */
  daw_lane_paint(&paint, rgba);
  DAW_TEST_ASSERT(!ink_in_column(rgba, 10, 48, 54), "no fade, no line");
  clip->fade_in = 24000; /* 0.5 s: 40 px */
  daw_lane_paint(&paint, rgba);
  DAW_TEST_ASSERT(ink_in_column(rgba, 10, 49, 53) &&
                      !ink_in_column(rgba, 10, 31, 44),
                  "a fade's line where its gain is");
  clip->curve_in = 0.9f; /* fast up: well above the linear's at a quarter */
  daw_lane_paint(&paint, rgba);
  DAW_TEST_ASSERT(!ink_in_column(rgba, 10, 49, 53) &&
                      ink_in_column(rgba, 10, 31, 44),
                  "its curve bends it");
  clip->curve_in = 0.0f;
  clip->fade_in = 0;
  clip->fade_out = 96; /* a declick: 2 ms, under a px */
  daw_lane_paint(&paint, rgba);
  int any = 0;

  for (int x = 150; x < 160; x++) {
    any |= ink_in_column(rgba, x, 31, 58);
  }

  DAW_TEST_ASSERT(!any, "a declick isn't drawn");
  free(rgba);
  daw_peaks_free(sample.peaks);
  daw_project_free(project);
}

/* the selected clip's fade handles: where they are, what a press finds,
 * drawn on it alone; a fade out ends where the sample does */
static void test_fade_handles(void) {
  enum { N = 96000 };
  DAW_ARR_LANE lane;
  DAW_PROJECT *project = one_track(&lane);
  static float quiet[N];
  DAW_SAMPLE sample = {
      .frames = quiet, .total = N, .rate = 48000, .channels = 1};
  sample.peaks = daw_peaks_of(quiet, N, 1, 48000);
  DAW_CLIP *clip =
      daw_clip_add(project->tracks[0], 960, 3840); /* px 0 .. 160 */
  clip->sample = &sample;
  const int head = daw_lane_head_px(H, CH);
  DAW_LANE_FADE lane_fade;
  DAW_TEST_ASSERT(
      head == CH &&
          daw_lane_fade(project, &VIEW, CW, clip, 0, head, H, &lane_fade) &&
          lane_fade.len_x == 9 && lane_fade.len_y == head + 4 &&
          !lane_fade.has_curve,
      "no fade: its square inside the corner, clear of the trim");
  DAW_TEST_ASSERT(daw_lane_fade_at(project, &VIEW, CW, clip, head, H, 10, 33) ==
                      DAW_LANE_FADE_IN,
                  "a press there takes the fade in");
  DAW_TEST_ASSERT(daw_lane_fade_at(project, &VIEW, CW, clip, head, H, 9, 50) ==
                      -1,
                  "below it: the clip's (its trim)");
  clip->fade_in = 24000; /* 0.5 s: 40 px */
  DAW_TEST_ASSERT(
      daw_lane_fade(project, &VIEW, CW, clip, 0, head, H, &lane_fade) &&
          lane_fade.len_x == 40 && lane_fade.has_curve &&
          lane_fade.curve_x == 20 && lane_fade.curve_y == 45,
      "a fade's square where it ends, its ring halfway on its line");
  DAW_TEST_ASSERT(daw_lane_fade_at(project, &VIEW, CW, clip, head, H, 21, 45) ==
                      DAW_LANE_CURVE_IN,
                  "the ring takes its curve");
  clip->curve_in = 0.9f;
  DAW_TEST_ASSERT(
      daw_lane_fade(project, &VIEW, CW, clip, 0, head, H, &lane_fade) &&
          lane_fade.curve_y < 40,
      "a fuller curve: its ring higher");
  DAW_TEST_ASSERT(daw_lane_clip_frame_px(project, &VIEW, CW, clip, 40) ==
                          24000 &&
                      daw_lane_clip_frame_px(project, &VIEW, CW, clip, -5) == 0,
                  "the frame under a px, none before the clip");
  DAW_TEST_ASSERT(
      daw_lane_fade(project, &VIEW, CW, clip, 1, head, H, &lane_fade) &&
          lane_fade.len_x == 150,
      "the fade out's square inside the end");
  sample.total = N / 2; /* the sample runs out a second in: there */
  DAW_TEST_ASSERT(
      daw_lane_fade(project, &VIEW, CW, clip, 1, head, H, &lane_fade) &&
          lane_fade.len_x == 80,
      "a fade out ends where the sound does");
  DAW_TEST_ASSERT(daw_lane_clip_frame_px(project, &VIEW, CW, clip, 120) ==
                      N / 2,
                  "no frame past it");
  sample.total = N;
  uint8_t lines[W] = {0};
  DAW_LANE_PAINT paint;
  paint_base(&paint, project, &lane, lines);

  unsigned char *rgba = malloc((size_t)W * H * 4);
  daw_lane_paint(&paint, rgba);
  const int bare = at(rgba, 40, head + 4)[0];

  paint.selected = clip;
  paint.ink_sel = paint.ink;
  daw_lane_paint(&paint, rgba);
  DAW_TEST_ASSERT(bare != 255 && at(rgba, 40, head + 4)[0] == 255 &&
                      at(rgba, 40, head + 4)[1] == 0,
                  "the handles on the selected clip alone");
  paint.fade_held = 1 + DAW_LANE_FADE_IN;
  const uint64_t idx = daw_lane_key(&paint, 1);

  daw_lane_paint(&paint, rgba);
  DAW_TEST_ASSERT(at(rgba, 40, head + 4)[1] == 0xf4 &&
                      idx != (paint.fade_held = 0, daw_lane_key(&paint, 1)),
                  "the one dragged lit, another key");
  free(rgba);
  daw_peaks_free(sample.peaks);
  daw_project_free(project);
}

/* the clip view draws a Tonal or transposed clip from its render once made
 * (its own frames, one to one); the whole sample's view the sample */
static void test_detail_render(void) {
  enum { N = 48000, PW = 200, PH = 41 };
  DAW_PROJECT *project = daw_project_new(48000);
  static float quiet[N];
  static float loud[N];

  for (int i = 0; i < N; i++) {
    loud[i] = i & 1 ? -0.9f : 0.9f;
  }

  DAW_SAMPLE sample = {
      .frames = quiet, .total = N, .rate = 48000, .channels = 1};
  DAW_SAMPLE rnd = {.frames = loud, .total = N, .rate = 48000, .channels = 1};

  sample.peaks = daw_peaks_of(quiet, N, 1, 48000);
  rnd.peaks = daw_peaks_of(loud, N, 1, 48000);
  DAW_CLIP clip = {.length = 1 << 20, .offset = 500, .sample = &sample};
  DAW_DETAIL_PAINT lp = {.p = project,
                         .c = &clip,
                         .w = PW,
                         .h = PH,
                         .fpp = (double)N / PW,
                         .n = N,
                         .picked = -1,
                         .bg = {1, 2, 3}};
  static unsigned char rgba[PW * PH * 4];
  const size_t top = ((size_t)3 * PW + 100) * 4;

  daw_detail_paint(&lp, rgba);
  DAW_TEST_ASSERT(!daw_detail_render(&lp) && rgba[top] == 1 &&
                      daw_detail_frame_src(&lp, 1000.0) == 1500.0,
                  "no render: the sample's (silent), along its offset");
  clip.render = &rnd;
  const uint64_t idx = daw_detail_key(&lp);

  clip.render = NULL;
  DAW_TEST_ASSERT(idx != daw_detail_key(&lp), "a render: another key");
  clip.render = &rnd;
  daw_detail_paint(&lp, rgba);
  DAW_TEST_ASSERT(daw_detail_render(&lp) == &rnd && rgba[top] != 1 &&
                      daw_detail_frame_src(&lp, 1000.0) == 1000.0,
                  "with it: the render's, its own frames");
  lp.whole = 1;
  lp.first = 0;
  lp.last = N;
  DAW_TEST_ASSERT(!daw_detail_render(&lp), "the whole sample: the sample");
  clip.render = NULL;
  daw_peaks_free(rnd.peaks);
  daw_peaks_free(sample.peaks);
  daw_project_free(project);
}

static void test_detail_zoom(void) {
  double from = 0.0;
  double fpp = 0.0;

  daw_detail_clamp(&from, &fpp, 48000, 1000);
  DAW_TEST_ASSERT(fpp == 48.0, "fpp 0: the whole clip");
  daw_detail_zoom(&from, &fpp, 0.5, 250, 48000, 1000);
  DAW_TEST_ASSERT(fpp == 24.0 && fabs(from + 250 * fpp - 12000.0) < 1e-6,
                  "the frame under the pointer stays under it");

  for (int i = 0; i < 40; i++) {
    daw_detail_zoom(&from, &fpp, 0.5, 250, 48000, 1000);
  }

  DAW_TEST_ASSERT(fpp == DAW_DETAIL_FPP_MIN, "in no further than the floor");
  for (int i = 0; i < 40; i++) {
    daw_detail_zoom(&from, &fpp, 2.0, 250, 48000, 1000);
  }

  DAW_TEST_ASSERT(fpp == 48.0 && from == 0.0, "out no further than the clip");
  from = 1e9;
  fpp = 1.0;
  daw_detail_clamp(&from, &fpp, 48000, 1000);
  DAW_TEST_ASSERT(from == 47000.0, "nothing past its end");
}

/* a square wave a sample apart at every level of zoom: the picture is the
 * samples, not a peak bin's extent */
static void test_detail_samples(void) {
  enum { N = 6400, PW = 200, PH = 101 };
  DAW_PROJECT *project = daw_project_new(48000);
  float bin[2 * (N / DAW_PEAK_BASE)];
  float en[3 * (N / DAW_PEAK_BASE)];
  static float raw[N];

  for (int i = 0; i < N / DAW_PEAK_BASE; i++) {
    bin[2 * i] = -1.0f; /* a loud bin: the peaks alone would fill the height */
    bin[2 * i + 1] = 1.0f;
    en[3 * i] = 1.0f;
    en[3 * i + 1] = en[3 * i + 2] = 0.0f;
  }

  for (int i = 0; i < N; i++) {
    raw[i] = i >= 3200 ? 0.5f : -0.5f;
  }

  DAW_PEAKS peaks = {0};
  peaks.v[0] = bin;
  peaks.e[0] = en;
  peaks.n[0] = N / DAW_PEAK_BASE;
  DAW_SAMPLE sample = {.peaks = &peaks, .total = N};
  DAW_CLIP clip = {.start = 0, .length = 1 << 20, .sample = &sample};
  DAW_DETAIL_PAINT lp = {.p = project,
                         .c = &clip,
                         .w = PW,
                         .h = PH,
                         .from = 3200.0 - PW * 0.05,
                         .fpp = 0.1,
                         .n = N,
                         .picked = -1,
                         .bg = {1, 2, 3}};
  int64_t base = -1;
  int64_t count = 0;

  DAW_TEST_ASSERT(daw_detail_raw_span(&lp, &base, &count) && base <= 3190 &&
                      base + count >= 3210,
                  "zoomed in it asks for the samples in view");
  lp.raw = raw + base;
  lp.raw_base = base;
  lp.raw_n = count;
  static unsigned char rgba[PW * PH * 4];
  daw_detail_paint(&lp, rgba);
  const size_t top = (size_t)PW * 4 * 10;
  int bg_at_top = rgba[top] == 1;

  DAW_TEST_ASSERT(bg_at_top, "the samples drawn, not the bin's full height");
  /* zoomed right out the bins are what's there */
  lp.fpp = 2.0 * DAW_DETAIL_RAW_SPP;
  lp.from = 0.0;
  lp.raw = NULL;
  lp.raw_n = 0;
  DAW_TEST_ASSERT(!daw_detail_raw_span(&lp, &base, &count),
                  "a whole clip wants no samples");
  daw_detail_paint(&lp, rgba);
  DAW_TEST_ASSERT(rgba[top] != 1, "its peaks fill the height");
  daw_project_free(project);
}

static void test_clip_at(void) {
  DAW_ARR_LANE lane;
  DAW_PROJECT *project = one_track(&lane);
  DAW_TRACK *track = project->tracks[0];
  /* at 24 ticks a pixel from tick 960: pixels 100-200, 200-300, a sliver */
  DAW_CLIP *clip_a = daw_clip_add(track, 960 + 2400, 2400);
  DAW_CLIP *clip_b = daw_clip_add(track, 960 + 4800, 2400);
  DAW_CLIP *clip_c = daw_clip_add(track, 960 + 12000, 48);
  int idx = 0;

  DAW_TEST_ASSERT(daw_lane_clip_at(track, &VIEW, CW, 99, &idx) == -1,
                  "before it");
  DAW_TEST_ASSERT(track->clips[daw_lane_clip_at(track, &VIEW, CW, 100, &idx)] ==
                          clip_a &&
                      idx == DAW_ARR_HIT_CLIP_START,
                  "its first pixel: its start");
  DAW_TEST_ASSERT(track->clips[daw_lane_clip_at(track, &VIEW, CW, 105, &idx)] ==
                          clip_a &&
                      idx == DAW_ARR_HIT_CLIP_START,
                  "a few pixels in, still");
  DAW_TEST_ASSERT(daw_lane_clip_at(track, &VIEW, CW, 106, &idx) >= 0 &&
                      idx == DAW_ARR_HIT_CLIP,
                  "past them: the clip");
  DAW_TEST_ASSERT(track->clips[daw_lane_clip_at(track, &VIEW, CW, 199, &idx)] ==
                          clip_a &&
                      idx == DAW_ARR_HIT_CLIP_END,
                  "its last pixel: its end");
  DAW_TEST_ASSERT(track->clips[daw_lane_clip_at(track, &VIEW, CW, 200, &idx)] ==
                          clip_b &&
                      idx == DAW_ARR_HIT_CLIP_START,
                  "the next pixel the next clip's, a cell not spanning both");
  DAW_TEST_ASSERT(track->clips[daw_lane_clip_at(track, &VIEW, CW, 500, &idx)] ==
                          clip_c &&
                      idx == DAW_ARR_HIT_CLIP,
                  "a two-pixel clip: still moved, not trimmed");
  daw_project_free(project);
}

static void test_wave_scale(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TEST_ASSERT(daw_lane_wave_scale(project, 0.5f) == 0.5f,
                  "linear by default");
  project->wave_zoom = 4.0f;
  DAW_TEST_ASSERT(daw_lane_wave_scale(project, 0.125f) == 0.5f &&
                      daw_lane_wave_scale(project, -0.5f) == -1.0f,
                  "zoomed, and clipped at the lane");
  project->wave_zoom = 0.0f;
  project->wave_log = 1;
  DAW_TEST_ASSERT(
      fabsf(daw_lane_wave_scale(project, 1.0f) - 1.0f) < 1e-6f &&
          fabsf(daw_lane_wave_scale(project, 0.1f) - 2.0f / 3.0f) < 1e-3f &&
          fabsf(daw_lane_wave_scale(project, -0.0316228f) + 0.5f) < 1e-3f,
      "by dB: -20 two thirds up, -30 halfway down");
  DAW_TEST_ASSERT(daw_lane_wave_scale(project, 1e-5f) == 0.0f,
                  "under -60 nothing");
  daw_project_free(project);
}

/* a lane in tiles (screen/lane_view.c's): a strip painted from a view whose
 * left is its first column is that strip of the lane painted whole -- the
 * clips, the grid, a tint and the automation line across the strips' edges */
static int tiles_differ(DAW_LANE_PAINT *paint, const uint8_t *lines,
                        int tile_cols, int tol) {
  unsigned char *whole = malloc((size_t)W * H * 4);
  unsigned char *tile = malloc((size_t)tile_cols * CW * H * 4);
  daw_lane_paint(paint, whole);
  int bad = 0;

  for (int j = 0; j * tile_cols * CW < W; j++) {
    DAW_LANE_PAINT tp = *paint;
    DAW_ARR_VIEW tv = VIEW;

    tv.left = VIEW.left + (int64_t)j * tile_cols * VIEW.zoom;
    tp.view = &tv;
    tp.w = tile_cols * CW;
    tp.lines = lines + j * tile_cols * CW;
    daw_lane_paint(&tp, tile);

    for (int y = 0; y < H; y++) {
      for (int x = 0; x < tp.w && j * tp.w + x < W; x++) {
        const uint8_t *bytes = at(whole, j * tp.w + x, y);
        const uint8_t *buf = tile + ((size_t)y * (size_t)tp.w + (size_t)x) * 4;

        for (int c = 0; c < 4; c++) {
          if (abs(bytes[c] - buf[c]) > tol) {
            bad++;
            break;
          }
        }
      }
    }
  }

  free(tile);
  free(whole);
  return bad;
}

static void test_tiles(void) {
  DAW_ARR_LANE lane;
  DAW_PROJECT *project = one_track(&lane);
  DAW_TRACK *track = project->tracks[0];

  /* clips across the strips' edges (pixels 100, 200, 300), one inside */
  daw_clip_add(track, 960 + 24 * 60, 24 * 80);
  daw_clip_add(track, 960 + 24 * 150, 24 * 160);
  daw_clip_add(track, 960 + 24 * 330, 24 * 20);
  uint8_t lines[W] = {0};

  for (int x = 0; x < W; x += 25) {
    lines[x] = x % 100 ? 1 : 2;
  }

  DAW_LANE_PAINT paint;
  paint_base(&paint, project, &lane, lines);
  paint.tint[0] = (DAW_LANE_TINT){960 + 24 * 90, 960 + 24 * 210, {9, 9, 9, 90}};
  int bad = tiles_differ(&paint, lines, 10, 0);
  DAW_TEST_ASSERT(bad == 0,
                  "clips, grid and a tint in strips of 10 columns: "
                  "the lane whole (%d pixels differ)",
                  bad);
  DAW_AUTO_POINT pts[4] = {{.tick = 960 + 24 * 40, .value = 0.1f},
                           {.tick = 960 + 24 * 130, .value = 0.9f},
                           {.tick = 960 + 24 * 199, .value = 0.3f},
                           {.tick = 960 + 24 * 380, .value = 0.6f}};
  DAW_ENVELOPE env = {.points = pts, .n_points = 4};

  paint.env = &env;
  paint.env_track = track;
  memcpy(paint.env_ink, (uint8_t[3]){1, 2, 3}, 3);
  /* the pen merges points in a line from where it starts: a step of
   * anti-aliasing apart here and there */
  bad = tiles_differ(&paint, lines, 10, 2);
  DAW_TEST_ASSERT(bad == 0,
                  "an automation line over them: the same, its "
                  "segments across the edges drawn (%d differ)",
                  bad);
  daw_project_free(project);
}

/* a lane a row high has no header: its clips' bottom px the edge, so the
 * lane under it parts from it; two rows: the body to the bottom */
static void test_row_edge(void) {
  DAW_ARR_LANE lane;
  DAW_PROJECT *project = one_track(&lane);
  daw_clip_add(project->tracks[0], 960, 3840); /* px 0 .. 160, no notes */
  uint8_t lines[W] = {0};
  DAW_LANE_PAINT paint;
  paint_base(&paint, project, &lane, lines);

  unsigned char *rgba = malloc((size_t)W * H * 4);
  daw_lane_paint(&paint, rgba);
  DAW_TEST_ASSERT(at(rgba, 50, H - 1)[0] == 50 && at(rgba, 50, H - 1)[2] == 0,
                  "two rows: the body down to the bottom");
  paint.h = paint.vis_h = CH;
  lane.h = 1;
  daw_lane_paint(&paint, rgba);
  const unsigned char *bytes = at(rgba, 50, CH - 1);
  const unsigned char *u = at(rgba, 50, CH - 2);

  DAW_TEST_ASSERT(bytes[0] == 0x10 && bytes[1] == 0x10 && bytes[2] == 0x14 &&
                      bytes[3] == 255,
                  "a row: the bottom px the edge (%d %d %d)", bytes[0],
                  bytes[1], bytes[2]);
  DAW_TEST_ASSERT(u[0] == 50 && at(rgba, 50, 0)[0] == 50,
                  "the body above it, from the top");
  DAW_TEST_ASSERT(at(rgba, 200, CH - 1)[3] == 0, "no clip there: clear");
  free(rgba);
  daw_project_free(project);
}

int main(void) {
  test_ticks_and_pixels();
  test_values_and_pixels();
  test_points_by_pixels();
  test_handles_by_pixels();
  test_spike_kept();
  test_key();
  test_grid_px();
  test_column();
  test_render_drawn();
  test_fades_drawn();
  test_fade_handles();
  test_clip_at();
  test_tiles();
  test_wave_scale();
  test_detail_zoom();
  test_detail_samples();
  test_detail_render();
  test_row_edge();

  return daw_test_summary();
}
