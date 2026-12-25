#include "lanepaint.h"

#include "palette.h"

#include "engine/clips.h"
#include "engine/hash.h"
#include "envelope.h"
#include "pen.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* the part of the lane being painted */
typedef struct {
  unsigned char *rgba;
  int w, y0, h;
} TARGET;

static inline void put(const TARGET *target, int x, int y,
                       const uint8_t color[3]) {
  y -= target->y0;
  if (x < 0 || x >= target->w || y < 0 || y >= target->h) {
    return;
  }

  unsigned char *q =
      target->rgba + ((size_t)y * (size_t)target->w + (size_t)x) * 4;
  q[0] = color[0];
  q[1] = color[1];
  q[2] = color[2];
  q[3] = 255;
}

/* `color` over the pixel at color[3] of 255 */
static inline void blend(const TARGET *target, int x, int y,
                         const uint8_t color[4]) {
  y -= target->y0;
  if (x < 0 || x >= target->w || y < 0 || y >= target->h) {
    return;
  }

  unsigned char *q =
      target->rgba + ((size_t)y * (size_t)target->w + (size_t)x) * 4;
  const unsigned a = color[3];
  const unsigned ia = 255 - a;
  const unsigned da = q[3];
  const unsigned oa = a + da * ia / 255;

  if (!oa) {
    return;
  }

  for (int i = 0; i < 3; i++) {
    q[i] = (unsigned char)((color[i] * a + q[i] * da * ia / 255) / oa);
  }

  q[3] = (unsigned char)oa;
}

static void rect(const TARGET *target, int x0, int x1, int y0, int y1,
                 const uint8_t color[3]) {
  x0 = x0 < 0 ? 0 : x0;
  x1 = x1 > target->w ? target->w : x1;

  for (int y = y0; y < y1; y++) {
    for (int x = x0; x < x1; x++) {
      put(target, x, y, color);
    }
  }
}

int daw_lane_value_y(double value, int h) {
  const int y = (int)lround((1.0 - value) * (h - 1));
  return y < 0 ? 0 : (y >= h ? h - 1 : y);
}

double daw_lane_y_value(int y, int h) {
  const double value = h > 1 ? 1.0 - (double)y / (h - 1) : 0.5;
  return value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
}

int daw_lane_point_at(const DAW_ENVELOPE *env, const DAW_ARR_VIEW *view,
                      int cell_w, int h, int x, int y, int radius) {
  int best = -1;
  int64_t best_d = (int64_t)radius * radius + 1;

  for (size_t i = 0; i < env->n_points; i++) {
    const int64_t dx = daw_lane_tick_px(view, cell_w, env->points[i].tick) - x;
    const int64_t dy = daw_lane_value_y(env->points[i].value, h) - y;
    const int64_t dist = dx * dx + dy * dy;

    if (dist < best_d) {
      best_d = dist;
      best = (int)i;
    }
  }

  return best;
}

int daw_lane_handle_px(const DAW_ENVELOPE *env, size_t at,
                       const DAW_ARR_VIEW *view, int cell_w, int h, int *x,
                       int *y) {
  double along;
  double value;

  if (!daw_ui_env_handle(env, at, &along, &value)) {
    return 0;
  }

  const int x0 = daw_lane_tick_px(view, cell_w, env->points[at].tick);
  const int x1 = daw_lane_tick_px(view, cell_w, env->points[at + 1].tick);

  if (x1 - x0 < DAW_LANE_HANDLE_PX) {
    return 0;
  }

  const int64_t len = env->points[at + 1].tick - env->points[at].tick;
  *x = daw_lane_tick_px(view, cell_w,
                        env->points[at].tick +
                            (int64_t)llround((double)len * along));
  *y = daw_lane_value_y(value, h);

  return 1;
}

int daw_lane_handle_at(const DAW_ENVELOPE *env, const DAW_ARR_VIEW *view,
                       int cell_w, int h, int x, int y, int radius) {
  int best = -1;
  int64_t best_d = (int64_t)radius * radius + 1;

  for (size_t i = 0; i + 1 < env->n_points; i++) {
    int hx;
    int hy;

    if (!daw_lane_handle_px(env, i, view, cell_w, h, &hx, &hy)) {
      continue;
    }

    const int64_t dx = hx - x;
    const int64_t dy = hy - y;
    const int64_t dist = dx * dx + dy * dy;

    if (dist < best_d) {
      best_d = dist;
      best = (int)i;
    }
  }

  return best;
}

#define CLIP_EDGE_PX 6

int daw_lane_clip_at(const DAW_TRACK *track, const DAW_ARR_VIEW *view,
                     int cell_w, int x, int *kind) {
  int best = -1;
  for (size_t i = 0; i < track->n_clips; i++) {
    const DAW_CLIP *clip = track->clips[i];
    const int x0 = daw_lane_tick_px(view, cell_w, clip->start);
    int x1 = daw_lane_tick_px(view, cell_w, daw_clip_end(clip));

    x1 = x1 <= x0 ? x0 + 1 : x1;
    if (x < x0 || x >= x1 ||
        (best >= 0 && clip->start < track->clips[best]->start)) {
      continue;
    }

    const int w = x1 - x0;
    const int edge =
        w >= 3 * CLIP_EDGE_PX ? CLIP_EDGE_PX : (w >= 4 ? w / 3 : 0);

    best = (int)i;
    *kind = x < x0 + edge    ? DAW_ARR_HIT_CLIP_START
            : x >= x1 - edge ? DAW_ARR_HIT_CLIP_END
                             : DAW_ARR_HIT_CLIP;
  }

  return best;
}

