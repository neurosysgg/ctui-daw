#include "steps.h"

#include <math.h>
#include <string.h>

int daw_ui_steps_is(const DAW_DEVICE *d, const DAW_PICTURE *pic) {
  return d && pic && pic->kind == DAW_PICTURE_STEPS && d->type == &daw_arp_type;
}

const DAW_UI_STEPS *daw_ui_steps(DAW_UI_STEPS *s, const DAW_DEVICE *d,
                                 uint32_t rate) {
  const uint32_t np = d->type->n_params < 32 ? d->type->n_params : 32;
  if (s->valid && s->rate == rate &&
      !memcmp(s->params, d->params, np * sizeof *d->params)) {
    return s;
  }
  memcpy(s->params, d->params, np * sizeof *d->params);
  s->rate = rate;
  s->n = daw_arp_pattern(d->params, rate ? rate : 48000, DAW_UI_STEPS_BEATS,
                         s->step, DAW_UI_STEPS_MAX);
  int lo = 127, hi = 0;
  for (size_t i = 0; i < s->n; i++) {
    lo = s->step[i].pitch < lo ? s->step[i].pitch : lo;
    hi = s->step[i].pitch > hi ? s->step[i].pitch : hi;
  }
  if (!s->n) {
    lo = 60;
    hi = 71;
  }
  /* an octave at least, about the middle */
  while (hi - lo < 11) {
    if ((hi - lo) % 2) {
      hi++;
    } else {
      lo--;
    }
  }
  s->lo = lo;
  s->hi = hi;
  s->valid = 1;
  return s;
}

void daw_ui_steps_geo(int w, int h, DAW_UI_STEPS_GEO *g) {
  g->axis = h >= 5 ? h - 1 : -1;
  g->figures = h >= 7 ? 0 : -1;
  g->plot_row = g->figures + 1;
  g->plot_h = (g->axis >= 0 ? g->axis : h) - g->plot_row;
  g->plot_h = g->plot_h < 1 ? 1 : g->plot_h;
  g->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  g->plot_w = w - 1 < 4 ? 4 : w - 1;
}

double daw_ui_steps_x(double beat, int n) {
  return beat / DAW_UI_STEPS_BEATS * n;
}

int daw_ui_steps_half(const DAW_UI_STEPS *s, int pitch, int h) {
  const int span = s->hi - s->lo;
  const double t = span > 0 ? (double)(pitch - s->lo) / span : 0.5;
  return (int)lround(t * (2 * h - 1));
}

const DAW_UI_STEPS_COLORS daw_ui_steps_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .beat = {0x18, 0x1c, 0x24},
    .bar = {0x3a, 0x40, 0x4c},
    .octave = {0x14, 0x18, 0x1e},
    .note = {0x48, 0xc0, 0x60},
};

static void put(unsigned char *rgba, int pw, int ph, int x, int y,
                const unsigned char c[3]) {
  if (x >= 0 && x < pw && y >= 0 && y < ph) {
    unsigned char *o = rgba + 4 * ((size_t)y * (size_t)pw + (size_t)x);
    o[0] = c[0];
    o[1] = c[1];
    o[2] = c[2];
    o[3] = 0xff;
  }
}

void daw_ui_steps_paint(const DAW_UI_STEPS *s, int off,
                        const DAW_UI_STEPS_COLORS *k, int w, int h, int cw,
                        int ch, unsigned char *rgba) {
  const int pw = w * cw, ph = h * ch;
  const int span = s && s->hi > s->lo ? s->hi - s->lo + 1 : 12;
  const double row = (double)ph / span; /* px a semitone */
  for (int y = 0; y < ph; y++) {
    const int pitch = s ? s->hi - (int)(y / row) : 0;
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, ph, x, y, s && pitch % 12 == 0 ? k->octave : k->bg);
    }
  }
  for (int b = 1; b < (int)DAW_UI_STEPS_BEATS; b++) {
    const int x = (int)lround(daw_ui_steps_x(b, pw));
    for (int y = 0; y < ph; y++) {
      put(rgba, pw, ph, x, y, b % 4 ? k->beat : k->bar);
    }
  }
  if (!s) {
    return;
  }
  /* each note a bar a px short of its next */
  for (size_t i = 0; i < s->n; i++) {
    const DAW_ARP_STEP *st = &s->step[i];
    const int x0 = (int)lround(daw_ui_steps_x(st->beat, pw)),
              x1 = (int)lround(daw_ui_steps_x(st->beat + st->length, pw));
    const int y0 = (int)lround((s->hi - st->pitch) * row),
              y1 = (int)lround((s->hi - st->pitch + 1) * row);
    unsigned char c[3];
    const float v = off ? 0.35f : 0.35f + 0.65f * st->velocity;
    for (int j = 0; j < 3; j++) {
      c[j] = (unsigned char)(k->bg[j] + (k->note[j] - k->bg[j]) * v);
    }
    for (int y = y0 + (y1 - y0 > 3 ? 1 : 0); y < y1; y++) {
      for (int x = x0; x < (x1 - 1 > x0 ? x1 - 1 : x0 + 1); x++) {
        put(rgba, pw, ph, x, y, c);
      }
    }
  }
}
