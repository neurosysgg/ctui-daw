/* A multiband's band display on its panel (ui/bands.h): the crossover's
 * track with its splits, then each band's track on one dB scale, the high
 * band's on top -- its below threshold a ▲ (lifted under it), its above a
 * ▼ (pulled down over it), its limiter's a ▼ in the limit's colour (▽
 * while off; past it ┅), the level coming in as a bar over them, the
 * level after its gain under it (what's taken off shaded, what's added
 * lit), its thresholds and gain in figures; the scale under them all. The
 * handles are the layout's slots (DAW_UI_SLOT_HANDLE): drawn here, the
 * focused one selected. The bars in a level meter's zones; under kitty a
 * band's two rows of bars are an image (ui/bands.h's paint: to the pixel),
 * a file per band as the monitors' (two, kitty maybe still reading the
 * last), as far as it's in view; cells when there's no image. */

#include "screen_internal.h"

#include "os/os.h"
#include <sys/stat.h>
#include <unistd.h>

/* slot's images let go, their files gone */
static void img_name(int slot, int band, char *out, size_t cap);
static void slot_drop(SCREEN *s, int slot) {
  for (int b = 0; b < DAW_UI_BANDS_MAX; b++) {
    char name[64];
    img_name(slot, b, name, sizeof name);
    daw_screen_img_drop(&s->bands[slot].img[b], name);
  }
  memset(&s->bands[slot], 0, sizeof s->bands[slot]);
}

void daw_screen_bands_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    slot_drop(s, i);
  }
}

/* the eighths of a cell a bar's end fills */
static const char *const EIGHTHS[] = {" ", "▏", "▎", "▍", "▌", "▋", "▊", "▉"};

/* d's readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->bands_tick, now = daw_screen_now_ms();
  int at = -1, old = 0;
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (s->bands[i].id == d->id) {
      at = i;
      break;
    }
    old = s->bands[i].seen < s->bands[old].seen ? i : old;
  }
  if (at < 0) {
    at = old;
    slot_drop(s, at);
    s->bands[at].id = d->id;
    s->bands[at].last_ms = now;
  }
  s->bands[at].seen = tick;
  double dt = (double)(now - s->bands[at].last_ms) / 1000.0;
  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  s->bands[at].last_ms = now;
  daw_ui_bands_update(&s->bands[at].v, d->type,
                      d->bypass ? NULL : daw_screen_instance(s, d), dt);
  return at;
}

/* the panel's slot for handle j of the picture, -1 none */
static int handle_slot(const SCREEN *s, int panel, uint32_t param) {
  for (int i = 0; i < s->lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &s->lo.slot[i];
    if (sl->panel == panel && sl->kind == DAW_UI_SLOT_HANDLE &&
        sl->param == param) {
      return i;
    }
  }
  return -1;
}

/* the cell along a track of w for dB (-1 under it) */
static int cell_of(float db, int w) {
  if (!(db >= DAW_UI_BANDS_LO_DB)) {
    return -1;
  }
  const double t = ((double)db - DAW_UI_BANDS_LO_DB) /
                   ((double)DAW_UI_BANDS_HI_DB - DAW_UI_BANDS_LO_DB);
  return (int)lround((t > 1.0 ? 1.0 : t) * (w - 1));
}

/* eighths of a cell a bar up to dB fills along w cells */
static int eighths_of(float db, int w) {
  if (!(db > DAW_UI_BANDS_LO_DB)) {
    return 0;
  }
  double t = ((double)db - DAW_UI_BANDS_LO_DB) /
             ((double)DAW_UI_BANDS_HI_DB - DAW_UI_BANDS_LO_DB);
  return (int)lround((t > 1.0 ? 1.0 : t) * w * 8);
}

/* a bar up to dB along w cells from (row, col): cells under it whole,
 * its last an eighth's worth; from `from` cells on only; in st, or (NULL)
 * each cell in the meter zone of the level at its middle */
