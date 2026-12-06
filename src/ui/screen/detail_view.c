#define _POSIX_C_SOURCE 200809L

/* An audio clip's waveform in pixels (ui/detailpaint.h paints it): an image
 * over the detail view's middle rows, zoomed down to single samples.
 * Without kitty's images clip_view.c's braille shows the whole clip. */

#include "screen_internal.h"

#include "ui/palette.h"

#include "io/audio.h"

#define IMG_DETAIL 0xDA00F2u
#define Z_DETAIL (CTUI_DRAWN_UNDER_Z - 8)

int daw_screen_detail_on(const SCREEN *s) {
  int cw = 0, ch = 0;
  const DAW_CLIP *c = s->roll_clip;
  return s->px.on && s->detail == DETAIL_CLIP && c && c->sample &&
         s->area_h >= 3 && s->area_w >= 10 && daw_screen_look_drawn(s) &&
         ctui_drawn_cell_px(&cw, &ch) == 0 && cw > 0 && ch > 0;
}

/* what a pixel of the picture is: its px width, the clip's frames */
static int geometry(SCREEN *s, int *w, int *h, int64_t *n) {
  int cw = 0, ch = 0;
  const DAW_CLIP *c = s->roll_clip;
  if (ctui_drawn_cell_px(&cw, &ch) != 0 || !c || !c->sample) {
    return 0;
  }
  *w = (s->area_w - 2) * cw;
  *h = daw_screen_clip_wave_h(s) * ch;
  *n = s->cv_whole ? (int64_t)c->sample->total : daw_screen_clip_frames(s, c);
  DAW_SCREEN_DETAIL *d = &s->cz;
  if (d->clip != c || d->whole != s->cv_whole) {
    d->clip = c;
    d->whole = s->cv_whole;
    d->fpp = 0.0;
    d->from = 0.0;
  }
  daw_detail_clamp(&d->from, &d->fpp, *n, *w);
  return *n > 0;
}

/* frames [base, base + count) of the file, mono, into d->raw: the head
 * in memory, past it the file (a window a screen wide, read when it
 * moves); 0 if it can't be had */
static int raw_load(SCREEN *s, const DAW_SAMPLE *smp, int64_t base,
                    int64_t count) {
  DAW_SCREEN_DETAIL *d = &s->cz;
  if (count > d->raw_cap) {
    float *r = realloc(d->raw, (size_t)count * sizeof(float));
    if (!r) {
      return 0;
    }
    d->raw = r;
    d->raw_cap = count;
  }
  const uint32_t ch = smp->channels ? smp->channels : 1;
  int64_t got = 0;
  if (smp->frames && base < (int64_t)smp->frame_count) {
    const int64_t have = (int64_t)smp->frame_count - base;
    got = have < count ? have : count;
    for (int64_t i = 0; i < got; i++) {
      float sum = 0.0f;
      for (uint32_t k = 0; k < ch; k++) {
        sum += smp->frames[(size_t)(base + i) * ch + k];
      }
      d->raw[i] = sum / (float)ch;
    }
  }
  if (got < count && smp->path) {
    DAW_AUDIO_INFO in;
    char err[160];
    DAW_AUDIO_FILE *f = daw_audio_open(smp->path, &in, err, sizeof err);
    float *x =
        f ? malloc((size_t)(count - got) * in.channels * sizeof(float)) : NULL;
    if (x && daw_audio_seek(f, (uint64_t)(base + got))) {
      const size_t n = daw_audio_read(f, x, (size_t)(count - got));
      for (size_t i = 0; i < n; i++) {
        float sum = 0.0f;
        for (uint32_t k = 0; k < in.channels; k++) {
          sum += x[i * in.channels + k];
        }
        d->raw[got + (int64_t)i] = sum / (float)in.channels;
      }
      got += (int64_t)n;
    }
    free(x);
    if (f) {
      daw_audio_close(f);
    }
  }
  d->raw_smp = got ? smp : NULL;
  d->raw_base = base;
  d->raw_n = got;
  return got > 0;
}

/* the same as clip c plays frames [base, base + count) of src: the
 * sample's, its mirror's reversed, or its render's (forwards already);
 * the sign inverted (d->raw_base in those frames) */
