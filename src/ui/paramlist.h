#ifndef DAW_UI_PARAMLIST_H
#define DAW_UI_PARAMLIST_H

/* A plugin's parameters as a list (decided, d6c2: Ableton's
 * Configure plus a list): every one that could be a knob, in sections by
 * the plugin's units (the type's groups) in their order, filtered by a
 * search -- a word matching a parameter's name or its section's, any
 * case -- a cursor through the parameters (headers skipped), kept in
 * view. No drawing (screen/param_view.c draws it, the suites check it).
 * Picking (daw_device_show) and values are the caller's. */

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

typedef struct {
  int header;     /* a section's heading line, else a parameter */
  uint32_t group; /* its section (the type's group) */
  uint32_t param; /* a parameter's index into its type's params */
} DAW_UI_PLIST_ROW;

typedef struct {
  const DAW_DEVICE *d;
  char filter[64];
  DAW_UI_PLIST_ROW *rows;
  int n, cap;
  int cursor, scroll; /* rows: the cursor always on a parameter's */
  int n_params;       /* the parameters listed */
} DAW_UI_PLIST;

/* d's list, unfiltered; 0 out of memory */
int daw_ui_plist_open(DAW_UI_PLIST *plist, const DAW_DEVICE *device);
void daw_ui_plist_free(DAW_UI_PLIST *plist);
/* listed again for filter, the cursor on the parameter it was on when
 * it's still there (else the first) */
int daw_ui_plist_filter(DAW_UI_PLIST *plist, const char *filter);
/* the cursor moved by delta parameters, kept in rows rows of view */
void daw_ui_plist_move(DAW_UI_PLIST *plist, int delta, int rows);
/* the cursor's parameter, -1 when nothing's listed */
int daw_ui_plist_param(const DAW_UI_PLIST *plist);
/* the cursor onto `row` (a click), when it's a parameter's; 1 if so */
int daw_ui_plist_at(DAW_UI_PLIST *plist, int row);

#endif