static void bar(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col, int w,
                float db, int from, const CTUI_CELL *st) {
  const int eighths = eighths_of(db, w);
  for (int x = from; x < w && x * 8 < eighths; x++) {
    const int e = eighths - x * 8;
    const float at =
        DAW_UI_BANDS_LO_DB +
        (float)((x + 0.5) / w) * (DAW_UI_BANDS_HI_DB - DAW_UI_BANDS_LO_DB);
    daw_screen_area_text(s, c, row, col + x, e >= 8 ? "█" : EIGHTHS[e], 1,
                         st ? st : &s->zone[daw_ui_bands_zone(at)], 0);
  }
}

unsigned char *daw_screen_img_pixels(SCREEN *s, DAW_SCREEN_BAND_IMG *im,
                                     int row, int x0, int w, int rows, int *cw,
                                     int *ch) {
  if (!ctui_icon_enabled() || ctui_drawn_cell_px(cw, ch) != 0 ||
      !daw_screen_area_any(s, row, x0, w, rows)) {
    return NULL;
  }
  const size_t bytes = (size_t)(w * *cw) * (size_t)(rows * *ch) * 4;
  if (bytes > im->cap) {
    unsigned char *x = realloc(im->rgba, bytes), *y = realloc(im->shown, bytes);
    im->rgba = x ? x : im->rgba;
    im->shown = y ? y : im->shown;
    if (!x || !y) {
      return NULL;
    }
    im->cap = bytes;
    im->w = 0;
  }
  return im->rgba;
}

int daw_screen_img_put(SCREEN *s, CTUI_COMPOSITOR *c, DAW_SCREEN_BAND_IMG *im,
                       const char *name, int row, int x0, int w, int rows) {
  int cw, ch;
  if (!daw_screen_area_any(s, row, x0, w, rows) ||
      ctui_drawn_cell_px(&cw, &ch) != 0) {
    return 0;
  }
  const int pw = w * cw, ph = rows * ch;
  const size_t bytes = (size_t)pw * (size_t)ph * 4;
  char path[4096];
  unsigned id;
  if (ctui_gfx_sunk()) {
    /* to a graphics sink (a window, ctui-wm): one slot, the pixels sent
     * when they change (or the slot went to another image), no file */
    snprintf(path, sizeof path, "daw-%s-%d", name, (int)getpid());
    int fresh;
    id = ctui_icon_slot(path, &fresh);
    if (id && (fresh || im->w != pw || im->h != ph ||
               (!im->same && memcmp(im->rgba, im->shown, bytes)))) {
      ctui_gfx_place_rgba(id, im->rgba, pw, ph, w, rows);
      s->live_drawn = 1;
      im->w = pw;
      im->h = ph;
      memcpy(im->shown, im->rgba, bytes);
    }
    return id ? daw_screen_area_pic(s, c, row, x0, id, w, rows) : 0;
  }
  if (im->w == pw && im->h == ph &&
      (im->same || !memcmp(im->rgba, im->shown, bytes))) {
    snprintf(path, sizeof path, "%s/daw-%s-%d-%d.png", ctui_drawn_dir(), name,
             (int)getpid(), im->flip);
    id = ctui_icon_id_box(path, w, rows);
  } else {
    snprintf(path, sizeof path, "%s/daw-%s-%d-%d.png", ctui_drawn_dir(), name,
             (int)getpid(), !im->flip);
    daw_os_mkdir(ctui_drawn_dir(), 0700);
    if (daw_mon_png_write(path, im->rgba, pw, ph) != 0) {
      return 0;
    }
    im->flip = !im->flip;
    s->live_drawn = 1;
    im->w = pw;
    im->h = ph;
    memcpy(im->shown, im->rgba, bytes);
    id = ctui_icon_id_again(path, w, rows);
  }
  return daw_screen_area_pic(s, c, row, x0, id, w, rows);
}