/* the clip's frames on the timeline: its first, how many sound (to its
 * end or its sample's, where the engine's fade out ends: clips.c) */
static int64_t clip_n(const DAW_PROJECT *project, const DAW_CLIP *clip,
                      int64_t *cf) {
  const DAW_TEMPO_MAP *tempo_map = &project->tempo;
  *cf = daw_tempo_map_frame(tempo_map, clip->start);
  const int64_t count =
      daw_tempo_map_frame(tempo_map, daw_clip_end(clip)) - *cf;
  const int64_t left = daw_clip_sample_end(clip, tempo_map);

  return left != INT64_MAX && left - *cf < count ? left - *cf : count;
}

/* the fade's line's y at u (0 silent .. 1) across the body */
static double fade_y(float gain, int head, int h) {
  const int y0 = head + 1;
  const int y1 = h - 1;
  return (double)y0 + (1.0f - gain) * (float)(y1 - y0 - 1);
}

#define FADE_SQ 3    /* the square's half side */
#define FADE_REACH 6 /* px a press finds a handle within */

int daw_lane_fade(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                  int cell_w, const DAW_CLIP *clip, int idx, int head, int h,
                  DAW_LANE_FADE *lane_fade) {
  const DAW_TEMPO_MAP *tempo_map = &project->tempo;
  int64_t clip_frame;
  const int64_t count = clip_n(project, clip, &clip_frame);
  const int x0 = daw_lane_tick_px(view, cell_w, clip->start);
  const int x1 = daw_lane_tick_px(view, cell_w, daw_clip_end(clip)) - 1;

  if (count <= 0 || x1 - x0 < 4 * (FADE_SQ + CLIP_EDGE_PX) || h - head < 12) {
    return 0;
  }

  int64_t len = idx ? clip->fade_out : clip->fade_in;
  len = len > count ? count : (len < 0 ? 0 : len);
  const int64_t end =
      idx ? count - len : len; /* where it ends, from the start */
  int x = daw_lane_tick_px(view, cell_w,
                           daw_tempo_map_tick(tempo_map, clip_frame + end));
  /* clear of the edges' trims */
  const int lo = x0 + CLIP_EDGE_PX + FADE_SQ;
  const int hi = x1 - CLIP_EDGE_PX - FADE_SQ;

  lane_fade->len_x = x < lo ? lo : (x > hi ? hi : x);
  lane_fade->len_y = head + 1 + FADE_SQ;
  const int64_t a = idx ? count - len : 0;
  const int xa = daw_lane_tick_px(
      view, cell_w, daw_tempo_map_tick(tempo_map, clip_frame + a));
  const int xb = daw_lane_tick_px(
      view, cell_w, daw_tempo_map_tick(tempo_map, clip_frame + a + len));

  lane_fade->has_curve = len > 0 && xb - xa >= DAW_LANE_FADE_PX;
  lane_fade->curve_x = daw_lane_tick_px(
      view, cell_w, daw_tempo_map_tick(tempo_map, clip_frame + a + len / 2));
  const float kk = daw_clip_fade_k(idx ? clip->curve_out : clip->curve_in);

  lane_fade->curve_y = (int)lround(fade_y(daw_clip_fade(0.5f, kk), head, h));
  return 1;
}

int daw_lane_fade_at(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                     int cell_w, const DAW_CLIP *clip, int head, int h, int x,
                     int y) {
  int best = -1;
  int bd = FADE_REACH * FADE_REACH + 1;

  for (int k = 0; k < 2; k++) {
    DAW_LANE_FADE lane_fade;
    if (!daw_lane_fade(project, view, cell_w, clip, k, head, h, &lane_fade)) {
      continue;
    }

    const int dx = x - lane_fade.len_x;
    const int dy = y - lane_fade.len_y;

    if (abs(dx) <= FADE_REACH && abs(dy) <= FADE_REACH &&
        dx * dx + dy * dy < bd) {
      bd = dx * dx + dy * dy;
      best = k ? DAW_LANE_FADE_OUT : DAW_LANE_FADE_IN;
    }

    const int ex = x - lane_fade.curve_x;
    const int ey = y - lane_fade.curve_y;

    if (lane_fade.has_curve && ex * ex + ey * ey < bd) {
      bd = ex * ex + ey * ey;
      best = k ? DAW_LANE_CURVE_OUT : DAW_LANE_CURVE_IN;
    }
  }

  return best;
}

int64_t daw_lane_clip_frame_px(const DAW_PROJECT *project,
                               const DAW_ARR_VIEW *view, int cell_w,
                               const DAW_CLIP *clip, int x) {
  int64_t clip_frame;
  const int64_t count = clip_n(project, clip, &clip_frame);
  const int64_t frame =
      daw_tempo_map_frame(&project->tempo, daw_lane_px_tick(view, cell_w, x)) -
      clip_frame;

  return frame < 0 ? 0 : (frame > count ? count : frame);
}

static int peak_level(const DAW_PEAKS *peaks, int64_t frames) {
  int count = 0;
  while (count + 1 < DAW_PEAK_LEVELS &&
         ((int64_t)DAW_PEAK_BASE << (DAW_PEAK_STEP * (count + 1))) <= frames &&
         peaks->n[count + 1]) {
    count++;
  }

  return count;
}

