#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "device.h"

static int discrete(const DAW_PARAM_INFO *info) {
  return info->scale == DAW_SCALE_INT || info->scale == DAW_SCALE_TOGGLE ||
         info->scale == DAW_SCALE_LIST;
}

float daw_param_clamp(const DAW_PARAM_INFO *info, float value) {
  if (value != value) {
    /* NaN */
    return info->def;
  }

  if (discrete(info)) {
    value = roundf(value);
  }

  return value < info->min ? info->min
                           : (value > info->max ? info->max : value);
}

double daw_param_to_norm(const DAW_PARAM_INFO *info, float value) {
  const float clamped = daw_param_clamp(info, value);
  if (info->max <= info->min) {
    return 0.0;
  }

  if (info->scale == DAW_SCALE_LOG && info->min > 0.0f) {
    return log((double)clamped / info->min) /
           log((double)info->max / info->min);
  }

  return ((double)clamped - info->min) / ((double)info->max - info->min);
}

float daw_param_from_norm(const DAW_PARAM_INFO *info, double norm) {
  norm = norm < 0.0 ? 0.0 : (norm > 1.0 ? 1.0 : norm);
  double value;

  if (info->scale == DAW_SCALE_LOG && info->min > 0.0f) {
    value = info->min * pow((double)info->max / info->min, norm);
  }

  else {
    value = info->min + norm * ((double)info->max - info->min);
  }

  return daw_param_clamp(info, (float)value);
}

/* decimals that keep three significant digits, at most two */
static int decimals(double value) {
  value = fabs(value);
  return value >= 100.0 ? 0 : (value >= 10.0 ? 1 : 2);
}

int daw_param_text(const DAW_PARAM_INFO *info, float value, char *buf,
                   size_t len) {
  const float clamped = daw_param_clamp(info, value);
  const char *unit = info->unit ? info->unit : "";

  switch (info->scale) {
  case DAW_SCALE_LIST:
    if (info->labels) {
      return snprintf(buf, len, "%s", info->labels[(int)(clamped - info->min)]);
    }

    break;
  case DAW_SCALE_TOGGLE:
    return snprintf(buf, len, "%s", clamped >= 0.5f ? "on" : "off");
  case DAW_SCALE_INT:
    return snprintf(buf, len, "%d%s%s", (int)clamped, unit[0] ? " " : "", unit);
  default:
    break;
  }

  if (strcmp(unit, "Hz") == 0 && fabsf(clamped) >= 1000.0f) {
    return snprintf(buf, len, "%.*f kHz", decimals(clamped / 1000.0),
                    clamped / 1000.0);
  }

  if (strcmp(unit, "ms") == 0 && fabsf(clamped) >= 1000.0f) {
    return snprintf(buf, len, "%.*f s", decimals(clamped / 1000.0),
                    clamped / 1000.0);
  }

  if (strcmp(unit, "dB") == 0 || strcmp(unit, "%") == 0) {
    return snprintf(buf, len, "%.*f %s", strcmp(unit, "%") == 0 ? 0 : 1,
                    (double)clamped, unit);
  }

  return snprintf(buf, len, "%.*f%s%s", decimals(clamped), (double)clamped,
                  unit[0] ? " " : "", unit);
}

int daw_param_parse(const DAW_PARAM_INFO *info, const char *text,
                    float *value) {
  while (isspace((unsigned char)*text)) {
    text++;
  }

  if (info->scale == DAW_SCALE_LIST && info->labels) {
    for (int i = 0; i <= (int)(info->max - info->min); i++) {
      if (strcasecmp(text, info->labels[i]) == 0) {
        *value = info->min + (float)i;
        return 1;
      }
    }
  }

  if (info->scale == DAW_SCALE_TOGGLE) {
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
  const char *unit = info->unit ? info->unit : "";
  if (*end == 'k' || *end == 'K') {
    v *= 1000.0;
    end++;
  }

  else if (strcmp(unit, "ms") == 0 && (strcmp(end, "s") == 0)) {
    v *= 1000.0;
    end++;
  }

  while (isspace((unsigned char)*end)) {
    end++;
  }

  if (*end && strcasecmp(end, unit) != 0 &&
      !(strcmp(unit, "Hz") == 0 && strcasecmp(end, "Hz") == 0) &&
      !(strcmp(unit, "ms") == 0 && strcasecmp(end, "ms") == 0)) {
    return 0;
  }

  *value = daw_param_clamp(info, (float)v);
  return 1;
}

int daw_param_index(const DAW_DEVICE_TYPE *type, const char *name) {
  for (uint32_t i = 0; i < type->n_params; i++) {
    if (strcmp(type->params[i].name, name) == 0) {
      return (int)i;
    }
  }

  return -1;
}

int daw_param_by_id(const DAW_DEVICE_TYPE *type, uint32_t id) {
  for (uint32_t i = 0; i < type->n_params; i++) {
    if (type->params[i].id == id) {
      return (int)i;
    }
  }

  return -1;
}

void daw_process_split(void *state, const DAW_PROCESS *proc,
                       const DAW_SPLIT *split) {
  uint32_t pos = 0;
  uint32_t param_count = 0;
  uint32_t number = 0;
  uint32_t nc = 0;
  const uint32_t n_ctls = split->ctl ? proc->n_ctls : 0;

  while (pos < proc->frames) {
    while (param_count < proc->n_params &&
           proc->params[param_count].offset <= pos) {
      split->param(state, proc->params[param_count].index,
                   proc->params[param_count].value);
      param_count++;
    }

    while (number < proc->n_notes && proc->notes[number].offset <= pos) {
      if (split->note) {
        split->note(state, &proc->notes[number].ev);
      }

      number++;
    }

    while (nc < n_ctls && proc->ctls[nc].offset <= pos) {
      split->ctl(state, &proc->ctls[nc].ev);
      nc++;
    }

    uint32_t end = proc->frames;
    if (param_count < proc->n_params &&
        proc->params[param_count].offset < end) {
      end = proc->params[param_count].offset;
    }

    if (number < proc->n_notes && proc->notes[number].offset < end) {
      end = proc->notes[number].offset;
    }

    if (nc < n_ctls && proc->ctls[nc].offset < end) {
      end = proc->ctls[nc].offset;
    }

    split->render(state, proc->io + (size_t)pos * 2, end - pos);
    pos = end;
  }
}

int daw_notes_put(DAW_NOTES *out, uint32_t offset, DAW_NOTE_EVENT event) {
  if (!out || out->n == out->cap) {
    return 0;
  }

  uint32_t idx = out->n;
  while (idx > 0 && out->at[idx - 1].offset > offset) {
    out->at[idx] = out->at[idx - 1];
    idx--;
  }

  out->at[idx] = (DAW_NOTE_AT){offset, event};
  out->n++;
  return 1;
}

int daw_ctl_controller(const DAW_CTL_EVENT *event, float *value) {
  *value = event->value;
  switch (event->kind) {
  case DAW_EV_CC:
    return event->number < 128 ? event->number : -1;
  case DAW_EV_CC14:
    return event->number < 32 ? event->number : -1;
  case DAW_EV_PRESSURE:
    return DAW_CTL_PRESSURE;
  case DAW_EV_BEND:
    return DAW_CTL_BEND;
  default:
    return -1;
  }
}
