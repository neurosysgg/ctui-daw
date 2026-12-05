/* The Arrangement's lanes in pixels (ui/lanepaint.h): ticks and pixels back
 * and forth, an automation line that loses nothing narrower than a pixel,
 * points told apart by pixels, the waveform's colours by its bands. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"

#include "engine/automation.h"
#include "engine/model.h"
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
  DAW_ENVELOPE e = {.points = pts, .n_points = 2};
  const int y = daw_lane_value_y(0.5, H);
  /* 3 px apart, in one 10 px column */
  DAW_TEST_ASSERT(daw_lane_point_at(&e, &VIEW, CW, H, 40, y, 7) == 0,
                  "the point under the pointer");
  DAW_TEST_ASSERT(daw_lane_point_at(&e, &VIEW, CW, H, 43, y, 7) == 1,
                  "its neighbour 3 px on, the same column");
  DAW_TEST_ASSERT(daw_lane_point_at(&e, &VIEW, CW, H, 60, y, 7) == -1,
                  "nothing past the radius");
}

/* the handles: one on a wide segment, under the pointer; none on one too
 * narrow for it */
static void test_handles_by_pixels(void) {
  DAW_AUTO_POINT pts[3] = {{.tick = 960 + 24 * 40, .value = 0.0f},
                           {.tick = 960 + 24 * 80, .value = 1.0f},
                           {.tick = 960 + 24 * 90, .value = 0.0f}};
  DAW_ENVELOPE e = {.points = pts, .n_points = 3};
  int x = 0, y = 0;
  const int wide = daw_lane_handle_px(&e, 0, &VIEW, CW, H, &x, &y);
  DAW_TEST_ASSERT(wide && x == 60 && y == daw_lane_value_y(0.5, H),
                  "a 40 px rise's handle halfway, on its line (%d, %d)", x, y);
  DAW_TEST_ASSERT(!daw_lane_handle_px(&e, 1, &VIEW, CW, H, &x, &y) &&
                      !daw_lane_handle_px(&e, 2, &VIEW, CW, H, &x, &y),
                  "none on a 10 px segment, none after the last point");
  DAW_TEST_ASSERT(daw_lane_handle_at(&e, &VIEW, CW, H, 62,
                                     daw_lane_value_y(0.5, H) + 2, 7) == 0 &&
                      daw_lane_handle_at(&e, &VIEW, CW, H, 85,
                                         daw_lane_value_y(0.5, H), 7) == -1,
                  "grabbed near it; nothing where it isn't");
}

static DAW_PROJECT *one_track(DAW_ARR_LANE *L) {
  DAW_PROJECT *p = daw_project_new(48000);
  daw_track_add(p, "t", DAW_TRACK_AUDIO, -1);
  *L = (DAW_ARR_LANE){.track = 0, .take = -1, .h = 2};
  return p;
}

