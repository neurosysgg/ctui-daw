/* An audio clip in the part under the Arrangement (d3d; decided:
 * gain, fades and trims): what it plays, its waveform as it sounds --
 * the gain and the fades applied -- across the part, and its controls:
 * its gain, fades and their curves (a fade's handle ◆ on the waveform's
 * top row dragged for its length, a drag up or down inside a fade for its
 * curve), warping (d7: on, it follows the song's tempo from its own BPM),
 * its mode (Re-Pitch, or Tonal: rendered offline through its map, se3),
 * its Pitch (a transpose, its speed kept) and Formants (kept through a
 * transpose), and its start and end in its sample (shift+W shows the
 * whole sample: [ ] dragged, the rest dimmed; shift+C crops the file to
 * what it plays, a new file, the old one untouched). ← → picks one, ↑ ↓
 * (shift: finer) or the wheel moves it, Del puts it back, * and / double
 * and halve the BPM; a run of moves is one undo. Rev, Invert, Swap, Mono
 * and Norm are the sampler's Sample section's on the clip: a click or
 * ↑ ↓ flips one. A warped clip's warp markers (d7b) show as ▼ over its
 * waveform: a double click adds one, a drag moves it (on 16ths; shift:
 * free), a right click takes it out; m adds one at the playhead, , and .
 * pick one, alt+← → move it, Del takes it out, Esc lets go of it. The
 * piano roll's entry points (roll_view.c) hand an audio clip to these. */

#include "screen_internal.h"

#include "ui/palette.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>

#include "engine/tonal.h"
#include "import/audio_clip.h"
#include "io/wav.h"

enum {
  CV_GAIN,
  CV_FADE_IN,
  CV_CURVE_IN,
  CV_FADE_OUT,
  CV_CURVE_OUT,
  CV_WARP,
  CV_BPM,
  CV_MODE,    /* Re-Pitch or Tonal (se3) */
  CV_PITCH,   /* its transpose */
  CV_FORMANT, /* its formants kept */
  CV_START,
  CV_END,
  CV_REV, /* its effects, FX's order, from here */
  CV_INVERT,
  CV_SWAP,
  CV_MONO,
  CV_NORM,
  CV_N
};

#define GAIN_MIN (-70.0f)
#define GAIN_MAX 24.0f
#define BPM_MIN 20000u /* thousandths */
#define BPM_MAX 999000u
#define MARK_GRID (DAW_PPQN / 4) /* a 16th: where a marker snaps */

static const char *const NAMES[CV_N] = {
    "Gain", "Fade in", "In curve", "Fade out", "Out curve", "Warp",
    "BPM",  "Mode",    "Pitch",    "Formants", "Start",     "End",
    "Rev",  "Invert",  "Swap",     "Mono",     "Norm"};

/* what a mouse drag in the clip view moves (s->cv_mdrag) */
enum {
  DRAG_NONE,
  DRAG_MARKER,
  DRAG_FADE_IN,
  DRAG_FADE_OUT,
  DRAG_CURVE_IN,
  DRAG_CURVE_OUT,
  DRAG_START, /* the whole sample's [ and ] */
  DRAG_END
};

static const uint32_t FX[CV_N - CV_REV] = {DAW_CLIP_REVERSE, DAW_CLIP_INVERT,
                                           DAW_CLIP_SWAP, DAW_CLIP_MONO,
                                           DAW_CLIP_NORMALIZE};

/* a curve held inside its range */
static float curve_held(float v) {
  return v < -DAW_CLIP_CURVE_MAX  ? -DAW_CLIP_CURVE_MAX
         : v > DAW_CLIP_CURVE_MAX ? DAW_CLIP_CURVE_MAX
                                  : v;
}

/* the frames the clip plays: its length, or up to the sample's end */
int64_t daw_screen_clip_frames(const SCREEN *s, const DAW_CLIP *c) {
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  const int64_t cf = daw_tempo_map_frame(m, c->start);
  int64_t n = daw_tempo_map_frame(m, daw_clip_end(c)) - cf;
  const int64_t left = daw_clip_sample_end(c, m) - cf;
  return left < n ? left : n;
}

/* the BPM a clip of n frames would be warped at: its guess, else 120 */
static uint32_t guessed(const SCREEN *s, int64_t n) {
  const uint32_t g = daw_clip_guess_bpm(n > 0 ? (uint64_t)n : 0, s->p->rate);
  return g ? g : 120000u;
}

static void value_text(const SCREEN *s, const DAW_CLIP *c, int k, char *buf,
                       size_t cap) {
  if (k >= CV_REV) {
    snprintf(buf, cap, "%s", c->fx & FX[k - CV_REV] ? "on" : "");
  } else if (k == CV_GAIN) {
    snprintf(buf, cap, "%+.1f dB", (double)c->gain);
  } else if (k == CV_START || k == CV_END) {
    int64_t a, b;
    daw_arr_clip_span(s->p, c, &a, &b);
    snprintf(buf, cap, "%.3f s", (double)(k == CV_START ? a : b) / s->p->rate);
  } else if (k == CV_CURVE_IN || k == CV_CURVE_OUT) {
    const float v = k == CV_CURVE_IN ? c->curve_in : c->curve_out;
    if (v == 0.0f) {
      snprintf(buf, cap, "lin");
    } else {
      snprintf(buf, cap, "%+.2f", (double)v);
    }
  } else if (k == CV_WARP) {
    snprintf(buf, cap, "%s", c->warp ? "On" : "Off");
  } else if (k == CV_MODE) {
    snprintf(buf, cap, "%s", c->tonal ? "Tonal" : "Re-Pitch");
  } else if (k == CV_PITCH) { /* semitones, cents the fraction */
    const int32_t a = c->transpose < 0 ? -c->transpose : c->transpose;
    snprintf(buf, cap, "%c%d.%02d st", c->transpose < 0 ? '-' : '+',
             (int)(a / 100), (int)(a % 100));
  } else if (k == CV_FORMANT) {
    snprintf(buf, cap, "%s", c->formants ? "kept" : "");
  } else if (k == CV_BPM) {
    if (c->bpm_milli) {
      snprintf(buf, cap, "%.2f", c->bpm_milli / 1000.0);
    } else {
      snprintf(buf, cap, "-");
    }
  } else {
    const int64_t f = k == CV_FADE_IN ? c->fade_in : c->fade_out;
    snprintf(buf, cap, "%.0f ms", (double)f * 1000.0 / s->p->rate);
  }
}