int daw_screen_img_same(DAW_SCREEN_BAND_IMG *im, uint64_t key) {
  im->same = im->w > 0 && im->key == key;
  im->key = key;
  return im->same;
}

void daw_screen_img_drop(DAW_SCREEN_BAND_IMG *im, const char *name) {
  for (int f = 0; f < 2 && im->cap; f++) {
    char path[4096];
    snprintf(path, sizeof path, "%s/daw-%s-%d-%d.png", ctui_drawn_dir(), name,
             (int)getpid(), f);
    unlink(path);
  }
  free(im->rgba);
  free(im->shown);
  memset(im, 0, sizeof *im);
}

/* the name band b of slot's image goes by */
static void img_name(int slot, int band, char *out, size_t cap) {
  snprintf(out, cap, "bands-%d-%d", slot, band);
}

/* band b's bars as an image over rows x w cells from (row, x0) of the
 * area: 1 shown so */
static int image(SCREEN *s, CTUI_COMPOSITOR *c, int slot, int b,
                 const DAW_UI_BAND_PAINT *bp, int row, int x0, int w,
                 int rows) {
  DAW_SCREEN_BAND_IMG *im = &s->bands[slot].img[b];
  int cw, ch;
  unsigned char *px = daw_screen_img_pixels(s, im, row, x0, w, rows, &cw, &ch);
  if (!px) {
    return 0;
  }
  daw_ui_bands_paint(bp, &daw_ui_bands_colors, w, rows, cw, ch, px);
  char name[64];
  img_name(slot, b, name, sizeof name);
  return daw_screen_img_put(s, c, im, name, row, x0, w, rows);
}

/* the splits' track at (row, col), their values on the row under it */
static void crossover(SCREEN *s, CTUI_COMPOSITOR *c, int panel,
                      const DAW_UI_BANDS *b, const DAW_UI_BANDS_GEO *g, int row,
                      int col, int off) {
  const DAW_DEVICE *d = s->lo.panel[panel].dev;
  const int x0 = col + g->track_col, w = g->track_w;
  daw_screen_area_text(s, c, row, col, "Hz", DAW_UI_BANDS_NAME_W, &s->dim, 0);
  for (int x = 0; x < w; x++) {
    daw_screen_area_text(s, c, row, x0 + x, "─", 1, &s->dim, 0);
  }
  int free = 0; /* the labels' row: the first column not written */
  for (int k = 0; k < b->n - 1; k++) {
    const int i = handle_slot(s, panel, b->split[k]);
    if (i < 0) {
      continue;
    }
    const DAW_UI_SLOT *sl = &s->lo.slot[i];
    const int x = (int)lround(daw_ui_handle_x(sl, d->params[sl->param]));
    const CTUI_CELL *st = i == s->focus ? &s->sel : off ? &s->dim : &s->accent;
    daw_screen_area_text(s, c, row, x0 + x, "┃", 1, st, 0);
    if (g->labels) {
      char v[32];
      daw_screen_param_text(s, d, sl->param, d->params[sl->param], v, sizeof v);
      const int n = (int)strlen(v); /* (ASCII) */
      int at = x - n / 2;
      at = at + n > w ? w - n : at;
      at = at < free ? free : at;
      daw_screen_area_text(s, c, row + 1, x0 + at, v, w - at,
                           i == s->focus ? &s->sel : &s->dim, 0);
      free = at + n + 1;
    }
  }
}

/* a band's thresholds as figures: "▲below ▼above", "▼threshold lim
 * limiter's" (" off" after it while off) */
typedef struct {
  float above, below, lim;
  int lim_is; /* DAW_UI_BAND_PAINT's */
} THRESHOLDS;

static void figures(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_BANDS_GEO *g,
                    int row, int x0, int w, float level, float gain,
                    const THRESHOLDS *th, const CTUI_CELL *lift,
                    const CTUI_CELL *squash);

static int is_focus(const SCREEN *s, int i) { return i >= 0 && i == s->focus; }

