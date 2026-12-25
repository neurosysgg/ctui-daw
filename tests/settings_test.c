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

static const char *text(const DAW_SETTINGS *settings, int i) {
  static char buf[256];
  daw_settings_text(settings, i, buf, sizeof buf);
  return buf;
}

static void test_defaults(void) {
  DAW_SETTINGS settings;
  daw_settings_init(&settings);
  DAW_TEST_ASSERT(
      !strcmp(text(&settings, row("autosave")), "60 s") &&
          !strcmp(text(&settings, row("ahead")), "50 ms") &&
          !strcmp(text(&settings, row("threads")), "one per core") &&
          !strcmp(text(&settings, row("quantum")), "256 frames") &&
          !strcmp(text(&settings, row("look")), "theme's") &&
          !strcmp(text(&settings, row("theme")), "default") &&
          !strcmp(text(&settings, row("desktop_scaling")), "on") &&
          !strcmp(text(&settings, row("projects")), "~/Music/ctui-daw"),
      "every row at the default docs/config.md gives");
  int set = 0;

  for (int i = 0; i < daw_settings_n; i++) {
    set += settings.v[i].set;
  }

  DAW_TEST_ASSERT(set == 0, "none of them set");
  DAW_TEST_ASSERT(daw_settings_find("nope") == -1, "no row for a stray key");
}

static void test_cursor(void) {
  DAW_SETTINGS settings;
  daw_settings_init(&settings);

  int count;
  const int first = daw_settings_first(DAW_SET_AUDIO, &count);

  DAW_TEST_ASSERT(settings.section == 0 && settings.cursor == 0,
                  "on General's first");
  daw_settings_section(&settings, 1);
  DAW_TEST_ASSERT(settings.section == DAW_SET_AUDIO && settings.cursor == first,
                  "a section on: its first row");
  daw_settings_move(&settings, 100);
  DAW_TEST_ASSERT(settings.cursor == first + count - 1,
                  "the cursor kept in it");
  daw_settings_move(&settings, -100);
  DAW_TEST_ASSERT(settings.cursor == first, "... both ways");
  daw_settings_section(&settings, 9);
  DAW_TEST_ASSERT(settings.section == DAW_SET_SECTIONS - 1, "the last section");
}

static void test_step(void) {
  DAW_SETTINGS settings;
  daw_settings_init(&settings);

  const int row_at = row("autosave");
  DAW_TEST_ASSERT(daw_settings_step(&settings, row_at, 1) &&
                      settings.v[row_at].num == 70 && settings.v[row_at].set,
                  "a number a step on, set");
  daw_settings_step(&settings, row_at, -100);
  DAW_TEST_ASSERT(settings.v[row_at].num == 0 &&
                      !strcmp(text(&settings, row_at), "off"),
                  "clamped at its least, 0 read as its word");
  DAW_TEST_ASSERT(!daw_settings_step(&settings, row_at, -1),
                  "no change past it");
  const int q = row("quantum");

  daw_settings_step(&settings, q, -1);
  DAW_TEST_ASSERT(settings.v[q].num == 128, "the buffer size halved");
  daw_settings_step(&settings, q, 10);
  DAW_TEST_ASSERT(settings.v[q].num == 8192, "... doubled up to its most");
  const int offset_row = row("record_offset_ms");

  daw_settings_step(&settings, offset_row, -3);
  DAW_TEST_ASSERT(settings.v[offset_row].num == -1.5 &&
                      !strcmp(text(&settings, offset_row), "-1.5 ms"),
                  "half milliseconds, below zero");
  const int d = row("desktop_scaling");

  daw_settings_step(&settings, d, 1);
  DAW_TEST_ASSERT(settings.v[d].num == 0 && !strcmp(text(&settings, d), "off"),
                  "on / off flipped");
  const int count = row("look");

  daw_settings_step(&settings, count, 1);
  DAW_TEST_ASSERT(!strcmp(settings.v[count].text, "nt-dark"),
                  "the theme's look: stepping starts the list");
  daw_settings_step(&settings, count, 1);
  DAW_TEST_ASSERT(!strcmp(settings.v[count].text, "win95"),
                  "a choice the next");
  daw_settings_step(&settings, count, -2);
  DAW_TEST_ASSERT(!strcmp(settings.v[count].text, "flat"),
                  "... round both ways");
  snprintf(settings.v[count].text, sizeof settings.v[count].text,
           "win95 (custom)");
  daw_settings_step(&settings, count, 1);
  DAW_TEST_ASSERT(!strcmp(settings.v[count].text, "nt-dark"),
                  "a look of the user's own: stepping starts the list");
  DAW_TEST_ASSERT(!daw_settings_step(&settings, row("projects"), 1),
                  "a text isn't stepped");
}

