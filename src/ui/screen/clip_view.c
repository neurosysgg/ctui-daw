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
static float curve_held(float value) {
  return value < -DAW_CLIP_CURVE_MAX  ? -DAW_CLIP_CURVE_MAX
         : value > DAW_CLIP_CURVE_MAX ? DAW_CLIP_CURVE_MAX
                                      : value;
}

/* the frames the clip plays: its length, or up to the sample's end */
int64_t daw_screen_clip_frames(const SCREEN *screen, const DAW_CLIP *clip) {
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  const int64_t frame = daw_tempo_map_frame(tempo_map, clip->start);
  int64_t count = daw_tempo_map_frame(tempo_map, daw_clip_end(clip)) - frame;
  const int64_t left = daw_clip_sample_end(clip, tempo_map) - frame;

  return left < count ? left : count;
}

/* the BPM a clip of `count` frames would be warped at: its guess, else 120 */
static uint32_t guessed(const SCREEN *screen, int64_t count) {
  const uint32_t bpm =
      daw_clip_guess_bpm(count > 0 ? (uint64_t)count : 0, screen->p->rate);
  return bpm ? bpm : 120000u;
}

static void value_text(const SCREEN *screen, const DAW_CLIP *clip, int idx,
                       char *buf, size_t cap) {
  if (idx >= CV_REV) {
    snprintf(buf, cap, "%s", clip->fx & FX[idx - CV_REV] ? "on" : "");
  }

  else if (idx == CV_GAIN) {
    snprintf(buf, cap, "%+.1f dB", (double)clip->gain);
  }

  else if (idx == CV_START || idx == CV_END) {
    int64_t a;
    int64_t b;
    daw_arr_clip_span(screen->p, clip, &a, &b);
    snprintf(buf, cap, "%.3f s",
             (double)(idx == CV_START ? a : b) / screen->p->rate);
  }

  else if (idx == CV_CURVE_IN || idx == CV_CURVE_OUT) {
    const float curve = idx == CV_CURVE_IN ? clip->curve_in : clip->curve_out;
    if (curve == 0.0f) {
      snprintf(buf, cap, "lin");
    }

    else {
      snprintf(buf, cap, "%+.2f", (double)curve);
    }
  }

  else if (idx == CV_WARP) {
    snprintf(buf, cap, "%s", clip->warp ? "On" : "Off");
  }

  else if (idx == CV_MODE) {
    snprintf(buf, cap, "%s", clip->tonal ? "Tonal" : "Re-Pitch");
  }

  else if (idx == CV_PITCH) {
    /* semitones, cents the fraction */
    const int32_t a = clip->transpose < 0 ? -clip->transpose : clip->transpose;
    snprintf(buf, cap, "%c%d.%02d st", clip->transpose < 0 ? '-' : '+',
             (int)(a / 100), (int)(a % 100));
  }

  else if (idx == CV_FORMANT) {
    snprintf(buf, cap, "%s", clip->formants ? "kept" : "");
  }

  else if (idx == CV_BPM) {
    if (clip->bpm_milli) {
      snprintf(buf, cap, "%.2f", clip->bpm_milli / 1000.0);
    }

    else {
      snprintf(buf, cap, "-");
    }
  }

  else {
    const int64_t fade = idx == CV_FADE_IN ? clip->fade_in : clip->fade_out;
    snprintf(buf, cap, "%.0f ms", (double)fade * 1000.0 / screen->p->rate);
  }
}

/* the controls' cells: each name and value, its width */
static void cells(const SCREEN *screen, const DAW_CLIP *clip,
                  char cell[CV_N][64], int width[CV_N]) {
  for (int k = 0; k < CV_N; k++) {
    char value[32];
    value_text(screen, clip, k, value, sizeof value);
    snprintf(cell[k], sizeof cell[k], value[0] ? " %s %s " : " %s ", NAMES[k],
             value);
    width[k] = (int)strlen(cell[k]);
  }
}

/* the most rows the controls take: three in a tall view, two, one */
static int ctl_most(const SCREEN *screen) {
  return screen->area_h >= 12 ? 3 : screen->area_h >= 6 ? 2 : 1;
}

/* the controls laid out in rows at the view's foot, filled in order as
 * far as each fits, the last taking the rest: each row's first control
 * into first (first[rows] = CV_N); how many rows */