static int raw_clip(SCREEN *s, const DAW_CLIP *c, const DAW_SAMPLE *src,
                    int64_t base, int64_t count) {
  DAW_SCREEN_DETAIL *d = &s->cz;
  const uint32_t fx =
      c->fx &
      (src == c->sample ? DAW_CLIP_REVERSE | DAW_CLIP_INVERT : DAW_CLIP_INVERT);
  if (d->raw_smp == src && d->raw_fx == fx && d->raw_ask == base &&
      d->raw_ask_n == count) {
    return 1;
  }
  const int64_t total = (int64_t)src->total;
  const int back = (fx & DAW_CLIP_REVERSE) != 0;
  const int64_t last = back ? total - base : 0;
  const int64_t first = back ? (last > count ? last - count : 0) : base;
  const int64_t n = back ? last - first : count;
  d->raw_smp = NULL;
  if (n <= 0 || !raw_load(s, src, first, n)) {
    return 0;
  }
  if (back) {
    for (int64_t a = 0, b = d->raw_n - 1; a < b; a++, b--) {
      const float t = d->raw[a];
      d->raw[a] = d->raw[b];
      d->raw[b] = t;
    }
    d->raw_base = total - first - d->raw_n;
  }
  for (int64_t i = 0; (fx & DAW_CLIP_INVERT) && i < d->raw_n; i++) {
    d->raw[i] = -d->raw[i];
  }
  d->raw_fx = fx;
  d->raw_ask = base;
  d->raw_ask_n = count;
  return 1;
}

void daw_screen_detail_gfx(SCREEN *s) {
  DAW_SCREEN_DETAIL *d = &s->cz;
  int w, h;
  int64_t n;
  if (!daw_screen_detail_on(s) || !geometry(s, &w, &h, &n)) {
    if (d->shown) {
      ctui_gfx_kitty_delete(IMG_DETAIL);
      d->shown = 0;
    }
    return;
  }
  const DAW_CLIP *c = s->roll_clip;
  const unsigned char *accent = s->look.color[CTUI_LOOK_ACCENT];
  const unsigned char *txt = s->look.color[CTUI_LOOK_TEXT];
  DAW_DETAIL_PAINT lp = {.p = s->p,
                         .c = c,
                         .w = w,
                         .h = h,
                         .from = d->from,
                         .fpp = d->fpp,
                         .n = n,
                         .picked = s->cv_marker,
                         .held = s->cv_mdrag,
                         .whole = s->cv_whole,
                         .bg = {0},
                         .line = {txt[0], txt[1], txt[2], 40},
                         .marker = {accent[0], accent[1], accent[2]},
                         .marker_sel = {0}};
  memcpy(lp.bg, daw_ui_pal_get(DAW_PAL_PANEL), 3);
  memcpy(lp.marker_sel, daw_ui_pal_get(DAW_PAL_WHITE), 3);
  if (s->cv_whole) {
    daw_arr_clip_span(s->p, c, &lp.first, &lp.last);
  }
  int64_t base, count;
  const DAW_SAMPLE *rnd = daw_detail_render(&lp);
  if (daw_detail_raw_span(&lp, &base, &count) &&
      raw_clip(s, c, rnd ? rnd : c->sample, base, count)) {
    lp.raw = d->raw;
    lp.raw_base = d->raw_base;
    lp.raw_n = d->raw_n;
  }
  const unsigned clears = ctui_screen_clears();
  uint64_t key = daw_detail_key(&lp);
  key = daw_lane_hash(key, &clears, sizeof clears);
  key = daw_lane_hash(key, &s->look_serial, sizeof s->look_serial);
  key = daw_lane_hash(key, &s->area_row, sizeof s->area_row);
  key = daw_lane_hash(key, &s->area_col, sizeof s->area_col);
  if (d->shown && d->key == key) {
    return;
  }
  if (!d->img && !(d->img = ctui_gfx_kitty_image_new(IMG_DETAIL))) {
    return;
  }
  unsigned char *px = ctui_gfx_kitty_image_begin(d->img, w, h, 0);
  if (!px) {
    return;
  }
  daw_detail_paint(&lp, px);
  ctui_gfx_kitty_image_commit(d->img, s->area_row + DAW_SCREEN_BAR_H + 2,
                              s->area_col + 2, s->area_w - 2,
                              daw_screen_clip_wave_h(s), Z_DETAIL);
  d->shown = 1;
  d->key = key;
}

