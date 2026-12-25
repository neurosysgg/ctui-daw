#define _POSIX_C_SOURCE 200809L

/* An audio clip's waveform in pixels (ui/detailpaint.h paints it): an image
 * over the detail view's middle rows, zoomed down to single samples.
 * Without kitty's images clip_view.c's braille shows the whole clip. */

#include "screen_internal.h"

#include "ui/palette.h"

#include "io/audio.h"

#define IMG_DETAIL 0xDA00F2u
#define Z_DETAIL (CTUI_DRAWN_UNDER_Z - 8)

int daw_screen_detail_on(const SCREEN *screen) {
  int cell_w = 0;
  int ch = 0;
  const DAW_CLIP *clip = screen->roll_clip;

  return screen->px.on && screen->detail == DETAIL_CLIP && clip &&
         clip->sample && screen->area_h >= 3 && screen->area_w >= 10 &&
         daw_screen_look_drawn(screen) &&
         ctui_drawn_cell_px(&cell_w, &ch) == 0 && cell_w > 0 && ch > 0;
}

/* what a pixel of the picture is: its px width, the clip's frames */
static int geometry(SCREEN *screen, int *w, int *h, int64_t *count) {
  int cell_w = 0;
  int ch = 0;
  const DAW_CLIP *clip = screen->roll_clip;

  if (ctui_drawn_cell_px(&cell_w, &ch) != 0 || !clip || !clip->sample) {
    return 0;
  }

  *w = (screen->area_w - 2) * cell_w;
  *h = daw_screen_clip_wave_h(screen) * ch;
  *count = screen->cv_whole ? (int64_t)clip->sample->total
                            : daw_screen_clip_frames(screen, clip);
  DAW_SCREEN_DETAIL *detail = &screen->cz;

  if (detail->clip != clip || detail->whole != screen->cv_whole) {
    detail->clip = clip;
    detail->whole = screen->cv_whole;
    detail->fpp = 0.0;
    detail->from = 0.0;
  }

  daw_detail_clamp(&detail->from, &detail->fpp, *count, *w);
  return *count > 0;
}

/* frames [base, base + count) of the file, mono, into detail->raw: the head
 * in memory, past it the file (a window a screen wide, read when it
 * moves); 0 if it can't be had */
static int raw_load(SCREEN *screen, const DAW_SAMPLE *sample, int64_t base,
                    int64_t count) {
  DAW_SCREEN_DETAIL *detail = &screen->cz;
  if (count > detail->raw_cap) {
    float *r = realloc(detail->raw, (size_t)count * sizeof(float));
    if (!r) {
      return 0;
    }

    detail->raw = r;
    detail->raw_cap = count;
  }

  const uint32_t ch = sample->channels ? sample->channels : 1;
  int64_t got = 0;

  if (sample->frames && base < (int64_t)sample->frame_count) {
    const int64_t have = (int64_t)sample->frame_count - base;
    got = have < count ? have : count;

    for (int64_t i = 0; i < got; i++) {
      float sum = 0.0f;
      for (uint32_t k = 0; k < ch; k++) {
        sum += sample->frames[(size_t)(base + i) * ch + k];
      }

      detail->raw[i] = sum / (float)ch;
    }
  }

  if (got < count && sample->path) {
    DAW_AUDIO_INFO info;
    char err[160];
    DAW_AUDIO_FILE *audio =
        daw_audio_open(sample->path, &info, err, sizeof err);
    float *x =
        audio ? malloc((size_t)(count - got) * info.channels * sizeof(float))
              : NULL;

    if (x && daw_audio_seek(audio, (uint64_t)(base + got))) {
      const size_t got_len = daw_audio_read(audio, x, (size_t)(count - got));
      for (size_t i = 0; i < got_len; i++) {
        float sum = 0.0f;
        for (uint32_t k = 0; k < info.channels; k++) {
          sum += x[i * info.channels + k];
        }

        detail->raw[got + (int64_t)i] = sum / (float)info.channels;
      }

      got += (int64_t)got_len;
    }

    free(x);
    if (audio) {
      daw_audio_close(audio);
    }
  }

  detail->raw_smp = got ? sample : NULL;
  detail->raw_base = base;
  detail->raw_n = got;

  return got > 0;
}

/* the same as `clip` plays frames [base, base + count) of src: the
 * sample's, its mirror's reversed, or its render's (forwards already);
 * the sign inverted (detail->raw_base in those frames) */