static void paint_base(DAW_LANE_PAINT *lp, DAW_PROJECT *p,
                       const DAW_ARR_LANE *L, const uint8_t *lines) {
  *lp = (DAW_LANE_PAINT){.p = p,
                         .view = &VIEW,
                         .lane = L,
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
  DAW_ARR_LANE L;
  DAW_PROJECT *p = one_track(&L);
  /* up and down inside a single pixel (a pixel is 24 ticks) */
  const int64_t t = 960 + 24 * 100;
  DAW_AUTO_POINT pts[4] = {{.tick = t + 2, .value = 0.0f},
                           {.tick = t + 3, .value = 1.0f},
                           {.tick = t + 4, .value = 1.0f},
                           {.tick = t + 5, .value = 0.0f}};
  DAW_ENVELOPE e = {.points = pts, .n_points = 4};
  uint8_t lines[W] = {0};
  DAW_LANE_PAINT lp;
  paint_base(&lp, p, &L, lines);
  lp.env = &e;
  lp.env_track = p->tracks[0];
  memcpy(lp.env_ink, (uint8_t[3]){1, 2, 3}, 3);
  unsigned char *rgba = malloc((size_t)W * H * 4);
  daw_lane_paint(&lp, rgba);
  int top = 0;
  for (int x = 96; x <= 104; x++) {
    top |= at(rgba, x, 0)[0] == 1;
  }
  DAW_TEST_ASSERT(top, "a spike under a pixel wide reaches the lane's top");
  DAW_TEST_ASSERT(at(rgba, 300, H - 1)[3] == 255 &&
                      at(rgba, 300, H - 1)[0] == 1,
                  "the line after it, on the bottom");
  free(rgba);
  daw_project_free(p);
}

static void test_key(void) {
  DAW_ARR_LANE L;
  DAW_PROJECT *p = one_track(&L);
  uint8_t lines[W] = {0};
  DAW_AUTO_POINT pts[1] = {{.tick = 2000, .value = 0.5f}};
  DAW_ENVELOPE e = {.points = pts, .n_points = 1};
  DAW_LANE_PAINT lp;
  paint_base(&lp, p, &L, lines);
  lp.env = &e;
  lp.env_track = p->tracks[0];
  const uint64_t k = daw_lane_key(&lp, 1);
  DAW_TEST_ASSERT(daw_lane_key(&lp, 1) == k, "the same lane, the same key");
  pts[0].value = 0.51f;
  DAW_TEST_ASSERT(daw_lane_key(&lp, 1) != k, "a point moved: another");
  pts[0].value = 0.5f;
  lp.tint[0] = (DAW_LANE_TINT){0, 100, {1, 1, 1, 1}};
  DAW_TEST_ASSERT(daw_lane_key(&lp, 1) != k, "a tint: another");
  daw_project_free(p);
}

static void test_grid_px(void) {
  DAW_ARR_LANE L;
  DAW_PROJECT *p = one_track(&L);
  uint8_t cols[40] = {0}, out[W];
  cols[10] = 1;
  const DAW_ARR_GRID g = {.ticks = 247, .bars = 0};
  daw_lane_grid_px(p, &VIEW, g, cols, 40, CW, W, out);
  int n = 0;
  for (int x = 0; x < W; x++) {
    n += out[x] != 0;
  }
  DAW_TEST_ASSERT(n == 1, "one line for a column's one");
  daw_project_free(p);
}

static void test_column(void) {
  DAW_PEAKS pk = {0};
  float v[2 * 4] = {-0.5f, 0.5f, -0.25f, 0.25f, -1.0f, 0.0f, 0.0f, 0.25f};
  float en[3 * 4] = {0};
  en[0] = 64.0f; /* all lows */
  en[5] = 64.0f; /* all highs */
  pk.v[0] = v;
  pk.e[0] = en;
  pk.n[0] = 4;
  DAW_SAMPLE smp = {.peaks = &pk, .total = 256};
  DAW_LANE_COLUMN c;
  DAW_TEST_ASSERT(daw_lane_column(&smp, 0, 64, &c), "a column of a bin");
  DAW_TEST_ASSERT(fabsf(c.rms - 1.0f) < 1e-6f && c.band[0] == 1.0f,
                  "its RMS, all of it low");
  uint8_t o[3], in[3];
  daw_lane_column_rgb(&c, o, in);
  DAW_TEST_ASSERT(o[2] == 255 && o[0] == 80, "lows are blue");
  DAW_TEST_ASSERT(in[2] == 255 && in[0] > o[0], "the core brighter");
  DAW_TEST_ASSERT(daw_lane_column(&smp, 64, 128, &c), "the next");
  daw_lane_column_rgb(&c, o, in);
  DAW_TEST_ASSERT(o[0] == 255 && o[2] == 80, "highs are red");
  DAW_TEST_ASSERT(daw_lane_column(&smp, 0, 128, &c), "both bins");
  DAW_TEST_ASSERT(c.band[0] == 0.5f && c.band[2] == 0.5f && c.lo == -0.5f,
                  "their shares, their extent");
  DAW_TEST_ASSERT(!daw_lane_column(&smp, 256, 300, &c), "none past the end");
}

static void test_detail_zoom(void) {
  double from = 0.0, fpp = 0.0;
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
  DAW_PROJECT *p = daw_project_new(48000);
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
  DAW_PEAKS pk = {0};
  pk.v[0] = bin;
  pk.e[0] = en;
  pk.n[0] = N / DAW_PEAK_BASE;
  DAW_SAMPLE smp = {.peaks = &pk, .total = N};
  DAW_CLIP c = {.start = 0, .length = 1 << 20, .sample = &smp};
  DAW_DETAIL_PAINT lp = {.p = p,
                         .c = &c,
                         .w = PW,
                         .h = PH,
                         .from = 3200.0 - PW * 0.05,
                         .fpp = 0.1,
                         .n = N,
                         .picked = -1,
                         .bg = {1, 2, 3}};
  int64_t base = -1, count = 0;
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
  daw_project_free(p);
}

static void test_clip_at(void) {
  DAW_ARR_LANE L;
  DAW_PROJECT *p = one_track(&L);
  DAW_TRACK *t = p->tracks[0];
  /* at 24 ticks a pixel from tick 960: pixels 100-200, 200-300, a sliver */
  DAW_CLIP *a = daw_clip_add(t, 960 + 2400, 2400);
  DAW_CLIP *b = daw_clip_add(t, 960 + 4800, 2400);
  DAW_CLIP *c = daw_clip_add(t, 960 + 12000, 48);
  int k = 0;
  DAW_TEST_ASSERT(daw_lane_clip_at(t, &VIEW, CW, 99, &k) == -1, "before it");
  DAW_TEST_ASSERT(t->clips[daw_lane_clip_at(t, &VIEW, CW, 100, &k)] == a &&
                      k == DAW_ARR_HIT_CLIP_START,
                  "its first pixel: its start");
  DAW_TEST_ASSERT(t->clips[daw_lane_clip_at(t, &VIEW, CW, 105, &k)] == a &&
                      k == DAW_ARR_HIT_CLIP_START,
                  "a few pixels in, still");
  DAW_TEST_ASSERT(daw_lane_clip_at(t, &VIEW, CW, 106, &k) >= 0 &&
                      k == DAW_ARR_HIT_CLIP,
                  "past them: the clip");
  DAW_TEST_ASSERT(t->clips[daw_lane_clip_at(t, &VIEW, CW, 199, &k)] == a &&
                      k == DAW_ARR_HIT_CLIP_END,
                  "its last pixel: its end");
  DAW_TEST_ASSERT(t->clips[daw_lane_clip_at(t, &VIEW, CW, 200, &k)] == b &&
                      k == DAW_ARR_HIT_CLIP_START,
                  "the next pixel the next clip's, a cell not spanning both");
  DAW_TEST_ASSERT(t->clips[daw_lane_clip_at(t, &VIEW, CW, 500, &k)] == c &&
                      k == DAW_ARR_HIT_CLIP,
                  "a two-pixel clip: still moved, not trimmed");
  daw_project_free(p);
}

static void test_wave_scale(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TEST_ASSERT(daw_lane_wave_scale(p, 0.5f) == 0.5f, "linear by default");
  p->wave_zoom = 4.0f;
  DAW_TEST_ASSERT(daw_lane_wave_scale(p, 0.125f) == 0.5f &&
                      daw_lane_wave_scale(p, -0.5f) == -1.0f,
                  "zoomed, and clipped at the lane");
  p->wave_zoom = 0.0f;
  p->wave_log = 1;
  DAW_TEST_ASSERT(fabsf(daw_lane_wave_scale(p, 1.0f) - 1.0f) < 1e-6f &&
                      fabsf(daw_lane_wave_scale(p, 0.1f) - 2.0f / 3.0f) <
                          1e-3f &&
                      fabsf(daw_lane_wave_scale(p, -0.0316228f) + 0.5f) < 1e-3f,
                  "by dB: -20 two thirds up, -30 halfway down");
  DAW_TEST_ASSERT(daw_lane_wave_scale(p, 1e-5f) == 0.0f, "under -60 nothing");
  daw_project_free(p);
}

/* a lane in tiles (screen/lane_view.c's): a strip painted from a view whose
 * left is its first column is that strip of the lane painted whole -- the
 * clips, the grid, a tint and the automation line across the strips' edges */
static int tiles_differ(DAW_LANE_PAINT *lp, const uint8_t *lines, int tc,
                        int tol) {
  unsigned char *whole = malloc((size_t)W * H * 4);
  unsigned char *tile = malloc((size_t)tc * CW * H * 4);
  daw_lane_paint(lp, whole);
  int bad = 0;
  for (int j = 0; j * tc * CW < W; j++) {
    DAW_LANE_PAINT tp = *lp;
    DAW_ARR_VIEW tv = VIEW;
    tv.left = VIEW.left + (int64_t)j * tc * VIEW.zoom;
    tp.view = &tv;
    tp.w = tc * CW;
    tp.lines = lines + j * tc * CW;
    daw_lane_paint(&tp, tile);
    for (int y = 0; y < H; y++) {
      for (int x = 0; x < tp.w && j * tp.w + x < W; x++) {
        const uint8_t *a = at(whole, j * tp.w + x, y);
        const uint8_t *b = tile + ((size_t)y * (size_t)tp.w + (size_t)x) * 4;
        for (int c = 0; c < 4; c++) {
          if (abs(a[c] - b[c]) > tol) {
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
  DAW_ARR_LANE L;
  DAW_PROJECT *p = one_track(&L);
  DAW_TRACK *t = p->tracks[0];
  /* clips across the strips' edges (pixels 100, 200, 300), one inside */
  daw_clip_add(t, 960 + 24 * 60, 24 * 80);
  daw_clip_add(t, 960 + 24 * 150, 24 * 160);
  daw_clip_add(t, 960 + 24 * 330, 24 * 20);
  uint8_t lines[W] = {0};
  for (int x = 0; x < W; x += 25) {
    lines[x] = x % 100 ? 1 : 2;
  }
  DAW_LANE_PAINT lp;
  paint_base(&lp, p, &L, lines);
  lp.tint[0] = (DAW_LANE_TINT){960 + 24 * 90, 960 + 24 * 210, {9, 9, 9, 90}};
  int bad = tiles_differ(&lp, lines, 10, 0);
  DAW_TEST_ASSERT(bad == 0,
                  "clips, grid and a tint in strips of 10 columns: "
                  "the lane whole (%d pixels differ)",
                  bad);
  DAW_AUTO_POINT pts[4] = {{.tick = 960 + 24 * 40, .value = 0.1f},
                           {.tick = 960 + 24 * 130, .value = 0.9f},
                           {.tick = 960 + 24 * 199, .value = 0.3f},
                           {.tick = 960 + 24 * 380, .value = 0.6f}};
  DAW_ENVELOPE e = {.points = pts, .n_points = 4};
  lp.env = &e;
  lp.env_track = t;
  memcpy(lp.env_ink, (uint8_t[3]){1, 2, 3}, 3);
  /* the pen merges points in a line from where it starts: a step of
   * anti-aliasing apart here and there */
  bad = tiles_differ(&lp, lines, 10, 2);
  DAW_TEST_ASSERT(bad == 0,
                  "an automation line over them: the same, its "
                  "segments across the edges drawn (%d differ)",
                  bad);
  daw_project_free(p);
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
  test_clip_at();
  test_tiles();
  test_wave_scale();
  test_detail_zoom();
  test_detail_samples();
  return daw_test_summary();
}