void daw_screen_detail_free(SCREEN *s) {
  ctui_gfx_kitty_image_free(s->cz.img);
  free(s->cz.raw);
  memset(&s->cz, 0, sizeof s->cz);
}

/* a painter's view of what's on screen: for the pointer and the markers */
static DAW_DETAIL_PAINT view_of(SCREEN *s, int w, int h, int64_t n) {
  return (DAW_DETAIL_PAINT){.p = s->p,
                            .c = s->roll_clip,
                            .w = w,
                            .h = h,
                            .from = s->cz.from,
                            .fpp = s->cz.fpp,
                            .n = n,
                            .whole = s->cv_whole};
}

int daw_screen_detail_px(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int *x) {
  int cw = 0, ch = 0;
  if (!daw_screen_detail_on(s) || m->px < 0 ||
      ctui_drawn_cell_px(&cw, &ch) != 0) {
    return 0;
  }
  *x = m->px - (s->area_col + 1) * cw;
  return 1;
}

int64_t daw_screen_detail_tick(SCREEN *s, int x) {
  int w, h;
  int64_t n;
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  const DAW_CLIP *c = s->roll_clip;
  if (!geometry(s, &w, &h, &n)) {
    return c->start;
  }
  const double t = s->cz.from + x * s->cz.fpp;
  return daw_tempo_map_tick(m, daw_tempo_map_frame(m, c->start) +
                                   (int64_t)(t < 0.0 ? 0.0 : t));
}

double daw_screen_detail_frame(SCREEN *s, int x) {
  int w, h;
  int64_t n;
  if (!geometry(s, &w, &h, &n)) {
    return 0.0;
  }
  return s->cz.from + x * s->cz.fpp;
}

int daw_screen_detail_frame_x(SCREEN *s, double f) {
  int w, h;
  int64_t n;
  if (!geometry(s, &w, &h, &n)) {
    return 0;
  }
  return daw_detail_frame_px(
      &(DAW_DETAIL_PAINT){.from = s->cz.from, .fpp = s->cz.fpp}, f);
}

int daw_screen_detail_marker(SCREEN *s, int x) {
  int w, h;
  int64_t n;
  const DAW_CLIP *c = s->roll_clip;
  if (!geometry(s, &w, &h, &n)) {
    return -1;
  }
  const DAW_DETAIL_PAINT lp = view_of(s, w, h, n);
  int best = -1, d = 7;
  for (size_t i = 0; c->warp && i < c->n_markers; i++) {
    const int e = abs(daw_detail_marker_px(&lp, i) - x);
    if (e < d) {
      d = e;
      best = (int)i;
    }
  }
  return best;
}

#define ZOOM_STEP 1.5

void daw_screen_detail_zoom(SCREEN *s, int in, int x) {
  int w, h;
  int64_t n;
  if (geometry(s, &w, &h, &n)) {
    daw_detail_zoom(&s->cz.from, &s->cz.fpp, in ? 1.0 / ZOOM_STEP : ZOOM_STEP,
                    x < 0 ? w / 2 : x, n, w);
  }
}

void daw_screen_detail_scroll(SCREEN *s, double clicks) {
  int w, h;
  int64_t n;
  if (geometry(s, &w, &h, &n)) {
    s->cz.from += clicks * s->cz.fpp * w / 8.0;
    daw_detail_clamp(&s->cz.from, &s->cz.fpp, n, w);
  }
}

void daw_screen_detail_fit(SCREEN *s) {
  s->cz.fpp = 0.0;
  s->cz.from = 0.0;
}

void daw_screen_detail_status(SCREEN *s, char *out, size_t cap) {
  int w, h;
  int64_t n;
  out[0] = '\0';
  if (!daw_screen_detail_on(s) || !geometry(s, &w, &h, &n) ||
      s->cz.fpp >= (double)n / w) {
    return;
  }
  snprintf(out, cap, "  view %.3f s, %.3g frames/px", s->cz.from / s->p->rate,
           s->cz.fpp);
}
