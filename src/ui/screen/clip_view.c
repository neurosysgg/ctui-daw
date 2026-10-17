/* An audio clip in the part under the Arrangement (d3d; the user's call:
 * gain, fades and trims): what it plays, its waveform as it sounds --
 * the gain and the fades applied -- across the part, and its three
 * controls. ← → picks one, ↑ ↓ (shift: finer) or the wheel moves it, Del
 * puts it back; a run of moves is one undo. The piano roll's entry
 * points (roll_view.c) hand an audio clip to these. */

#include "screen_internal.h"

#include <ctype.h>

#include "dyn.h"

enum { CV_GAIN, CV_FADE_IN, CV_FADE_OUT, CV_N };

#define GAIN_MIN (-70.0f)
#define GAIN_MAX 24.0f

static const char *const NAMES[CV_N] = {"Gain", "Fade in", "Fade out"};

/* the frames the clip plays: its length, or up to the sample's end */
static int64_t clip_frames(const SCREEN *s, const DAW_CLIP *c) {
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  int64_t n = daw_tempo_map_frame(m, daw_clip_end(c)) -
              daw_tempo_map_frame(m, c->start);
  const int64_t left = (int64_t)c->sample->total - c->offset;
  return left < n ? left : n;
}

static void value_text(const SCREEN *s, const DAW_CLIP *c, int k, char *buf,
                       size_t cap) {
  if (k == CV_GAIN) {
    snprintf(buf, cap, "%+.1f dB", (double)c->gain);
  } else {
    const int64_t f = k == CV_FADE_IN ? c->fade_in : c->fade_out;
    snprintf(buf, cap, "%.0f ms", (double)f * 1000.0 / s->p->rate);
  }
}

/* the controls' row: each name and value, its first and last column into
 * at (for the mouse) */
static void controls(SCREEN *s, CTUI_COMPOSITOR *cc, const DAW_CLIP *c,
                     int row, int at[CV_N][2]) {
  int x = s->area_col + 1;
  for (int k = 0; k < CV_N; k++) {
    char v[32], cell[64];
    value_text(s, c, k, v, sizeof v);
    snprintf(cell, sizeof cell, " %s %s ", NAMES[k], v);
    const int n = (int)strlen(cell);
    if (cc) {
      daw_screen_put_cut(s, cc, row, x, cell, s->area_col + s->area_w - x,
                         k == s->cv_sel ? &s->sel : &s->text);
    }
    at[k][0] = x;
    at[k][1] = x + n - 1;
    x += n + 2;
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

/* the envelope at frame t of the clip (its gain and fades) */
static float envelope(const DAW_CLIP *c, int64_t t, int64_t n) {
  float v = udsp_gain_from_db(c->gain);
  if (t < c->fade_in) {
    v *= (float)t / (float)c->fade_in;
  }
  if (n - t < c->fade_out) {
    v *= (float)(n - t) / (float)c->fade_out;
  }
  return v;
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
  const int64_t n = clip_frames(s, c);
  char info[512];
  snprintf(info, sizeof info, "%s  %u Hz %s  %.2f s from %.3f s", name,
           smp->rate, smp->channels == 2 ? "stereo" : "mono",
           (double)n / s->p->rate, (double)c->offset / s->p->rate);
  daw_screen_put_cut(s, cc, s->area_row, x0, info, w, &s->dim);
  int at[CV_N][2];
  controls(s, cc, c, s->area_row + rows - 1, at);

  /* the waveform: rows 1 .. rows - 2, braille, two half columns a cell */
  const int h = rows - 2, dots_h = h * 4;
  static unsigned char bits[1 << 16];
  if (w * h > (int)sizeof bits || n <= 0 || !smp->peaks) {
    return;
  }
  memset(bits, 0, (size_t)(w * h));
  const float mid = (float)(dots_h - 1) * 0.5f;
  for (int x = 0; x < 2 * w; x++) {
    const int64_t t0 = n * x / (2 * w), t1 = n * (x + 1) / (2 * w);
    float lo, hi;
    if (!daw_screen_peak_range(smp, c->offset + t0,
                               c->offset + (t1 > t0 ? t1 : t0 + 1), &lo,
                               &hi)) {
      continue;
    }
    const float e = envelope(c, t0, n);
    lo = lo * e < -1.0f ? -1.0f : lo * e;
    hi = hi * e > 1.0f ? 1.0f : hi * e;
    const int y0 = (int)lroundf(mid - hi * mid), y1 = (int)lroundf(mid - lo * mid);
    for (int y = y0; y <= y1; y++) {
      static const unsigned L[4] = {0x01, 0x02, 0x04, 0x40};
      static const unsigned R[4] = {0x08, 0x10, 0x20, 0x80};
      bits[(y / 4) * w + x / 2] |=
          (unsigned char)((x & 1) ? R[y % 4] : L[y % 4]);
    }
  }
  const CTUI_CELL st = s->look_on
                           ? daw_screen_rgb(daw_screen_track_rgb(s->track),
                                            (const unsigned char[3]){0x18,
                                                                     0x18,
                                                                     0x1c},
                                            0)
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
}

/* control k of the clip moved dir steps (fine: smaller ones), or put
 * back (dir 0); a run of them one undo */
static void move(SCREEN *s, int k, int dir, int fine) {
  DAW_CLIP *c = s->roll_clip;
  const int64_t n = clip_frames(s, c);
  daw_edit_begin(s->h, NAMES[k],
                 ((uint64_t)(uintptr_t)c * 31u) ^ (s->gesture << 3) ^
                     (uint64_t)(k + 1));
  if (k == CV_GAIN) {
    daw_edit_touch(s->h, &c->gain, sizeof c->gain);
    float g = dir ? c->gain + (float)dir * (fine ? 0.1f : 0.5f) : 0.0f;
    g = roundf(g * 10.0f) / 10.0f;
    c->gain = g < GAIN_MIN ? GAIN_MIN : (g > GAIN_MAX ? GAIN_MAX : g);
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

int daw_screen_clip_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  const int fine = (k->mods & CTUI_MOD_SHIFT) != 0;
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
    if (k->ch == 0x7f || k->ch == 0x08) {
      s->gesture++;
      move(s, s->cv_sel, 0, 0);
      s->gesture++;
      return 1;
    }
    return 0;
  default:
    return 0;
  }
}

int daw_screen_clip_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                          int col) {
  int at[CV_N][2];
  controls(s, NULL, s->roll_clip, s->area_row + s->area_h - 1, at);
  int under = -1;
  for (int k = 0; k < CV_N && r == s->area_row + s->area_h - 1; k++) {
    under = col >= at[k][0] && col <= at[k][1] ? k : under;
  }
  if (m->action == CTUI_MOUSE_SCROLL_UP || m->action == CTUI_MOUSE_SCROLL_DOWN) {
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
  }
  return 1;
}