int daw_lane_peak_range(const DAW_SAMPLE *sample, int64_t f0, int64_t frame1,
                        float *lo, float *hi) {
  const DAW_PEAKS *peaks = sample->peaks;
  if (!peaks || f0 < 0 || (uint64_t)f0 >= sample->total || frame1 <= f0) {
    return 0;
  }

  const int level = peak_level(peaks, frame1 - f0);
  const int64_t bin = (int64_t)DAW_PEAK_BASE << (DAW_PEAK_STEP * level);
  const int64_t last = (int64_t)peaks->n[level] - 1;
  int64_t b1 = (frame1 - 1) / bin;

  b1 = b1 > last ? last : b1;
  *lo = 1.0f;
  *hi = -1.0f;

  for (int64_t b = f0 / bin; b <= b1; b++) {
    *lo = peaks->v[level][2 * b] < *lo ? peaks->v[level][2 * b] : *lo;
    *hi = peaks->v[level][2 * b + 1] > *hi ? peaks->v[level][2 * b + 1] : *hi;
  }

  return *hi >= *lo;
}

int daw_lane_column(const DAW_SAMPLE *sample, int64_t f0, int64_t frame1,
                    DAW_LANE_COLUMN *out) {
  const DAW_PEAKS *peaks = sample->peaks;
  if (!peaks || f0 < 0 || (uint64_t)f0 >= sample->total || frame1 <= f0) {
    return 0;
  }

  const int level = peak_level(peaks, frame1 - f0);
  const int64_t bin = (int64_t)DAW_PEAK_BASE << (DAW_PEAK_STEP * level);
  const int64_t last = (int64_t)peaks->n[level] - 1;
  int64_t b1 = (frame1 - 1) / bin;
  b1 = b1 > last ? last : b1;
  float lo = 1.0f;
  float hi = -1.0f;
  double env[DAW_PEAK_BANDS] = {0};
  int64_t bins = 0;

  for (int64_t b = f0 / bin; b <= b1; b++, bins++) {
    lo = peaks->v[level][2 * b] < lo ? peaks->v[level][2 * b] : lo;
    hi = peaks->v[level][2 * b + 1] > hi ? peaks->v[level][2 * b + 1] : hi;

    for (int i = 0; i < DAW_PEAK_BANDS; i++) {
      env[i] += peaks->e[level][DAW_PEAK_BANDS * b + i];
    }
  }

  if (hi < lo || !bins) {
    return 0;
  }

  const double sum = env[0] + env[1] + env[2];
  out->lo = lo;
  out->hi = hi;
  out->rms = (float)sqrt(sum / (double)(bins * bin));

  for (int i = 0; i < DAW_PEAK_BANDS; i++) {
    out->band[i] = sum > 0.0 ? (float)(env[i] / sum) : 0.0f;
  }

  return 1;
}

/* the file's frames under `clip`'s [f0, `frame1`) */
static void clip_span(const DAW_CLIP *clip, int64_t *f0, int64_t *frame1) {
  if (clip->fx & DAW_CLIP_REVERSE) {
    const int64_t total = (int64_t)clip->sample->total;
    const int64_t a = total - *frame1;
    const int64_t b = total - *f0;

    *f0 = a < 0 ? 0 : a;
    *frame1 = b;
  }
}

static void clip_sign(const DAW_CLIP *clip, float *lo, float *hi) {
  if (clip->fx & DAW_CLIP_INVERT) {
    const float l = *lo;
    *lo = -*hi;
    *hi = -l;
  }
}

int daw_lane_clip_range(const DAW_CLIP *clip, int64_t f0, int64_t frame1,
                        float *lo, float *hi) {
  clip_span(clip, &f0, &frame1);
  if (!daw_lane_peak_range(clip->sample, f0, frame1, lo, hi)) {
    return 0;
  }

  clip_sign(clip, lo, hi);
  return 1;
}

int daw_lane_clip_column(const DAW_CLIP *clip, int64_t f0, int64_t frame1,
                         DAW_LANE_COLUMN *out) {
  clip_span(clip, &f0, &frame1);
  if (!daw_lane_column(clip->sample, f0, frame1, out)) {
    return 0;
  }

  clip_sign(clip, &out->lo, &out->hi);
  return 1;
}

const DAW_SAMPLE *daw_lane_clip_render(const DAW_CLIP *clip) {
  return clip->render && clip->render->peaks ? clip->render : NULL;
}

int daw_lane_render_range(const DAW_CLIP *clip, int64_t f0, int64_t frame1,
                          float *lo, float *hi) {
  const DAW_SAMPLE *sample = daw_lane_clip_render(clip);
  if (!sample || !daw_lane_peak_range(sample, f0, frame1, lo, hi)) {
    return 0;
  }

  clip_sign(clip, lo, hi);
  return 1;
}

int daw_lane_render_column(const DAW_CLIP *clip, int64_t f0, int64_t frame1,
                           DAW_LANE_COLUMN *out) {
  const DAW_SAMPLE *sample = daw_lane_clip_render(clip);
  if (!sample || !daw_lane_column(sample, f0, frame1, out)) {
    return 0;
  }

  clip_sign(clip, &out->lo, &out->hi);
  return 1;
}

/* the frames under ticks [t0, t1) of `clip`: its render's (the clip's own
 * frames from its start) when it's drawn from one, else its sample's along
 * its map; 1 the render */
