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
static void slot_drop(SCREEN *screen, int slot) {
  for (int band = 0; band < DAW_UI_BANDS_MAX; band++) {
    char name[64];
    img_name(slot, band, name, sizeof name);
    daw_screen_img_drop(&screen->bands[slot].img[band], name);
  }

  memset(&screen->bands[slot], 0, sizeof screen->bands[slot]);
}

void daw_screen_bands_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    slot_drop(screen, i);
  }
}

/* the eighths of a cell a bar's end fills */
static const char *const EIGHTHS[] = {" ", "▏", "▎", "▍", "▌", "▋", "▊", "▉"};

/* `device`'s readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->bands_tick;
  const long long now = daw_screen_now_ms();
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->bands[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->bands[i].seen < screen->bands[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    slot_drop(screen, at);
    screen->bands[at].id = device->id;
    screen->bands[at].last_ms = now;
  }

  screen->bands[at].seen = tick;
  double dt = (double)(now - screen->bands[at].last_ms) / 1000.0;

  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  screen->bands[at].last_ms = now;
  daw_ui_bands_update(
      &screen->bands[at].v, device->type,
      device->bypass ? NULL : daw_screen_instance(screen, device), dt);

  return at;
}

/* the panel's slot for handle j of the picture, -1 none */
static int handle_slot(const SCREEN *screen, int panel, uint32_t param) {
  for (int i = 0; i < screen->lo.n_slots; i++) {
    const DAW_UI_SLOT *slot = &screen->lo.slot[i];
    if (slot->panel == panel && slot->kind == DAW_UI_SLOT_HANDLE &&
        slot->param == param) {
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
 * its last an eighth's worth; from `from` cells on only; in `style`, or (NULL)
 * each cell in the meter zone of the level at its middle */
static void bar(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col, int w,
                float db, int from, const CTUI_CELL *style) {
  const int eighths = eighths_of(db, w);
  for (int x = from; x < w && x * 8 < eighths; x++) {
    const int e = eighths - x * 8;
    const float at =
        DAW_UI_BANDS_LO_DB +
        (float)((x + 0.5) / w) * (DAW_UI_BANDS_HI_DB - DAW_UI_BANDS_LO_DB);

    daw_screen_area_text(
        screen, comp, row, col + x, e >= 8 ? "█" : EIGHTHS[e], 1,
        style ? style : &screen->zone[daw_ui_bands_zone(at)], 0);
  }
}

unsigned char *daw_screen_img_pixels(SCREEN *screen, DAW_SCREEN_BAND_IMG *image,
                                     int row, int x0, int w, int rows,
                                     int *cell_w, int *cell_h) {
  if (!ctui_icon_enabled() || ctui_drawn_cell_px(cell_w, cell_h) != 0 ||
      !daw_screen_area_any(screen, row, x0, w, rows)) {
    return NULL;
  }

  const size_t bytes = (size_t)(w * *cell_w) * (size_t)(rows * *cell_h) * 4;
  if (bytes > image->cap) {
    unsigned char *x = realloc(image->rgba, bytes);
    unsigned char *y = realloc(image->shown, bytes);

    image->rgba = x ? x : image->rgba;
    image->shown = y ? y : image->shown;

    if (!x || !y) {
      return NULL;
    }

    image->cap = bytes;
    image->w = 0;
  }

  return image->rgba;
}

int daw_screen_img_put(SCREEN *screen, CTUI_COMPOSITOR *comp,
                       DAW_SCREEN_BAND_IMG *image, const char *name, int row,
                       int x0, int w, int rows) {
  int cell_w;
  int ch;

  if (!daw_screen_area_any(screen, row, x0, w, rows) ||
      ctui_drawn_cell_px(&cell_w, &ch) != 0) {
    return 0;
  }

  const int pw = w * cell_w;
  const int px_h = rows * ch;
  const size_t bytes = (size_t)pw * (size_t)px_h * 4;
  char path[4096];
  unsigned id;

  if (ctui_gfx_sunk()) {
    /* to a graphics sink (a window, ctui-wm): one slot, the pixels sent
     * when they change (or the slot went to another image), no file */
    snprintf(path, sizeof path, "daw-%s-%d", name, (int)getpid());
    int fresh;
    id = ctui_icon_slot(path, &fresh);

    if (id && (fresh || image->w != pw || image->h != px_h ||
               (!image->same && memcmp(image->rgba, image->shown, bytes)))) {
      ctui_gfx_place_rgba(id, image->rgba, pw, px_h, w, rows);
      screen->live_drawn = 1;
      image->w = pw;
      image->h = px_h;
      memcpy(image->shown, image->rgba, bytes);
    }

    return id ? daw_screen_area_pic(screen, comp, row, x0, id, w, rows) : 0;
  }

  if (image->w == pw && image->h == px_h &&
      (image->same || !memcmp(image->rgba, image->shown, bytes))) {
    snprintf(path, sizeof path, "%s/daw-%s-%d-%d.png", ctui_drawn_dir(), name,
             (int)getpid(), image->flip);
    id = ctui_icon_id_box(path, w, rows);
  }

  else {
    snprintf(path, sizeof path, "%s/daw-%s-%d-%d.png", ctui_drawn_dir(), name,
             (int)getpid(), !image->flip);
    daw_os_mkdir(ctui_drawn_dir(), 0700);

    if (daw_mon_png_write(path, image->rgba, pw, px_h) != 0) {
      return 0;
    }

    image->flip = !image->flip;
    screen->live_drawn = 1;
    image->w = pw;
    image->h = px_h;
    memcpy(image->shown, image->rgba, bytes);
    id = ctui_icon_id_again(path, w, rows);
  }

  return daw_screen_area_pic(screen, comp, row, x0, id, w, rows);
}

int daw_screen_img_same(DAW_SCREEN_BAND_IMG *image, uint64_t key) {
  image->same = image->w > 0 && image->key == key;
  image->key = key;
  return image->same;
}

void daw_screen_img_drop(DAW_SCREEN_BAND_IMG *image, const char *name) {
  for (int f = 0; f < 2 && image->cap; f++) {
    char path[4096];
    snprintf(path, sizeof path, "%s/daw-%s-%d-%d.png", ctui_drawn_dir(), name,
             (int)getpid(), f);
    unlink(path);
  }

  free(image->rgba);
  free(image->shown);
  memset(image, 0, sizeof *image);
}

/* the name band b of slot's image goes by */
static void img_name(int slot, int band, char *out, size_t cap) {
  snprintf(out, cap, "bands-%d-%d", slot, band);
}

/* `band`'s bars as an image over rows x w cells from (row, x0) of the
 * area: 1 shown so */
static int image(SCREEN *screen, CTUI_COMPOSITOR *comp, int slot, int band,
                 const DAW_UI_BAND_PAINT *paint, int row, int x0, int w,
                 int rows) {
  DAW_SCREEN_BAND_IMG *image = &screen->bands[slot].img[band];
  int cell_w;
  int ch;
  unsigned char *px =
      daw_screen_img_pixels(screen, image, row, x0, w, rows, &cell_w, &ch);

  if (!px) {
    return 0;
  }

  daw_ui_bands_paint(paint, &daw_ui_bands_colors, w, rows, cell_w, ch, px);
  char name[64];

  img_name(slot, band, name, sizeof name);
  return daw_screen_img_put(screen, comp, image, name, row, x0, w, rows);
}

/* the splits' track at (row, col), their values on the row under it */
static void crossover(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                      const DAW_UI_BANDS *bands,
                      const DAW_UI_BANDS_GEO *bands_geo, int row, int col,
                      int off) {
  const DAW_DEVICE *device = screen->lo.panel[panel].dev;
  const int x0 = col + bands_geo->track_col;
  const int w = bands_geo->track_w;

  daw_screen_area_text(screen, comp, row, col, "Hz", DAW_UI_BANDS_NAME_W,
                       &screen->dim, 0);
  for (int x = 0; x < w; x++) {
    daw_screen_area_text(screen, comp, row, x0 + x, "─", 1, &screen->dim, 0);
  }

  int free = 0; /* the labels' row: the first column not written */
  for (int k = 0; k < bands->n - 1; k++) {
    const int i = handle_slot(screen, panel, bands->split[k]);
    if (i < 0) {
      continue;
    }

    const DAW_UI_SLOT *slot = &screen->lo.slot[i];
    const int x =
        (int)lround(daw_ui_handle_x(slot, device->params[slot->param]));
    const CTUI_CELL *style = i == screen->focus ? &screen->sel
                             : off              ? &screen->dim
                                                : &screen->accent;

    daw_screen_area_text(screen, comp, row, x0 + x, "┃", 1, style, 0);
    if (bands_geo->labels) {
      char value[32];
      daw_screen_param_text(screen, device, slot->param,
                            device->params[slot->param], value, sizeof value);
      const int len = (int)strlen(value); /* (ASCII) */
      int at = x - len / 2;

      at = at + len > w ? w - len : at;
      at = at < free ? free : at;
      daw_screen_area_text(screen, comp, row + 1, x0 + at, value, w - at,
                           i == screen->focus ? &screen->sel : &screen->dim, 0);
      free = at + len + 1;
    }
  }
}

/* a band's thresholds as figures: "▲below ▼above", "▼threshold lim
 * limiter's" (" off" after it while off) */
typedef struct {
  float above, below, lim;
  int lim_is; /* DAW_UI_BAND_PAINT's */
} THRESHOLDS;

static void figures(SCREEN *screen, CTUI_COMPOSITOR *comp,
                    const DAW_UI_BANDS_GEO *bands_geo, int row, int x0, int w,
                    float level, float gain, const THRESHOLDS *thresholds,
                    const CTUI_CELL *lift, const CTUI_CELL *squash);

static int is_focus(const SCREEN *screen, int i) {
  return i >= 0 && i == screen->focus;
}

/* band b's rows from row: its track, the level after its gain, figures */
static void band(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                 const DAW_UI_BANDS *bands, const DAW_UI_BANDS_GEO *bands_geo,
                 int idx, int slot, int row, int col, int off) {
  const DAW_UI_BANDS_SHOWN *bands_shown = &screen->bands[slot].v;
  const DAW_DEVICE *device = screen->lo.panel[panel].dev;
  const int x0 = col + bands_geo->track_col;
  const int w = bands_geo->track_w;
  const int slot_at = handle_slot(screen, panel, bands->above[idx]);
  const int ib = bands->below[idx] != DAW_UI_BANDS_NONE
                     ? handle_slot(screen, panel, bands->below[idx])
                     : -1;
  const int il = bands->lim[idx] != DAW_UI_BANDS_NONE
                     ? handle_slot(screen, panel, bands->lim[idx])
                     : -1;
  THRESHOLDS thresholds = {device->params[bands->above[idx]], -INFINITY, 0.0f,
                           0};

  if (bands->below[idx] != DAW_UI_BANDS_NONE) {
    thresholds.below = device->params[bands->below[idx]];
  }

  if (bands->lim[idx] != DAW_UI_BANDS_NONE) {
    thresholds.lim = device->params[bands->lim[idx]];
    thresholds.lim_is = bands->lim_on[idx] == DAW_UI_BANDS_NONE ||
                                device->params[bands->lim_on[idx]] >= 0.5f
                            ? 1
                            : 2;
  }

  const int xa = cell_of(thresholds.above, w);
  const int xb = cell_of(thresholds.below, w);
  const int xl = thresholds.lim_is == 1 ? cell_of(thresholds.lim, w) : w;
  const CTUI_CELL *text = off ? &screen->dim : &screen->text;
  const CTUI_CELL *lift = off ? &screen->dim : &screen->accent;
  const CTUI_CELL *squash = off ? &screen->dim : &screen->warn;
  const CTUI_CELL *limit =
      off || thresholds.lim_is == 2 ? &screen->dim : &screen->zone[2];
  /* its name: lit while one of its handles is focused, the accent's while
   * its knobs are the ones shown */
  const int picked = !off && daw_ui_bands_selected(device) == idx;
  daw_screen_area_text(screen, comp, row, col, daw_ui_bands_name(idx, bands->n),
                       DAW_UI_BANDS_NAME_W - 1,
                       is_focus(screen, slot_at) || is_focus(screen, ib) ||
                               is_focus(screen, il)
                           ? &screen->sel
                       : picked ? &screen->accent
                                : text,
                       0);
  const float level = off ? -INFINITY : bands_shown->level[idx];
  const float gain = bands_shown->gain[idx];
  const DAW_UI_BAND_PAINT paint = {level,
                                   gain,
                                   thresholds.above,
                                   thresholds.below,
                                   is_focus(screen, slot_at) ? 1
                                   : is_focus(screen, ib)    ? 2
                                   : is_focus(screen, il)    ? 3
                                                             : 0,
                                   off,
                                   thresholds.lim,
                                   thresholds.lim_is};

  if (image(screen, comp, slot, idx, &paint, row, x0, w,
            bands_geo->lines < 2 ? 1 : 2)) {
    figures(screen, comp, bands_geo, row, x0, w, level, gain, &thresholds, lift,
            squash);
    return;
  }

  /* the track: lifted under ▲, pulled down over ▼ (harder over the
   * limiter's), the level over it */
  for (int x = 0; x < w; x++) {
    const int zone = x < xb ? 1 : x > xl ? 3 : x > xa ? 2 : 0;
    daw_screen_area_text(screen, comp, row, x0 + x,
                         zone == 3 ? "┅"
                         : zone    ? "┄"
                                   : "─",
                         1,
                         zone == 1   ? lift
                         : zone == 2 ? squash
                         : zone == 3 ? limit
                                     : &screen->dim,
                         0);
  }

  const CTUI_CELL *zoned = off ? &screen->dim : NULL;
  bar(screen, comp, row, x0, w, level, 0, zoned);

  if (ib >= 0) {
    daw_screen_area_text(screen, comp, row, x0 + (xb < 0 ? 0 : xb), "▲", 1,
                         is_focus(screen, ib) ? &screen->sel : lift, 0);
  }

  if (il >= 0) {
    daw_screen_area_text(screen, comp, row, x0 + cell_of(thresholds.lim, w),
                         thresholds.lim_is == 2 ? "▽" : "▼", 1,
                         is_focus(screen, il) ? &screen->sel : limit, 0);
  }

  daw_screen_area_text(screen, comp, row, x0 + xa, "▼", 1,
                       is_focus(screen, slot_at) ? &screen->sel : squash, 0);
  if (bands_geo->lines < 2) {
    return;
  }

  /* after the gain: what's left, then what it took off or added */
  const float out = level + gain;
  if (isfinite(level)) {
    /* (the cells the bars end in: a lift drawn over the level's last) */
    const int e_in = eighths_of(level, w);
    const int e_out = eighths_of(out, w);

    bar(screen, comp, row + 1, x0, w, gain < 0.0f ? out : level, 0, zoned);
    if (gain < -0.05f) {
      for (int x = (e_out + 7) / 8; x * 8 < e_in && x < w; x++) {
        daw_screen_area_text(screen, comp, row + 1, x0 + x, "░", 1,
                             &screen->dim, 0);
      }
    }

    else if (gain > 0.05f) {
      bar(screen, comp, row + 1, x0, w, out, e_in / 8, lift);
    }
  }

  figures(screen, comp, bands_geo, row, x0, w, level, gain, &thresholds, lift,
          squash);
}

/* a band's third row: its thresholds, its gain */
static void figures(SCREEN *screen, CTUI_COMPOSITOR *comp,
                    const DAW_UI_BANDS_GEO *bands_geo, int row, int x0, int w,
                    float level, float gain, const THRESHOLDS *thresholds,
                    const CTUI_CELL *lift, const CTUI_CELL *squash) {
  if (bands_geo->lines < 3) {
    return;
  }

  char figure[64];
  char gain_text[24];

  if (thresholds->lim_is) {
    snprintf(figure, sizeof figure, "▼%.1f lim %.1f%s",
             (double)thresholds->above, (double)thresholds->lim,
             thresholds->lim_is == 2 ? " off" : "");
  }

  else {
    snprintf(figure, sizeof figure, "▲%.1f ▼%.1f", (double)thresholds->below,
             (double)thresholds->above);
  }

  daw_screen_area_text(screen, comp, row + 2, x0, figure, w, &screen->dim, 0);
  if (isfinite(level) && fabsf(gain) >= 0.05f) {
    snprintf(gain_text, sizeof gain_text, "%+.1f dB", (double)gain);
  }

  else if (isfinite(level)) {
    snprintf(gain_text, sizeof gain_text, "0.0 dB");
  }

  else {
    snprintf(gain_text, sizeof gain_text, "-- dB");
  }

  const int len = (int)strlen(gain_text);
  daw_screen_area_text(screen, comp, row + 2, x0 + w - len, gain_text, len,
                       !isfinite(level) || fabsf(gain) < 0.05f ? &screen->dim
                       : gain < 0.0f                           ? squash
                                                               : lift,
                       0);
}

void daw_screen_bands_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_BANDS bands;

  if (!daw_ui_bands(device, &device->type->pictures[ui_panel->views[idx].pic],
                    &bands)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_BANDS_GEO bands_geo;
  daw_ui_bands_geo(bands.n, ui_panel->views[idx].w, ui_panel->views[idx].h,
                   &bands_geo);

  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const int slot = shown(screen, device);

  crossover(screen, comp, panel, &bands, &bands_geo, row + bands_geo.xover, col,
            off);
  for (int j = 0; j < bands.n; j++) {
    band(screen, comp, panel, &bands, &bands_geo, j, slot,
         row + bands_geo.band[j], col, off);
  }

  if (bands_geo.axis < 0) {
    return;
  }

  daw_screen_area_text(screen, comp, row + bands_geo.axis, col, "dB",
                       DAW_UI_BANDS_NAME_W, &screen->dim, 0);
  for (int db = (int)DAW_UI_BANDS_LO_DB; db <= (int)DAW_UI_BANDS_HI_DB;
       db += 20) {
    char tick[8];
    snprintf(tick, sizeof tick, "%d", db);
    const int len = (int)strlen(tick);
    int x = cell_of((float)db, bands_geo.track_w);

    x = x + len > bands_geo.track_w ? bands_geo.track_w - len : x;
    daw_screen_area_text(screen, comp, row + bands_geo.axis,
                         col + bands_geo.track_col + x, tick, len, &screen->dim,
                         0);
  }
}