/* the controls' cells: each name and value, its width */
static void cells(const SCREEN *s, const DAW_CLIP *c, char cell[CV_N][64],
                  int width[CV_N]) {
  for (int k = 0; k < CV_N; k++) {
    char v[32];
    value_text(s, c, k, v, sizeof v);
    snprintf(cell[k], sizeof cell[k], v[0] ? " %s %s " : " %s ", NAMES[k], v);
    width[k] = (int)strlen(cell[k]);
  }
}

/* the most rows the controls take: three in a tall view, two, one */
static int ctl_most(const SCREEN *s) {
  return s->area_h >= 12 ? 3 : s->area_h >= 6 ? 2 : 1;
}

/* the controls laid out in rows at the view's foot, filled in order as
 * far as each fits, the last taking the rest: each row's first control
 * into first (first[rows] = CV_N); how many rows */
static int ctl_layout(const SCREEN *s, const int width[CV_N], int first[4]) {
  const int room = s->area_w - 2, most = ctl_most(s);
  int rows = 1, used = -2;
  first[0] = 0;
  for (int k = 0; k < CV_N; k++) {
    if (used + 2 + width[k] > room && k > first[rows - 1] && rows < most) {
      first[rows++] = k;
      used = -2;
    }
    used += width[k] + 2;
  }
  first[rows] = CV_N;
  return rows;
}

static int ctl_rows(const SCREEN *s, const DAW_CLIP *c) {
  char cell[CV_N][64];
  int width[CV_N], first[4];
  if (!c) {
    return 1;
  }
  cells(s, c, cell, width);
  return ctl_layout(s, width, first);
}

int daw_screen_clip_wave_h(const SCREEN *s) {
  const int h = s->area_h - 1 - ctl_rows(s, s->roll_clip);
  return h > 0 ? h : 1;
}

/* the controls' rows: each name and value, its row and first and last
 * column into at (for the mouse; -1 slid off); the selected one's row
 * from the first that lets it fit */
static void controls(SCREEN *s, CTUI_COMPOSITOR *cc, const DAW_CLIP *c,
                     int at[CV_N][3]) {
  char cell[CV_N][64];
  int width[CV_N], start[4];
  cells(s, c, cell, width);
  const int rows = ctl_layout(s, width, start), room = s->area_w - 2;
  const int foot = s->area_row + s->area_h - 1;
  for (int r = 0; r < rows; r++) {
    const int lo = start[r], hi = start[r + 1], row = foot - (rows - 1) + r;
    int first = lo;
    if (s->cv_sel >= lo && s->cv_sel < hi) {
      int span = 0;
      for (int k = lo; k <= s->cv_sel; k++) {
        span += width[k] + (k > lo ? 2 : 0);
      }
      while (first < s->cv_sel && span > room) {
        span -= width[first++] + 2;
      }
    }
    int x = s->area_col + 1;
    for (int k = lo; k < hi; k++) {
      at[k][0] = at[k][1] = -1;
      at[k][2] = row;
      if (k < first) {
        continue;
      }
      if (cc) {
        daw_screen_put_cut(s, cc, row, x, cell[k], s->area_col + s->area_w - x,
                           k == s->cv_sel ? &s->sel
                           : (k >= CV_REV && c->fx & FX[k - CV_REV]) ||
                                   (k == CV_MODE && c->tonal) ||
                                   (k == CV_FORMANT && c->formants)
                               ? &s->accent
                               : &s->text);
      }
      at[k][0] = x;
      at[k][1] = x + width[k] - 1;
      x += width[k] + 2;
    }
  }
}

/* a sample's file name as shown: a converted copy's (NAME-HASH.RATE.wav,
 * audio_clip.h) as "NAME (converted)" */
static void shown_name(const char *path, char *out, size_t cap) {
  const char *name = strrchr(path, '/');
  name = name ? name + 1 : path;
  const char *dash = strrchr(name, '-');
  size_t hex = 0;
  while (dash && isxdigit((unsigned char)dash[1 + hex])) {
    hex++;
  }
  if (dash && hex == 16 && dash[17] == '.' &&
      strspn(dash + 18, "0123456789") > 0 &&
      !strcmp(dash + 18 + strspn(dash + 18, "0123456789"), ".wav")) {
    snprintf(out, cap, "%.*s (converted)", (int)(dash - name), name);
  } else {
    snprintf(out, cap, "%s", name);
  }
}

/* the waveform's cell of timeline tick t, -1 off it */
static int cell_of(const SCREEN *s, const DAW_CLIP *c, int64_t t) {
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  const int64_t n = daw_screen_clip_frames(s, c), w = s->area_w - 2;
  const int64_t f =
      daw_tempo_map_frame(m, t) - daw_tempo_map_frame(m, c->start);
  if (n <= 0 || f < 0 || f >= n) {
    return -1;
  }
  return (int)(f * w / n);
}

/* the timeline tick under screen column col of the waveform, on a 16th
 * unless free, inside the clip */
static int64_t tick_at(const SCREEN *s, const DAW_CLIP *c, int col, int free) {
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  const int64_t n = daw_screen_clip_frames(s, c), w = s->area_w - 2;
  const int64_t x = col - (s->area_col + 1);
  const int64_t f = daw_tempo_map_frame(m, c->start) + (n * x + n / 2) / w;
  int64_t t = daw_tempo_map_tick(m, f);
  if (!free) {
    t = (t + MARK_GRID / 2) / MARK_GRID * MARK_GRID;
  }
  const int64_t end = daw_clip_end(c);
  return t < c->start ? c->start : t >= end ? end - 1 : t;
}

/* the marker drawn at screen column col (one cell either side), -1 */
static int marker_at(const SCREEN *s, const DAW_CLIP *c, int col) {
  int best = -1, d = 2;
  for (size_t i = 0; c->warp && i < c->n_markers; i++) {
    const int x = cell_of(s, c, c->start + c->markers[i].tick);
    const int e = x < 0 ? 99 : abs(x + s->area_col + 1 - col);
    if (e < d) {
      d = e;
      best = (int)i;
    }
  }
  return best;
}

