/* The Settings view's logic (ui/settings.h): every row at its default,
 * the sections and the cursor, a number stepped and clamped on its step
 * (the buffer size on its doublings), on / off flipped, a choice cycled,
 * values typed (numbers with their unit, a zero's word, on / off, a
 * choice by name, a text; nonsense refused), a row back to its default,
 * the values' text. */

#include "daw_test.h"
#include "io/driver.h"
#include "ui/settings.h"

static int row(const char *key) {
  const int i = daw_settings_find(key);
  if (i < 0) {
    printf("  no row %s\n", key);
    exit(1);
  }
  return i;
}

static const char *text(const DAW_SETTINGS *st, int i) {
  static char buf[256];
  daw_settings_text(st, i, buf, sizeof buf);
  return buf;
}

static void test_defaults(void) {
  DAW_SETTINGS st;
  daw_settings_init(&st);
  DAW_TEST_ASSERT(!strcmp(text(&st, row("autosave")), "60 s") &&
                      !strcmp(text(&st, row("ahead")), "50 ms") &&
                      !strcmp(text(&st, row("threads")), "one per core") &&
                      !strcmp(text(&st, row("quantum")), "256 frames") &&
                      !strcmp(text(&st, row("look")), "theme's") &&
                      !strcmp(text(&st, row("theme")), "default") &&
                      !strcmp(text(&st, row("desktop_scaling")), "on") &&
                      !strcmp(text(&st, row("projects")), "~/Music/ctui-daw"),
                  "every row at the default docs/config.md gives");
  int set = 0;
  for (int i = 0; i < daw_settings_n; i++) {
    set += st.v[i].set;
  }
  DAW_TEST_ASSERT(set == 0, "none of them set");
  DAW_TEST_ASSERT(daw_settings_find("nope") == -1, "no row for a stray key");
}

static void test_cursor(void) {
  DAW_SETTINGS st;
  daw_settings_init(&st);
  int n;
  const int first = daw_settings_first(DAW_SET_AUDIO, &n);
  DAW_TEST_ASSERT(st.section == 0 && st.cursor == 0, "on General's first");
  daw_settings_section(&st, 1);
  DAW_TEST_ASSERT(st.section == DAW_SET_AUDIO && st.cursor == first,
                  "a section on: its first row");
  daw_settings_move(&st, 100);
  DAW_TEST_ASSERT(st.cursor == first + n - 1, "the cursor kept in it");
  daw_settings_move(&st, -100);
  DAW_TEST_ASSERT(st.cursor == first, "... both ways");
  daw_settings_section(&st, 9);
  DAW_TEST_ASSERT(st.section == DAW_SET_SECTIONS - 1, "the last section");
}

static void test_step(void) {
  DAW_SETTINGS st;
  daw_settings_init(&st);
  const int a = row("autosave");
  DAW_TEST_ASSERT(daw_settings_step(&st, a, 1) && st.v[a].num == 70 &&
                      st.v[a].set,
                  "a number a step on, set");
  daw_settings_step(&st, a, -100);
  DAW_TEST_ASSERT(st.v[a].num == 0 && !strcmp(text(&st, a), "off"),
                  "clamped at its least, 0 read as its word");
  DAW_TEST_ASSERT(!daw_settings_step(&st, a, -1), "no change past it");
  const int q = row("quantum");
  daw_settings_step(&st, q, -1);
  DAW_TEST_ASSERT(st.v[q].num == 128, "the buffer size halved");
  daw_settings_step(&st, q, 10);
  DAW_TEST_ASSERT(st.v[q].num == 8192, "... doubled up to its most");
  const int o = row("record_offset_ms");
  daw_settings_step(&st, o, -3);
  DAW_TEST_ASSERT(st.v[o].num == -1.5 && !strcmp(text(&st, o), "-1.5 ms"),
                  "half milliseconds, below zero");
  const int d = row("desktop_scaling");
  daw_settings_step(&st, d, 1);
  DAW_TEST_ASSERT(st.v[d].num == 0 && !strcmp(text(&st, d), "off"),
                  "on / off flipped");
  const int l = row("look");
  daw_settings_step(&st, l, 1);
  DAW_TEST_ASSERT(!strcmp(st.v[l].text, "nt-dark"),
                  "the theme's look: stepping starts the list");
  daw_settings_step(&st, l, 1);
  DAW_TEST_ASSERT(!strcmp(st.v[l].text, "win95"), "a choice the next");
  daw_settings_step(&st, l, -2);
  DAW_TEST_ASSERT(!strcmp(st.v[l].text, "flat"), "... round both ways");
  snprintf(st.v[l].text, sizeof st.v[l].text, "win95 (custom)");
  daw_settings_step(&st, l, 1);
  DAW_TEST_ASSERT(!strcmp(st.v[l].text, "nt-dark"),
                  "a look of the user's own: stepping starts the list");
  DAW_TEST_ASSERT(!daw_settings_step(&st, row("projects"), 1),
                  "a text isn't stepped");
}