static int clip_frames(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                       int64_t t0, int64_t t1, int64_t *f0, int64_t *frame1) {
  const int is_rendered = daw_lane_clip_render(clip) != NULL;
  if (is_rendered) {
    const int64_t frame = daw_tempo_map_frame(tempo_map, clip->start);
    *f0 = daw_tempo_map_frame(tempo_map, t0) - frame;
    *frame1 = daw_tempo_map_frame(tempo_map, t1) - frame;
  }

  else {
    *f0 = daw_clip_offset_at(clip, tempo_map, t0);
    *frame1 = daw_clip_offset_at(clip, tempo_map, t1);
  }

  *frame1 = *frame1 <= *f0 ? *f0 + 1 : *frame1;
  return is_rendered;
}

int daw_lane_clip_range_at(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                           int64_t t0, int64_t t1, float *lo, float *hi) {
  int64_t f0;
  int64_t frame1;
  return clip_frames(clip, tempo_map, t0, t1, &f0, &frame1)
             ? daw_lane_render_range(clip, f0, frame1, lo, hi)
             : daw_lane_clip_range(clip, f0, frame1, lo, hi);
}

int daw_lane_clip_column_at(const DAW_CLIP *clip,
                            const DAW_TEMPO_MAP *tempo_map, int64_t t0,
                            int64_t t1, DAW_LANE_COLUMN *out) {
  int64_t f0;
  int64_t frame1;
  return clip_frames(clip, tempo_map, t0, t1, &f0, &frame1)
             ? daw_lane_render_column(clip, f0, frame1, out)
             : daw_lane_clip_column(clip, f0, frame1, out);
}

void daw_lane_column_rgb(const DAW_LANE_COLUMN *lane_column, uint8_t outer[3],
                         uint8_t inner[3]) {
  for (int k = 0; k < 3; k++) {
    outer[k] = (uint8_t)(80.0f + 175.0f * sqrtf(lane_column->band[2 - k]));
    inner[k] = (uint8_t)((outer[k] + 255) / 2);
  }
}

#define LOG_FLOOR_DB 60.0f

float daw_lane_wave_scale(const DAW_PROJECT *project, float value) {
  const float wave_zoom = project->wave_zoom > 1.0f ? project->wave_zoom : 1.0f;
  float a = fabsf(value) * wave_zoom;

  if (project->wave_log) {
    a = a > 0.0f ? 1.0f + 20.0f * log10f(a) / LOG_FLOOR_DB : 0.0f;
    a = a < 0.0f ? 0.0f : a;
  }

  a = a > 1.0f ? 1.0f : a;
  return value < 0.0f ? -a : a;
}

float daw_lane_clip_gain(const DAW_CLIP *clip, int64_t frame, int64_t count) {
  float level = daw_clip_level(clip);
  if (frame < clip->fade_in) {
    level *= daw_clip_fade((float)frame / (float)clip->fade_in,
                           daw_clip_fade_k(clip->curve_in));
  }

  if (count - frame < clip->fade_out) {
    level *= daw_clip_fade((float)(count - frame) / (float)clip->fade_out,
                           daw_clip_fade_k(clip->curve_out));
  }

  return level;
}

void daw_lane_grid_px(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                      DAW_ARR_GRID grid, const uint8_t *lines_col, int cols,
                      int cell_w, int w, uint8_t *out) {
  const DAW_ARR_GRID bar = {daw_arr_bar_ticks(project, view->left), 1};
  memset(out, 0, (size_t)w);

  for (int c = 0; c < cols; c++) {
    if (!lines_col[c]) {
      continue;
    }

    const int64_t a = daw_arr_col_tick(view, c);
    const int64_t b = a + view->zoom;
    int64_t tick = daw_arr_snap(project, lines_col[c] == 2 ? bar : grid, a, 1);
    tick = tick >= b ? a : tick; /* a ruler's own line */
    const int x = daw_lane_tick_px(view, cell_w, tick);

    if (x >= 0 && x < w && out[x] < lines_col[c]) {
      out[x] = lines_col[c];
    }
  }
}

uint64_t daw_lane_hash(uint64_t hash, const void *data, size_t len) {
  return daw_fnv(hash, data, len);
}

#define HASH(h, x) ((h) = daw_lane_hash((h), &(x), sizeof(x)))

static uint64_t hash_ptr(uint64_t hash, const void *q) {
  const uintptr_t uintptr = (uintptr_t)q;
  return daw_lane_hash(hash, &uintptr, sizeof uintptr);
}

static uint64_t hash_clip(uint64_t hash, const DAW_CLIP *clip) {
  HASH(hash, clip->start);
  HASH(hash, clip->length);
  HASH(hash, clip->offset);
  HASH(hash, clip->gain);
  HASH(hash, clip->fade_in);
  HASH(hash, clip->fade_out);
  HASH(hash, clip->curve_in);
  HASH(hash, clip->curve_out);
  HASH(hash, clip->muted);
  HASH(hash, clip->color);
  HASH(hash, clip->warp);
  HASH(hash, clip->fx);
  HASH(hash, clip->bpm_milli);
  HASH(hash, clip->tonal);
  HASH(hash, clip->transpose);
  HASH(hash, clip->formants);
  hash = hash_ptr(hash, clip->render);

  if (clip->render) {
    /* drawn once it has its waveform */
    hash = hash_ptr(hash, clip->render->peaks);
  }

  hash = hash_ptr(hash, clip->sample);
  HASH(hash, clip->n_notes);

  if (clip->sample) {
    hash = hash_ptr(hash, clip->sample->peaks);
    HASH(hash, clip->sample->total);
  }

  hash = daw_lane_hash(hash, clip->markers,
                       clip->n_markers * sizeof *clip->markers);
  for (size_t i = 0; i < clip->n_notes; i++) {
    HASH(hash, clip->notes[i].start);
    HASH(hash, clip->notes[i].length);
    HASH(hash, clip->notes[i].pitch);
  }

  return hash;
}