/* a marker added at tick, picked; an undo of its own */
static void marker_add(SCREEN *s, int64_t tick) {
  DAW_CLIP *c = s->roll_clip;
  if (!c->warp) {
    snprintf(s->msg, sizeof s->msg, "Warp markers: turn its Warp on first.");
    return;
  }
  s->gesture++;
  daw_edit_begin(s->h, "Add Warp Marker", 0);
  const int i = daw_arr_marker_add(s->h, s->p, c, tick);
  daw_screen_done(s);
  if (i >= 0) {
    s->cv_marker = i;
    daw_screen_clips_changed(s);
  }
}

/* the picked marker to tick (a drag's or a key's run: one undo) */
static void marker_move(SCREEN *s, int64_t tick) {
  DAW_CLIP *c = s->roll_clip;
  daw_edit_begin(s->h, "Move Warp Marker",
                 ((uint64_t)(uintptr_t)c * 31u) ^ (s->gesture << 3) ^ 7u);
  daw_arr_marker_move(s->h, s->p, c, (size_t)s->cv_marker, tick);
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

static void marker_delete(SCREEN *s, int i) {
  s->gesture++;
  daw_edit_begin(s->h, "Delete Warp Marker", 0);
  daw_arr_marker_delete(s->h, s->p, s->roll_clip, (size_t)i);
  daw_screen_done(s);
  s->cv_marker = -1;
  daw_screen_clips_changed(s);
}

/* the whole sample's cell of frame f (a cell short of the edge at its
 * end) */
static int whole_cell(const SCREEN *s, const DAW_CLIP *c, int64_t f) {
  const int64_t total = (int64_t)c->sample->total, w = s->area_w - 2;
  const int64_t x = total > 0 ? f * w / total : 0;
  return (int)(x < 0 ? 0 : (x >= w ? w - 1 : x));
}

/* the whole sample as braille (no pictures): what the clip plays lit, at
 * its level, the rest dim; [ and ] at its ends */
static void whole_view(SCREEN *s, CTUI_COMPOSITOR *cc, const DAW_CLIP *c) {
  const int w = s->area_w - 2, h = daw_screen_clip_wave_h(s),
            x0 = s->area_col + 1;
  const int64_t total = (int64_t)c->sample->total;
  static unsigned char bits[1 << 16];
  if (w * h > (int)sizeof bits || total <= 0 || !c->sample->peaks) {
    return;
  }
  int64_t a, b;
  daw_arr_clip_span(s->p, c, &a, &b);
  memset(bits, 0, (size_t)w * (size_t)h);
  const int dots_h = h * 4;
  const float mid = (float)(dots_h - 1) * 0.5f, level = daw_clip_level(c);
  for (int x = 0; x < 2 * w; x++) {
    const int64_t f0 = total * x / (2 * w);
    int64_t f1 = total * (x + 1) / (2 * w);
    f1 = f1 > f0 ? f1 : f0 + 1;
    DAW_LANE_COLUMN col;
    if (!daw_lane_clip_column(c, f0, f1, &col)) {
      continue;
    }
    const float lo = col.lo * level < -1.0f ? -1.0f : col.lo * level;
    const float hi = col.hi * level > 1.0f ? 1.0f : col.hi * level;
    const int y0 = (int)lroundf(mid - hi * mid),
              y1 = (int)lroundf(mid - lo * mid);
    for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < dots_h; y++) {
      static const unsigned L[4] = {0x01, 0x02, 0x04, 0x40};
      static const unsigned R[4] = {0x08, 0x10, 0x20, 0x80};
      bits[(y / 4) * w + x / 2] |=
          (unsigned char)((x & 1) ? R[y % 4] : L[y % 4]);
    }
  }
  const CTUI_CELL lit = s->look_on
                            ? daw_screen_rgb(daw_screen_track_rgb(s, s->track),
                                             daw_ui_pal_get(DAW_PAL_PANEL), 0)
                            : s->text;
  for (int r = 0; r < h; r++) {
    for (int x = 0; x < w; x++) {
      const unsigned v = bits[r * w + x];
      const int64_t fc = total * (2 * x + 1) / (2 * w);
      char u[4] = " ";
      if (v) {
        u[0] = (char)0xe2;
        u[1] = (char)(0xa0 + (v >> 6));
        u[2] = (char)(0x80 + (v & 0x3f));
        u[3] = '\0';
      }
      daw_screen_put(s, cc, s->area_row + 1 + r, x0 + x, u,
                     fc >= a && fc < b ? &lit : &s->dim);
    }
  }
  const int xa = whole_cell(s, c, a), xb = whole_cell(s, c, b - 1);
  for (int r = 0; r < h; r += h - 1 > 0 ? h - 1 : 1) {
    daw_screen_put(s, cc, s->area_row + 1 + r, x0 + xa, "[",
                   s->cv_mdrag == DRAG_START ? &s->sel : &s->accent);
    daw_screen_put(s, cc, s->area_row + 1 + r, x0 + xb, "]",
                   s->cv_mdrag == DRAG_END ? &s->sel : &s->accent);
  }
}

