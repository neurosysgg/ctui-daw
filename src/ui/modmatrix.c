#include "modmatrix.h"

#include <math.h>

#include "lfoedit.h"
#include "synth/lfo.h"

static const DAW_MOD_MATRIX *mx(const DAW_DEVICE *device) {
  return device ? device->type->matrix : NULL;
}

uint32_t daw_ui_mod_src(const DAW_DEVICE *device, int row) {
  return mx(device)->row(row);
}

int daw_ui_mod_on(const DAW_DEVICE *device, int row) {
  return device->params[daw_ui_mod_src(device, row)] >= 0.5f;
}

int daw_ui_mod_shown(const DAW_DEVICE *device, int *out, int cap) {
  const DAW_MOD_MATRIX *matrix = mx(device);
  int count = 0;
  int spare = -1;

  for (int r = 0; matrix && r < (int)matrix->rows; r++) {
    if (daw_ui_mod_on(device, r)) {
      if (count < cap) {
        out[count++] = r;
      }
    }

    else if (spare < 0) {
      spare = r;
    }
  }

  if (spare >= 0 && count < cap) {
    out[count++] = spare;
  }

  return count;
}

/* row `row`'s destination's knob, -1 none */
static int dst_knob(const DAW_DEVICE *device, int row) {
  return mx(device)->dst_param(
      (int)device->params[daw_ui_mod_src(device, row) + 1]);
}

int daw_ui_mod_rows_on(const DAW_DEVICE *device, uint32_t param, int *out,
                       int cap) {
  const DAW_MOD_MATRIX *matrix = mx(device);
  int count = 0;

  for (int r = 0; matrix && r < (int)matrix->rows; r++) {
    if (daw_ui_mod_on(device, r) && dst_knob(device, r) == (int)param &&
        count < cap) {
      out[count++] = r;
    }
  }

  return count;
}

int daw_ui_mod_find(const DAW_DEVICE *device, int src, uint32_t param) {
  const DAW_MOD_MATRIX *matrix = mx(device);
  for (int r = 0; matrix && r < (int)matrix->rows; r++) {
    const uint32_t b = daw_ui_mod_src(device, r);
    if ((int)device->params[b] == src && dst_knob(device, r) == (int)param) {
      return r;
    }
  }

  return -1;
}

int daw_ui_mod_add(DAW_DEVICE *device, int src, uint32_t param, float amount,
                   int *added) {
  const DAW_MOD_MATRIX *matrix = mx(device);
  *added = 0;
  const int dst = matrix ? matrix->dst_of(param) : -1;

  if (dst < 0 || src <= 0) {
    return -1;
  }

  const int had = daw_ui_mod_find(device, src, param);
  if (had >= 0) {
    return had;
  }

  for (int r = 0; r < (int)matrix->rows; r++) {
    if (!daw_ui_mod_on(device, r)) {
      const uint32_t b = daw_ui_mod_src(device, r);
      device->params[b] = (float)src;
      device->params[b + 1] = (float)dst;
      device->params[b + 2] = amount;
      *added = 1;

      return r;
    }
  }

  return -1;
}

void daw_ui_mod_clear(DAW_DEVICE *device, int row) {
  const uint32_t b = daw_ui_mod_src(device, row);
  device->params[b] = 0.0f;
  device->params[b + 1] = 0.0f;
  device->params[b + 2] = 0.0f;
}

int daw_ui_mod_range(const DAW_DEVICE *device, uint32_t param, double norm,
                     double *lo, double *hi) {
  const DAW_MOD_MATRIX *matrix = mx(device);
  double down = 0.0;
  double up = 0.0;
  int any = 0;

  for (int r = 0; matrix && r < (int)matrix->rows; r++) {
    if (!daw_ui_mod_on(device, r) || dst_knob(device, r) != (int)param) {
      continue;
    }

    const uint32_t b = daw_ui_mod_src(device, r);
    const int dst = (int)device->params[b + 1];
    const double a = device->params[b + 2] * matrix->travel(dst);

    if (matrix->bipolar((int)device->params[b])) {
      down += fabs(a);
      up += fabs(a);
    }

    else if (a > 0.0) {
      up += a;
    }

    else {
      down -= a;
    }

    any = 1;
  }

  if (!any) {
    return 0;
  }

  *lo = norm - down < 0.0 ? 0.0 : norm - down;
  *hi = norm + up > 1.0 ? 1.0 : norm + up;
  return 1;
}

void daw_ui_mod_shape(const DAW_DEVICE *device, int value, float *out,
                      int count) {
  const DAW_MOD_MATRIX *matrix = mx(device);
  if (!matrix || value < 0 || value >= (int)matrix->n_sources || count <= 0) {
    return;
  }

  if (daw_ui_lfo_custom(device, value)) {
    for (int i = 0; i < count; i++) {
      out[i] =
          daw_ui_lfo_at(device, value, (i + 0.5) / count); /* drawn by points */
    }

    return;
  }

  if (matrix->sources[value].shape >= 0) {
    /* one cycle; the random shape held steps from a fixed seed */
    UDSP_LFO lfo;
    udsp_lfo_init(
        &lfo, (UDSP_LFO_SHAPE)(int)device->params[matrix->sources[value].shape],
        0x2545f491u);

    const int steps = 4;
    for (int i = 0; i < count; i++) {
      const double t = (i + 0.5) / count;
      lfo.phase = (uint32_t)(t * 4294967295.0);

      if (lfo.shape == UDSP_LFO_RANDOM &&
          (i == 0 || i * steps / count != (i - 1) * steps / count)) {
        udsp_lfo_reset(&lfo, lfo.phase); /* a new held value each step */
      }

      out[i] = udsp_lfo_value(&lfo);
    }

    return;
  }

  /* the envelope: attack, decay, sustain held, release -- the times
   * geometric (a knob's travel), the hold a fifth of the width */
  const DAW_PARAM_INFO *info = device->type->params;
  const uint32_t first = matrix->sources[value].first;
  double w[3];

  for (int k = 0; k < 3; k++) {
    const uint32_t i = first + (uint32_t)(k == 2 ? 3 : k);
    w[k] = 0.05 + daw_param_to_norm(&info[i], device->params[i]);
  }

  const double hold = 0.2 * (w[0] + w[1] + w[2]) / 0.8;
  const double total = w[0] + w[1] + hold + w[2];
  /* along its range: the synth's 0..1, FM's percentages */
  const float sus =
      (float)daw_param_to_norm(&info[first + 2], device->params[first + 2]);

  for (int i = 0; i < count; i++) {
    double t = (i + 0.5) / count * total;
    float y;

    if (t < w[0]) {
      y = (float)(t / w[0]);
    }

    else if ((t -= w[0]) < w[1]) {
      y = 1.0f - (1.0f - sus) * (float)(t / w[1]);
    }

    else if ((t -= w[1]) < hold) {
      y = sus;
    }

    else {
      y = sus * (1.0f - (float)((t - hold) / w[2]));
    }

    out[i] = y < 0.0f ? 0.0f : y;
  }
}

const char *daw_ui_mod_view_name(const DAW_DEVICE *device, int value) {
  const DAW_MOD_MATRIX *matrix = mx(device);
  const uint32_t group = matrix->sources[value].group;
  return group < device->type->n_groups ? device->type->groups[group] : "?";
}