/* the Theme row's choices given by the screen (the themes found) */
static void test_choices(void) {
  DAW_SETTINGS settings;
  daw_settings_init(&settings);

  const int row_at = row("theme");
  DAW_TEST_ASSERT(!daw_settings_step(&settings, row_at, 1),
                  "one theme alone: nothing to step to");
  static const char *const names[] = {"default", "dusk", "mine"};

  daw_settings_choices(&settings, row_at, names, 3);
  daw_settings_step(&settings, row_at, 1);
  DAW_TEST_ASSERT(!strcmp(settings.v[row_at].text, "dusk"),
                  "the choices given");
  char err[256];

  DAW_TEST_ASSERT(
      daw_settings_parse(&settings, row_at, "MINE", err, sizeof err) &&
          !strcmp(settings.v[row_at].text, "mine"),
      "... typed by name");
  DAW_TEST_ASSERT(
      !daw_settings_parse(&settings, row_at, "other", err, sizeof err) &&
          strstr(err, "dusk"),
      "... the others refused, the choices said: %s", err);
  DAW_SETTINGS other;
  daw_settings_init(&other);
  DAW_TEST_ASSERT(!daw_settings_step(&other, row_at, 1),
                  "another's choices its own");
}

static void test_parse(void) {
  DAW_SETTINGS settings;
  daw_settings_init(&settings);

  char err[256];
  const int row_at = row("autosave");

  DAW_TEST_ASSERT(
      daw_settings_parse(&settings, row_at, "125", err, sizeof err) &&
          settings.v[row_at].num == 130,
      "a typed number put on its step");
  DAW_TEST_ASSERT(
      daw_settings_parse(&settings, row_at, " 30 s", err, sizeof err) &&
          settings.v[row_at].num == 30,
      "... with its unit");
  DAW_TEST_ASSERT(
      daw_settings_parse(&settings, row_at, "off", err, sizeof err) &&
          settings.v[row_at].num == 0,
      "... its zero's word");
  DAW_TEST_ASSERT(
      daw_settings_parse(&settings, row_at, "99999", err, sizeof err) &&
          settings.v[row_at].num == 3600,
      "... clamped");
  DAW_TEST_ASSERT(
      !daw_settings_parse(&settings, row_at, "soon", err, sizeof err) &&
          settings.v[row_at].num == 3600,
      "nonsense refused, the value kept: %s", err);
  DAW_TEST_ASSERT(
      !daw_settings_parse(&settings, row_at, "30 ms", err, sizeof err),
      "another unit refused");
  const int q = row("quantum");

  daw_settings_parse(&settings, q, "300", err, sizeof err);
  DAW_TEST_ASSERT(settings.v[q].num == 256,
                  "a buffer size to the nearest power "
                  "of two");
  const int d = row("desktop_scaling");
  DAW_TEST_ASSERT(
      daw_settings_parse(&settings, d, "Off", err, sizeof err) &&
          settings.v[d].num == 0 &&
          daw_settings_parse(&settings, d, "yes", err, sizeof err) &&
          settings.v[d].num == 1,
      "on / off typed in words");
  const int dr = row("driver");

  DAW_TEST_ASSERT(daw_settings_parse(&settings, dr, "NULL", err, sizeof err) &&
                      !strcmp(settings.v[dr].text, "null"),
                  "a choice by its name, case ignored");
  DAW_TEST_ASSERT(!daw_settings_parse(&settings, dr, "jack", err, sizeof err) &&
                      strstr(err, DAW_DRIVER_DEFAULT),
                  "one that isn't says which there are: %s", err);
  const int p = row("projects");

  DAW_TEST_ASSERT(
      daw_settings_parse(&settings, p, "~/Songs", err, sizeof err) &&
          !strcmp(settings.v[p].text, "~/Songs") && settings.v[p].set,
      "a text typed");
  DAW_TEST_ASSERT(daw_settings_parse(&settings, p, "", err, sizeof err) &&
                      !strcmp(settings.v[p].text, "~/Music/ctui-daw") &&
                      !settings.v[p].set,
                  "... empty: its default");
  daw_settings_reset(&settings, row_at);
  DAW_TEST_ASSERT(settings.v[row_at].num == 60 && !settings.v[row_at].set,
                  "a row reset");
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
