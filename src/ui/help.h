#ifndef DAW_UI_HELP_H
#define DAW_UI_HELP_H

/* The keys' help ('?', a popup over the screen): the keys by
 * section, a header line each, in two columns when one is too tall for
 * the window, scrolled when even two are. No drawing here (screen.c
 * draws it, the suites check it): the lines, where the second column
 * starts, the box's size. The rows of the global commands (ui/actions.h)
 * follow their keys; the rest are fixed. */

#include "actions.h"

#define DAW_HELP_MAX 400
#define DAW_HELP_KEYS 24
#define DAW_HELP_GAP 3 /* between the two columns */

typedef struct {
  int header;               /* 1: a section's name (what), no keys */
  char keys[DAW_HELP_KEYS]; /* "Z X", "shift+Tab ←" */
  const char *what;         /* static */
} DAW_HELP_LINE;

/* the lines, sections in order (a header, its keys); their count. `actmap`: the
 * global commands' keys -- a row of one that's rebound shows its keys --
 * or NULL (every row as written) */
int daw_help_lines(DAW_HELP_LINE *out, int cap, const DAW_ACTMAP *actmap);

/* where a second column starts: the header that evens the two columns'
 * heights best (the taller as short as can be); `count` when there's none */
int daw_help_split(const DAW_HELP_LINE *lines, int count);

/* the rows lines [from, to) take in a column: a line each, a blank
 * before every header but the column's first */
int daw_help_rows(const DAW_HELP_LINE *lines, int from, int to);

/* the popup for a window max_w x max_h: its border, the title set into
 * the top edge, the lines, a blank row, the hint row, the border */
typedef struct {
  int split;  /* the second column's first line; n: one column */
  int keys_w; /* the keys' column, a gap of 2 after it */
  int col_w;  /* a column's cells, keys and words */
  int total;  /* the rows of lines there are (the taller column) */
  int rows;   /* ... shown: total, or fewer when they don't fit */
  int w, h;   /* the box, borders included */
} DAW_HELP_BOX;

/* the rows that aren't lines: borders, blank, hint */
#define DAW_HELP_CHROME 4

void daw_help_place(const DAW_HELP_LINE *lines, int count, const char *hint,
                    int max_w, int max_h, DAW_HELP_BOX *box);

/* scroll moved by delta rows, kept in 0..total - rows */
int daw_help_scroll(const DAW_HELP_BOX *box, int scroll, int delta);

/* a string's cells: one per code point (the lines' arrows and letters
 * are all narrow) */
int daw_help_width(const char *text);

#endif
