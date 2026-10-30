#include "irview.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "engine/effects/convolver.h"
#include "engine/instruments/granular.h"

/* the file's peak over 256 stretches (both channels, its loudest one at
 * 1), kept for the last file asked about: a panel redrawn doesn't read
 * the whole file again */
#define BINS 256
static const DAW_SAMPLE *g_of;
static const float *g_frames;
static float g_bins[BINS];

static void bins(const DAW_SAMPLE *s) {
  if (g_of == s && g_frames == s->frames) {
    return;
  }
  g_of = s;
  g_frames = s->frames;
  float top = 0.0f;
  for (int b = 0; b < BINS; b++) {
    const uint64_t a = (uint64_t)s->frame_count * b / BINS;
    const uint64_t e = (uint64_t)s->frame_count * (b + 1) / BINS;
    float m = 0.0f;
    for (uint64_t i = a * s->channels; i < e * s->channels; i++) {
      m = fabsf(s->frames[i]) > m ? fabsf(s->frames[i]) : m;
    }
    g_bins[b] = m;
    top = m > top ? m : top;
  }
  for (int b = 0; top > 0.0f && b < BINS; b++) {
    g_bins[b] /= top;
  }
}

static const DAW_SAMPLE *ir_of(const DAW_DEVICE *d) {
  const DAW_SAMPLE *s = d && d->type == &daw_convolver_type ? d->data : NULL;
  return s && s->frames && s->frame_count && s->rate && s->channels ? s : NULL;
}

/* the kept part's seconds, as convolver.c's prepare() makes it */
static double kept(const DAW_DEVICE *d, const DAW_SAMPLE *s, double *from,
                   double *to) {
  *from = d->params[CONV_START] * 0.01;
  *to = d->params[CONV_END] * 0.01;
  if (*to <= *from) {
    *to = *from + 1.0 / s->frame_count;
  }
  return (*to - *from) * s->frame_count / s->rate * d->params[CONV_STRETCH] *
         0.01;
}

int daw_ui_ir_levels(const DAW_DEVICE *d, float *y, int dots) {
  const DAW_SAMPLE *s = ir_of(d);
  if (!s) {
    return 0;
  }
  bins(s);
  double from, to;
  const double secs = kept(d, s, &from, &to);
  const int rev = d->params[CONV_REVERSE] >= 0.5f;
  const double dec = d->params[CONV_DECAY] * 0.01;
  const double att = d->params[CONV_ATTACK] * 0.001;
  for (int x = 0; x < dots; x++) {
    double u0 = (double)x / dots, u1 = (double)(x + 1) / dots;
    /* the file's stretch under this column */
    double f0 = rev ? to - u1 * (to - from) : from + u0 * (to - from);
    double f1 = rev ? to - u0 * (to - from) : from + u1 * (to - from);
    int b0 = (int)(f0 * BINS), b1 = (int)ceil(f1 * BINS);
    b1 = b1 > b0 ? b1 : b0 + 1;
    float m = 0.0f;
    for (int b = b0; b < b1 && b < BINS; b++) {
      m = g_bins[b] > m ? g_bins[b] : m;
    }
    const double u = (u0 + u1) * 0.5;
    double g =
        dec < 1.0 ? pow(2.0, -(60.0 / 6.0206) * u * (1.0 / dec - 1.0)) : 1.0;
    g *= att > 0.0 && u * secs < att ? u * secs / att : 1.0;
    const double db = m * g > 0.0 ? 20.0 * log10(m * g) : -96.0;
    const double v = (db + 60.0) / 60.0;
    y[x] = (float)(v < 0.0 ? 0.0 : v > 1.0 ? 1.0 : v);
  }
  return 1;
}

int daw_ui_grain_levels(const DAW_DEVICE *d, float *y, int dots) {
  const DAW_SAMPLE *s = d && d->type == &daw_granular_type ? d->data : NULL;
  if (!s || !s->frames || !s->frame_count || !s->channels) {
    return 0;
  }
  bins(s);
  for (int x = 0; x < dots; x++) {
    int b0 = x * BINS / dots, b1 = (x + 1) * BINS / dots;
    b1 = b1 > b0 ? b1 : b0 + 1;
    float m = 0.0f;
    for (int b = b0; b < b1 && b < BINS; b++) {
      m = g_bins[b] > m ? g_bins[b] : m;
    }
    y[x] = m; /* linear: a sound's shape, not a tail's */
  }
  return 1;
}

void daw_ui_grain_span(const DAW_DEVICE *d, double *from, double *to) {
  const double at = d->params[GRN_POSITION] * 0.01;
  const double sp = d->params[GRN_SPRAY] * 0.01;
  *from = at - sp > 0.0 ? at - sp : 0.0;
  *to = at + sp < 1.0 ? at + sp : 1.0;
}

void daw_ui_ir_name(const DAW_DEVICE *d, char *name, size_t cap) {
  const DAW_SAMPLE *s = d && daw_type_takes_sample(d->type) ? d->data : NULL;
  if (!s || !s->path) {
    snprintf(name, cap,
             d && d->type == &daw_granular_type ? "No sample" : "No IR");
    return;
  }
  const char *b = strrchr(s->path, '/');
  snprintf(name, cap, "%s", b ? b + 1 : s->path);
  char *dot = strrchr(name, '.');
  if (dot && dot != name) {
    *dot = '\0';
  }
}

void daw_ui_ir_what(const DAW_DEVICE *d, char *what, size_t cap) {
  const DAW_SAMPLE *s = ir_of(d);
  if (!s) {
    snprintf(what, cap, d && d->data ? "missing" : "▸ load");
    return;
  }
  double from, to;
  /* in a slot's 8 cells */
  static const char *const LAYOUT[] = {"", "mono", "st", "st", "TS"};
  const double secs = kept(d, s, &from, &to);
  snprintf(what, cap, secs < 10.0 ? "%.1fs %s" : "%.0fs %s", secs,
           s->channels <= 4 ? LAYOUT[s->channels] : "st");
}
