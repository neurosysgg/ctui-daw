#include "settings.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *const daw_set_section_names[DAW_SET_SECTIONS] = {"General", "Audio",
                                                             "Look", "Keys"};

/* step 0: a number doubled and halved (the quantum) */
const DAW_SETTING daw_settings[] = {
    {.key = "autosave",
     .label = "Autosave every",
     .help = "Seconds between autosaves of unsaved changes",
     .section = DAW_SET_GENERAL,
     .kind = DAW_SET_NUMBER,
     .def = 60,
     .max = 3600,
     .step = 10,
     .unit = "s",
     .zero = "off"},
    {.key = "projects",
     .label = "Projects folder",
     .help = "Where projects are saved and the Projects view lists (~ is "
             "home)",
     .section = DAW_SET_GENERAL,
     .kind = DAW_SET_TEXT,
     .unit = "",
     .def_text = "~/Music/ctui-daw"},
    {.key = "sysex_gap_ms",
     .label = "SysEx gap",
     .help = "Between two SysEx messages sent from a .syx",
     .section = DAW_SET_GENERAL,
     .kind = DAW_SET_NUMBER,
     .def = 20,
     .max = 1000,
     .step = 1,
     .unit = "ms"},
    {.key = "driver",
     .label = "Audio driver",
     .help = "--driver overrides it",
     .section = DAW_SET_AUDIO,
     .kind = DAW_SET_CHOICE,
     .when = DAW_SET_RESTART,
     .unit = "",
#ifdef _WIN32 /* io/driver.h's names */
     .def_text = "wasapi",
     .choices = {"wasapi", "wasapi-exclusive", "null"}},
#else
     .def_text = "pipewire",
     .choices = {"pipewire", "null"}},
#endif
    {.key = "quantum",
     .label = "Buffer size",
     .help = "Frames a cycle: lower is less latency, more load (--quantum "
             "overrides it)",
     .section = DAW_SET_AUDIO,
     .kind = DAW_SET_NUMBER,
     .when = DAW_SET_RESTART,
     .def = 256,
     .min = 16,
     .max = 8192,
     .unit = "frames"},
    {.key = "threads",
     .label = "Threads",
     .help = "For renders, exports, freezes and live play; live, a limit",
     .section = DAW_SET_AUDIO,
     .kind = DAW_SET_NUMBER,
     .when = DAW_SET_RESTART,
     .max = 256,
     .step = 1,
     .unit = "",
     .zero = "one per core"},
    {.key = "ahead",
     .label = "Render ahead",
     .help = "Tracks that can are rendered this far ahead of the realtime "
             "cycle",
     .section = DAW_SET_AUDIO,
     .kind = DAW_SET_NUMBER,
     .when = DAW_SET_RESTART,
     .def = 50,
     .max = 200,
     .step = 5,
     .unit = "ms",
     .zero = "off"},
    {.key = "record_offset_ms",
     .label = "Record offset",
     .help = "Added to the recording latency (`ctui-daw latency` measures "
             "it)",
     .section = DAW_SET_AUDIO,
     .kind = DAW_SET_NUMBER,
     .min = -1000,
     .max = 1000,
     .step = 0.5,
     .unit = "ms"},
    {.key = "theme",
     .label = "Theme",
     .help = "The look and the DAW's colours (yours: "
             "~/.local/share/ctui-daw/themes/)",
     .section = DAW_SET_LOOK,
     .kind = DAW_SET_CHOICE,
     .unit = "",
     .def_text = "default",
     .choices = {"default"}},
    {.key = "look",
     .label = "Look",
     .help = "How the panels are drawn, over the theme's",
     .section = DAW_SET_LOOK,
     .kind = DAW_SET_CHOICE,
     .unit = "",
     .def_text = "theme's",
     .choices = {"nt-dark", "win95", "flat"}},
    {.key = "desktop_scaling",
     .label = "Desktop scaling",
     .help = "In a window of its own, the text at the desktop's scale (off: "
             "100 %)",
     .section = DAW_SET_LOOK,
     .kind = DAW_SET_BOOL,
     .def = 1,
     .max = 1,
     .step = 1,
     .unit = ""},
    {.key = "window",
     .label = "Open in a window",
     .help = "A window of its own when started from a terminal (as -w)",
     .section = DAW_SET_LOOK,
     .kind = DAW_SET_BOOL,
     .when = DAW_SET_RESTART,
     .max = 1,
     .step = 1,
     .unit = ""},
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
  st->taker = -1;
  for (int i = 0; i < daw_settings_n; i++) {
    daw_settings_reset(st, i);
    memcpy(st->choices[i], daw_settings[i].choices, sizeof st->choices[i]);
  }
}

void daw_settings_choices(DAW_SETTINGS *st, int i, const char *const *names,
                          int n) {
  n = n < DAW_SET_CHOICES - 1 ? n : DAW_SET_CHOICES - 1;
  for (int k = 0; k < DAW_SET_CHOICES; k++) {
    st->choices[i][k] = k < n ? names[k] : NULL;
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

static int choice_at(const char *const *ch, const char *text) {
  for (int k = 0; k < DAW_SET_CHOICES && ch[k]; k++) {
    if (!strcasecmp(ch[k], text)) {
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
    const char *const *ch = st->choices[i];
    while (n < DAW_SET_CHOICES && ch[n]) {
      n++;
    }
    if (n == 0) {
      return 0;
    }
    int k = choice_at(ch, v->text);
    k = k < 0 ? 0 : ((k + delta) % n + n) % n;
    if (!strcmp(v->text, ch[k])) {
      return 0;
    }
    snprintf(v->text, sizeof v->text, "%s", ch[k]);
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
    const char *const *ch = st->choices[i];
    const int k = choice_at(ch, text);
    if (k < 0) {
      int n = snprintf(err, cap, "%s: one of", d->label);
      for (int c = 0; c < DAW_SET_CHOICES && ch[c] && n > 0 && (size_t)n < cap;
           c++) {
        n += snprintf(err + n, cap - (size_t)n, " %s", ch[c]);
      }
      return 0;
    }
    snprintf(v->text, sizeof v->text, "%s", ch[k]);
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