void daw_screen_clip_view(SCREEN *s, CTUI_COMPOSITOR *cc) {
  const DAW_CLIP *c = s->roll_clip;
  const int rows = s->area_h, w = s->area_w - 2, x0 = s->area_col + 1;
  if (!c || !c->sample || rows < 3 || w < 8) {
    return;
  }
  const DAW_SAMPLE *smp = c->sample;
  char name[256];
  shown_name(smp->path, name, sizeof name);
  const int64_t n = daw_screen_clip_frames(s, c);
  char info[512];
  char mark[96] = "";
  if (s->cv_marker >= 0 && (size_t)s->cv_marker < c->n_markers) {
    const DAW_WARP_MARKER *k = &c->markers[s->cv_marker];
    int64_t bar, beat, rest;
    daw_tempo_map_bbt(&s->p->tempo, c->start + k->tick, &bar, &beat, &rest);
    snprintf(mark, sizeof mark, "  marker %d/%zu: %lld.%lld.%03lld = %.3f s",
             s->cv_marker + 1, c->n_markers, (long long)bar, (long long)beat,
             (long long)rest, (double)k->frame / smp->rate);
  } else if (c->warp && c->n_markers) {
    snprintf(mark, sizeof mark, "  %zu marker%s", c->n_markers,
             c->n_markers == 1 ? "" : "s");
  }
  char zoomed[64];
  daw_screen_detail_status(s, zoomed, sizeof zoomed);
  if (s->cv_whole) {
    int64_t a, b;
    daw_arr_clip_span(s->p, c, &a, &b);
    snprintf(info, sizeof info,
             "%s  %u Hz %s  the whole %.2f s, it plays %.3f .. %.3f s%s  "
             "(shift+W: the clip, shift+C: crop)",
             name, smp->rate, smp->channels == 2 ? "stereo" : "mono",
             (double)smp->total / s->p->rate, (double)a / s->p->rate,
             (double)b / s->p->rate, zoomed);
  } else {
    /* a render being made (engine/tonal.h): Re-Pitch meanwhile */
    const char *how = !c->warp   ? ""
                      : c->tonal ? "  warped: Tonal"
                                 : "  warped: Re-Pitch";
    snprintf(info, sizeof info, "%s  %u Hz %s  %.2f s from %.3f s%s%s%s%s",
             name, smp->rate, smp->channels == 2 ? "stereo" : "mono",
             (double)n / s->p->rate, (double)c->offset / s->p->rate, how,
             daw_tonal_needs(c) && !c->render ? " (rendering...)" : "", mark,
             zoomed);
  }
  daw_screen_put_cut(s, cc, s->area_row, x0, info, w, &s->dim);
  int at[CV_N][3] = {{0}};
  controls(s, cc, c, at);

  if (daw_screen_detail_on(s)) {
    return; /* the image has it (detail_view.c) */
  }
  if (s->cv_whole) {
    whole_view(s, cc, c);
    return;
  }
  /* the waveform: from row 1 down to the controls, braille, two half
   * columns a cell */
  const int h = daw_screen_clip_wave_h(s), dots_h = h * 4;
  static unsigned char bits[1 << 16];
  if (w * h > (int)sizeof bits || n <= 0 || !smp->peaks) {
    return;
  }
  memset(bits, 0, (size_t)w * (size_t)h);
  const float mid = (float)(dots_h - 1) * 0.5f;
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  const int64_t cf = daw_tempo_map_frame(m, c->start);
  const int rendered = daw_lane_clip_render(c) != NULL;
  for (int x = 0; x < 2 * w; x++) {
    const int64_t t0 = n * x / (2 * w), t1 = n * (x + 1) / (2 * w);
    float lo, hi;
    if (rendered) { /* its render's own frames (engine/tonal.h) */
      if (!daw_lane_render_range(c, t0, t1 > t0 ? t1 : t0 + 1, &lo, &hi)) {
        continue;
      }
    } else {
      /* the sample's frames under the column (a warped clip's at its
       * speed) */
      const int64_t f0 = (int64_t)daw_clip_source(c, m, cf + t0);
      int64_t f1 = (int64_t)daw_clip_source(c, m, cf + (t1 > t0 ? t1 : t0 + 1));
      f1 = f1 > f0 ? f1 : f0 + 1;
      if (!daw_lane_peak_range(smp, f0, f1, &lo, &hi)) {
        continue;
      }
    }
    const float e = daw_lane_clip_gain(c, t0, n);
    lo = lo * e < -1.0f ? -1.0f : lo * e;
    hi = hi * e > 1.0f ? 1.0f : hi * e;
    const int y0 = (int)lroundf(mid - hi * mid),
              y1 = (int)lroundf(mid - lo * mid);
    for (int y = y0; y <= y1; y++) {
      static const unsigned L[4] = {0x01, 0x02, 0x04, 0x40};
      static const unsigned R[4] = {0x08, 0x10, 0x20, 0x80};
      bits[(y / 4) * w + x / 2] |=
          (unsigned char)((x & 1) ? R[y % 4] : L[y % 4]);
    }
  }
  const CTUI_CELL st = s->look_on
                           ? daw_screen_rgb(daw_screen_track_rgb(s, s->track),
                                            daw_ui_pal_get(DAW_PAL_PANEL), 0)
                           : s->text;
  for (int r = 0; r < h; r++) {
    for (int x = 0; x < w; x++) {
      const unsigned b = bits[r * w + x];
      char u[4] = " ";
      if (b) {
        u[0] = (char)0xe2;
        u[1] = (char)(0xa0 + (b >> 6));
        u[2] = (char)(0x80 + (b & 0x3f));
        u[3] = '\0';
      }
      daw_screen_put(s, cc, s->area_row + 1 + r, x0 + x, u, &st);
    }
  }
  /* its fades' handles: where each ends inside the clip */
  for (int k = 0; k < 2; k++) {
    const int64_t f = k ? n - c->fade_out : c->fade_in;
    int x = (int)(f * w / n);
    x = x < 0 ? 0 : (x >= w ? w - 1 : x);
    const int held = s->cv_mdrag == (k ? DRAG_FADE_OUT : DRAG_FADE_IN) ||
                     s->cv_mdrag == (k ? DRAG_CURVE_OUT : DRAG_CURVE_IN);
    daw_screen_put(s, cc, s->area_row + 1, x0 + x, "◆",
                   held ? &s->sel : &s->accent);
  }
  /* its warp markers over the waveform's top row */
  for (size_t i = 0; c->warp && i < c->n_markers; i++) {
    const int x = cell_of(s, c, c->start + c->markers[i].tick);
    if (x >= 0) {
      daw_screen_put(s, cc, s->area_row + 1, x0 + x, "▼",
                     (int)i == s->cv_marker ? &s->sel : &s->accent);
    }
  }
}

/* control k of the clip moved dir steps (fine: smaller ones), or put
 * back (dir 0); a run of them one undo */
