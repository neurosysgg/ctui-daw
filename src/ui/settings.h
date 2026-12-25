#ifndef DAW_UI_SETTINGS_H
#define DAW_UI_SETTINGS_H

#include <stddef.h>

#include "actions.h"

/* The Settings view's logic (notes/settings.md st1): config.json's keys
 * as rows under sections, each with its kind (a number in a range, on /
 * off, one of a few choices, a text), its default, and when a change
 * takes effect (now, or at the next start). The cursor, a value stepped
 * or typed and clamped, its text as the view shows it. No files: the
 * screen loads the values from the config and writes a change back
 * (settings_view.c). */

typedef enum {
  DAW_SET_NUMBER,
  DAW_SET_BOOL,
  DAW_SET_CHOICE, /* text, one of choices[] */
  DAW_SET_TEXT,
} DAW_SET_KIND;

typedef enum { DAW_SET_NOW, DAW_SET_RESTART } DAW_SET_WHEN;

typedef enum {
  DAW_SET_GENERAL,
  DAW_SET_AUDIO,
  DAW_SET_LOOK,
  DAW_SET_KEYS, /* the global commands' keys: no rows of daw_settings[] */
  DAW_SET_SECTIONS
} DAW_SET_SECTION;

#define DAW_SET_CHOICES 33 /* the themes' 32 and the end */

typedef struct {
  const char *key; /* config.json's */
  const char *label;
  const char *help; /* a line on what it does */
  DAW_SET_SECTION section;
  DAW_SET_KIND kind;
  DAW_SET_WHEN when;
  double def, min, max, step; /* NUMBER (BOOL: def 0 / 1) */
  const char *unit;           /* "s", "ms", "" */
  const char *zero;           /* NUMBER: what 0 reads as ("off"), or NULL */
  const char *def_text;       /* CHOICE / TEXT: the default */
  const char *choices[DAW_SET_CHOICES]; /* CHOICE: NULL-ended */
} DAW_SETTING;

typedef struct {
  double num;      /* NUMBER, BOOL */
  char text[1024]; /* CHOICE, TEXT */
  int set;         /* in the config (not its default) */
} DAW_SET_VALUE;

/* the rows, in order (sections together) */
extern const DAW_SETTING daw_settings[];
extern const int daw_settings_n;
extern const char *const daw_set_section_names[DAW_SET_SECTIONS];

#define DAW_SET_ROWS 32

typedef struct {
  DAW_SET_VALUE v[DAW_SET_ROWS];
  /* a CHOICE's choices: the row's own, or what the screen gave it
   * (daw_settings_choices: the themes found) */
  const char *choices[DAW_SET_ROWS][DAW_SET_CHOICES];
  int section; /* the section shown */
  int cursor;  /* a row of daw_settings[], in the section */
  /* typing a value (Enter): the text so far */
  int typing;
  char typed[1024];
  /* the Keys section: the command picked and the first shown; capture: 1
   * waiting for a key to put in place of its keys, 2 beside them; taker:
   * the command that has the key pressed (taken), waiting for a second
   * Enter to take it over, -1 none */
  int act, act_top, capture, taker;
  DAW_KEY taken;
} DAW_SETTINGS;

/* every row at its default, the cursor on the first */
void daw_settings_init(DAW_SETTINGS *settings);

/* the row index for a key, -1 for none */
int daw_settings_find(const char *key);
/* a section's first row and its count */
int daw_settings_first(int section, int *count);

/* the cursor delta rows on within its section, the section delta on (the
 * cursor to its first row) */
void daw_settings_move(DAW_SETTINGS *settings, int delta);
void daw_settings_section(DAW_SETTINGS *settings, int delta);

/* row i's choices from names (`count` of them, the caller's: kept while
 * they're shown), the value kept */
void daw_settings_choices(DAW_SETTINGS *settings, int i,
                          const char *const *names, int count);

/* row i a step on (delta steps; a choice the next, on / off flipped):
 * 1 when it changed */
int daw_settings_step(DAW_SETTINGS *settings, int i, int delta);
/* row i from text (a number parsed and clamped, a choice matched by
 * name, case ignored; on / off, true / false, yes / no, 1 / 0): 1 when it
 * was a value (changed or not), 0 with why in err */
int daw_settings_parse(DAW_SETTINGS *settings, int i, const char *text,
                       char *err, size_t cap);
/* row i back to its default (set cleared) */
void daw_settings_reset(DAW_SETTINGS *settings, int i);

/* row i's value as text ("60 s", "off", "on", "nt-dark") */
void daw_settings_text(const DAW_SETTINGS *settings, int i, char *out,
                       size_t cap);
/* a number clamped and put on its step (from min) */
double daw_settings_clamp(const DAW_SETTING *setting, double n);

#endif