static int ctl_layout(const SCREEN *screen, const int width[CV_N],
                      int first[4]) {
  const int room = screen->area_w - 2;
  const int most = ctl_most(screen);
  int rows = 1;
  int used = -2;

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

static int ctl_rows(const SCREEN *screen, const DAW_CLIP *clip) {
  char cell[CV_N][64];
  int width[CV_N];
  int first[4];

  if (!clip) {
    return 1;
  }

  cells(screen, clip, cell, width);
  return ctl_layout(screen, width, first);
}

int daw_screen_clip_wave_h(const SCREEN *screen) {
  const int h = screen->area_h - 1 - ctl_rows(screen, screen->roll_clip);
  return h > 0 ? h : 1;
}

/* the controls' rows: each name and value, its row and first and last
 * column into at (for the mouse; -1 slid off); the selected one's row
 * from the first that lets it fit */
static void controls(SCREEN *screen, CTUI_COMPOSITOR *comp,
                     const DAW_CLIP *clip, int at[CV_N][3]) {
  char cell[CV_N][64];
  int width[CV_N];
  int start[4];
  cells(screen, clip, cell, width);
  const int rows = ctl_layout(screen, width, start);
  const int room = screen->area_w - 2;
  const int foot = screen->area_row + screen->area_h - 1;

  for (int r = 0; r < rows; r++) {
    const int lo = start[r];
    const int hi = start[r + 1];
    const int row = foot - (rows - 1) + r;
    int first = lo;

    if (screen->cv_sel >= lo && screen->cv_sel < hi) {
      int span = 0;
      for (int k = lo; k <= screen->cv_sel; k++) {
        span += width[k] + (k > lo ? 2 : 0);
      }

      while (first < screen->cv_sel && span > room) {
        span -= width[first++] + 2;
      }
    }

    int x = screen->area_col + 1;
    for (int k = lo; k < hi; k++) {
      at[k][0] = at[k][1] = -1;
      at[k][2] = row;

      if (k < first) {
        continue;
      }

      if (comp) {
        daw_screen_put_cut(screen, comp, row, x, cell[k],
                           screen->area_col + screen->area_w - x,
                           k == screen->cv_sel ? &screen->sel
                           : (k >= CV_REV && clip->fx & FX[k - CV_REV]) ||
                                   (k == CV_MODE && clip->tonal) ||
                                   (k == CV_FORMANT && clip->formants)
                               ? &screen->accent
                               : &screen->text);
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
  }

  else {
    snprintf(out, cap, "%s", name);
  }
}

/* the waveform's cell of timeline `tick`, -1 off it */
static int cell_of(const SCREEN *screen, const DAW_CLIP *clip, int64_t tick) {
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  const int64_t frames = daw_screen_clip_frames(screen, clip);
  const int64_t w = screen->area_w - 2;
  const int64_t frame = daw_tempo_map_frame(tempo_map, tick) -
                        daw_tempo_map_frame(tempo_map, clip->start);

  if (frames <= 0 || frame < 0 || frame >= frames) {
    return -1;
  }

  return (int)(frame * w / frames);
}

/* the timeline tick under screen column col of the waveform, on a 16th
 * unless free, inside the clip */
static int64_t tick_at(const SCREEN *screen, const DAW_CLIP *clip, int col,
                       int free) {
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  const int64_t frames = daw_screen_clip_frames(screen, clip);
  const int64_t w = screen->area_w - 2;
  const int64_t x = col - (screen->area_col + 1);
  const int64_t frame = daw_tempo_map_frame(tempo_map, clip->start) +
                        (frames * x + frames / 2) / w;
  int64_t tick = daw_tempo_map_tick(tempo_map, frame);

  if (!free) {
    tick = (tick + MARK_GRID / 2) / MARK_GRID * MARK_GRID;
  }

  const int64_t end = daw_clip_end(clip);
  return tick < clip->start ? clip->start : tick >= end ? end - 1 : tick;
}

/* the marker drawn at screen column col (one cell either side), -1 */
static int marker_at(const SCREEN *screen, const DAW_CLIP *clip, int col) {
  int best = -1;
  int d = 2;

  for (size_t i = 0; clip->warp && i < clip->n_markers; i++) {
    const int x = cell_of(screen, clip, clip->start + clip->markers[i].tick);
    const int e = x < 0 ? 99 : abs(x + screen->area_col + 1 - col);

    if (e < d) {
      d = e;
      best = (int)i;
    }
  }

  return best;
}

/* a marker added at tick, picked; an undo of its own */
static void marker_add(SCREEN *screen, int64_t tick) {
  DAW_CLIP *clip = screen->roll_clip;
  if (!clip->warp) {
    snprintf(screen->msg, sizeof screen->msg,
             "Warp markers: turn its Warp on first.");
    return;
  }

  screen->gesture++;
  daw_edit_begin(screen->h, "Add Warp Marker", 0);
  const int i = daw_arr_marker_add(screen->h, screen->p, clip, tick);

  daw_screen_done(screen);
  if (i >= 0) {
    screen->cv_marker = i;
    daw_screen_clips_changed(screen);
  }
}

/* the picked marker to tick (a drag's or a key's run: one undo) */
static void marker_move(SCREEN *screen, int64_t tick) {
  DAW_CLIP *clip = screen->roll_clip;
  daw_edit_begin(screen->h, "Move Warp Marker",
                 ((uint64_t)(uintptr_t)clip * 31u) ^ (screen->gesture << 3) ^
                     7u);
  daw_arr_marker_move(screen->h, screen->p, clip, (size_t)screen->cv_marker,
                      tick);
  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
}

static void marker_delete(SCREEN *screen, int i) {
  screen->gesture++;
  daw_edit_begin(screen->h, "Delete Warp Marker", 0);
  daw_arr_marker_delete(screen->h, screen->p, screen->roll_clip, (size_t)i);
  daw_screen_done(screen);
  screen->cv_marker = -1;
  daw_screen_clips_changed(screen);
}

/* the whole sample's cell of `frame` (a cell short of the edge at its
 * end) */
static int whole_cell(const SCREEN *screen, const DAW_CLIP *clip,
                      int64_t frame) {
  const int64_t total = (int64_t)clip->sample->total;
  const int64_t w = screen->area_w - 2;
  const int64_t x = total > 0 ? frame * w / total : 0;

  return (int)(x < 0 ? 0 : (x >= w ? w - 1 : x));
}

/* the whole sample as braille (no pictures): what the clip plays lit, at
 * its level, the rest dim; [ and ] at its ends */
static void whole_view(SCREEN *screen, CTUI_COMPOSITOR *comp,
                       const DAW_CLIP *clip) {
  const int w = screen->area_w - 2;
  const int h = daw_screen_clip_wave_h(screen);
  const int x0 = screen->area_col + 1;
  const int64_t total = (int64_t)clip->sample->total;
  static unsigned char bits[1 << 16];

  if (w * h > (int)sizeof bits || total <= 0 || !clip->sample->peaks) {
    return;
  }

  int64_t a;
  int64_t b;
  daw_arr_clip_span(screen->p, clip, &a, &b);
  memset(bits, 0, (size_t)w * (size_t)h);
  const int dots_h = h * 4;
  const float mid = (float)(dots_h - 1) * 0.5f;
  const float level = daw_clip_level(clip);

  for (int x = 0; x < 2 * w; x++) {
    const int64_t f0 = total * x / (2 * w);
    int64_t frame1 = total * (x + 1) / (2 * w);
    frame1 = frame1 > f0 ? frame1 : f0 + 1;
    DAW_LANE_COLUMN col;

    if (!daw_lane_clip_column(clip, f0, frame1, &col)) {
      continue;
    }

    const float lo = col.lo * level < -1.0f ? -1.0f : col.lo * level;
    const float hi = col.hi * level > 1.0f ? 1.0f : col.hi * level;
    const int y0 = (int)lroundf(mid - hi * mid);
    const int y1 = (int)lroundf(mid - lo * mid);

    for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < dots_h; y++) {
      static const unsigned L[4] = {0x01, 0x02, 0x04, 0x40};
      static const unsigned R[4] = {0x08, 0x10, 0x20, 0x80};

      bits[(y / 4) * w + x / 2] |=
          (unsigned char)((x & 1) ? R[y % 4] : L[y % 4]);
    }
  }

  const CTUI_CELL lit =
      screen->look_on
          ? daw_screen_rgb(daw_screen_track_rgb(screen, screen->track),
                           daw_ui_pal_get(DAW_PAL_PANEL), 0)
          : screen->text;
  for (int r = 0; r < h; r++) {
    for (int x = 0; x < w; x++) {
      const unsigned bit = bits[r * w + x];
      const int64_t fc = total * (2 * x + 1) / (2 * w);
      char glyph[4] = " ";

      if (bit) {
        glyph[0] = (char)0xe2;
        glyph[1] = (char)(0xa0 + (bit >> 6));
        glyph[2] = (char)(0x80 + (bit & 0x3f));
        glyph[3] = '\0';
      }

      daw_screen_put(screen, comp, screen->area_row + 1 + r, x0 + x, glyph,
                     fc >= a && fc < b ? &lit : &screen->dim);
    }
  }

  const int xa = whole_cell(screen, clip, a);
  const int xb = whole_cell(screen, clip, b - 1);

  for (int r = 0; r < h; r += h - 1 > 0 ? h - 1 : 1) {
    daw_screen_put(screen, comp, screen->area_row + 1 + r, x0 + xa, "[",
                   screen->cv_mdrag == DRAG_START ? &screen->sel
                                                  : &screen->accent);
    daw_screen_put(screen, comp, screen->area_row + 1 + r, x0 + xb, "]",
                   screen->cv_mdrag == DRAG_END ? &screen->sel
                                                : &screen->accent);
  }
}

void daw_screen_clip_view(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  const DAW_CLIP *clip = screen->roll_clip;
  const int rows = screen->area_h;
  const int w = screen->area_w - 2;
  const int x0 = screen->area_col + 1;

  if (!clip || !clip->sample || rows < 3 || w < 8) {
    return;
  }

  const DAW_SAMPLE *sample = clip->sample;
  char name[256];
  shown_name(sample->path, name, sizeof name);
  const int64_t frames = daw_screen_clip_frames(screen, clip);
  char info[512];
  char mark[96] = "";

  if (screen->cv_marker >= 0 && (size_t)screen->cv_marker < clip->n_markers) {
    const DAW_WARP_MARKER *marker = &clip->markers[screen->cv_marker];
    int64_t bar;
    int64_t beat;
    int64_t rest;
    daw_tempo_map_bbt(&screen->p->tempo, clip->start + marker->tick, &bar,
                      &beat, &rest);
    snprintf(mark, sizeof mark, "  marker %d/%zu: %lld.%lld.%03lld = %.3f s",
             screen->cv_marker + 1, clip->n_markers, (long long)bar,
             (long long)beat, (long long)rest,
             (double)marker->frame / sample->rate);
  }

  else if (clip->warp && clip->n_markers) {
    snprintf(mark, sizeof mark, "  %zu marker%s", clip->n_markers,
             clip->n_markers == 1 ? "" : "s");
  }

  char zoomed[64];
  daw_screen_detail_status(screen, zoomed, sizeof zoomed);

  if (screen->cv_whole) {
    int64_t a;
    int64_t b;
    daw_arr_clip_span(screen->p, clip, &a, &b);
    snprintf(info, sizeof info,
             "%s  %u Hz %s  the whole %.2f s, it plays %.3f .. %.3f s%s  "
             "(shift+W: the clip, shift+C: crop)",
             name, sample->rate, sample->channels == 2 ? "stereo" : "mono",
             (double)sample->total / screen->p->rate,
             (double)a / screen->p->rate, (double)b / screen->p->rate, zoomed);
  }

  else {
    /* a render being made (engine/tonal.h): Re-Pitch meanwhile */
    const char *how = !clip->warp   ? ""
                      : clip->tonal ? "  warped: Tonal"
                                    : "  warped: Re-Pitch";
    snprintf(info, sizeof info, "%s  %u Hz %s  %.2f s from %.3f s%s%s%s%s",
             name, sample->rate, sample->channels == 2 ? "stereo" : "mono",
             (double)frames / screen->p->rate,
             (double)clip->offset / screen->p->rate, how,
             daw_tonal_needs(clip) && !clip->render ? " (rendering...)" : "",
             mark, zoomed);
  }

  daw_screen_put_cut(screen, comp, screen->area_row, x0, info, w, &screen->dim);
  int at[CV_N][3] = {{0}};

  controls(screen, comp, clip, at);

  if (daw_screen_detail_on(screen)) {
    return; /* the image has it (detail_view.c) */
  }

  if (screen->cv_whole) {
    whole_view(screen, comp, clip);
    return;
  }

  /* the waveform: from row 1 down to the controls, braille, two half
   * columns a cell */
  const int h = daw_screen_clip_wave_h(screen);
  const int dots_h = h * 4;
  static unsigned char bits[1 << 16];

  if (w * h > (int)sizeof bits || frames <= 0 || !sample->peaks) {
    return;
  }

  memset(bits, 0, (size_t)w * (size_t)h);
  const float mid = (float)(dots_h - 1) * 0.5f;
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  const int64_t frame = daw_tempo_map_frame(tempo_map, clip->start);
  const int rendered = daw_lane_clip_render(clip) != NULL;

  for (int x = 0; x < 2 * w; x++) {
    const int64_t t0 = frames * x / (2 * w);
    const int64_t t1 = frames * (x + 1) / (2 * w);
    float lo;
    float hi;

    if (rendered) {
      /* its render's own frames (engine/tonal.h) */
      if (!daw_lane_render_range(clip, t0, t1 > t0 ? t1 : t0 + 1, &lo, &hi)) {
        continue;
      }
    }

    else {
      /* the sample's frames under the column (a warped clip's at its
       * speed) */
      const int64_t f0 = (int64_t)daw_clip_source(clip, tempo_map, frame + t0);
      int64_t frame1 = (int64_t)daw_clip_source(
          clip, tempo_map, frame + (t1 > t0 ? t1 : t0 + 1));

      frame1 = frame1 > f0 ? frame1 : f0 + 1;
      if (!daw_lane_peak_range(sample, f0, frame1, &lo, &hi)) {
        continue;
      }
    }

    const float gain = daw_lane_clip_gain(clip, t0, frames);
    lo = lo * gain < -1.0f ? -1.0f : lo * gain;
    hi = hi * gain > 1.0f ? 1.0f : hi * gain;
    const int y0 = (int)lroundf(mid - hi * mid);
    const int y1 = (int)lroundf(mid - lo * mid);

    for (int y = y0; y <= y1; y++) {
      static const unsigned L[4] = {0x01, 0x02, 0x04, 0x40};
      static const unsigned R[4] = {0x08, 0x10, 0x20, 0x80};

      bits[(y / 4) * w + x / 2] |=
          (unsigned char)((x & 1) ? R[y % 4] : L[y % 4]);
    }
  }

  const CTUI_CELL style =
      screen->look_on
          ? daw_screen_rgb(daw_screen_track_rgb(screen, screen->track),
                           daw_ui_pal_get(DAW_PAL_PANEL), 0)
          : screen->text;
  for (int r = 0; r < h; r++) {
    for (int x = 0; x < w; x++) {
      const unsigned b = bits[r * w + x];
      char glyph[4] = " ";

      if (b) {
        glyph[0] = (char)0xe2;
        glyph[1] = (char)(0xa0 + (b >> 6));
        glyph[2] = (char)(0x80 + (b & 0x3f));
        glyph[3] = '\0';
      }

      daw_screen_put(screen, comp, screen->area_row + 1 + r, x0 + x, glyph,
                     &style);
    }
  }

  /* its fades' handles: where each ends inside the clip */
  for (int k = 0; k < 2; k++) {
    const int64_t fade = k ? frames - clip->fade_out : clip->fade_in;
    int x = (int)(fade * w / frames);
    x = x < 0 ? 0 : (x >= w ? w - 1 : x);
    const int held = screen->cv_mdrag == (k ? DRAG_FADE_OUT : DRAG_FADE_IN) ||
                     screen->cv_mdrag == (k ? DRAG_CURVE_OUT : DRAG_CURVE_IN);

    daw_screen_put(screen, comp, screen->area_row + 1, x0 + x, "◆",
                   held ? &screen->sel : &screen->accent);
  }

  /* its warp markers over the waveform's top row */
  for (size_t i = 0; clip->warp && i < clip->n_markers; i++) {
    const int x = cell_of(screen, clip, clip->start + clip->markers[i].tick);
    if (x >= 0) {
      daw_screen_put(screen, comp, screen->area_row + 1, x0 + x, "▼",
                     (int)i == screen->cv_marker ? &screen->sel
                                                 : &screen->accent);
    }
  }
}

/* control `idx` of the clip moved dir steps (fine: smaller ones), or put
 * back (dir 0); a run of them one undo */
static void move(SCREEN *screen, int idx, int dir, int fine) {
  DAW_CLIP *clip = screen->roll_clip;
  const int64_t frames = daw_screen_clip_frames(screen, clip);

  daw_edit_begin(screen->h, NAMES[idx],
                 ((uint64_t)(uintptr_t)clip * 31u) ^ (screen->gesture << 3) ^
                     (uint64_t)(idx + 1));
  if (idx >= CV_REV) {
    /* flipped; put back: off */
    const uint32_t bit = FX[idx - CV_REV];
    if (dir || (clip->fx & bit)) {
      if (idx != CV_REV) {
        daw_edit_touch(screen->h, &clip->fx, sizeof clip->fx);
        clip->fx ^= bit;
      }

      else if (!daw_arr_clip_reverse(screen->h, screen->p, clip)) {
        snprintf(screen->msg, sizeof screen->msg,
                 "Reverse: its length isn't known yet.");
      }
    }
  }

  else if (idx == CV_GAIN) {
    daw_edit_touch(screen->h, &clip->gain, sizeof clip->gain);
    float gain = dir ? clip->gain + (float)dir * (fine ? 0.1f : 0.5f) : 0.0f;

    gain = roundf(gain * 10.0f) / 10.0f;
    clip->gain =
        gain < GAIN_MIN ? GAIN_MIN : (gain > GAIN_MAX ? GAIN_MAX : gain);
  }

  else if (idx == CV_START || idx == CV_END) {
    /* 10 ms, 1; put back: all */
    DAW_TRACK *track = daw_screen_track(screen);
    int64_t a;
    int64_t b;
    daw_arr_clip_span(screen->p, clip, &a, &b);

    const int64_t step = (int64_t)screen->p->rate / (fine ? 1000 : 100);
    if (track && idx == CV_START) {
      daw_arr_clip_start(screen->h, screen->p, track, clip,
                         dir ? a + dir * step : 0);
    }

    else if (track) {
      daw_arr_clip_stop(screen->h, screen->p, track, clip,
                        dir ? b + dir * step : (int64_t)clip->sample->total);
    }
  }

  else if (idx == CV_CURVE_IN || idx == CV_CURVE_OUT) {
    float *values = idx == CV_CURVE_IN ? &clip->curve_in : &clip->curve_out;
    daw_edit_touch(screen->h, values, sizeof *values);
    const float gain =
        dir ? *values + (float)dir * (fine ? 0.01f : 0.05f) : 0.0f;

    *values = curve_held(roundf(gain * 100.0f) / 100.0f);
  }

  else if (idx == CV_WARP) {
    /* on (Re-Pitch) or off; on: a BPM first */
    daw_edit_touch(screen->h, &clip->warp, sizeof clip->warp);
    daw_edit_touch(screen->h, &clip->bpm_milli, sizeof clip->bpm_milli);
    clip->warp = dir ? !clip->warp : 0;

    if (clip->warp && !clip->bpm_milli) {
      clip->bpm_milli = guessed(screen, frames);
    }
  }

  else if (idx == CV_MODE) {
    /* Tonal or Re-Pitch; Tonal: warped too */
    daw_edit_touch(screen->h, &clip->tonal, sizeof clip->tonal);
    daw_edit_touch(screen->h, &clip->warp, sizeof clip->warp);
    daw_edit_touch(screen->h, &clip->bpm_milli, sizeof clip->bpm_milli);
    clip->tonal = dir ? !clip->tonal : 0;

    if (clip->tonal && !clip->warp) {
      clip->warp = 1;
      clip->bpm_milli =
          clip->bpm_milli ? clip->bpm_milli : guessed(screen, frames);
    }
  }

  else if (idx == CV_PITCH) {
    /* a semitone, a cent; put back: none */
    daw_edit_touch(screen->h, &clip->transpose, sizeof clip->transpose);
    int32_t value = dir ? clip->transpose + dir * (fine ? 1 : 100) : 0;

    value = value < -DAW_CLIP_TRANSPOSE_MAX  ? -DAW_CLIP_TRANSPOSE_MAX
            : value > DAW_CLIP_TRANSPOSE_MAX ? DAW_CLIP_TRANSPOSE_MAX
                                             : value;
    clip->transpose = value;
  }

  else if (idx == CV_FORMANT) {
    /* kept or not; put back: not */
    daw_edit_touch(screen->h, &clip->formants, sizeof clip->formants);
    clip->formants = dir ? !clip->formants : 0;
  }

  else if (idx == CV_BPM) {
    /* its audio's tempo: a whole BPM, a hundredth */
    daw_edit_touch(screen->h, &clip->bpm_milli, sizeof clip->bpm_milli);
    int64_t b = clip->bpm_milli ? clip->bpm_milli : guessed(screen, frames);

    b = dir ? b + dir * (fine ? 10 : 1000) : guessed(screen, frames);
    b = fine || !dir ? b / 10 * 10 : (b + 500) / 1000 * 1000;
    clip->bpm_milli = (uint32_t)(b < BPM_MIN   ? BPM_MIN
                                 : b > BPM_MAX ? BPM_MAX
                                               : b);
  }

  else {
    int64_t *fade_in = idx == CV_FADE_IN ? &clip->fade_in : &clip->fade_out;
    daw_edit_touch(screen->h, fade_in, sizeof *fade_in);
    const int64_t ms = screen->p->rate / 1000;
    int64_t value = dir ? *fade_in + dir * (fine ? 1 : 10) * ms
                        : (int64_t)screen->p->rate * DAW_CLIP_FADE_MS / 1000;

    value = dir ? value / ms * ms : value; /* on whole ms */
    *fade_in = value < 0 ? 0 : (value > frames ? frames : value);
  }

  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
}

/* its BPM doubled or halved (Ableton's x2, :2), an undo of its own */
static void bpm_scale(SCREEN *screen, int up) {
  DAW_CLIP *clip = screen->roll_clip;
  const uint32_t bpm_milli =
      clip->bpm_milli ? clip->bpm_milli
                      : guessed(screen, daw_screen_clip_frames(screen, clip));
  const uint64_t value = up ? (uint64_t)bpm_milli * 2 : bpm_milli / 2;

  if (value < BPM_MIN || value > BPM_MAX) {
    snprintf(screen->msg, sizeof screen->msg, "BPM %.2f is past the range.",
             value / 1000.0);
    return;
  }

  screen->gesture++;
  daw_edit_begin(screen->h, up ? "BPM x2" : "BPM /2", 0);
  daw_edit_touch(screen->h, &clip->bpm_milli, sizeof clip->bpm_milli);
  clip->bpm_milli = (uint32_t)value;
  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
}

/* the markers' keys (1 taken) */
static int marker_key(SCREEN *screen,
                      const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  DAW_CLIP *clip = screen->roll_clip;
  const int picked =
      screen->cv_marker >= 0 && (size_t)screen->cv_marker < clip->n_markers;
  const int alt = (keypress->mods & CTUI_MOD_ALT) != 0;

  if (keypress->type == CTUI_KEY_CHAR && keypress->ch == 'm') {
    const int64_t at = daw_tempo_map_tick(&screen->p->tempo, screen->st.frame);
    marker_add(screen, at >= clip->start && at < daw_clip_end(clip)
                           ? at
                           : clip->start + clip->length / 2);
    return 1;
  }

  if (keypress->type == CTUI_KEY_CHAR &&
      (keypress->ch == ',' || keypress->ch == '.') && clip->n_markers) {
    const int n_markers = (int)clip->n_markers;
    const int step = keypress->ch == '.' ? 1 : -1;

    screen->cv_marker =
        !picked ? (step > 0 ? 0 : n_markers - 1)
                : (screen->cv_marker + step + n_markers) % n_markers;
    screen->gesture++;
    return 1;
  }

  if (!picked) {
    return 0;
  }

  if (alt &&
      (keypress->type == CTUI_KEY_LEFT || keypress->type == CTUI_KEY_RIGHT)) {
    const int64_t step =
        (keypress->mods & CTUI_MOD_SHIFT) ? MARK_GRID / 10 : MARK_GRID;
    marker_move(screen, clip->start + clip->markers[screen->cv_marker].tick +
                            (keypress->type == CTUI_KEY_LEFT ? -step : step));
    return 1;
  }

  if (keypress->type == CTUI_KEY_DELETE ||
      (keypress->type == CTUI_KEY_CHAR &&
       (keypress->ch == 0x7f || keypress->ch == 0x08))) {
    marker_delete(screen, screen->cv_marker);
    return 1;
  }

  if (keypress->type == CTUI_KEY_ESC) {
    screen->cv_marker = -1;
    return 1;
  }

  return 0;
}

/* the whole sample shown or the clip again */
static void whole_toggle(SCREEN *screen) {
  const DAW_CLIP *clip = screen->roll_clip;
  if (!screen->cv_whole && (!clip->sample->total || clip->sample->loading)) {
    snprintf(screen->msg, sizeof screen->msg,
             "The whole sample: its length isn't "
             "known yet.");
    return;
  }

  screen->cv_whole = !screen->cv_whole;
  screen->cv_marker = -1;
  screen->gesture++;
}

void daw_screen_clip_crop(SCREEN *screen, DAW_CLIP *clip) {
  const DAW_SAMPLE *sample = clip ? clip->sample : NULL;
  if (!sample) {
    return;
  }

  const int64_t total = (int64_t)sample->total;
  int64_t a;
  int64_t b;
  daw_arr_clip_span(screen->p, clip, &a, &b);

  if (!total || sample->loading) {
    snprintf(screen->msg, sizeof screen->msg,
             "Crop: its length isn't known yet.");
    return;
  }

  /* what's inside the file: a warped clip may start before it (silence,
   * kept by its offset) */
  a = a < 0 ? 0 : a;
  b = b > total ? total : b;

  if (a <= 0 && b >= total) {
    snprintf(screen->msg, sizeof screen->msg,
             "Crop: it plays the whole file already.");
    return;
  }

  if (b <= a) {
    snprintf(screen->msg, sizeof screen->msg,
             "Crop: it plays none of the file.");
    return;
  }

  /* the file's frames: a reversed clip's span is its mirror's */
  const int64_t from = (clip->fx & DAW_CLIP_REVERSE) ? total - b : a;
  char name[256];
  char path[4096];
  char cache[4096];
  char err[512];

  err[0] = '\0';
  shown_name(sample->path, name, sizeof name);
  char *dot = strrchr(name, '.');

  if (dot && dot != name) {
    *dot = '\0';
  }

  if (!daw_screen_new_file(screen, "cropped", "Crop", name, path,
                           sizeof path)) {
    snprintf(screen->msg, sizeof screen->msg, "Crop: no folder for its file.");
    return;
  }

  if (!daw_wav_crop(sample, (uint64_t)from, (uint64_t)(b - a), path, err,
                    sizeof err)) {
    daw_screen_fail(screen, "Crop: %.600s", err);
    return;
  }

  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    cache[0] = '\0';
  }

  const DAW_SAMPLE *to =
      daw_clip_sample(screen->p, path, cache, DAW_SAMPLE_HEAD, err, sizeof err);
  if (!to) {
    remove(path);
    daw_screen_fail(screen, "Crop: %.600s", err);
    return;
  }

  screen->gesture++;
  daw_edit_begin(screen->h, "Crop", 0);
  daw_arr_clip_crop(screen->h, screen->p, clip, to, a);
  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
  screen->gesture++;
  const char *base = strrchr(path, '/');

  snprintf(screen->msg, sizeof screen->msg, "Cropped: %.3f s into %.300s.",
           (double)(b - a) / screen->p->rate, base ? base + 1 : path);
}

int daw_screen_clip_key(SCREEN *screen,
                        const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  const int fine = (keypress->mods & CTUI_MOD_SHIFT) != 0;
  if (marker_key(screen, keypress)) {
    return 1;
  }

  switch (keypress->type) {
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    screen->cv_sel += keypress->type == CTUI_KEY_LEFT ? -1 : 1;
    screen->cv_sel = screen->cv_sel < 0
                         ? 0
                         : (screen->cv_sel >= CV_N ? CV_N - 1 : screen->cv_sel);
    screen->gesture++;
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    move(screen, screen->cv_sel, keypress->type == CTUI_KEY_UP ? 1 : -1, fine);
    return 1;
  case CTUI_KEY_DELETE:
    screen->gesture++;
    move(screen, screen->cv_sel, 0, 0);
    screen->gesture++;
    return 1;
  case CTUI_KEY_CHAR:
    if (daw_screen_detail_on(screen) && (keypress->mods & CTUI_MOD_ALT) &&
        (keypress->ch == 'g' || keypress->ch == 'G')) {
      daw_screen_wave_log(screen);
      return 1;
    }

    if (daw_screen_detail_on(screen) &&
        (keypress->ch == '-' || keypress->ch == '=' || keypress->ch == '+' ||
         keypress->ch == '0' || keypress->ch == '[' || keypress->ch == ']')) {
      if (keypress->ch == '0') {
        daw_screen_detail_fit(screen);
      }

      else if (keypress->ch == '[' || keypress->ch == ']') {
        daw_screen_detail_scroll(screen, keypress->ch == '[' ? -1 : 1);
      }

      else {
        daw_screen_detail_zoom(screen, keypress->ch != '-', -1);
      }

      return 1;
    }

    if (keypress->ch == 0x7f || keypress->ch == 0x08) {
      screen->gesture++;
      move(screen, screen->cv_sel, 0, 0);
      screen->gesture++;

      return 1;
    }

    if (keypress->ch == '*' || keypress->ch == '/') {
      bpm_scale(screen, keypress->ch == '*');
      return 1;
    }

    if (keypress->ch == 'W' &&
        !(keypress->mods & (CTUI_MOD_CTRL | CTUI_MOD_ALT))) {
      whole_toggle(screen);
      return 1;
    }

    if (keypress->ch == 'C' &&
        !(keypress->mods & (CTUI_MOD_CTRL | CTUI_MOD_ALT))) {
      daw_screen_clip_crop(screen, screen->roll_clip);
      return 1;
    }

    return 0;
  default:
    return 0;
  }
}

/* the tick under the pointer: on a 16th unless shift frees it; in the
 * picture free from a pixel */
static int64_t pointer_tick(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                            const DAW_CLIP *clip, int col) {
  const int free = (mouse->mods & CTUI_MOD_SHIFT) != 0;
  int x;

  if (!daw_screen_detail_px(screen, mouse, &x)) {
    return tick_at(screen, clip, col, free);
  }

  int64_t tick = daw_screen_detail_tick(screen, x);
  if (!free) {
    tick = (tick + MARK_GRID / 2) / MARK_GRID * MARK_GRID;
  }

  const int64_t end = daw_clip_end(clip);
  return tick < clip->start ? clip->start : tick >= end ? end - 1 : tick;
}

/* the marker under the pointer */
static int pointer_marker(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          const DAW_CLIP *clip, int col) {
  int x;
  return daw_screen_detail_px(screen, mouse, &x)
             ? daw_screen_detail_marker(screen, x)
             : marker_at(screen, clip, col);
}

/* the clip's frame (from its start, 0 .. its frames) under the pointer:
 * a pixel's in the picture */
static int64_t pointer_frame(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                             const DAW_CLIP *clip, int col) {
  const int64_t frames = daw_screen_clip_frames(screen, clip);
  const int64_t w = screen->area_w - 2;
  int x;
  int64_t frame;

  if (daw_screen_detail_px(screen, mouse, &x)) {
    frame = (int64_t)llround(daw_screen_detail_frame(screen, x));
  }

  else {
    frame = (frames * (col - (screen->area_col + 1)) + frames / 2) / w;
  }

  return frame < 0 ? 0 : (frame > frames ? frames : frame);
}

/* the fade whose handle is under the pointer (DRAG_FADE_IN, _OUT), the
 * nearer of the two; DRAG_NONE */
static int pointer_fade(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                        const DAW_CLIP *clip, int col) {
  const int64_t frames = daw_screen_clip_frames(screen, clip);
  const int64_t w = screen->area_w - 2;
  int x;
  int reach;
  int at[2];
  const int64_t f[2] = {clip->fade_in, frames - clip->fade_out};

  if (frames <= 0) {
    return DRAG_NONE;
  }

  if (daw_screen_detail_px(screen, mouse, &x)) {
    reach = 6;
    for (int k = 0; k < 2; k++) {
      at[k] = daw_screen_detail_frame_x(screen, (double)f[k]);
    }
  }

  else {
    x = col - (screen->area_col + 1);
    reach = 1;

    for (int k = 0; k < 2; k++) {
      const int64_t value = f[k] * w / frames;
      at[k] = (int)(value < 0 ? 0 : (value >= w ? w - 1 : value));
    }
  }

  const int din = abs(x - at[0]);
  const int dout = abs(x - at[1]);

  if (din > reach && dout > reach) {
    return DRAG_NONE;
  }

  return din < dout || (din == dout && x <= at[0]) ? DRAG_FADE_IN
                                                   : DRAG_FADE_OUT;
}

/* how far down the waveform the pointer is, in its heights (a pixel's
 * in the picture): a curve's drag reads how far it moved */
static double pointer_y(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                        int row) {
  int cell_w = 0;
  int ch = 0;
  const int h = daw_screen_clip_wave_h(screen);

  if (daw_screen_detail_on(screen) && mouse->py >= 0 &&
      ctui_drawn_cell_px(&cell_w, &ch) == 0 && ch > 0) {
    return (double)mouse->py / (double)(h * ch);
  }

  return (double)row / (double)h;
}

/* control `idx` (a fade or a curve) to `value` by a drag: a run of them one
 * undo */
static void drag_set(SCREEN *screen, int idx, double value) {
  DAW_CLIP *clip = screen->roll_clip;
  daw_edit_begin(screen->h, NAMES[idx],
                 ((uint64_t)(uintptr_t)clip * 31u) ^ (screen->gesture << 3) ^
                     (uint64_t)(idx + 1));

  if (idx == CV_FADE_IN || idx == CV_FADE_OUT) {
    int64_t *fade_in = idx == CV_FADE_IN ? &clip->fade_in : &clip->fade_out;
    daw_edit_touch(screen->h, fade_in, sizeof *fade_in);
    *fade_in = (int64_t)value;
  }

  else {
    float *gains = idx == CV_CURVE_IN ? &clip->curve_in : &clip->curve_out;
    daw_edit_touch(screen->h, gains, sizeof *gains);
    *gains = curve_held(roundf((float)value * 100.0f) / 100.0f);
  }

  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
}

/* a fade's handle or curve picked up (DRAG_*): its control selected */
static void drag_start(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                       int row, int what) {
  const DAW_CLIP *clip = screen->roll_clip;
  screen->cv_mdrag = what;
  screen->cv_sel = what == DRAG_FADE_IN    ? CV_FADE_IN
                   : what == DRAG_FADE_OUT ? CV_FADE_OUT
                   : what == DRAG_CURVE_IN ? CV_CURVE_IN
                                           : CV_CURVE_OUT;
  screen->cv_y0 = pointer_y(screen, mouse, row);
  screen->cv_curve0 = what == DRAG_CURVE_IN ? clip->curve_in : clip->curve_out;
  screen->gesture++;
  ctui_pointer_shape(what == DRAG_CURVE_IN || what == DRAG_CURVE_OUT
                         ? "ns-resize"
                         : "ew-resize");
}

/* a fade or curve's drag moved to the pointer: a fade ends under it (no
 * further than the clip), a curve rises with it -- the waveform's height
 * up is +2 */
static void drag_fade(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                      int row, int col) {
  const DAW_CLIP *clip = screen->roll_clip;
  const int64_t frames = daw_screen_clip_frames(screen, clip);
  const int64_t frame = pointer_frame(screen, mouse, clip, col);

  switch (screen->cv_mdrag) {
  case DRAG_FADE_IN:
    if (frame != clip->fade_in) {
      drag_set(screen, CV_FADE_IN, (double)frame);
    }

    break;
  case DRAG_FADE_OUT:
    if (frames - frame != clip->fade_out) {
      drag_set(screen, CV_FADE_OUT, (double)(frames - frame));
    }

    break;
  default: {
    const int in = screen->cv_mdrag == DRAG_CURVE_IN;
    const double value = screen->cv_curve0 +
                         2.0 * (screen->cv_y0 - pointer_y(screen, mouse, row));
    const float was = in ? clip->curve_in : clip->curve_out;

    if (curve_held(roundf((float)value * 100.0f) / 100.0f) != was) {
      drag_set(screen, in ? CV_CURVE_IN : CV_CURVE_OUT, value);
    }

    break;
  }
  }
}

/* the whole sample's frame under the pointer, 0 .. its frames */
static int64_t whole_frame(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                           const DAW_CLIP *clip, int col) {
  const int64_t total = (int64_t)clip->sample->total;
  const int64_t w = screen->area_w - 2;
  int x;
  int64_t frame;

  if (daw_screen_detail_px(screen, mouse, &x)) {
    frame = (int64_t)llround(daw_screen_detail_frame(screen, x));
  }

  else {
    frame = (total * (col - (screen->area_col + 1)) + total / 2) / w;
  }

  return frame < 0 ? 0 : (frame > total ? total : frame);
}

/* the whole sample's handle under the pointer: DRAG_START, _END, or
 * DRAG_NONE -- the nearer, a cell's (6 px') reach */
static int whole_handle(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                        const DAW_CLIP *clip, int col) {
  int64_t a;
  int64_t b;
  daw_arr_clip_span(screen->p, clip, &a, &b);

  int x;
  int at[2];
  int reach;

  if (daw_screen_detail_px(screen, mouse, &x)) {
    reach = 6;
    at[0] = daw_screen_detail_frame_x(screen, (double)a);
    at[1] = daw_screen_detail_frame_x(screen, (double)b);
  }

  else {
    x = col - (screen->area_col + 1);
    reach = 1;
    at[0] = whole_cell(screen, clip, a);
    at[1] = whole_cell(screen, clip, b - 1);
  }

  const int da = abs(x - at[0]);
  const int db = abs(x - at[1]);

  if (da > reach && db > reach) {
    return DRAG_NONE;
  }

  return da < db || (da == db && x <= at[0]) ? DRAG_START : DRAG_END;
}

/* the start or end dragged to the frame under the pointer: one undo */
static void drag_span(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                      int col) {
  DAW_CLIP *clip = screen->roll_clip;
  DAW_TRACK *track = daw_screen_track(screen);
  const int idx = screen->cv_mdrag == DRAG_START ? CV_START : CV_END;

  if (!track) {
    return;
  }

  const int64_t frame = whole_frame(screen, mouse, clip, col);
  daw_edit_begin(screen->h, NAMES[idx],
                 ((uint64_t)(uintptr_t)clip * 31u) ^ (screen->gesture << 3) ^
                     (uint64_t)(idx + 1));

  if (idx == CV_START) {
    daw_arr_clip_start(screen->h, screen->p, track, clip, frame);
  }

  else {
    daw_arr_clip_stop(screen->h, screen->p, track, clip, frame);
  }

  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
}

int daw_screen_clip_mdrag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row, int col) {
  DAW_CLIP *clip = screen->roll_clip;
  const int marker = screen->cv_mdrag == DRAG_MARKER;

  if (!clip || !clip->sample ||
      (marker && (screen->cv_marker < 0 ||
                  (size_t)screen->cv_marker >= clip->n_markers))) {
    screen->cv_mdrag = 0;
    return 1;
  }

  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
    if (screen->cv_mdrag == DRAG_START || screen->cv_mdrag == DRAG_END) {
      drag_span(screen, mouse, col);
      return 1;
    }

    if (!marker) {
      drag_fade(screen, mouse, row, col);
      return 1;
    }

    const int64_t tick = pointer_tick(screen, mouse, clip, col);
    if (tick != clip->start + clip->markers[screen->cv_marker].tick) {
      marker_move(screen, tick);
    }

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
    screen->cv_mdrag = 0;
    screen->gesture++;
    ctui_pointer_shape("default");
  }

  return 1;
}