static void move(SCREEN *s, int k, int dir, int fine) {
  DAW_CLIP *c = s->roll_clip;
  const int64_t n = daw_screen_clip_frames(s, c);
  daw_edit_begin(s->h, NAMES[k],
                 ((uint64_t)(uintptr_t)c * 31u) ^ (s->gesture << 3) ^
                     (uint64_t)(k + 1));
  if (k >= CV_REV) { /* flipped; put back: off */
    const uint32_t bit = FX[k - CV_REV];
    if (dir || (c->fx & bit)) {
      if (k != CV_REV) {
        daw_edit_touch(s->h, &c->fx, sizeof c->fx);
        c->fx ^= bit;
      } else if (!daw_arr_clip_reverse(s->h, s->p, c)) {
        snprintf(s->msg, sizeof s->msg, "Reverse: its length isn't known yet.");
      }
    }
  } else if (k == CV_GAIN) {
    daw_edit_touch(s->h, &c->gain, sizeof c->gain);
    float g = dir ? c->gain + (float)dir * (fine ? 0.1f : 0.5f) : 0.0f;
    g = roundf(g * 10.0f) / 10.0f;
    c->gain = g < GAIN_MIN ? GAIN_MIN : (g > GAIN_MAX ? GAIN_MAX : g);
  } else if (k == CV_START || k == CV_END) { /* 10 ms, 1; put back: all */
    DAW_TRACK *t = daw_screen_track(s);
    int64_t a, b;
    daw_arr_clip_span(s->p, c, &a, &b);
    const int64_t step = (int64_t)s->p->rate / (fine ? 1000 : 100);
    if (t && k == CV_START) {
      daw_arr_clip_start(s->h, s->p, t, c, dir ? a + dir * step : 0);
    } else if (t) {
      daw_arr_clip_stop(s->h, s->p, t, c,
                        dir ? b + dir * step : (int64_t)c->sample->total);
    }
  } else if (k == CV_CURVE_IN || k == CV_CURVE_OUT) {
    float *v = k == CV_CURVE_IN ? &c->curve_in : &c->curve_out;
    daw_edit_touch(s->h, v, sizeof *v);
    const float g = dir ? *v + (float)dir * (fine ? 0.01f : 0.05f) : 0.0f;
    *v = curve_held(roundf(g * 100.0f) / 100.0f);
  } else if (k == CV_WARP) { /* on (Re-Pitch) or off; on: a BPM first */
    daw_edit_touch(s->h, &c->warp, sizeof c->warp);
    daw_edit_touch(s->h, &c->bpm_milli, sizeof c->bpm_milli);
    c->warp = dir ? !c->warp : 0;
    if (c->warp && !c->bpm_milli) {
      c->bpm_milli = guessed(s, n);
    }
  } else if (k == CV_MODE) { /* Tonal or Re-Pitch; Tonal: warped too */
    daw_edit_touch(s->h, &c->tonal, sizeof c->tonal);
    daw_edit_touch(s->h, &c->warp, sizeof c->warp);
    daw_edit_touch(s->h, &c->bpm_milli, sizeof c->bpm_milli);
    c->tonal = dir ? !c->tonal : 0;
    if (c->tonal && !c->warp) {
      c->warp = 1;
      c->bpm_milli = c->bpm_milli ? c->bpm_milli : guessed(s, n);
    }
  } else if (k == CV_PITCH) { /* a semitone, a cent; put back: none */
    daw_edit_touch(s->h, &c->transpose, sizeof c->transpose);
    int32_t v = dir ? c->transpose + dir * (fine ? 1 : 100) : 0;
    v = v < -DAW_CLIP_TRANSPOSE_MAX  ? -DAW_CLIP_TRANSPOSE_MAX
        : v > DAW_CLIP_TRANSPOSE_MAX ? DAW_CLIP_TRANSPOSE_MAX
                                     : v;
    c->transpose = v;
  } else if (k == CV_FORMANT) { /* kept or not; put back: not */
    daw_edit_touch(s->h, &c->formants, sizeof c->formants);
    c->formants = dir ? !c->formants : 0;
  } else if (k == CV_BPM) { /* its audio's tempo: a whole BPM, a hundredth */
    daw_edit_touch(s->h, &c->bpm_milli, sizeof c->bpm_milli);
    int64_t b = c->bpm_milli ? c->bpm_milli : guessed(s, n);
    b = dir ? b + dir * (fine ? 10 : 1000) : guessed(s, n);
    b = fine || !dir ? b / 10 * 10 : (b + 500) / 1000 * 1000;
    c->bpm_milli = (uint32_t)(b < BPM_MIN   ? BPM_MIN
                              : b > BPM_MAX ? BPM_MAX
                                            : b);
  } else {
    int64_t *f = k == CV_FADE_IN ? &c->fade_in : &c->fade_out;
    daw_edit_touch(s->h, f, sizeof *f);
    const int64_t ms = s->p->rate / 1000;
    int64_t v = dir ? *f + dir * (fine ? 1 : 10) * ms
                    : (int64_t)s->p->rate * DAW_CLIP_FADE_MS / 1000;
    v = dir ? v / ms * ms : v; /* on whole ms */
    *f = v < 0 ? 0 : (v > n ? n : v);
  }
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

/* its BPM doubled or halved (Ableton's x2, :2), an undo of its own */
static void bpm_scale(SCREEN *s, int up) {
  DAW_CLIP *c = s->roll_clip;
  const uint32_t b =
      c->bpm_milli ? c->bpm_milli : guessed(s, daw_screen_clip_frames(s, c));
  const uint64_t v = up ? (uint64_t)b * 2 : b / 2;
  if (v < BPM_MIN || v > BPM_MAX) {
    snprintf(s->msg, sizeof s->msg, "BPM %.2f is past the range.", v / 1000.0);
    return;
  }
  s->gesture++;
  daw_edit_begin(s->h, up ? "BPM x2" : "BPM /2", 0);
  daw_edit_touch(s->h, &c->bpm_milli, sizeof c->bpm_milli);
  c->bpm_milli = (uint32_t)v;
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

/* the markers' keys (1 taken) */
static int marker_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  DAW_CLIP *c = s->roll_clip;
  const int picked = s->cv_marker >= 0 && (size_t)s->cv_marker < c->n_markers;
  const int alt = (k->mods & CTUI_MOD_ALT) != 0;
  if (k->type == CTUI_KEY_CHAR && k->ch == 'm') {
    const int64_t at = daw_tempo_map_tick(&s->p->tempo, s->st.frame);
    marker_add(s, at >= c->start && at < daw_clip_end(c)
                      ? at
                      : c->start + c->length / 2);
    return 1;
  }
  if (k->type == CTUI_KEY_CHAR && (k->ch == ',' || k->ch == '.') &&
      c->n_markers) {
    const int n = (int)c->n_markers, d = k->ch == '.' ? 1 : -1;
    s->cv_marker = !picked ? (d > 0 ? 0 : n - 1) : (s->cv_marker + d + n) % n;
    s->gesture++;
    return 1;
  }
  if (!picked) {
    return 0;
  }
  if (alt && (k->type == CTUI_KEY_LEFT || k->type == CTUI_KEY_RIGHT)) {
    const int64_t step =
        (k->mods & CTUI_MOD_SHIFT) ? MARK_GRID / 10 : MARK_GRID;
    marker_move(s, c->start + c->markers[s->cv_marker].tick +
                       (k->type == CTUI_KEY_LEFT ? -step : step));
    return 1;
  }
  if (k->type == CTUI_KEY_DELETE ||
      (k->type == CTUI_KEY_CHAR && (k->ch == 0x7f || k->ch == 0x08))) {
    marker_delete(s, s->cv_marker);
    return 1;
  }
  if (k->type == CTUI_KEY_ESC) {
    s->cv_marker = -1;
    return 1;
  }
  return 0;
}

/* the whole sample shown or the clip again */
static void whole_toggle(SCREEN *s) {
  const DAW_CLIP *c = s->roll_clip;
  if (!s->cv_whole && (!c->sample->total || c->sample->loading)) {
    snprintf(s->msg, sizeof s->msg,
             "The whole sample: its length isn't "
             "known yet.");
    return;
  }
  s->cv_whole = !s->cv_whole;
  s->cv_marker = -1;
  s->gesture++;
}

void daw_screen_clip_crop(SCREEN *s, DAW_CLIP *c) {
  const DAW_SAMPLE *smp = c ? c->sample : NULL;
  if (!smp) {
    return;
  }
  const int64_t total = (int64_t)smp->total;
  int64_t a, b;
  daw_arr_clip_span(s->p, c, &a, &b);
  if (!total || smp->loading) {
    snprintf(s->msg, sizeof s->msg, "Crop: its length isn't known yet.");
    return;
  }
  /* what's inside the file: a warped clip may start before it (silence,
   * kept by its offset) */
  a = a < 0 ? 0 : a;
  b = b > total ? total : b;
  if (a <= 0 && b >= total) {
    snprintf(s->msg, sizeof s->msg, "Crop: it plays the whole file already.");
    return;
  }
  if (b <= a) {
    snprintf(s->msg, sizeof s->msg, "Crop: it plays none of the file.");
    return;
  }
  /* the file's frames: a reversed clip's span is its mirror's */
  const int64_t from = (c->fx & DAW_CLIP_REVERSE) ? total - b : a;
  char name[256], path[4096], cache[4096], err[512];
  err[0] = '\0';
  shown_name(smp->path, name, sizeof name);
  char *dot = strrchr(name, '.');
  if (dot && dot != name) {
    *dot = '\0';
  }
  if (!daw_screen_new_file(s, "cropped", "Crop", name, path, sizeof path)) {
    snprintf(s->msg, sizeof s->msg, "Crop: no folder for its file.");
    return;
  }
  if (!daw_wav_crop(smp, (uint64_t)from, (uint64_t)(b - a), path, err,
                    sizeof err)) {
    daw_screen_fail(s, "Crop: %.600s", err);
    return;
  }
  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    cache[0] = '\0';
  }
  const DAW_SAMPLE *to =
      daw_clip_sample(s->p, path, cache, DAW_SAMPLE_HEAD, err, sizeof err);
  if (!to) {
    remove(path);
    daw_screen_fail(s, "Crop: %.600s", err);
    return;
  }
  s->gesture++;
  daw_edit_begin(s->h, "Crop", 0);
  daw_arr_clip_crop(s->h, s->p, c, to, a);
  daw_screen_done(s);
  daw_screen_clips_changed(s);
  s->gesture++;
  const char *base = strrchr(path, '/');
  snprintf(s->msg, sizeof s->msg, "Cropped: %.3f s into %.300s.",
           (double)(b - a) / s->p->rate, base ? base + 1 : path);
}