uint64_t daw_lane_key(const DAW_LANE_PAINT *paint, uint64_t hash) {
  const DAW_ARR_LANE *lane = paint->lane;
  const DAW_TRACK *track = daw_arr_lane_track(paint->p, lane);

  HASH(hash, paint->w);
  HASH(hash, paint->h);
  HASH(hash, paint->y0);
  HASH(hash, paint->vis_h);
  HASH(hash, lane->take);
  HASH(hash, lane->slim);
  HASH(hash, lane->depth);
  HASH(hash, paint->ink);
  HASH(hash, paint->ink_sel);
  HASH(hash, paint->ink_muted);
  HASH(hash, paint->tint);
  HASH(hash, paint->fade_held);

  if (track) {
    HASH(hash, track->kind);
    HASH(hash, track->n_clips);

    for (size_t i = 0; i < track->n_clips; i++) {
      hash = hash_clip(hash, track->clips[i]);
      const uint8_t lit = track->clips[i] == paint->selected;

      HASH(hash, lit);
    }

    if (track->kind == DAW_TRACK_GROUP) {
      const int end = daw_arr_subtree_end(paint->p, lane->track);
      for (int k = lane->track + 1; k <= end; k++) {
        const DAW_TRACK *in_track = paint->p->tracks[k];
        for (size_t i = 0; i < in_track->n_clips; i++) {
          HASH(hash, in_track->clips[i]->start);
          HASH(hash, in_track->clips[i]->length);
          HASH(hash, in_track->clips[i]->muted);
        }
      }
    }

    if (lane->take >= 0) {
      /* what the track plays dims the take */
      const DAW_TRACK *owner = paint->p->tracks[lane->track];
      for (size_t i = 0; i < owner->n_clips; i++) {
        HASH(hash, owner->clips[i]->start);
        HASH(hash, owner->clips[i]->length);
      }
    }
  }

  if (paint->env) {
    const DAW_ENVELOPE *env = paint->env;
    hash = hash_ptr(hash, env);
    HASH(hash, env->off);
    HASH(hash, paint->env_ink);
    hash =
        daw_lane_hash(hash, env->points, env->n_points * sizeof *env->points);
  }

  return hash;
}

/* --- the parts ------------------------------------------------------------ */

static void grid(const DAW_LANE_PAINT *paint, const TARGET *target) {
  for (int x = 0; x < paint->w; x++) {
    const uint8_t *color = paint->lines[x] == 2   ? paint->line_bar
                           : paint->lines[x] == 1 ? paint->line_fine
                                                  : NULL;
    if (color) {
      for (int y = target->y0; y < target->y0 + target->h; y++) {
        blend(target, x, y, color);
      }
    }
  }
}

/* `clip`'s notes in [y0, y1): a pitch a row, spread over them */
static void notes(const DAW_LANE_PAINT *paint, const TARGET *target,
                  const DAW_CLIP *clip, int y0, int y1, const uint8_t ink[3]) {
  int lo = 0;
  int hi = 0;

  if (!daw_arr_pitches(clip, &lo, &hi) || y1 <= y0) {
    return;
  }

  const DAW_ARR_VIEW *view = paint->view;
  const int span = hi - lo + 1;
  const int room = y1 - y0;
  int new_h = room / span;
  new_h = new_h < 1 ? 1 : (new_h > 6 ? 6 : new_h);
  const int used = new_h * span < room ? new_h * span : room;
  const int top = y0 + (room - used) / 2;

  for (size_t i = 0; i < clip->n_notes; i++) {
    const DAW_NOTE *note = &clip->notes[i];
    if (note->start < 0 || note->start >= clip->length) {
      continue;
    }

    const int y =
        top + (hi - note->pitch) * (used - new_h) / (span > 1 ? span - 1 : 1);
    const int64_t on = clip->start + note->start;
    const int64_t len = note->length < clip->length - note->start
                            ? note->length
                            : clip->length - note->start;
    const int x0 = daw_lane_tick_px(view, paint->cw, on);
    int x1 = daw_lane_tick_px(view, paint->cw, on + len);

    x1 = x1 <= x0 ? x0 + 1 : x1;
    rect(target, x0, x1 - (x1 - x0 > 2), y, y + new_h, ink);
  }
}

/* `clip`'s waveform in [y0, y1): each px the lowest and highest sample under it
 * (its render's once made), times its gain and fades, a bar through the
 * middle */
