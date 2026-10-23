#include "modmatrix.h"

#include <math.h>

#include "synth/lfo.h"
#include "lfoedit.h"

static const DAW_MOD_MATRIX *mx(const DAW_DEVICE *d) {
  return d ? d->type->matrix : NULL;
}

uint32_t daw_ui_mod_src(const DAW_DEVICE *d, int r) { return mx(d)->row(r); }

int daw_ui_mod_on(const DAW_DEVICE *d, int r) {
  return d->params[daw_ui_mod_src(d, r)] >= 0.5f;
}

int daw_ui_mod_shown(const DAW_DEVICE *d, int *out, int cap) {
  const DAW_MOD_MATRIX *m = mx(d);
  int n = 0, spare = -1;
  for (int r = 0; m && r < (int)m->rows; r++) {
    if (daw_ui_mod_on(d, r)) {
      if (n < cap) {
        out[n++] = r;
      }
    } else if (spare < 0) {
      spare = r;
    }
  }
  if (spare >= 0 && n < cap) {
    out[n++] = spare;
  }
  return n;
}

/* row r's destination's knob, -1 none */
static int dst_knob(const DAW_DEVICE *d, int r) {
  return mx(d)->dst_param((int)d->params[daw_ui_mod_src(d, r) + 1]);
}

int daw_ui_mod_rows_on(const DAW_DEVICE *d, uint32_t param, int *out, int cap) {
  const DAW_MOD_MATRIX *m = mx(d);
  int n = 0;
  for (int r = 0; m && r < (int)m->rows; r++) {
    if (daw_ui_mod_on(d, r) && dst_knob(d, r) == (int)param && n < cap) {
      out[n++] = r;
    }
  }
  return n;
}

int daw_ui_mod_find(const DAW_DEVICE *d, int src, uint32_t param) {
  const DAW_MOD_MATRIX *m = mx(d);
  for (int r = 0; m && r < (int)m->rows; r++) {
    const uint32_t b = daw_ui_mod_src(d, r);
    if ((int)d->params[b] == src && dst_knob(d, r) == (int)param) {
      return r;
    }
  }
  return -1;
}

int daw_ui_mod_add(DAW_DEVICE *d, int src, uint32_t param, float amt,
                   int *added) {
  const DAW_MOD_MATRIX *m = mx(d);
  *added = 0;
  const int dst = m ? m->dst_of(param) : -1;
  if (dst < 0 || src <= 0) {
    return -1;
  }
  const int had = daw_ui_mod_find(d, src, param);
  if (had >= 0) {
    return had;
  }
  for (int r = 0; r < (int)m->rows; r++) {
    if (!daw_ui_mod_on(d, r)) {
      const uint32_t b = daw_ui_mod_src(d, r);
      d->params[b] = (float)src;
      d->params[b + 1] = (float)dst;
      d->params[b + 2] = amt;
      *added = 1;
      return r;
    }
  }
  return -1;
}

void daw_ui_mod_clear(DAW_DEVICE *d, int r) {
  const uint32_t b = daw_ui_mod_src(d, r);
  d->params[b] = 0.0f;
  d->params[b + 1] = 0.0f;
  d->params[b + 2] = 0.0f;
}

int daw_ui_mod_range(const DAW_DEVICE *d, uint32_t param, double norm,
                     double *lo, double *hi) {
  const DAW_MOD_MATRIX *m = mx(d);
  double down = 0.0, up = 0.0;
  int any = 0;
  for (int r = 0; m && r < (int)m->rows; r++) {
    if (!daw_ui_mod_on(d, r) || dst_knob(d, r) != (int)param) {
      continue;
    }
    const uint32_t b = daw_ui_mod_src(d, r);
    const int dst = (int)d->params[b + 1];
    const double a = d->params[b + 2] * m->travel(dst);
    if (m->bipolar((int)d->params[b])) {
      down += fabs(a);
      up += fabs(a);
    } else if (a > 0.0) {
      up += a;
    } else {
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

void daw_ui_mod_shape(const DAW_DEVICE *d, int v, float *out, int n) {
  const DAW_MOD_MATRIX *m = mx(d);
  if (!m || v < 0 || v >= (int)m->n_sources || n <= 0) {
    return;
  }
  if (daw_ui_lfo_custom(d, v)) {
    for (int i = 0; i < n; i++) {
      out[i] = daw_ui_lfo_at(d, v, (i + 0.5) / n); /* drawn by points */
    }
    return;
  }
  if (m->sources[v].shape >= 0) {
    /* one cycle; the random shape held steps from a fixed seed */
    UDSP_LFO l;
    udsp_lfo_init(&l, (UDSP_LFO_SHAPE)(int)d->params[m->sources[v].shape],
                  0x2545f491u);
    const int steps = 4;
    for (int i = 0; i < n; i++) {
      const double t = (i + 0.5) / n;
      l.phase = (uint32_t)(t * 4294967295.0);
      if (l.shape == UDSP_LFO_RANDOM &&
          (i == 0 || i * steps / n != (i - 1) * steps / n)) {
        udsp_lfo_reset(&l, l.phase); /* a new held value each step */
      }
      out[i] = udsp_lfo_value(&l);
    }
    return;
  }
  /* the envelope: attack, decay, sustain held, release -- the times
   * geometric (a knob's travel), the hold a fifth of the width */
  const DAW_PARAM_INFO *pi = d->type->params;
  const uint32_t a = m->sources[v].first;
  double w[3];
  for (int k = 0; k < 3; k++) {
    const uint32_t i = a + (uint32_t)(k == 2 ? 3 : k);
    w[k] = 0.05 + daw_param_to_norm(&pi[i], d->params[i]);
  }
  const double hold = 0.2 * (w[0] + w[1] + w[2]) / 0.8;
  const double total = w[0] + w[1] + hold + w[2];
  /* along its range: the synth's 0..1, FM's percentages */
  const float sus = (float)daw_param_to_norm(&pi[a + 2], d->params[a + 2]);
  for (int i = 0; i < n; i++) {
    double t = (i + 0.5) / n * total;
    float y;
    if (t < w[0]) {
      y = (float)(t / w[0]);
    } else if ((t -= w[0]) < w[1]) {
      y = 1.0f - (1.0f - sus) * (float)(t / w[1]);
    } else if ((t -= w[1]) < hold) {
      y = sus;
    } else {
      y = sus * (1.0f - (float)((t - hold) / w[2]));
    }
    out[i] = y < 0.0f ? 0.0f : y;
  }
}

const char *daw_ui_mod_view_name(const DAW_DEVICE *d, int v) {
  const DAW_MOD_MATRIX *m = mx(d);
  const uint32_t g = m->sources[v].group;
  return g < d->type->n_groups ? d->type->groups[g] : "?";
}