/* band b's rows from row: its track, the level after its gain, figures */
static void band(SCREEN *s, CTUI_COMPOSITOR *c, int panel,
                 const DAW_UI_BANDS *b, const DAW_UI_BANDS_GEO *g, int k,
                 int slot, int row, int col, int off) {
  const DAW_UI_BANDS_SHOWN *v = &s->bands[slot].v;
  const DAW_DEVICE *d = s->lo.panel[panel].dev;
  const int x0 = col + g->track_col, w = g->track_w;
  const int ia = handle_slot(s, panel, b->above[k]),
            ib = b->below[k] != DAW_UI_BANDS_NONE
                     ? handle_slot(s, panel, b->below[k])
                     : -1,
            il = b->lim[k] != DAW_UI_BANDS_NONE
                     ? handle_slot(s, panel, b->lim[k])
                     : -1;
  THRESHOLDS th = {d->params[b->above[k]], -INFINITY, 0.0f, 0};
  if (b->below[k] != DAW_UI_BANDS_NONE) {
    th.below = d->params[b->below[k]];
  }
  if (b->lim[k] != DAW_UI_BANDS_NONE) {
    th.lim = d->params[b->lim[k]];
    th.lim_is =
        b->lim_on[k] == DAW_UI_BANDS_NONE || d->params[b->lim_on[k]] >= 0.5f
            ? 1
            : 2;
  }
  const int xa = cell_of(th.above, w), xb = cell_of(th.below, w),
            xl = th.lim_is == 1 ? cell_of(th.lim, w) : w;
  const CTUI_CELL *text = off ? &s->dim : &s->text,
                  *lift = off ? &s->dim : &s->accent,
                  *squash = off ? &s->dim : &s->warn,
                  *limit = off || th.lim_is == 2 ? &s->dim : &s->zone[2];
  /* its name: lit while one of its handles is focused, the accent's while
   * its knobs are the ones shown */
  const int picked = !off && daw_ui_bands_selected(d) == k;
  daw_screen_area_text(
      s, c, row, col, daw_ui_bands_name(k, b->n), DAW_UI_BANDS_NAME_W - 1,
      is_focus(s, ia) || is_focus(s, ib) || is_focus(s, il) ? &s->sel
      : picked                                              ? &s->accent
                                                            : text,
      0);
  const float level = off ? -INFINITY : v->level[k], gain = v->gain[k];
  const DAW_UI_BAND_PAINT bp = {level,
                                gain,
                                th.above,
                                th.below,
                                is_focus(s, ia)   ? 1
                                : is_focus(s, ib) ? 2
                                : is_focus(s, il) ? 3
                                                  : 0,
                                off,
                                th.lim,
                                th.lim_is};
  if (image(s, c, slot, k, &bp, row, x0, w, g->lines < 2 ? 1 : 2)) {
    figures(s, c, g, row, x0, w, level, gain, &th, lift, squash);
    return;
  }
  /* the track: lifted under ▲, pulled down over ▼ (harder over the
   * limiter's), the level over it */
  for (int x = 0; x < w; x++) {
    const int zone = x < xb ? 1 : x > xl ? 3 : x > xa ? 2 : 0;
    daw_screen_area_text(s, c, row, x0 + x,
                         zone == 3 ? "┅"
                         : zone    ? "┄"
                                   : "─",
                         1,
                         zone == 1   ? lift
                         : zone == 2 ? squash
                         : zone == 3 ? limit
                                     : &s->dim,
                         0);
  }
  const CTUI_CELL *zoned = off ? &s->dim : NULL;
  bar(s, c, row, x0, w, level, 0, zoned);
  if (ib >= 0) {
    daw_screen_area_text(s, c, row, x0 + (xb < 0 ? 0 : xb), "▲", 1,
                         is_focus(s, ib) ? &s->sel : lift, 0);
  }
  if (il >= 0) {
    daw_screen_area_text(s, c, row, x0 + cell_of(th.lim, w),
                         th.lim_is == 2 ? "▽" : "▼", 1,
                         is_focus(s, il) ? &s->sel : limit, 0);
  }
  daw_screen_area_text(s, c, row, x0 + xa, "▼", 1,
                       is_focus(s, ia) ? &s->sel : squash, 0);
  if (g->lines < 2) {
    return;
  }
  /* after the gain: what's left, then what it took off or added */
  const float out = level + gain;
  if (isfinite(level)) {
    /* (the cells the bars end in: a lift drawn over the level's last) */
    const int e_in = eighths_of(level, w), e_out = eighths_of(out, w);
    bar(s, c, row + 1, x0, w, gain < 0.0f ? out : level, 0, zoned);
    if (gain < -0.05f) {
      for (int x = (e_out + 7) / 8; x * 8 < e_in && x < w; x++) {
        daw_screen_area_text(s, c, row + 1, x0 + x, "░", 1, &s->dim, 0);
      }
    } else if (gain > 0.05f) {
      bar(s, c, row + 1, x0, w, out, e_in / 8, lift);
    }
  }
  figures(s, c, g, row, x0, w, level, gain, &th, lift, squash);
}

