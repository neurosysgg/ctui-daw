#include "settings.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *const daw_set_section_names[DAW_SET_SECTIONS] = {"General", "Audio",
                                                             "Look"};

/* step 0: a number doubled and halved (the quantum) */
const DAW_SETTING daw_settings[] = {
    {"autosave",
     "Autosave every",
     "Seconds between autosaves of unsaved changes",
     DAW_SET_GENERAL,
     DAW_SET_NUMBER,
     DAW_SET_NOW,
     60,
     0,
     3600,
     10,
     "s",
     "off",
     NULL,
     {NULL}},
    {"projects",
     "Projects folder",
     "Where projects are saved and the Projects view lists (~ is home)",
     DAW_SET_GENERAL,
     DAW_SET_TEXT,
     DAW_SET_NOW,
     0,
     0,
     0,
     0,
     "",
     NULL,
     "~/Music/ctui-daw",
     {NULL}},
    {"sysex_gap_ms",
     "SysEx gap",
     "Between two SysEx messages sent from a .syx",
     DAW_SET_GENERAL,
     DAW_SET_NUMBER,
     DAW_SET_NOW,
     20,
     0,
     1000,
     1,
     "ms",
     NULL,
     NULL,
     {NULL}},
    {"driver",
     "Audio driver",
     "--driver overrides it",
     DAW_SET_AUDIO,
     DAW_SET_CHOICE,
     DAW_SET_RESTART,
     0,
     0,
     0,
     0,
     "",
     NULL,
     "pipewire",
     {"pipewire", "null", NULL}},
    {"quantum",
     "Buffer size",
     "Frames a cycle: lower is less latency, more load (--quantum "
     "overrides it)",
     DAW_SET_AUDIO,
     DAW_SET_NUMBER,
     DAW_SET_RESTART,
     256,
     16,
     8192,
     0,
     "frames",
     NULL,
     NULL,
     {NULL}},
    {"threads",
     "Threads",
     "For renders, exports, freezes and live play; live, a limit",
     DAW_SET_AUDIO,
     DAW_SET_NUMBER,
     DAW_SET_RESTART,
     0,
     0,
     256,
     1,
     "",
     "one per core",
     NULL,
     {NULL}},
    {"ahead",
     "Render ahead",
     "Tracks that can are rendered this far ahead of the realtime cycle",
     DAW_SET_AUDIO,
     DAW_SET_NUMBER,
     DAW_SET_RESTART,
     50,
     0,
     200,
     5,
     "ms",
     "off",
     NULL,
     {NULL}},
    {"record_offset_ms",
     "Record offset",
     "Added to the recording latency (`ctui-daw latency` measures it)",
     DAW_SET_AUDIO,
     DAW_SET_NUMBER,
     DAW_SET_NOW,
     0,
     -1000,
     1000,
     0.5,
     "ms",
     NULL,
     NULL,
     {NULL}},
    {"look",
     "Look",
     "How the panels are drawn",
     DAW_SET_LOOK,
     DAW_SET_CHOICE,
     DAW_SET_NOW,
     0,
     0,
     0,
     0,
     "",
     NULL,
     "nt-dark",
     {"nt-dark", "win95", "flat", NULL}},
    {"desktop_scaling",
     "Desktop scaling",
     "In a window of its own, the text at the desktop's scale (off: 100 %)",
     DAW_SET_LOOK,
     DAW_SET_BOOL,
     DAW_SET_NOW,
     1,
     0,
     1,
     1,
     "",
     NULL,
     NULL,
     {NULL}},
    {"window",
     "Open in a window",
     "A window of its own when started from a terminal (as -w)",
     DAW_SET_LOOK,
     DAW_SET_BOOL,
     DAW_SET_RESTART,
     0,
     0,
     1,
     1,
     "",
     NULL,
     NULL,
     {NULL}},
};
const int daw_settings_n = (int)(sizeof daw_settings / sizeof *daw_settings);

_Static_assert(sizeof daw_settings / sizeof *daw_settings <=
                   sizeof((DAW_SETTINGS *)0)->v /
                       sizeof((DAW_SETTINGS *)0)->v[0],
               "DAW_SETTINGS.v holds every row");

void daw_settings_reset(DAW_SETTINGS *st, int i) {
  const DAW_SETTING *d = &daw_settings[i];
  DAW_SET_VALUE *v = &st->v[i];
  v->num = d->def;
  snprintf(v->text, sizeof v->text, "%s", d->def_text ? d->def_text : "");
  v->set = 0;
}

void daw_settings_init(DAW_SETTINGS *st) {
  memset(st, 0, sizeof *st);
  for (int i = 0; i < daw_settings_n; i++) {
    daw_settings_reset(st, i);
  }
}

int daw_settings_find(const char *key) {
  for (int i = 0; i < daw_settings_n; i++) {
    if (!strcmp(daw_settings[i].key, key)) {
      return i;
    }
  }
  return -1;
}

int daw_settings_first(int section, int *count) {
  int first = -1, n = 0;
  for (int i = 0; i < daw_settings_n; i++) {
    if ((int)daw_settings[i].section == section) {
      first = first < 0 ? i : first;
      n++;
    }
  }
  *count = n;
  return first;
}

void daw_settings_move(DAW_SETTINGS *st, int delta) {
  int n;
  const int first = daw_settings_first(st->section, &n);
  if (n <= 0) {
    return;
  }
  int at = st->cursor - first + delta;
  at = at < 0 ? 0 : at >= n ? n - 1 : at;
  st->cursor = first + at;
}

