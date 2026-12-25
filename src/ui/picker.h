#ifndef DAW_UI_PICKER_H
#define DAW_UI_PICKER_H

#include <stddef.h>

#include "engine/device.h"

/* The device picker's logic ('a'; decided, 2026-11-03: FL's
 * plugin database): categories, each folding, ours first then the
 * plugins in it, every list by name ignoring case; a search (typed)
 * over names and vendors listing what matches under its categories,
 * open. No drawing (chain_view.c draws it, the suites check it). */

typedef enum {
  DAW_PICK_INSTRUMENTS,
  DAW_PICK_MIDI,
  DAW_PICK_ANALYZERS,
  DAW_PICK_SPACE, /* delay and reverb */
  DAW_PICK_DISTORTION,
  DAW_PICK_DYNAMICS,
  DAW_PICK_EQ, /* and filters */
  DAW_PICK_MODULATION,
  DAW_PICK_PITCH,   /* and the odd ones: vocoder, dispersion, reverser */
  DAW_PICK_UTILITY, /* gain, stereo, routing */
  DAW_PICK_RACKS,
  DAW_PICK_OTHER,
  DAW_PICK_CATS
} DAW_PICK_CAT;

const char *daw_pick_cat_name(DAW_PICK_CAT category);
/* its label in a menu (an accelerator, && for &) */
const char *daw_pick_cat_menu(DAW_PICK_CAT category);
/* a built-in's category, by its id (a MIDI effect's by its role);
 * DAW_PICK_OTHER for one the table doesn't know */
DAW_PICK_CAT daw_pick_cat_of(const DAW_DEVICE_TYPE *type);
/* a plugin's, from its VST3 subcategories ("Fx|Dynamics|Stereo") */
DAW_PICK_CAT daw_pick_cat_of_sub(const char *sub, int instrument);

typedef struct {
  const DAW_DEVICE_TYPE *type;
  const char *vendor; /* a plugin's (NULL: ours) */
  DAW_PICK_CAT cat;
  int instrument; /* goes at the head of a track's chain */
} DAW_PICK_ENTRY;

typedef enum {
  DAW_PICK_ROW_HEAD, /* a category: cat, its count */
  DAW_PICK_ROW_ITEM, /* an entry: entry */
  DAW_PICK_ROW_SEP   /* between ours and the plugins in a category */
} DAW_PICK_ROW_KIND;

typedef struct {
  DAW_PICK_ROW_KIND kind;
  DAW_PICK_CAT cat;
  int entry; /* an item's; a heading's: how many it holds (shown) */
} DAW_PICK_ROW;

typedef struct {
  DAW_PICK_ENTRY *e;
  size_t n, cap;
  DAW_PICK_ROW *rows;
  size_t n_rows, rows_cap;
  unsigned open; /* a bit per category: unfolded (kept between opens) */
  char search[64];
  int sel, top; /* the cursor's row, the first row shown */
} DAW_PICKER;

void daw_picker_free(DAW_PICKER *picker);
/* the entries gone (the folds kept), the search empty */
void daw_picker_clear(DAW_PICKER *picker);
/* an entry more; 0 out of memory */
int daw_picker_add(DAW_PICKER *picker, const DAW_DEVICE_TYPE *type,
                   const char *vendor, DAW_PICK_CAT category, int instrument);
/* the entries in order (category, ours first, name), the rows made, the
 * cursor on the row of the entry for `type` if it's shown, else the first
 * row; 0 out of memory */
int daw_picker_done(DAW_PICKER *picker, const DAW_DEVICE_TYPE *type);
/* the rows again (a fold, the search changed): the cursor on the same
 * entry, else its category's heading, else the first item (a search) */
int daw_picker_layout(DAW_PICKER *picker);

/* the entry under the cursor, NULL on a heading */
const DAW_PICK_ENTRY *daw_picker_current(const DAW_PICKER *picker);
/* the cursor up or down a row (separators skipped), wrapping */
void daw_picker_move(DAW_PICKER *picker, int dir);
/* a category folded (0), unfolded (1) or switched (-1); the cursor on
 * its heading */
void daw_picker_fold(DAW_PICKER *picker, DAW_PICK_CAT category, int open);
/* the search's text: a character more (1), one less (-1 for the last;
 * 0 when empty) */
void daw_picker_type(DAW_PICKER *picker, char ch);
int daw_picker_erase(DAW_PICKER *picker);
/* the rows shown in `visible` keeping the cursor among them (top moved) */
void daw_picker_scroll(DAW_PICKER *picker, int visible);

#endif