static void wave(const DAW_LANE_PAINT *paint, const TARGET *target,
                 const DAW_CLIP *clip, int y0, int y1, int dim) {
  const DAW_SAMPLE *sample = clip->sample;
  if (!sample->peaks || y1 <= y0) {
    return;
  }

  const DAW_ARR_VIEW *view = paint->view;
  const DAW_TEMPO_MAP *tempo_map = &paint->p->tempo;
  const int64_t end = daw_clip_end(clip);
  int64_t clip_frame;
  const int64_t count = clip_n(paint->p, clip, &clip_frame);
  int x0 = daw_lane_tick_px(view, paint->cw, clip->start);
  int x1 =
      daw_lane_tick_px(view, paint->cw, end) - 1; /* the clip's edge left */

  x0 = x0 < 0 ? 0 : x0;
  x1 = x1 > paint->w ? paint->w : x1;
  const float mid = (float)(y1 - y0 - 1) * 0.5f;

  for (int x = x0; x < x1; x++) {
    int64_t t0 = daw_lane_px_tick(view, paint->cw, x);
    int64_t t1 = daw_lane_px_tick(view, paint->cw, x + 1);

    t0 = t0 < clip->start ? clip->start : t0;
    t1 = t1 > end ? end : t1;

    if (t1 <= t0) {
      continue;
    }

    DAW_LANE_COLUMN col;
    if (!daw_lane_clip_column_at(clip, tempo_map, t0, t1, &col)) {
      continue;
    }

    const float gain = daw_lane_clip_gain(
        clip, daw_tempo_map_frame(tempo_map, t0) - clip_frame, count);
    const float lo = daw_lane_wave_scale(paint->p, col.lo * gain);
    const float hi = daw_lane_wave_scale(paint->p, col.hi * gain);
    const float rms = daw_lane_wave_scale(paint->p, col.rms * gain);
    uint8_t outer[3];
    uint8_t inner[3];

    daw_lane_column_rgb(&col, outer, inner);
    if (dim) {
      /* muted, or under an automation line */
      for (int i = 0; i < 3; i++) {
        outer[i] = (uint8_t)(outer[i] * 2 / 5);
        inner[i] = (uint8_t)(inner[i] * 2 / 5);
      }
    }

    const int a = (int)lroundf(mid - hi * mid);
    const int b = (int)lroundf(mid - lo * mid);
    /* the core only where it has a height: a quiet tail stays its colour */
    const int core = rms * mid >= 0.75f;
    const int ra = core ? (int)lroundf(mid - rms * mid) : 1;
    const int rb = core ? (int)lroundf(mid + rms * mid) : 0;

    for (int y = a; y <= b; y++) {
      put(target, x, y0 + y, y >= ra && y <= rb ? inner : outer);
    }
  }
}

/* `clip`'s fades over its body [y0, y1): each one's gain from the bottom
 * (silent) to the top, an anti-aliased line as the clip view's
 * (detailpaint.c); a fade under a few px (a cut's declick) left out */
static void fades(const DAW_LANE_PAINT *paint, const TARGET *target,
                  const DAW_CLIP *clip, int y0, int y1, const uint8_t ink[3]) {
  const DAW_ARR_VIEW *view = paint->view;
  const DAW_TEMPO_MAP *tempo_map = &paint->p->tempo;
  int64_t clip_frame;
  const int64_t count = clip_n(paint->p, clip, &clip_frame);

  if (y1 - y0 < 3 || count <= 0) {
    return;
  }

  for (int k = 0; k < 2; k++) {
    int64_t len = k ? clip->fade_out : clip->fade_in;
    len = len > count ? count : len;

    if (len <= 0) {
      continue;
    }

    const int64_t a = k ? count - len : 0;
    int xa = daw_lane_tick_px(view, paint->cw,
                              daw_tempo_map_tick(tempo_map, clip_frame + a));
    int xb = daw_lane_tick_px(
        view, paint->cw, daw_tempo_map_tick(tempo_map, clip_frame + a + len));

    if (xb - xa < 3 || xb < -1 || xa > paint->w) {
      continue;
    }

    xa = xa < -1 ? -1 : xa; /* a px past either edge, as automation's */
    xb = xb > paint->w ? paint->w : xb;
    const float kk = daw_clip_fade_k(k ? clip->curve_out : clip->curve_in);
    DAW_UI_PEN pen; /* (the target's rows from y0) */
    daw_ui_pen_begin(&pen, target->rgba, target->w, target->h, 1.25, ink);

    for (int x = xa; x <= xb; x++) {
      const int64_t frame =
          daw_tempo_map_frame(tempo_map, daw_lane_px_tick(view, paint->cw, x)) -
          clip_frame;
      float u = (float)(k ? count - frame : frame) / (float)len;
      u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
      const float gain = 1.0f - daw_clip_fade(u, kk);

      daw_ui_pen_to(&pen, x,
                    (double)y0 + gain * (float)(y1 - y0 - 1) - target->y0);
    }

    daw_ui_pen_lift(&pen);
  }
}

/* the selected clip's fade handles (daw_lane_fade): its length's square,
 * its curve's ring (hollow, as automation's), the one dragged lit */