int daw_screen_clip_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row, int col) {
  DAW_CLIP *clip = screen->roll_clip;
  const int wave = row >= screen->area_row + 1 &&
                   row < screen->area_row + 1 + daw_screen_clip_wave_h(screen);
  const int top = row == screen->area_row + 1;

  if (mouse->action == CTUI_MOUSE_PRESS && wave && screen->cv_whole) {
    const int idx =
        mouse->button == 0 ? whole_handle(screen, mouse, clip, col) : DRAG_NONE;
    if (idx) {
      /* [ or ]: dragged */
      screen->cv_mdrag = idx;
      screen->cv_sel = idx == DRAG_START ? CV_START : CV_END;
      screen->gesture++;
      ctui_pointer_shape("ew-resize");
    }

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_PRESS && wave) {
    const int idx = clip->warp ? pointer_marker(screen, mouse, clip, col) : -1;
    if (idx >= 0 && mouse->button == 2) {
      /* a right click: taken out */
      marker_delete(screen, idx);
      return 1;
    }

    if (idx >= 0 && mouse->button == 0 && top) {
      screen->cv_marker = idx; /* picked, and dragged as the mouse moves */
      screen->cv_mdrag = DRAG_MARKER;
      screen->gesture++;
      ctui_pointer_shape("ew-resize");

      return 1;
    }

    const int fade =
        mouse->button == 0 && top ? pointer_fade(screen, mouse, clip, col) : 0;
    if (fade) {
      /* a fade's handle: its length dragged */
      drag_start(screen, mouse, row, fade);
      return 1;
    }

    if (mouse->button == 0) {
      const long long ms = daw_screen_now_ms();
      if (clip->warp && ms - screen->click_ms < DOUBLE_MS &&
          abs(col - screen->click_col) <= 1) {
        marker_add(screen, pointer_tick(screen, mouse, clip, col));
        screen->click_ms = 0;
        return 1;
      }

      screen->click_ms = ms;
      screen->click_col = col;
      screen->cv_marker = -1;
      /* inside a fade: its curve dragged up or down */
      const int64_t frame = pointer_frame(screen, mouse, clip, col);
      const int64_t frames = daw_screen_clip_frames(screen, clip);

      if (frame < clip->fade_in) {
        drag_start(screen, mouse, row, DRAG_CURVE_IN);
        return 1;
      }

      if (frame > frames - clip->fade_out) {
        drag_start(screen, mouse, row, DRAG_CURVE_OUT);
        return 1;
      }
    }
  }

  int at[CV_N][3] = {{0}};
  controls(screen, NULL, screen->roll_clip, at);
  int under = -1;

  for (int k = 0; k < CV_N; k++) {
    under = row == at[k][2] && col >= at[k][0] && col <= at[k][1] ? k : under;
  }

  if (mouse->action == CTUI_MOUSE_SCROLL) {
    /* sideways (a tilt): along the zoomed waveform, as shift+wheel */
    if (wave && daw_screen_detail_on(screen) && mouse->scroll_x) {
      daw_screen_detail_scroll(screen,
                               mouse->scroll_x / (double)CTUI_SCROLL_CLICK);
    }

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int up = mouse->action == CTUI_MOUSE_SCROLL_UP;
    if (wave && daw_screen_detail_on(screen) &&
        (mouse->mods & (CTUI_MOD_CTRL | CTUI_MOD_SHIFT | CTUI_MOD_ALT))) {
      int x = -1;
      if (mouse->mods & CTUI_MOD_ALT) {
        daw_screen_wave_zoom(screen, up);
      }

      else if (mouse->mods & CTUI_MOD_CTRL) {
        daw_screen_detail_px(screen, mouse, &x);
        daw_screen_detail_zoom(screen, up, x);
      }

      else {
        daw_screen_detail_scroll(screen, up ? -1 : 1);
      }

      return 1;
    }

    if (under >= 0 && under != screen->cv_sel) {
      screen->cv_sel = under;
      screen->gesture++;
    }

    move(screen, screen->cv_sel, mouse->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1,
         (mouse->mods & CTUI_MOD_SHIFT) != 0);
    return 1;
  }

  if (mouse->action == CTUI_MOUSE_PRESS && under >= 0) {
    screen->cv_sel = under;
    screen->gesture++;

    if ((under >= CV_REV || under == CV_MODE || under == CV_FORMANT) &&
        mouse->button == 0) {
      /* a switch: flipped */
      move(screen, under, 1, 0);
      screen->gesture++;
    }
  }

  return 1;
}