static int raw_clip(SCREEN *screen, const DAW_CLIP *clip, const DAW_SAMPLE *src,
                    int64_t base, int64_t count) {
  DAW_SCREEN_DETAIL *detail = &screen->cz;
  const uint32_t fx =
      clip->fx & (src == clip->sample ? DAW_CLIP_REVERSE | DAW_CLIP_INVERT
                                      : DAW_CLIP_INVERT);

  if (detail->raw_smp == src && detail->raw_fx == fx &&
      detail->raw_ask == base && detail->raw_ask_n == count) {
    return 1;
  }

  const int64_t total = (int64_t)src->total;
  const int back = (fx & DAW_CLIP_REVERSE) != 0;
  const int64_t last = back ? total - base : 0;
  const int64_t first = back ? (last > count ? last - count : 0) : base;
  const int64_t span = back ? last - first : count;

  detail->raw_smp = NULL;
  if (span <= 0 || !raw_load(screen, src, first, span)) {
    return 0;
  }

  if (back) {
    for (int64_t a = 0, b = detail->raw_n - 1; a < b; a++, b--) {
      const float t = detail->raw[a];
      detail->raw[a] = detail->raw[b];
      detail->raw[b] = t;
    }

    detail->raw_base = total - first - detail->raw_n;
  }

  for (int64_t i = 0; (fx & DAW_CLIP_INVERT) && i < detail->raw_n; i++) {
    detail->raw[i] = -detail->raw[i];
  }

  detail->raw_fx = fx;
  detail->raw_ask = base;
  detail->raw_ask_n = count;

  return 1;
}

void daw_screen_detail_gfx(SCREEN *screen) {
  DAW_SCREEN_DETAIL *detail = &screen->cz;
  int w;
  int h;
  int64_t total;

  if (!daw_screen_detail_on(screen) || !geometry(screen, &w, &h, &total)) {
    if (detail->shown) {
      ctui_gfx_kitty_delete(IMG_DETAIL);
      detail->shown = 0;
    }

    return;
  }

  const DAW_CLIP *clip = screen->roll_clip;
  const unsigned char *accent = screen->look.color[CTUI_LOOK_ACCENT];
  const unsigned char *text = screen->look.color[CTUI_LOOK_TEXT];
  DAW_DETAIL_PAINT lp = {.p = screen->p,
                         .c = clip,
                         .w = w,
                         .h = h,
                         .from = detail->from,
                         .fpp = detail->fpp,
                         .n = total,
                         .picked = screen->cv_marker,
                         .held = screen->cv_mdrag,
                         .whole = screen->cv_whole,
                         .bg = {0},
                         .line = {text[0], text[1], text[2], 40},
                         .marker = {accent[0], accent[1], accent[2]},
                         .marker_sel = {0}};

  memcpy(lp.bg, daw_ui_pal_get(DAW_PAL_PANEL), 3);
  memcpy(lp.marker_sel, daw_ui_pal_get(DAW_PAL_WHITE), 3);

  if (screen->cv_whole) {
    daw_arr_clip_span(screen->p, clip, &lp.first, &lp.last);
  }

  int64_t base;
  int64_t count;
  const DAW_SAMPLE *rnd = daw_detail_render(&lp);

  if (daw_detail_raw_span(&lp, &base, &count) &&
      raw_clip(screen, clip, rnd ? rnd : clip->sample, base, count)) {
    lp.raw = detail->raw;
    lp.raw_base = detail->raw_base;
    lp.raw_n = detail->raw_n;
  }

  const unsigned clears = ctui_screen_clears();
  uint64_t key = daw_detail_key(&lp);

  key = daw_lane_hash(key, &clears, sizeof clears);
  key = daw_lane_hash(key, &screen->look_serial, sizeof screen->look_serial);
  key = daw_lane_hash(key, &screen->area_row, sizeof screen->area_row);
  key = daw_lane_hash(key, &screen->area_col, sizeof screen->area_col);

  if (detail->shown && detail->key == key) {
    return;
  }

  if (!detail->img && !(detail->img = ctui_gfx_kitty_image_new(IMG_DETAIL))) {
    return;
  }

  unsigned char *px = ctui_gfx_kitty_image_begin(detail->img, w, h, 0);
  if (!px) {
    return;
  }

  daw_detail_paint(&lp, px);
  ctui_gfx_kitty_image_commit(detail->img,
                              screen->area_row + DAW_SCREEN_BAR_H + 2,
                              screen->area_col + 2, screen->area_w - 2,
                              daw_screen_clip_wave_h(screen), Z_DETAIL);
  detail->shown = 1;
  detail->key = key;
}