static void fade_handles(const DAW_LANE_PAINT *paint, const TARGET *target,
                         const DAW_CLIP *clip, int head, const uint8_t ink[3]) {
  uint8_t HALO[3];
  daw_ui_pal((const unsigned char[3]){0x10, 0x10, 0x14}, HALO);
  uint8_t LIT[3];

  daw_ui_pal((const unsigned char[3]){0xf4, 0xf4, 0xf4}, LIT);
  for (int k = 0; k < 2; k++) {
    DAW_LANE_FADE lane_fade;
    if (!daw_lane_fade(paint->p, paint->view, paint->cw, clip, k, head,
                       paint->h, &lane_fade)) {
      continue;
    }

    const uint8_t *sq = paint->fade_held == 1 + k ? LIT : ink;
    for (int dy = -FADE_SQ - 1; dy <= FADE_SQ + 1; dy++) {
      for (int dx = -FADE_SQ - 1; dx <= FADE_SQ + 1; dx++) {
        const int edge = abs(dx) > FADE_SQ || abs(dy) > FADE_SQ;
        put(target, lane_fade.len_x + dx, lane_fade.len_y + dy,
            edge ? HALO : sq);
      }
    }

    if (!lane_fade.has_curve) {
      continue;
    }

    const uint8_t *ring = paint->fade_held == 3 + k ? LIT : ink;
    for (int dy = -4; dy <= 4; dy++) {
      for (int dx = -4; dx <= 4; dx++) {
        const int r2 = dx * dx + dy * dy;
        if (r2 >= 5 && r2 <= 10) {
          put(target, lane_fade.curve_x + dx, lane_fade.curve_y + dy, ring);
        }

        else if (r2 > 10 && r2 <= 17) {
          put(target, lane_fade.curve_x + dx, lane_fade.curve_y + dy, HALO);
        }
      }
    }
  }
}

static void shade(const TARGET *target, int x0, int x1,
                  const uint8_t color[4]) {
  x0 = x0 < 0 ? 0 : x0;
  x1 = x1 > target->w ? target->w : x1;

  for (int y = target->y0; y < target->y0 + target->h; y++) {
    for (int x = x0; x < x1; x++) {
      blend(target, x, y, color);
    }
  }
}

/* where a take isn't what the track plays (d4d: the comp shows on its
 * takes) */
static void take_dim(const DAW_LANE_PAINT *paint, const TARGET *target,
                     const DAW_CLIP *clip, int x0, int x1) {
  static const uint8_t DIM[4] = {0, 0, 0, 150};
  const DAW_ARR_VIEW *view = paint->view;
  const DAW_TRACK *owner = paint->p->tracks[paint->lane->track];

  for (int x = x0; x < x1;) {
    int e = x + paint->cw;
    e = e > x1 ? x1 : e;
    int64_t at = daw_lane_px_tick(view, paint->cw, x);

    at = at < clip->start ? clip->start : at;
    if (!daw_arr_take_used(paint->p, owner, clip, at)) {
      shade(target, x, e, DIM);
    }

    x = e;
  }
}

static void clip(const DAW_LANE_PAINT *paint, const TARGET *target,
                 const DAW_CLIP *clip) {
  const DAW_ARR_VIEW *view = paint->view;
  int x0 = daw_lane_tick_px(view, paint->cw, clip->start);
  int x1 = daw_lane_tick_px(view, paint->cw, daw_clip_end(clip));

  x1 = x1 <= x0 ? x0 + 1 : x1;
  if (x1 <= 0 || x0 >= paint->w) {
    return;
  }

  const DAW_LANE_INK *ink = clip == paint->selected ? &paint->ink_sel
                            : clip->muted           ? &paint->ink_muted
                                                    : &paint->ink;
  DAW_LANE_INK own;

  if (clip->color && !clip->muted && paint->clip_ink) {
    paint->clip_ink(paint->ink_user, clip, clip == paint->selected, &own);
    ink = &own;
  }

  const int head = daw_lane_head_px(paint->h, paint->ch);
  rect(target, x0, x1, 0, head, ink->head);
  rect(target, x0, x1, head, paint->h, ink->body);
  /* the clip's edge, so neighbours part */
  uint8_t EDGE[3];

  daw_ui_pal((const unsigned char[3]){0x10, 0x10, 0x14}, EDGE);
  rect(target, x1 - 1, x1, 0, paint->h, EDGE);
  uint8_t wash[3];

  for (int i = 0; i < 3; i++) {
    /* the line alone reads over a dim clip */
    wash[i] = (uint8_t)((ink->ink[i] * 2 + ink->body[i] * 3) / 5);
  }

  const uint8_t *fg = paint->env ? wash : ink->ink;
  if (clip->sample) {
    wave(paint, target, clip, head + 1, paint->h - 1,
         paint->env != NULL || clip->muted);
    if (!paint->env) {
      fades(paint, target, clip, head + 1, paint->h - 1, ink->ink);
      if (clip == paint->selected && paint->lane->take < 0) {
        fade_handles(paint, target, clip, head, ink->ink);
      }
    }
  }

  else {
    notes(paint, target, clip, head + 1, paint->h - 1, fg);
  }

  if (!head) {
    /* no header to part it from the lane below: its edge */
    rect(target, x0, x1, paint->h - 1, paint->h, EDGE);
  }

  if (paint->lane->take >= 0 && clip != paint->selected) {
    take_dim(paint, target, clip, x0 < 0 ? 0 : x0,
             x1 > paint->w ? paint->w : x1);
  }
}

/* a clip as a bar along a row's middle: a folded group's, a group's */
static void bar(const DAW_LANE_PAINT *paint, const TARGET *target,
                const DAW_CLIP *clip, const uint8_t ink[3], int y0, int y1) {
  const DAW_ARR_VIEW *view = paint->view;
  rect(target, daw_lane_tick_px(view, paint->cw, clip->start),
       daw_lane_tick_px(view, paint->cw, daw_clip_end(clip)), y0, y1, ink);
}