/* a band's third row: its thresholds, its gain */
static void figures(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_UI_BANDS_GEO *g,
                    int row, int x0, int w, float level, float gain,
                    const THRESHOLDS *th, const CTUI_CELL *lift,
                    const CTUI_CELL *squash) {
  if (g->lines < 3) {
    return;
  }
  char fig[64], gn[24];
  if (th->lim_is) {
    snprintf(fig, sizeof fig, "▼%.1f lim %.1f%s", (double)th->above,
             (double)th->lim, th->lim_is == 2 ? " off" : "");
  } else {
    snprintf(fig, sizeof fig, "▲%.1f ▼%.1f", (double)th->below,
             (double)th->above);
  }
  daw_screen_area_text(s, c, row + 2, x0, fig, w, &s->dim, 0);
  if (isfinite(level) && fabsf(gain) >= 0.05f) {
    snprintf(gn, sizeof gn, "%+.1f dB", (double)gain);
  } else if (isfinite(level)) {
    snprintf(gn, sizeof gn, "0.0 dB");
  } else {
    snprintf(gn, sizeof gn, "-- dB");
  }
  const int n = (int)strlen(gn);
  daw_screen_area_text(s, c, row + 2, x0 + w - n, gn, n,
                       !isfinite(level) || fabsf(gain) < 0.05f ? &s->dim
                       : gain < 0.0f                           ? squash
                                                               : lift,
                       0);
}

void daw_screen_bands_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  DAW_UI_BANDS b;
  if (!daw_ui_bands(d, &d->type->pictures[p->views[k].pic], &b)) {
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  DAW_UI_BANDS_GEO g;
  daw_ui_bands_geo(b.n, p->views[k].w, p->views[k].h, &g);
  const DAW_TRACK *t = daw_screen_track(s);
  const int off = d->bypass || (t && t->frozen);
  const int slot = shown(s, d);
  crossover(s, c, panel, &b, &g, row + g.xover, col, off);
  for (int j = 0; j < b.n; j++) {
    band(s, c, panel, &b, &g, j, slot, row + g.band[j], col, off);
  }
  if (g.axis < 0) {
    return;
  }
  daw_screen_area_text(s, c, row + g.axis, col, "dB", DAW_UI_BANDS_NAME_W,
                       &s->dim, 0);
  for (int db = (int)DAW_UI_BANDS_LO_DB; db <= (int)DAW_UI_BANDS_HI_DB;
       db += 20) {
    char tick[8];
    snprintf(tick, sizeof tick, "%d", db);
    const int n = (int)strlen(tick);
    int x = cell_of((float)db, g.track_w);
    x = x + n > g.track_w ? g.track_w - n : x;
    daw_screen_area_text(s, c, row + g.axis, col + g.track_col + x, tick, n,
                         &s->dim, 0);
  }
}
