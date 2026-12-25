#include "steps.h"

#include <math.h>
#include <string.h>

int daw_ui_steps_is(const DAW_DEVICE *device, const DAW_PICTURE *picture) {
  return device && picture && picture->kind == DAW_PICTURE_STEPS &&
         device->type == &daw_arp_type;
}

const DAW_UI_STEPS *daw_ui_steps(DAW_UI_STEPS *steps, const DAW_DEVICE *device,
                                 uint32_t rate) {
  const uint32_t n_params =
      device->type->n_params < 32 ? device->type->n_params : 32;
  if (steps->valid && steps->rate == rate &&
      !memcmp(steps->params, device->params,
              n_params * sizeof *device->params)) {
    return steps;
  }

  memcpy(steps->params, device->params, n_params * sizeof *device->params);
  steps->rate = rate;
  steps->n = daw_arp_pattern(device->params, rate ? rate : 48000,
                             DAW_UI_STEPS_BEATS, steps->step, DAW_UI_STEPS_MAX);
  int lo = 127;
  int hi = 0;

  for (size_t i = 0; i < steps->n; i++) {
    lo = steps->step[i].pitch < lo ? steps->step[i].pitch : lo;
    hi = steps->step[i].pitch > hi ? steps->step[i].pitch : hi;
  }

  if (!steps->n) {
    lo = 60;
    hi = 71;
  }

  /* an octave at least, about the middle */
  while (hi - lo < 11) {
    if ((hi - lo) % 2) {
      hi++;
    }

    else {
      lo--;
    }
  }

  steps->lo = lo;
  steps->hi = hi;
  steps->valid = 1;

  return steps;
}

void daw_ui_steps_geo(int w, int h, DAW_UI_STEPS_GEO *steps_geo) {
  steps_geo->axis = h >= 5 ? h - 1 : -1;
  steps_geo->figures = h >= 7 ? 0 : -1;
  steps_geo->plot_row = steps_geo->figures + 1;
  steps_geo->plot_h =
      (steps_geo->axis >= 0 ? steps_geo->axis : h) - steps_geo->plot_row;
  steps_geo->plot_h = steps_geo->plot_h < 1 ? 1 : steps_geo->plot_h;
  steps_geo->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  steps_geo->plot_w = w - 1 < 4 ? 4 : w - 1;
}

double daw_ui_steps_x(double beat, int count) {
  return beat / DAW_UI_STEPS_BEATS * count;
}

int daw_ui_steps_half(const DAW_UI_STEPS *steps, int pitch, int h) {
  const int span = steps->hi - steps->lo;
  const double t = span > 0 ? (double)(pitch - steps->lo) / span : 0.5;
  return (int)lround(t * (2 * h - 1));
}

DAW_UI_STEPS_COLORS daw_ui_steps_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .beat = {0x18, 0x1c, 0x24},
    .bar = {0x3a, 0x40, 0x4c},
    .octave = {0x14, 0x18, 0x1e},
    .note = {0x48, 0xc0, 0x60},
};

static void put(unsigned char *rgba, int pw, int px_h, int x, int y,
                const unsigned char color[3]) {
  if (x >= 0 && x < pw && y >= 0 && y < px_h) {
    unsigned char *pixel = rgba + 4 * ((size_t)y * (size_t)pw + (size_t)x);
    pixel[0] = color[0];
    pixel[1] = color[1];
    pixel[2] = color[2];
    pixel[3] = 0xff;
  }
}

void daw_ui_steps_paint(const DAW_UI_STEPS *steps, int off,
                        const DAW_UI_STEPS_COLORS *steps_colors, int w, int h,
                        int cell_w, int ch, unsigned char *rgba) {
  const int pw = w * cell_w;
  const int px_h = h * ch;
  const int span =
      steps && steps->hi > steps->lo ? steps->hi - steps->lo + 1 : 12;
  const double row = (double)px_h / span; /* px a semitone */

  for (int y = 0; y < px_h; y++) {
    const int pitch = steps ? steps->hi - (int)(y / row) : 0;
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, px_h, x, y,
          steps && pitch % 12 == 0 ? steps_colors->octave : steps_colors->bg);
    }
  }

  for (int bar = 1; bar < (int)DAW_UI_STEPS_BEATS; bar++) {
    const int x = (int)lround(daw_ui_steps_x(bar, pw));
    for (int y = 0; y < px_h; y++) {
      put(rgba, pw, px_h, x, y,
          bar % 4 ? steps_colors->beat : steps_colors->bar);
    }
  }

  if (!steps) {
    return;
  }

  /* each note a bar a px short of its next */
  for (size_t i = 0; i < steps->n; i++) {
    const DAW_ARP_STEP *step = &steps->step[i];
    const int x0 = (int)lround(daw_ui_steps_x(step->beat, pw));
    const int x1 = (int)lround(daw_ui_steps_x(step->beat + step->length, pw));
    const int y0 = (int)lround((steps->hi - step->pitch) * row);
    const int y1 = (int)lround((steps->hi - step->pitch + 1) * row);
    unsigned char color[3];
    const float value = off ? 0.35f : 0.5f + 0.5f * step->velocity;

    for (int j = 0; j < 3; j++) {
      color[j] = (unsigned char)(steps_colors->bg[j] +
                                 (steps_colors->note[j] - steps_colors->bg[j]) *
                                     value);
    }

    for (int y = y0 + (y1 - y0 > 3 ? 1 : 0); y < y1; y++) {
      for (int x = x0; x < (x1 - 1 > x0 ? x1 - 1 : x0 + 1); x++) {
        put(rgba, pw, px_h, x, y, color);
      }
    }
  }
}
