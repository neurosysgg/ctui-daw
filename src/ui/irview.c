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

static void bins(const DAW_SAMPLE *sample) {
  if (g_of == sample && g_frames == sample->frames) {
    return;
  }

  g_of = sample;
  g_frames = sample->frames;
  float top = 0.0f;

  for (int b = 0; b < BINS; b++) {
    const uint64_t a = (uint64_t)sample->frame_count * b / BINS;
    const uint64_t e = (uint64_t)sample->frame_count * (b + 1) / BINS;
    float m = 0.0f;

    for (uint64_t i = a * sample->channels; i < e * sample->channels; i++) {
      m = fabsf(sample->frames[i]) > m ? fabsf(sample->frames[i]) : m;
    }

    g_bins[b] = m;
    top = m > top ? m : top;
  }

  for (int b = 0; top > 0.0f && b < BINS; b++) {
    g_bins[b] /= top;
  }
}

static const DAW_SAMPLE *ir_of(const DAW_DEVICE *device) {
  const DAW_SAMPLE *sample =
      device && device->type == &daw_convolver_type ? device->data : NULL;
  return sample && sample->frames && sample->frame_count && sample->rate &&
                 sample->channels
             ? sample
             : NULL;
}

/* the kept part's seconds, as convolver.c's prepare() makes it */
static double kept(const DAW_DEVICE *device, const DAW_SAMPLE *sample,
                   double *from, double *to) {
  *from = device->params[CONV_START] * 0.01;
  *to = device->params[CONV_END] * 0.01;

  if (*to <= *from) {
    *to = *from + 1.0 / sample->frame_count;
  }

  return (*to - *from) * sample->frame_count / sample->rate *
         device->params[CONV_STRETCH] * 0.01;
}

int daw_ui_ir_levels(const DAW_DEVICE *device, float *y, int dots) {
  const DAW_SAMPLE *sample = ir_of(device);
  if (!sample) {
    return 0;
  }

  bins(sample);
  double from;
  double to;
  const double secs = kept(device, sample, &from, &to);
  const int rev = device->params[CONV_REVERSE] >= 0.5f;
  const double dec = device->params[CONV_DECAY] * 0.01;
  const double attack = device->params[CONV_ATTACK] * 0.001;

  for (int x = 0; x < dots; x++) {
    double u0 = (double)x / dots;
    double u1 = (double)(x + 1) / dots;
    /* the file's stretch under this column */
    double f0 = rev ? to - u1 * (to - from) : from + u0 * (to - from);
    double f1 = rev ? to - u0 * (to - from) : from + u1 * (to - from);
    int b0 = (int)(f0 * BINS);
    int b1 = (int)ceil(f1 * BINS);
    b1 = b1 > b0 ? b1 : b0 + 1;
    float top = 0.0f;

    for (int b = b0; b < b1 && b < BINS; b++) {
      top = g_bins[b] > top ? g_bins[b] : top;
    }

    const double u = (u0 + u1) * 0.5;
    double gain =
        dec < 1.0 ? pow(2.0, -(60.0 / 6.0206) * u * (1.0 / dec - 1.0)) : 1.0;
    gain *= attack > 0.0 && u * secs < attack ? u * secs / attack : 1.0;
    const double db = top * gain > 0.0 ? 20.0 * log10(top * gain) : -96.0;
    const double value = (db + 60.0) / 60.0;

    y[x] = (float)(value < 0.0 ? 0.0 : value > 1.0 ? 1.0 : value);
  }

  return 1;
}

int daw_ui_grain_levels(const DAW_DEVICE *device, float *y, int dots) {
  const DAW_SAMPLE *sample =
      device && device->type == &daw_granular_type ? device->data : NULL;
  if (!sample || !sample->frames || !sample->frame_count || !sample->channels) {
    return 0;
  }

  bins(sample);
  for (int x = 0; x < dots; x++) {
    int b0 = x * BINS / dots;
    int b1 = (x + 1) * BINS / dots;
    b1 = b1 > b0 ? b1 : b0 + 1;
    float top = 0.0f;

    for (int b = b0; b < b1 && b < BINS; b++) {
      top = g_bins[b] > top ? g_bins[b] : top;
    }

    y[x] = top; /* linear: a sound's shape, not a tail's */
  }

  return 1;
}

void daw_ui_grain_span(const DAW_DEVICE *device, double *from, double *to) {
  const double at = device->params[GRN_POSITION] * 0.01;
  const double sp = device->params[GRN_SPRAY] * 0.01;

  *from = at - sp > 0.0 ? at - sp : 0.0;
  *to = at + sp < 1.0 ? at + sp : 1.0;
}

void daw_ui_ir_name(const DAW_DEVICE *device, char *name, size_t cap) {
  const DAW_SAMPLE *sample =
      device && daw_type_takes_sample(device->type) ? device->data : NULL;
  if (!sample || !sample->path) {
    snprintf(name, cap,
             device && device->type == &daw_granular_type ? "No sample"
                                                          : "No IR");
    return;
  }

  const char *slash = strrchr(sample->path, '/');
  snprintf(name, cap, "%s", slash ? slash + 1 : sample->path);
  char *dot = strrchr(name, '.');

  if (dot && dot != name) {
    *dot = '\0';
  }
}

void daw_ui_ir_what(const DAW_DEVICE *device, char *what, size_t cap) {
  const DAW_SAMPLE *sample = ir_of(device);
  if (!sample) {
    snprintf(what, cap, device && device->data ? "missing" : "▸ load");
    return;
  }

  double from;
  double to;
  /* in a slot's 8 cells */
  static const char *const LAYOUT[] = {"", "mono", "st", "st", "TS"};
  const double secs = kept(device, sample, &from, &to);

  snprintf(what, cap, secs < 10.0 ? "%.1fs %s" : "%.0fs %s", secs,
           sample->channels <= 4 ? LAYOUT[sample->channels] : "st");
}
