#define _GNU_SOURCE /* strcasestr */

#include "paramlist.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "layout.h"
#include "os/os.h"

static const char *group_name(const DAW_DEVICE *device, uint32_t g) {
  return device->type->groups && g < device->type->n_groups
             ? device->type->groups[g]
             : "";
}

static int push(DAW_UI_PLIST *plist, DAW_UI_PLIST_ROW row) {
  if (plist->n == plist->cap) {
    int cap = plist->cap ? plist->cap * 2 : 64;
    DAW_UI_PLIST_ROW *grown =
        realloc(plist->rows, (size_t)cap * sizeof(*grown));

    if (!grown) {
      return 0;
    }

    plist->rows = grown;
    plist->cap = cap;
  }

  plist->rows[plist->n++] = row;
  return 1;
}

/* every word of the filter in the name or the section's name */
static int matches(const DAW_DEVICE *device, uint32_t i, const char *filter) {
  char words[64];
  snprintf(words, sizeof words, "%s", filter);
  const char *name = device->type->params[i].name;
  const char *group = group_name(device, device->type->params[i].group);

  for (char *save = NULL, *w = strtok_r(words, " ", &save); w;
       w = strtok_r(NULL, " ", &save)) {
    if (!daw_os_strcasestr(name, w) && !daw_os_strcasestr(group, w)) {
      return 0;
    }
  }

  return 1;
}

static int build(DAW_UI_PLIST *plist) {
  const DAW_DEVICE *device = plist->d;
  const uint32_t n_groups = device->type->n_groups ? device->type->n_groups : 1;
  const int sections = device->type->n_groups > 1;

  plist->n = plist->n_params = 0;
  /* by section in the type's order, then the parameters' own */
  for (uint32_t g = 0; g < n_groups; g++) {
    int headed = 0;
    for (uint32_t i = 0; i < device->type->n_params; i++) {
      if ((device->type->n_groups && device->type->params[i].group != g) ||
          !daw_ui_knobbable(device, i) || !matches(device, i, plist->filter)) {
        continue;
      }

      if (sections && !headed && group_name(device, g)[0]) {
        if (!push(plist, (DAW_UI_PLIST_ROW){1, g, 0})) {
          return 0;
        }

        headed = 1;
      }

      if (!push(plist, (DAW_UI_PLIST_ROW){0, g, i})) {
        return 0;
      }

      plist->n_params++;
    }
  }

  return 1;
}

int daw_ui_plist_open(DAW_UI_PLIST *plist, const DAW_DEVICE *device) {
  memset(plist, 0, sizeof(*plist));
  plist->d = device;

  if (!build(plist)) {
    return 0;
  }

  daw_ui_plist_move(plist, 0, 1);
  return 1;
}

void daw_ui_plist_free(DAW_UI_PLIST *plist) {
  free(plist->rows);
  memset(plist, 0, sizeof(*plist));
}

int daw_ui_plist_param(const DAW_UI_PLIST *plist) {
  return plist->n && plist->cursor < plist->n &&
                 !plist->rows[plist->cursor].header
             ? (int)plist->rows[plist->cursor].param
             : -1;
}

int daw_ui_plist_filter(DAW_UI_PLIST *plist, const char *filter) {
  const int was = daw_ui_plist_param(plist);
  snprintf(plist->filter, sizeof plist->filter, "%s", filter);

  if (!build(plist)) {
    return 0;
  }

  plist->cursor = plist->scroll = 0;
  for (int r = 0; was >= 0 && r < plist->n; r++) {
    if (!plist->rows[r].header && plist->rows[r].param == (uint32_t)was) {
      plist->cursor = r;
    }
  }

  daw_ui_plist_move(plist, 0, 1);
  return 1;
}

void daw_ui_plist_move(DAW_UI_PLIST *plist, int delta, int rows) {
  if (!plist->n_params) {
    plist->cursor = plist->scroll = 0;
    return;
  }

  /* the cursor's place among the parameters (a header's: the next's) */
  int at = 0;
  for (int r = 0; r < plist->cursor && r < plist->n; r++) {
    at += !plist->rows[r].header;
  }

  at += delta;
  at = at < 0 ? 0 : at >= plist->n_params ? plist->n_params - 1 : at;

  for (int r = 0, k = 0; r < plist->n; r++) {
    if (!plist->rows[r].header && k++ == at) {
      plist->cursor = r;
      break;
    }
  }

  rows = rows < 1 ? 1 : rows;
  /* a section's heading kept in view above its first parameter */
  const int cursor = plist->cursor;
  const int top =
      cursor > 0 && plist->rows[cursor - 1].header ? cursor - 1 : cursor;

  if (top < plist->scroll) {
    plist->scroll = top;
  }

  else if (cursor >= plist->scroll + rows) {
    plist->scroll = cursor - rows + 1;
  }

  const int most = plist->n - rows;
  plist->scroll = plist->scroll > most ? (most > 0 ? most : 0) : plist->scroll;
}

int daw_ui_plist_at(DAW_UI_PLIST *plist, int row) {
  if (row < 0 || row >= plist->n || plist->rows[row].header) {
    return 0;
  }

  plist->cursor = row;
  return 1;
}