/* the Theme row's choices given by the screen (the themes found) */
static void test_choices(void) {
  DAW_SETTINGS st;
  daw_settings_init(&st);
  const int t = row("theme");
  DAW_TEST_ASSERT(!daw_settings_step(&st, t, 1),
                  "one theme alone: nothing to step to");
  static const char *const names[] = {"default", "dusk", "mine"};
  daw_settings_choices(&st, t, names, 3);
  daw_settings_step(&st, t, 1);
  DAW_TEST_ASSERT(!strcmp(st.v[t].text, "dusk"), "the choices given");
  char err[256];
  DAW_TEST_ASSERT(daw_settings_parse(&st, t, "MINE", err, sizeof err) &&
                      !strcmp(st.v[t].text, "mine"),
                  "... typed by name");
  DAW_TEST_ASSERT(!daw_settings_parse(&st, t, "other", err, sizeof err) &&
                      strstr(err, "dusk"),
                  "... the others refused, the choices said: %s", err);
  DAW_SETTINGS other;
  daw_settings_init(&other);
  DAW_TEST_ASSERT(!daw_settings_step(&other, t, 1),
                  "another's choices its own");
}

static void test_parse(void) {
  DAW_SETTINGS st;
  daw_settings_init(&st);
  char err[256];
  const int a = row("autosave");
  DAW_TEST_ASSERT(daw_settings_parse(&st, a, "125", err, sizeof err) &&
                      st.v[a].num == 130,
                  "a typed number put on its step");
  DAW_TEST_ASSERT(daw_settings_parse(&st, a, " 30 s", err, sizeof err) &&
                      st.v[a].num == 30,
                  "... with its unit");
  DAW_TEST_ASSERT(daw_settings_parse(&st, a, "off", err, sizeof err) &&
                      st.v[a].num == 0,
                  "... its zero's word");
  DAW_TEST_ASSERT(daw_settings_parse(&st, a, "99999", err, sizeof err) &&
                      st.v[a].num == 3600,
                  "... clamped");
  DAW_TEST_ASSERT(!daw_settings_parse(&st, a, "soon", err, sizeof err) &&
                      st.v[a].num == 3600,
                  "nonsense refused, the value kept: %s", err);
  DAW_TEST_ASSERT(!daw_settings_parse(&st, a, "30 ms", err, sizeof err),
                  "another unit refused");
  const int q = row("quantum");
  daw_settings_parse(&st, q, "300", err, sizeof err);
  DAW_TEST_ASSERT(st.v[q].num == 256, "a buffer size to the nearest power "
                                      "of two");
  const int d = row("desktop_scaling");
  DAW_TEST_ASSERT(daw_settings_parse(&st, d, "Off", err, sizeof err) &&
                      st.v[d].num == 0 &&
                      daw_settings_parse(&st, d, "yes", err, sizeof err) &&
                      st.v[d].num == 1,
                  "on / off typed in words");
  const int dr = row("driver");
  DAW_TEST_ASSERT(daw_settings_parse(&st, dr, "NULL", err, sizeof err) &&
                      !strcmp(st.v[dr].text, "null"),
                  "a choice by its name, case ignored");
  DAW_TEST_ASSERT(!daw_settings_parse(&st, dr, "jack", err, sizeof err) &&
                      strstr(err, DAW_DRIVER_DEFAULT),
                  "one that isn't says which there are: %s", err);
  const int p = row("projects");
  DAW_TEST_ASSERT(daw_settings_parse(&st, p, "~/Songs", err, sizeof err) &&
                      !strcmp(st.v[p].text, "~/Songs") && st.v[p].set,
                  "a text typed");
  DAW_TEST_ASSERT(daw_settings_parse(&st, p, "", err, sizeof err) &&
                      !strcmp(st.v[p].text, "~/Music/ctui-daw") && !st.v[p].set,
                  "... empty: its default");
  daw_settings_reset(&st, a);
  DAW_TEST_ASSERT(st.v[a].num == 60 && !st.v[a].set, "a row reset");
}

int main(void) {
  printf("settings\n");
  test_defaults();
  test_cursor();
  test_step();
  test_parse();
  test_choices();
  return daw_test_summary();
}