int daw_screen_clip_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  const int fine = (k->mods & CTUI_MOD_SHIFT) != 0;
  if (marker_key(s, k)) {
    return 1;
  }
  switch (k->type) {
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    s->cv_sel += k->type == CTUI_KEY_LEFT ? -1 : 1;
    s->cv_sel = s->cv_sel < 0 ? 0 : (s->cv_sel >= CV_N ? CV_N - 1 : s->cv_sel);
    s->gesture++;
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    move(s, s->cv_sel, k->type == CTUI_KEY_UP ? 1 : -1, fine);
    return 1;
  case CTUI_KEY_DELETE:
    s->gesture++;
    move(s, s->cv_sel, 0, 0);
    s->gesture++;
    return 1;
  case CTUI_KEY_CHAR:
    if (daw_screen_detail_on(s) && (k->mods & CTUI_MOD_ALT) &&
        (k->ch == 'g' || k->ch == 'G')) {
      daw_screen_wave_log(s);
      return 1;
    }
    if (daw_screen_detail_on(s) &&
        (k->ch == '-' || k->ch == '=' || k->ch == '+' || k->ch == '0' ||
         k->ch == '[' || k->ch == ']')) {
      if (k->ch == '0') {
        daw_screen_detail_fit(s);
      } else if (k->ch == '[' || k->ch == ']') {
        daw_screen_detail_scroll(s, k->ch == '[' ? -1 : 1);
      } else {
        daw_screen_detail_zoom(s, k->ch != '-', -1);
      }
      return 1;
    }
    if (k->ch == 0x7f || k->ch == 0x08) {
      s->gesture++;
      move(s, s->cv_sel, 0, 0);
      s->gesture++;
      return 1;
    }
    if (k->ch == '*' || k->ch == '/') {
      bpm_scale(s, k->ch == '*');
      return 1;
    }
    if (k->ch == 'W' && !(k->mods & (CTUI_MOD_CTRL | CTUI_MOD_ALT))) {
      whole_toggle(s);
      return 1;
    }
    if (k->ch == 'C' && !(k->mods & (CTUI_MOD_CTRL | CTUI_MOD_ALT))) {
      daw_screen_clip_crop(s, s->roll_clip);
      return 1;
    }
    return 0;
  default:
    return 0;
  }
}

/* the tick under the pointer: on a 16th unless shift frees it; in the
 * picture free from a pixel */
static int64_t pointer_tick(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                            const DAW_CLIP *c, int col) {
  const int free = (m->mods & CTUI_MOD_SHIFT) != 0;
  int x;
  if (!daw_screen_detail_px(s, m, &x)) {
    return tick_at(s, c, col, free);
  }
  int64_t t = daw_screen_detail_tick(s, x);
  if (!free) {
    t = (t + MARK_GRID / 2) / MARK_GRID * MARK_GRID;
  }
  const int64_t end = daw_clip_end(c);
  return t < c->start ? c->start : t >= end ? end - 1 : t;
}

