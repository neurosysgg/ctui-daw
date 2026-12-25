#include "palette.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "bands.h"
#include "bars.h"
#include "curve.h"
#include "decay.h"
#include "filterbank.h"
#include "levels.h"
#include "monitor.h"
#include "onset.h"
#include "response.h"
#include "shaper.h"
#include "steps.h"
#include "taps.h"
#include "transfer.h"
#include "widths.h"

const DAW_UI_PALETTE daw_ui_palette_default = {
    .role =
        {
            [DAW_PAL_BG] = {0x0c, 0x0e, 0x12},
            [DAW_PAL_GRID] = {0x1e, 0x22, 0x2a},
            [DAW_PAL_MID] = {0x3a, 0x40, 0x4c},
            [DAW_PAL_LINE] = {0xc8, 0xd0, 0xdc},
            [DAW_PAL_WHITE] = {0xf4, 0xf4, 0xf4},
            [DAW_PAL_DARK] = {0x10, 0x10, 0x14},
            [DAW_PAL_PANEL] = {0x18, 0x18, 0x1c},
            [DAW_PAL_GREY] = {0x6c, 0x6c, 0x74},
            [DAW_PAL_OFF] = {0x5c, 0x62, 0x70},
            [DAW_PAL_COLD] = {0x30, 0x90, 0xe0},
            [DAW_PAL_DEEP] = {0x30, 0x60, 0x90},
            [DAW_PAL_HOT] = {0xd0, 0x60, 0x40},
            [DAW_PAL_AMBER] = {0xe8, 0xb0, 0x40},
            [DAW_PAL_ORANGE] = {0xe8, 0xa0, 0x48},
            [DAW_PAL_GREEN] = {0x48, 0xc0, 0x60},
            [DAW_PAL_YELLOW] = {0xe8, 0xc0, 0x38},
            [DAW_PAL_RED] = {0xf0, 0x48, 0x38},
            [DAW_PAL_LIMIT] = {0xe0, 0x38, 0x58},
            [DAW_PAL_FROZEN] = {0xa8, 0xd8, 0xf0},
        },
    .track = {{0xe0, 0x8a, 0x4f},
              {0xd9, 0xb8, 0x4a},
              {0x8d, 0xc2, 0x5a},
              {0x4f, 0xb8, 0xa8},
              {0x5a, 0x9b, 0xd8},
              {0x9b, 0x7f, 0xd8},
              {0xd8, 0x6f, 0xa8},
              {0xb5, 0x8f, 0x6c}},
};

DAW_UI_PALETTE daw_ui_palette = daw_ui_palette_default;

const char *const daw_ui_palette_names[DAW_PAL_ROLES] = {
    [DAW_PAL_BG] = "bg",         [DAW_PAL_GRID] = "grid",
    [DAW_PAL_MID] = "mid",       [DAW_PAL_LINE] = "line",
    [DAW_PAL_WHITE] = "white",   [DAW_PAL_DARK] = "dark",
    [DAW_PAL_PANEL] = "panel",   [DAW_PAL_GREY] = "grey",
    [DAW_PAL_OFF] = "off",       [DAW_PAL_COLD] = "cold",
    [DAW_PAL_DEEP] = "deep",     [DAW_PAL_HOT] = "hot",
    [DAW_PAL_AMBER] = "amber",   [DAW_PAL_ORANGE] = "orange",
    [DAW_PAL_GREEN] = "green",   [DAW_PAL_YELLOW] = "yellow",
    [DAW_PAL_RED] = "red",       [DAW_PAL_LIMIT] = "limit",
    [DAW_PAL_FROZEN] = "frozen",
};

int daw_ui_pal_role(const unsigned char def[3]) {
  int best = 0;
  long best_d = -1;

  for (int k = 0; k < DAW_PAL_ROLES; k++) {
    const unsigned char *bytes = daw_ui_palette_default.role[k];
    long d = 0;

    for (int i = 0; i < 3; i++) {
      d += (long)(def[i] - bytes[i]) * (def[i] - bytes[i]);
    }

    if (best_d < 0 || d < best_d) {
      best = k;
      best_d = d;
    }
  }

  return best;
}