void daw_settings_section(DAW_SETTINGS *st, int delta) {
  int s = st->section + delta;
  s = s < 0 ? 0 : s >= DAW_SET_SECTIONS ? DAW_SET_SECTIONS - 1 : s;
  int n;
  st->section = s;
  st->cursor = daw_settings_first(s, &n);
}

double daw_settings_clamp(const DAW_SETTING *d, double n) {
  if (!isfinite(n)) {
    return d->def;
  }
  if (d->step > 0) {
    n = d->min + round((n - d->min) / d->step) * d->step;
  } else if (n > 0) {
    n = exp2(round(log2(n))); /* on the doublings */
  }
  return n < d->min ? d->min : n > d->max ? d->max : n;
}

static int choice_at(const DAW_SETTING *d, const char *text) {
  for (int k = 0; k < DAW_SET_CHOICES && d->choices[k]; k++) {
    if (!strcasecmp(d->choices[k], text)) {
      return k;
    }
  }
  return -1;
}

int daw_settings_step(DAW_SETTINGS *st, int i, int delta) {
  const DAW_SETTING *d = &daw_settings[i];
  DAW_SET_VALUE *v = &st->v[i];
  if (!delta) {
    return 0;
  }
  switch (d->kind) {
  case DAW_SET_NUMBER: {
    const double was = v->num;
    v->num = daw_settings_clamp(d, d->step > 0 ? was + delta * d->step
                                               : was * exp2(delta));
    v->set = 1;
    return v->num != was;
  }
  case DAW_SET_BOOL:
    v->num = v->num ? 0 : 1;
    v->set = 1;
    return 1;
  case DAW_SET_CHOICE: {
    int n = 0;
    while (n < DAW_SET_CHOICES && d->choices[n]) {
      n++;
    }
    if (n == 0) {
      return 0;
    }
    int k = choice_at(d, v->text);
    k = k < 0 ? 0 : ((k + delta) % n + n) % n;
    if (!strcmp(v->text, d->choices[k])) {
      return 0;
    }
    snprintf(v->text, sizeof v->text, "%s", d->choices[k]);
    v->set = 1;
    return 1;
  }
  case DAW_SET_TEXT:
    return 0;
  }
  return 0;
}

static int bool_of(const char *t, int *out) {
  static const char *const ON[] = {"on", "true", "yes", "1"};
  static const char *const OFF[] = {"off", "false", "no", "0"};
  for (int k = 0; k < 4; k++) {
    if (!strcasecmp(t, ON[k])) {
      *out = 1;
      return 1;
    }
    if (!strcasecmp(t, OFF[k])) {
      *out = 0;
      return 1;
    }
  }
  return 0;
}

int daw_settings_parse(DAW_SETTINGS *st, int i, const char *text, char *err,
                       size_t cap) {
  const DAW_SETTING *d = &daw_settings[i];
  DAW_SET_VALUE *v = &st->v[i];
  while (*text == ' ') {
    text++;
  }
  switch (d->kind) {
  case DAW_SET_NUMBER: {
    if (d->zero && !strcasecmp(text, d->zero)) {
      v->num = daw_settings_clamp(d, 0);
      v->set = 1;
      return 1;
    }
    char *end;
    const double n = strtod(text, &end);
    while (*end == ' ') {
      end++;
    }
    if (end == text || (*end && strcasecmp(end, d->unit))) {
      snprintf(err, cap, "%s: a number from %g to %g", d->label, d->min,
               d->max);
      return 0;
    }
    v->num = daw_settings_clamp(d, n);
    v->set = 1;
    return 1;
  }
  case DAW_SET_BOOL: {
    int b;
    if (!bool_of(text, &b)) {
      snprintf(err, cap, "%s: on or off", d->label);
      return 0;
    }
    v->num = b;
    v->set = 1;
    return 1;
  }
  case DAW_SET_CHOICE: {
    const int k = choice_at(d, text);
    if (k < 0) {
      int n = snprintf(err, cap, "%s: one of", d->label);
      for (int c = 0;
           c < DAW_SET_CHOICES && d->choices[c] && n > 0 && (size_t)n < cap;
           c++) {
        n += snprintf(err + n, cap - (size_t)n, " %s", d->choices[c]);
      }
      return 0;
    }
    snprintf(v->text, sizeof v->text, "%s", d->choices[k]);
    v->set = 1;
    return 1;
  }
  case DAW_SET_TEXT:
    if (!*text) {
      daw_settings_reset(st, i); /* empty: the default */
      return 1;
    }
    snprintf(v->text, sizeof v->text, "%s", text);
    v->set = 1;
    return 1;
  }
  return 0;
}

void daw_settings_text(const DAW_SETTINGS *st, int i, char *out, size_t cap) {
  const DAW_SETTING *d = &daw_settings[i];
  const DAW_SET_VALUE *v = &st->v[i];
  switch (d->kind) {
  case DAW_SET_NUMBER:
    if (v->num == 0 && d->zero) {
      snprintf(out, cap, "%s", d->zero);
    } else {
      snprintf(out, cap, "%g%s%s", v->num, d->unit[0] ? " " : "", d->unit);
    }
    break;
  case DAW_SET_BOOL:
    snprintf(out, cap, "%s", v->num ? "on" : "off");
    break;
  case DAW_SET_CHOICE:
  case DAW_SET_TEXT:
    snprintf(out, cap, "%s", v->text);
    break;
  }
}