/* the marker under the pointer */
static int pointer_marker(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                          const DAW_CLIP *c, int col) {
  int x;
  return daw_screen_detail_px(s, m, &x) ? daw_screen_detail_marker(s, x)
                                        : marker_at(s, c, col);
}

/* the clip's frame (from its start, 0 .. its frames) under the pointer:
 * a pixel's in the picture */
static int64_t pointer_frame(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                             const DAW_CLIP *c, int col) {
  const int64_t n = daw_screen_clip_frames(s, c), w = s->area_w - 2;
  int x;
  int64_t f;
  if (daw_screen_detail_px(s, m, &x)) {
    f = (int64_t)llround(daw_screen_detail_frame(s, x));
  } else {
    f = (n * (col - (s->area_col + 1)) + n / 2) / w;
  }
  return f < 0 ? 0 : (f > n ? n : f);
}

/* the fade whose handle is under the pointer (DRAG_FADE_IN, _OUT), the
 * nearer of the two; DRAG_NONE */
static int pointer_fade(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                        const DAW_CLIP *c, int col) {
  const int64_t n = daw_screen_clip_frames(s, c), w = s->area_w - 2;
  int x, reach, at[2];
  const int64_t f[2] = {c->fade_in, n - c->fade_out};
  if (n <= 0) {
    return DRAG_NONE;
  }
  if (daw_screen_detail_px(s, m, &x)) {
    reach = 6;
    for (int k = 0; k < 2; k++) {
      at[k] = daw_screen_detail_frame_x(s, (double)f[k]);
    }
  } else {
    x = col - (s->area_col + 1);
    reach = 1;
    for (int k = 0; k < 2; k++) {
      const int64_t v = f[k] * w / n;
      at[k] = (int)(v < 0 ? 0 : (v >= w ? w - 1 : v));
    }
  }
  const int din = abs(x - at[0]), dout = abs(x - at[1]);
  if (din > reach && dout > reach) {
    return DRAG_NONE;
  }
  return din < dout || (din == dout && x <= at[0]) ? DRAG_FADE_IN
                                                   : DRAG_FADE_OUT;
}

/* how far down the waveform the pointer is, in its heights (a pixel's
 * in the picture): a curve's drag reads how far it moved */
static double pointer_y(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r) {
  int cw = 0, ch = 0;
  const int h = daw_screen_clip_wave_h(s);
  if (daw_screen_detail_on(s) && m->py >= 0 &&
      ctui_drawn_cell_px(&cw, &ch) == 0 && ch > 0) {
    return (double)m->py / (double)(h * ch);
  }
  return (double)r / (double)h;
}

/* control k (a fade or a curve) to v by a drag: a run of them one undo */
static void drag_set(SCREEN *s, int k, double v) {
  DAW_CLIP *c = s->roll_clip;
  daw_edit_begin(s->h, NAMES[k],
                 ((uint64_t)(uintptr_t)c * 31u) ^ (s->gesture << 3) ^
                     (uint64_t)(k + 1));
  if (k == CV_FADE_IN || k == CV_FADE_OUT) {
    int64_t *f = k == CV_FADE_IN ? &c->fade_in : &c->fade_out;
    daw_edit_touch(s->h, f, sizeof *f);
    *f = (int64_t)v;
  } else {
    float *g = k == CV_CURVE_IN ? &c->curve_in : &c->curve_out;
    daw_edit_touch(s->h, g, sizeof *g);
    *g = curve_held(roundf((float)v * 100.0f) / 100.0f);
  }
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

/* a fade's handle or curve picked up (DRAG_*): its control selected */
static void drag_start(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                       int what) {
  const DAW_CLIP *c = s->roll_clip;
  s->cv_mdrag = what;
  s->cv_sel = what == DRAG_FADE_IN    ? CV_FADE_IN
              : what == DRAG_FADE_OUT ? CV_FADE_OUT
              : what == DRAG_CURVE_IN ? CV_CURVE_IN
                                      : CV_CURVE_OUT;
  s->cv_y0 = pointer_y(s, m, r);
  s->cv_curve0 = what == DRAG_CURVE_IN ? c->curve_in : c->curve_out;
  s->gesture++;
  ctui_pointer_shape(what == DRAG_CURVE_IN || what == DRAG_CURVE_OUT
                         ? "ns-resize"
                         : "ew-resize");
}

/* a fade or curve's drag moved to the pointer: a fade ends under it (no
 * further than the clip), a curve rises with it -- the waveform's height
 * up is +2 */
static void drag_fade(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                      int col) {
  const DAW_CLIP *c = s->roll_clip;
  const int64_t n = daw_screen_clip_frames(s, c);
  const int64_t f = pointer_frame(s, m, c, col);
  switch (s->cv_mdrag) {
  case DRAG_FADE_IN:
    if (f != c->fade_in) {
      drag_set(s, CV_FADE_IN, (double)f);
    }
    break;
  case DRAG_FADE_OUT:
    if (n - f != c->fade_out) {
      drag_set(s, CV_FADE_OUT, (double)(n - f));
    }
    break;
  default: {
    const int in = s->cv_mdrag == DRAG_CURVE_IN;
    const double v = s->cv_curve0 + 2.0 * (s->cv_y0 - pointer_y(s, m, r));
    const float was = in ? c->curve_in : c->curve_out;
    if (curve_held(roundf((float)v * 100.0f) / 100.0f) != was) {
      drag_set(s, in ? CV_CURVE_IN : CV_CURVE_OUT, v);
    }
    break;
  }
  }
}

/* the whole sample's frame under the pointer, 0 .. its frames */
static int64_t whole_frame(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                           const DAW_CLIP *c, int col) {
  const int64_t total = (int64_t)c->sample->total, w = s->area_w - 2;
  int x;
  int64_t f;
  if (daw_screen_detail_px(s, m, &x)) {
    f = (int64_t)llround(daw_screen_detail_frame(s, x));
  } else {
    f = (total * (col - (s->area_col + 1)) + total / 2) / w;
  }
  return f < 0 ? 0 : (f > total ? total : f);
}

/* the whole sample's handle under the pointer: DRAG_START, _END, or
 * DRAG_NONE -- the nearer, a cell's (6 px') reach */
static int whole_handle(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                        const DAW_CLIP *c, int col) {
  int64_t a, b;
  daw_arr_clip_span(s->p, c, &a, &b);
  int x, at[2], reach;
  if (daw_screen_detail_px(s, m, &x)) {
    reach = 6;
    at[0] = daw_screen_detail_frame_x(s, (double)a);
    at[1] = daw_screen_detail_frame_x(s, (double)b);
  } else {
    x = col - (s->area_col + 1);
    reach = 1;
    at[0] = whole_cell(s, c, a);
    at[1] = whole_cell(s, c, b - 1);
  }
  const int da = abs(x - at[0]), db = abs(x - at[1]);
  if (da > reach && db > reach) {
    return DRAG_NONE;
  }
  return da < db || (da == db && x <= at[0]) ? DRAG_START : DRAG_END;
}

/* the start or end dragged to the frame under the pointer: one undo */
static void drag_span(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int col) {
  DAW_CLIP *c = s->roll_clip;
  DAW_TRACK *t = daw_screen_track(s);
  const int k = s->cv_mdrag == DRAG_START ? CV_START : CV_END;
  if (!t) {
    return;
  }
  const int64_t f = whole_frame(s, m, c, col);
  daw_edit_begin(s->h, NAMES[k],
                 ((uint64_t)(uintptr_t)c * 31u) ^ (s->gesture << 3) ^
                     (uint64_t)(k + 1));
  if (k == CV_START) {
    daw_arr_clip_start(s->h, s->p, t, c, f);
  } else {
    daw_arr_clip_stop(s->h, s->p, t, c, f);
  }
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

int daw_screen_clip_mdrag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                          int col) {
  DAW_CLIP *c = s->roll_clip;
  const int marker = s->cv_mdrag == DRAG_MARKER;
  if (!c || !c->sample ||
      (marker && (s->cv_marker < 0 || (size_t)s->cv_marker >= c->n_markers))) {
    s->cv_mdrag = 0;
    return 1;
  }
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
    if (s->cv_mdrag == DRAG_START || s->cv_mdrag == DRAG_END) {
      drag_span(s, m, col);
      return 1;
    }
    if (!marker) {
      drag_fade(s, m, r, col);
      return 1;
    }
    const int64_t t = pointer_tick(s, m, c, col);
    if (t != c->start + c->markers[s->cv_marker].tick) {
      marker_move(s, t);
    }
    return 1;
  }
  if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
    s->cv_mdrag = 0;
    s->gesture++;
    ctui_pointer_shape("default");
  }
  return 1;
}