/* a value's y, unrounded (daw_lane_value_y's before its rounding) */
static double value_fy(double value, int h) {
  const double y = (1.0 - value) * (h - 1);
  return y < 0.0 ? 0.0 : (y > h - 1 ? h - 1 : y);
}

/* the line, anti-aliased: each px's value at its start, then every point
 * in it where it falls across the px, so nothing narrower than a pixel is
 * lost */
static void automation(const DAW_LANE_PAINT *paint, const TARGET *target) {
  const DAW_ENVELOPE *env = paint->env;
  const DAW_ARR_VIEW *view = paint->view;
  const int h = paint->h;
  size_t next = 0;
  DAW_UI_PEN pen; /* (the target's rows from y0) */
  daw_ui_pen_begin(&pen, target->rgba, target->w, target->h, 1.5,
                   paint->env_ink);

  /* a pixel past either edge: the segments crossing them drawn (a tile's
   * neighbour draws the rest of them) */
  for (int x = -1; x <= paint->w; x++) {
    const int64_t t0 = daw_lane_px_tick(view, paint->cw, x);
    const int64_t t1 = daw_lane_px_tick(view, paint->cw, x + 1);

    daw_ui_pen_to(
        &pen, x,
        value_fy(daw_ui_env_value(paint->p, paint->env_track, env, t0), h) -
            target->y0);
    while (next < env->n_points && env->points[next].tick < t0) {
      next++;
    }

    for (size_t i = next; i < env->n_points && env->points[i].tick < t1; i++) {
      daw_ui_pen_to(&pen,
                    x + (double)(env->points[i].tick - t0) / (double)(t1 - t0),
                    value_fy(env->points[i].value, h) - target->y0);
    }
  }

  daw_ui_pen_lift(&pen);
  uint8_t HALO[3];

  daw_ui_pal((const unsigned char[3]){0x10, 0x10, 0x14}, HALO);
  /* the segments' tension handles: a small ring, hollow (the line seen
   * through it); crisp, as the points' diamonds (anti-aliased at this size
   * it fills in) */
  for (size_t i = 0; i + 1 < env->n_points; i++) {
    int cx;
    int cy;

    if (!daw_lane_handle_px(env, i, view, paint->cw, h, &cx, &cy)) {
      continue;
    }

    for (int dy = -4; dy <= 4; dy++) {
      for (int dx = -4; dx <= 4; dx++) {
        const int r2 = dx * dx + dy * dy;
        if (r2 >= 5 && r2 <= 10) {
          put(target, cx + dx, cy + dy, paint->env_ink);
        }

        else if (r2 > 10 && r2 <= 17) {
          put(target, cx + dx, cy + dy, HALO);
        }
      }
    }
  }

  /* its points: a small diamond, dark around it to read over a wave */
  for (size_t i = 0; i < env->n_points; i++) {
    const int cx = daw_lane_tick_px(view, paint->cw, env->points[i].tick);
    const int cy = daw_lane_value_y(env->points[i].value, h);

    for (int dy = -4; dy <= 4; dy++) {
      const int rest = 4 - (dy < 0 ? -dy : dy);
      for (int dx = -rest; dx <= rest; dx++) {
        const int inner = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) <= 3;
        put(target, cx + dx, cy + dy, inner ? paint->env_ink : HALO);
      }
    }
  }
}

void daw_lane_paint(const DAW_LANE_PAINT *paint, unsigned char *rgba) {
  const TARGET target = {rgba, paint->w, paint->y0, paint->vis_h};
  memset(rgba, 0, (size_t)paint->w * (size_t)paint->vis_h * 4);
  const DAW_ARR_LANE *lane = paint->lane;
  const DAW_TRACK *track = daw_arr_lane_track(paint->p, lane);

  if (track && lane->slim) {
    const int count = paint->h / 2;
    for (size_t i = 0; track->kind != DAW_TRACK_GROUP && i < track->n_clips;
         i++) {
      bar(paint, &target, track->clips[i],
          track->clips[i]->muted ? paint->ink_muted.head : paint->ink.head,
          count - 1, count + 2);
    }
  }

  else if (track && track->kind == DAW_TRACK_GROUP) {
    const int end = daw_arr_subtree_end(paint->p, lane->track);
    for (int k = lane->track + 1; k <= end; k++) {
      const DAW_TRACK *in_track = paint->p->tracks[k];
      for (size_t i = 0; i < in_track->n_clips; i++) {
        bar(paint, &target, in_track->clips[i],
            in_track->clips[i]->muted ? paint->ink_muted.head : paint->ink.head,
            paint->ch / 3, paint->ch * 2 / 3);
      }
    }
  }

  else if (track) {
    for (size_t i = 0; i < track->n_clips; i++) {
      clip(paint, &target, track->clips[i]);
    }
  }

  grid(paint, &target); /* over the clips too: a hit lines up with the beat */
  if (paint->env) {
    automation(paint, &target);
  }

  for (int i = 0; i < DAW_LANE_TINTS; i++) {
    const DAW_LANE_TINT *lane_tint = &paint->tint[i];
    if (lane_tint->rgba[3] && lane_tint->b > lane_tint->a) {
      shade(&target, daw_lane_tick_px(paint->view, paint->cw, lane_tint->a),
            daw_lane_tick_px(paint->view, paint->cw, lane_tint->b),
            lane_tint->rgba);
    }
  }
}
