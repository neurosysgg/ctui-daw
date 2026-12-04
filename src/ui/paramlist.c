#define _GNU_SOURCE /* strcasestr */

#include "paramlist.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "layout.h"
#include "os/os.h"

static const char *group_name(const DAW_DEVICE *d, uint32_t g) {
  return d->type->groups && g < d->type->n_groups ? d->type->groups[g] : "";
}

static int push(DAW_UI_PLIST *l, DAW_UI_PLIST_ROW r) {
  if (l->n == l->cap) {
    int cap = l->cap ? l->cap * 2 : 64;
    DAW_UI_PLIST_ROW *n = realloc(l->rows, (size_t)cap * sizeof(*n));
    if (!n) {
      return 0;
    }
    l->rows = n;
    l->cap = cap;
  }
  l->rows[l->n++] = r;
  return 1;
}

/* every word of the filter in the name or the section's name */
static int matches(const DAW_DEVICE *d, uint32_t i, const char *filter) {
  char f[64];
  snprintf(f, sizeof f, "%s", filter);
  const char *name = d->type->params[i].name;
  const char *group = group_name(d, d->type->params[i].group);
  for (char *save = NULL, *w = strtok_r(f, " ", &save); w;
       w = strtok_r(NULL, " ", &save)) {
    if (!daw_os_strcasestr(name, w) && !daw_os_strcasestr(group, w)) {
      return 0;
    }
  }
  return 1;
}

static int build(DAW_UI_PLIST *l) {
  const DAW_DEVICE *d = l->d;
  const uint32_t ng = d->type->n_groups ? d->type->n_groups : 1;
  const int sections = d->type->n_groups > 1;
  l->n = l->n_params = 0;
  /* by section in the type's order, then the parameters' own */
  for (uint32_t g = 0; g < ng; g++) {
    int headed = 0;
    for (uint32_t i = 0; i < d->type->n_params; i++) {
      if ((d->type->n_groups && d->type->params[i].group != g) ||
          !daw_ui_knobbable(d, i) || !matches(d, i, l->filter)) {
        continue;
      }
      if (sections && !headed && group_name(d, g)[0]) {
        if (!push(l, (DAW_UI_PLIST_ROW){1, g, 0})) {
          return 0;
        }
        headed = 1;
      }
      if (!push(l, (DAW_UI_PLIST_ROW){0, g, i})) {
        return 0;
      }
      l->n_params++;
    }
  }
  return 1;
}

int daw_ui_plist_open(DAW_UI_PLIST *l, const DAW_DEVICE *d) {
  memset(l, 0, sizeof(*l));
  l->d = d;
  if (!build(l)) {
    return 0;
  }
  daw_ui_plist_move(l, 0, 1);
  return 1;
}

void daw_ui_plist_free(DAW_UI_PLIST *l) {
  free(l->rows);
  memset(l, 0, sizeof(*l));
}

int daw_ui_plist_param(const DAW_UI_PLIST *l) {
  return l->n && l->cursor < l->n && !l->rows[l->cursor].header
             ? (int)l->rows[l->cursor].param
             : -1;
}

int daw_ui_plist_filter(DAW_UI_PLIST *l, const char *filter) {
  const int was = daw_ui_plist_param(l);
  snprintf(l->filter, sizeof l->filter, "%s", filter);
  if (!build(l)) {
    return 0;
  }
  l->cursor = l->scroll = 0;
  for (int r = 0; was >= 0 && r < l->n; r++) {
    if (!l->rows[r].header && l->rows[r].param == (uint32_t)was) {
      l->cursor = r;
    }
  }
  daw_ui_plist_move(l, 0, 1);
  return 1;
}

void daw_ui_plist_move(DAW_UI_PLIST *l, int delta, int rows) {
  if (!l->n_params) {
    l->cursor = l->scroll = 0;
    return;
  }
  /* the cursor's place among the parameters (a header's: the next's) */
  int at = 0;
  for (int r = 0; r < l->cursor && r < l->n; r++) {
    at += !l->rows[r].header;
  }
  at += delta;
  at = at < 0 ? 0 : at >= l->n_params ? l->n_params - 1 : at;
  for (int r = 0, k = 0; r < l->n; r++) {
    if (!l->rows[r].header && k++ == at) {
      l->cursor = r;
      break;
    }
  }
  rows = rows < 1 ? 1 : rows;
  /* a section's heading kept in view above its first parameter */
  const int c = l->cursor;
  const int top = c > 0 && l->rows[c - 1].header ? c - 1 : c;
  if (top < l->scroll) {
    l->scroll = top;
  } else if (c >= l->scroll + rows) {
    l->scroll = c - rows + 1;
  }
  const int most = l->n - rows;
  l->scroll = l->scroll > most ? (most > 0 ? most : 0) : l->scroll;
}

int daw_ui_plist_at(DAW_UI_PLIST *l, int r) {
  if (r < 0 || r >= l->n || l->rows[r].header) {
    return 0;
  }
  l->cursor = r;
  return 1;
}
