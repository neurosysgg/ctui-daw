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

void daw_settings_reset(DAW_SETTINGS *settings, int i) {
  const DAW_SETTING *setting = &daw_settings[i];
  DAW_SET_VALUE *value = &settings->v[i];

  value->num = setting->def;
  snprintf(value->text, sizeof value->text, "%s",
           setting->def_text ? setting->def_text : "");
  value->set = 0;
}

void daw_settings_init(DAW_SETTINGS *settings) {
  memset(settings, 0, sizeof *settings);
  settings->taker = -1;

  for (int i = 0; i < daw_settings_n; i++) {
    daw_settings_reset(settings, i);
    memcpy(settings->choices[i], daw_settings[i].choices,
           sizeof settings->choices[i]);
  }
}

void daw_settings_choices(DAW_SETTINGS *settings, int i,
                          const char *const *names, int count) {
  count = count < DAW_SET_CHOICES - 1 ? count : DAW_SET_CHOICES - 1;
  for (int k = 0; k < DAW_SET_CHOICES; k++) {
    settings->choices[i][k] = k < count ? names[k] : NULL;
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
  int first = -1;
  int total = 0;

  for (int i = 0; i < daw_settings_n; i++) {
    if ((int)daw_settings[i].section == section) {
      first = first < 0 ? i : first;
      total++;
    }
  }

  *count = total;
  return first;
}

void daw_settings_move(DAW_SETTINGS *settings, int delta) {
  int count;
  const int first = daw_settings_first(settings->section, &count);

  if (count <= 0) {
    return;
  }

  int at = settings->cursor - first + delta;
  at = at < 0 ? 0 : at >= count ? count - 1 : at;
  settings->cursor = first + at;
}

void daw_settings_section(DAW_SETTINGS *settings, int delta) {
  int s = settings->section + delta;
  s = s < 0 ? 0 : s >= DAW_SET_SECTIONS ? DAW_SET_SECTIONS - 1 : s;
  int count;

  settings->section = s;
  settings->cursor = daw_settings_first(s, &count);
}

double daw_settings_clamp(const DAW_SETTING *setting, double n) {
  if (!isfinite(n)) {
    return setting->def;
  }

  if (setting->step > 0) {
    n = setting->min +
        round((n - setting->min) / setting->step) * setting->step;
  }

  else if (n > 0) {
    n = exp2(round(log2(n))); /* on the doublings */
  }

  return n < setting->min ? setting->min : n > setting->max ? setting->max : n;
}

static int choice_at(const char *const *ch, const char *text) {
  for (int k = 0; k < DAW_SET_CHOICES && ch[k]; k++) {
    if (!strcasecmp(ch[k], text)) {
      return k;
    }
  }

  return -1;
}

int daw_settings_step(DAW_SETTINGS *settings, int i, int delta) {
  const DAW_SETTING *setting = &daw_settings[i];
  DAW_SET_VALUE *value = &settings->v[i];

  if (!delta) {
    return 0;
  }

  switch (setting->kind) {
  case DAW_SET_NUMBER: {
    const double was = value->num;
    value->num = daw_settings_clamp(setting, setting->step > 0
                                                 ? was + delta * setting->step
                                                 : was * exp2(delta));
    value->set = 1;

    return value->num != was;
  }

  case DAW_SET_BOOL:
    value->num = value->num ? 0 : 1;
    value->set = 1;
    return 1;
  case DAW_SET_CHOICE: {
    int count = 0;
    const char *const *ch = settings->choices[i];

    while (count < DAW_SET_CHOICES && ch[count]) {
      count++;
    }

    if (count == 0) {
      return 0;
    }

    int at = choice_at(ch, value->text);
    at = at < 0 ? 0 : ((at + delta) % count + count) % count;

    if (!strcmp(value->text, ch[at])) {
      return 0;
    }

    snprintf(value->text, sizeof value->text, "%s", ch[at]);
    value->set = 1;
    return 1;
  }

  case DAW_SET_TEXT:
    return 0;
  }

  return 0;
}

static int bool_of(const char *text, int *out) {
  static const char *const ON[] = {"on", "true", "yes", "1"};
  static const char *const OFF[] = {"off", "false", "no", "0"};

  for (int k = 0; k < 4; k++) {
    if (!strcasecmp(text, ON[k])) {
      *out = 1;
      return 1;
    }

    if (!strcasecmp(text, OFF[k])) {
      *out = 0;
      return 1;
    }
  }

  return 0;
}

int daw_settings_parse(DAW_SETTINGS *settings, int i, const char *text,
                       char *err, size_t cap) {
  const DAW_SETTING *setting = &daw_settings[i];
  DAW_SET_VALUE *value = &settings->v[i];

  while (*text == ' ') {
    text++;
  }

  switch (setting->kind) {
  case DAW_SET_NUMBER: {
    if (setting->zero && !strcasecmp(text, setting->zero)) {
      value->num = daw_settings_clamp(setting, 0);
      value->set = 1;
      return 1;
    }

    char *end;
    const double n = strtod(text, &end);

    while (*end == ' ') {
      end++;
    }

    if (end == text || (*end && strcasecmp(end, setting->unit))) {
      snprintf(err, cap, "%s: a number from %g to %g", setting->label,
               setting->min, setting->max);
      return 0;
    }

    value->num = daw_settings_clamp(setting, n);
    value->set = 1;
    return 1;
  }

  case DAW_SET_BOOL: {
    int b;
    if (!bool_of(text, &b)) {
      snprintf(err, cap, "%s: on or off", setting->label);
      return 0;
    }

    value->num = b;
    value->set = 1;
    return 1;
  }

  case DAW_SET_CHOICE: {
    const char *const *ch = settings->choices[i];
    const int at = choice_at(ch, text);

    if (at < 0) {
      int written = snprintf(err, cap, "%s: one of", setting->label);
      for (int c = 0;
           c < DAW_SET_CHOICES && ch[c] && written > 0 && (size_t)written < cap;
           c++) {
        written += snprintf(err + written, cap - (size_t)written, " %s", ch[c]);
      }

      return 0;
    }

    snprintf(value->text, sizeof value->text, "%s", ch[at]);
    value->set = 1;
    return 1;
  }

  case DAW_SET_TEXT:
    if (!*text) {
      daw_settings_reset(settings, i); /* empty: the default */
      return 1;
    }

    snprintf(value->text, sizeof value->text, "%s", text);
    value->set = 1;
    return 1;
  }

  return 0;
}

void daw_settings_text(const DAW_SETTINGS *settings, int i, char *out,
                       size_t cap) {
  const DAW_SETTING *setting = &daw_settings[i];
  const DAW_SET_VALUE *value = &settings->v[i];

  switch (setting->kind) {
  case DAW_SET_NUMBER:
    if (value->num == 0 && setting->zero) {
      snprintf(out, cap, "%s", setting->zero);
    }

    else {
      snprintf(out, cap, "%g%s%s", value->num, setting->unit[0] ? " " : "",
               setting->unit);
    }

    break;
  case DAW_SET_BOOL:
    snprintf(out, cap, "%s", value->num ? "on" : "off");
    break;
  case DAW_SET_CHOICE:
  case DAW_SET_TEXT:
    snprintf(out, cap, "%s", value->text);
    break;
  }
}