void daw_screen_detail_free(SCREEN *screen) {
  ctui_gfx_kitty_image_free(screen->cz.img);
  free(screen->cz.raw);
  memset(&screen->cz, 0, sizeof screen->cz);
}

/* a painter's view of what's on screen: for the pointer and the markers */
static DAW_DETAIL_PAINT view_of(SCREEN *screen, int w, int h, int64_t count) {
  return (DAW_DETAIL_PAINT){.p = screen->p,
                            .c = screen->roll_clip,
                            .w = w,
                            .h = h,
                            .from = screen->cz.from,
                            .fpp = screen->cz.fpp,
                            .n = count,
                            .whole = screen->cv_whole};
}

int daw_screen_detail_px(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                         int *x) {
  int cell_w = 0;
  int ch = 0;

  if (!daw_screen_detail_on(screen) || mouse->px < 0 ||
      ctui_drawn_cell_px(&cell_w, &ch) != 0) {
    return 0;
  }

  *x = mouse->px - (screen->area_col + 1) * cell_w;
  return 1;
}

int64_t daw_screen_detail_tick(SCREEN *screen, int x) {
  int w;
  int h;
  int64_t count;
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  const DAW_CLIP *clip = screen->roll_clip;

  if (!geometry(screen, &w, &h, &count)) {
    return clip->start;
  }

  const double t = screen->cz.from + x * screen->cz.fpp;
  return daw_tempo_map_tick(tempo_map,
                            daw_tempo_map_frame(tempo_map, clip->start) +
                                (int64_t)(t < 0.0 ? 0.0 : t));
}

double daw_screen_detail_frame(SCREEN *screen, int x) {
  int w;
  int h;
  int64_t count;

  if (!geometry(screen, &w, &h, &count)) {
    return 0.0;
  }

  return screen->cz.from + x * screen->cz.fpp;
}

int daw_screen_detail_frame_x(SCREEN *screen, double f) {
  int w;
  int h;
  int64_t count;

  if (!geometry(screen, &w, &h, &count)) {
    return 0;
  }

  return daw_detail_frame_px(
      &(DAW_DETAIL_PAINT){.from = screen->cz.from, .fpp = screen->cz.fpp}, f);
}

int daw_screen_detail_marker(SCREEN *screen, int x) {
  int w;
  int h;
  int64_t count;
  const DAW_CLIP *clip = screen->roll_clip;

  if (!geometry(screen, &w, &h, &count)) {
    return -1;
  }

  const DAW_DETAIL_PAINT lp = view_of(screen, w, h, count);
  int best = -1;
  int d = 7;

  for (size_t i = 0; clip->warp && i < clip->n_markers; i++) {
    const int e = abs(daw_detail_marker_px(&lp, i) - x);
    if (e < d) {
      d = e;
      best = (int)i;
    }
  }

  return best;
}

#define ZOOM_STEP 1.5

void daw_screen_detail_zoom(SCREEN *screen, int in, int x) {
  int w;
  int h;
  int64_t count;

  if (geometry(screen, &w, &h, &count)) {
    daw_detail_zoom(&screen->cz.from, &screen->cz.fpp,
                    in ? 1.0 / ZOOM_STEP : ZOOM_STEP, x < 0 ? w / 2 : x, count,
                    w);
  }
}

void daw_screen_detail_scroll(SCREEN *screen, double clicks) {
  int w;
  int h;
  int64_t count;

  if (geometry(screen, &w, &h, &count)) {
    screen->cz.from += clicks * screen->cz.fpp * w / 8.0;
    daw_detail_clamp(&screen->cz.from, &screen->cz.fpp, count, w);
  }
}

void daw_screen_detail_fit(SCREEN *screen) {
  screen->cz.fpp = 0.0;
  screen->cz.from = 0.0;
}

void daw_screen_detail_status(SCREEN *screen, char *out, size_t cap) {
  int w;
  int h;
  int64_t count;

  out[0] = '\0';
  if (!daw_screen_detail_on(screen) || !geometry(screen, &w, &h, &count) ||
      screen->cz.fpp >= (double)count / w) {
    return;
  }

  snprintf(out, cap, "  view %.3f s, %.3g frames/px",
           screen->cz.from / screen->p->rate, screen->cz.fpp);
}