int daw_screen_clip_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                          int col) {
  DAW_CLIP *c = s->roll_clip;
  const int wave =
      r >= s->area_row + 1 && r < s->area_row + 1 + daw_screen_clip_wave_h(s);
  const int top = r == s->area_row + 1;
  if (m->action == CTUI_MOUSE_PRESS && wave && s->cv_whole) {
    const int k = m->button == 0 ? whole_handle(s, m, c, col) : DRAG_NONE;
    if (k) { /* [ or ]: dragged */
      s->cv_mdrag = k;
      s->cv_sel = k == DRAG_START ? CV_START : CV_END;
      s->gesture++;
      ctui_pointer_shape("ew-resize");
    }
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS && wave) {
    const int k = c->warp ? pointer_marker(s, m, c, col) : -1;
    if (k >= 0 && m->button == 2) { /* a right click: taken out */
      marker_delete(s, k);
      return 1;
    }
    if (k >= 0 && m->button == 0 && top) {
      s->cv_marker = k; /* picked, and dragged as the mouse moves */
      s->cv_mdrag = DRAG_MARKER;
      s->gesture++;
      ctui_pointer_shape("ew-resize");
      return 1;
    }
    const int fade = m->button == 0 && top ? pointer_fade(s, m, c, col) : 0;
    if (fade) { /* a fade's handle: its length dragged */
      drag_start(s, m, r, fade);
      return 1;
    }
    if (m->button == 0) {
      const long long t = daw_screen_now_ms();
      if (c->warp && t - s->click_ms < DOUBLE_MS &&
          abs(col - s->click_col) <= 1) {
        marker_add(s, pointer_tick(s, m, c, col));
        s->click_ms = 0;
        return 1;
      }
      s->click_ms = t;
      s->click_col = col;
      s->cv_marker = -1;
      /* inside a fade: its curve dragged up or down */
      const int64_t f = pointer_frame(s, m, c, col);
      const int64_t n = daw_screen_clip_frames(s, c);
      if (f < c->fade_in) {
        drag_start(s, m, r, DRAG_CURVE_IN);
        return 1;
      }
      if (f > n - c->fade_out) {
        drag_start(s, m, r, DRAG_CURVE_OUT);
        return 1;
      }
    }
  }
  int at[CV_N][3] = {{0}};
  controls(s, NULL, s->roll_clip, at);
  int under = -1;
  for (int k = 0; k < CV_N; k++) {
    under = r == at[k][2] && col >= at[k][0] && col <= at[k][1] ? k : under;
  }
  if (m->action == CTUI_MOUSE_SCROLL) {
    /* sideways (a tilt): along the zoomed waveform, as shift+wheel */
    if (wave && daw_screen_detail_on(s) && m->scroll_x) {
      daw_screen_detail_scroll(s, m->scroll_x / (double)CTUI_SCROLL_CLICK);
    }
    return 1;
  }
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int up = m->action == CTUI_MOUSE_SCROLL_UP;
    if (wave && daw_screen_detail_on(s) &&
        (m->mods & (CTUI_MOD_CTRL | CTUI_MOD_SHIFT | CTUI_MOD_ALT))) {
      int x = -1;
      if (m->mods & CTUI_MOD_ALT) {
        daw_screen_wave_zoom(s, up);
      } else if (m->mods & CTUI_MOD_CTRL) {
        daw_screen_detail_px(s, m, &x);
        daw_screen_detail_zoom(s, up, x);
      } else {
        daw_screen_detail_scroll(s, up ? -1 : 1);
      }
      return 1;
    }
    if (under >= 0 && under != s->cv_sel) {
      s->cv_sel = under;
      s->gesture++;
    }
    move(s, s->cv_sel, m->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1,
         (m->mods & CTUI_MOD_SHIFT) != 0);
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS && under >= 0) {
    s->cv_sel = under;
    s->gesture++;
    if ((under >= CV_REV || under == CV_MODE || under == CV_FORMANT) &&
        m->button == 0) { /* a switch: flipped */
      move(s, under, 1, 0);
      s->gesture++;
    }
  }
  return 1;
}
