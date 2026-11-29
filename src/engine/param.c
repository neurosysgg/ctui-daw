#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "device.h"

static int discrete(const DAW_PARAM_INFO *p) {
  return p->scale == DAW_SCALE_INT || p->scale == DAW_SCALE_TOGGLE ||
         p->scale == DAW_SCALE_LIST;
}

float daw_param_clamp(const DAW_PARAM_INFO *p, float v) {
  if (v != v) { /* NaN */
    return p->def;
  }
  if (discrete(p)) {
    v = roundf(v);
  }
  return v < p->min ? p->min : (v > p->max ? p->max : v);
}

double daw_param_to_norm(const DAW_PARAM_INFO *p, float value) {
  const float v = daw_param_clamp(p, value);
  if (p->max <= p->min) {
    return 0.0;
  }
  if (p->scale == DAW_SCALE_LOG && p->min > 0.0f) {
    return log((double)v / p->min) / log((double)p->max / p->min);
  }
  return ((double)v - p->min) / ((double)p->max - p->min);
}

float daw_param_from_norm(const DAW_PARAM_INFO *p, double norm) {
  norm = norm < 0.0 ? 0.0 : (norm > 1.0 ? 1.0 : norm);
  double v;
  if (p->scale == DAW_SCALE_LOG && p->min > 0.0f) {
    v = p->min * pow((double)p->max / p->min, norm);
  } else {
    v = p->min + norm * ((double)p->max - p->min);
  }
  return daw_param_clamp(p, (float)v);
}

/* decimals that keep three significant digits, at most two */
static int decimals(double v) {
  v = fabs(v);
  return v >= 100.0 ? 0 : (v >= 10.0 ? 1 : 2);
}

int daw_param_text(const DAW_PARAM_INFO *p, float value, char *buf,
                   size_t len) {
  const float v = daw_param_clamp(p, value);
  const char *u = p->unit ? p->unit : "";
  switch (p->scale) {
  case DAW_SCALE_LIST:
    if (p->labels) {
      return snprintf(buf, len, "%s", p->labels[(int)(v - p->min)]);
    }
    break;
  case DAW_SCALE_TOGGLE:
    return snprintf(buf, len, "%s", v >= 0.5f ? "on" : "off");
  case DAW_SCALE_INT:
    return snprintf(buf, len, "%d%s%s", (int)v, u[0] ? " " : "", u);
  default:
    break;
  }
  if (strcmp(u, "Hz") == 0 && fabsf(v) >= 1000.0f) {
    return snprintf(buf, len, "%.*f kHz", decimals(v / 1000.0), v / 1000.0);
  }
  if (strcmp(u, "ms") == 0 && fabsf(v) >= 1000.0f) {
    return snprintf(buf, len, "%.*f s", decimals(v / 1000.0), v / 1000.0);
  }
  if (strcmp(u, "dB") == 0 || strcmp(u, "%") == 0) {
    return snprintf(buf, len, "%.*f %s", strcmp(u, "%") == 0 ? 0 : 1, (double)v,
                    u);
  }
  return snprintf(buf, len, "%.*f%s%s", decimals(v), (double)v, u[0] ? " " : "",
                  u);
}

int daw_param_parse(const DAW_PARAM_INFO *p, const char *text, float *value) {
  while (isspace((unsigned char)*text)) {
    text++;
  }
  if (p->scale == DAW_SCALE_LIST && p->labels) {
    for (int i = 0; i <= (int)(p->max - p->min); i++) {
      if (strcasecmp(text, p->labels[i]) == 0) {
        *value = p->min + (float)i;
        return 1;
      }
    }
  }
  if (p->scale == DAW_SCALE_TOGGLE) {
    if (strcasecmp(text, "on") == 0 || strcasecmp(text, "off") == 0) {
      *value = strcasecmp(text, "on") == 0 ? 1.0f : 0.0f;
      return 1;
    }
  }
  char *end;
  double v = strtod(text, &end);
  if (end == text || v != v) {
    return 0;
  }
  while (isspace((unsigned char)*end)) {
    end++;
  }
  /* a unit or a multiplier after the number: "1.2k", "1.2 kHz", "2 s" */
  const char *u = p->unit ? p->unit : "";
  if (*end == 'k' || *end == 'K') {
    v *= 1000.0;
    end++;
  } else if (strcmp(u, "ms") == 0 && (strcmp(end, "s") == 0)) {
    v *= 1000.0;
    end++;
  }
  while (isspace((unsigned char)*end)) {
    end++;
  }
  if (*end && strcasecmp(end, u) != 0 &&
      !(strcmp(u, "Hz") == 0 && strcasecmp(end, "Hz") == 0) &&
      !(strcmp(u, "ms") == 0 && strcasecmp(end, "ms") == 0)) {
    return 0;
  }
  *value = daw_param_clamp(p, (float)v);
  return 1;
}

int daw_param_index(const DAW_DEVICE_TYPE *t, const char *name) {
  for (uint32_t i = 0; i < t->n_params; i++) {
    if (strcmp(t->params[i].name, name) == 0) {
      return (int)i;
    }
  }
  return -1;
}

int daw_param_by_id(const DAW_DEVICE_TYPE *t, uint32_t id) {
  for (uint32_t i = 0; i < t->n_params; i++) {
    if (t->params[i].id == id) {
      return (int)i;
    }
  }
  return -1;
}

void daw_process_split(void *st, const DAW_PROCESS *p, const DAW_SPLIT *s) {
  uint32_t pos = 0, np = 0, nn = 0, nc = 0;
  const uint32_t n_ctls = s->ctl ? p->n_ctls : 0;
  while (pos < p->frames) {
    while (np < p->n_params && p->params[np].offset <= pos) {
      s->param(st, p->params[np].index, p->params[np].value);
      np++;
    }
    while (nn < p->n_notes && p->notes[nn].offset <= pos) {
      if (s->note) {
        s->note(st, &p->notes[nn].ev);
      }
      nn++;
    }
    while (nc < n_ctls && p->ctls[nc].offset <= pos) {
      s->ctl(st, &p->ctls[nc].ev);
      nc++;
    }
    uint32_t end = p->frames;
    if (np < p->n_params && p->params[np].offset < end) {
      end = p->params[np].offset;
    }
    if (nn < p->n_notes && p->notes[nn].offset < end) {
      end = p->notes[nn].offset;
    }
    if (nc < n_ctls && p->ctls[nc].offset < end) {
      end = p->ctls[nc].offset;
    }
    s->render(st, p->io + (size_t)pos * 2, end - pos);
    pos = end;
  }
}

int daw_notes_put(DAW_NOTES *out, uint32_t offset, DAW_NOTE_EVENT ev) {
  if (!out || out->n == out->cap) {
    return 0;
  }
  uint32_t k = out->n;
  while (k > 0 && out->at[k - 1].offset > offset) {
    out->at[k] = out->at[k - 1];
    k--;
  }
  out->at[k] = (DAW_NOTE_AT){offset, ev};
  out->n++;
  return 1;
}

int daw_ctl_controller(const DAW_CTL_EVENT *ev, float *value) {
  *value = ev->value;
  switch (ev->kind) {
  case DAW_EV_CC:
    return ev->number < 128 ? ev->number : -1;
  case DAW_EV_CC14:
    return ev->number < 32 ? ev->number : -1;
  case DAW_EV_PRESSURE:
    return DAW_CTL_PRESSURE;
  case DAW_EV_BEND:
    return DAW_CTL_BEND;
  default:
    return -1;
  }
}