void daw_ui_pal(const unsigned char def[3], unsigned char out[3]) {
  const int idx = daw_ui_pal_role(def);
  const unsigned char *was = daw_ui_palette_default.role[idx];
  const unsigned char *now = daw_ui_palette.role[idx];

  for (int i = 0; i < 3; i++) {
    const int value = def[i] + now[i] - was[i];
    out[i] = (unsigned char)(value < 0 ? 0 : value > 255 ? 255 : value);
  }
}

const unsigned char *daw_ui_pal_c(const unsigned char def[3]) {
  static unsigned char ring[8][3];
  static unsigned at;
  unsigned char *out = ring[at++ % 8];

  daw_ui_pal(def, out);
  return out;
}

const unsigned char *daw_ui_pal_get(int idx) {
  return daw_ui_palette.role[idx];
}

int daw_ui_pal_hex(const char *text, unsigned char out[3]) {
  text += *text == '#';
  if (strlen(text) != 6) {
    return 0;
  }

  for (int i = 0; i < 6; i++) {
    if (!isxdigit((unsigned char)text[i])) {
      return 0;
    }
  }

  for (int i = 0; i < 3; i++) {
    const char h[3] = {text[2 * i], text[2 * i + 1], 0};
    out[i] = (unsigned char)strtol(h, NULL, 16);
  }

  return 1;
}

/* the device panels' colour sets: their defaults kept the first time, each
 * made again from them by the palette (a triple at a time: every field is
 * one) */
#define SET(x) {&x, sizeof x}
static const struct {
  void *live;
  size_t n;
} SETS[] = {
    SET(daw_ui_bars_colors),     SET(daw_mon_colors),
    SET(daw_ui_bands_colors),    SET(daw_ui_curve_colors),
    SET(daw_ui_taps_colors),     SET(daw_ui_levels_colors),
    SET(daw_ui_decay_colors),    SET(daw_ui_onset_colors),
    SET(daw_ui_fbank_colors),    SET(daw_ui_shaper_colors),
    SET(daw_ui_transfer_colors), SET(daw_ui_steps_colors),
    SET(daw_ui_widths_colors),   SET(daw_ui_response_colors),
};
#define N_SETS (sizeof SETS / sizeof *SETS)
#define SETS_BYTES 1024
_Static_assert(
    sizeof daw_ui_bars_colors + sizeof daw_mon_colors +
            sizeof daw_ui_bands_colors + sizeof daw_ui_curve_colors +
            sizeof daw_ui_taps_colors + sizeof daw_ui_levels_colors +
            sizeof daw_ui_decay_colors + sizeof daw_ui_onset_colors +
            sizeof daw_ui_fbank_colors + sizeof daw_ui_shaper_colors +
            sizeof daw_ui_transfer_colors + sizeof daw_ui_steps_colors +
            sizeof daw_ui_widths_colors + sizeof daw_ui_response_colors <=
        SETS_BYTES,
    "the colour sets' defaults fit");

void daw_ui_palette_set(const DAW_UI_PALETTE *palette) {
  static unsigned char defaults[SETS_BYTES];
  static int kept;
  size_t at = 0;

  if (!kept) {
    for (size_t i = 0; i < N_SETS; i++) {
      memcpy(defaults + at, SETS[i].live, SETS[i].n);
      at += SETS[i].n;
    }

    kept = 1;
    at = 0;
  }

  daw_ui_palette = *palette;
  for (size_t i = 0; i < N_SETS; i++) {
    unsigned char *live = SETS[i].live;
    for (size_t b = 0; b + 3 <= SETS[i].n; b += 3) {
      daw_ui_pal(defaults + at + b, live + b);
    }

    at += SETS[i].n;
  }
}
