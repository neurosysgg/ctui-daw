#define _POSIX_C_SOURCE 200809L

/* A project's outline (the library, l1): what the browser shows inside
 * another project -- its tracks, their devices, racks' chains -- read
 * from its project.json without building anything. */

#include "project.h"
#include "project_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/device.h"
#include "files.h"
#include "json/json.h"

static int add(DAW_OUTLINE_ITEM **out, size_t *n, size_t *cap, const char *name,
               DAW_OUTLINE_KIND kind, int depth, int index) {
  if (!daw_project_grow(out, cap, *n, sizeof(**out))) {
    return 0;
  }
  char *d = strdup(name);
  if (!d) {
    return 0;
  }
  DAW_OUTLINE_ITEM *it = &(*out)[(*n)++];
  it->name = d;
  it->kind = kind;
  it->depth = depth;
  it->index = index;
  return 1;
}

/* a device's name as the screen titles it: its type's, a plugin's not
 * here by its own, else its type's id */
const char *daw_project_device_name(const CTUI_JSON *v) {
  const char *id = ctui_json_str(ctui_json_get(v, "type"), "");
  const DAW_DEVICE_TYPE *t = daw_device_type(id);
  if (t && strcmp(t->id, "daw.missing") &&
      strcmp(t->id, "daw.missing_instrument")) {
    return t->name;
  }
  const char *pl =
      ctui_json_str(ctui_json_get(ctui_json_get(v, "plugin"), "name"), "");
  return pl[0] ? pl : id;
}

static int is_rack(const CTUI_JSON *v) {
  const CTUI_JSON *c = ctui_json_get(v, "chains");
  return c && c->type == CTUI_JSON_ARRAY && c->count > 0;
}

/* at's numbers into path (at most cap): "m" or a track, then "/n"s; the
 * count, -1 when it isn't one */
static int parse_at(const char *at, int *track, size_t *path, size_t cap) {
  if (!strcmp(at, "m") || !strncmp(at, "m/", 2)) {
    *track = -1;
    at++;
  } else {
    char *end;
    long t = strtol(at, &end, 10);
    if (end == at || t < 0 || t > 1 << 20) {
      return -1;
    }
    *track = (int)t;
    at = end;
  }
  size_t n = 0;
  while (*at == '/') {
    char *end;
    long v = strtol(at + 1, &end, 10);
    if (end == at + 1 || v < 0 || v > 1 << 20 || n == cap) {
      return -1;
    }
    path[n++] = (size_t)v;
    at = end;
  }
  return *at ? -1 : (int)n;
}

int daw_project_at(const char *at, int *track, size_t *path, size_t cap) {
  return parse_at(at, track, path, cap);
}

int daw_project_outline(const char *dir, const char *at, DAW_OUTLINE_ITEM **out,
                        size_t *n, char *err, size_t errlen) {
  *out = NULL;
  *n = 0;
  char file[4200];
  snprintf(file, sizeof file, "%s/%s", dir, FILE_NAME);
  char *text = daw_file_text(file, MAX_TEXT, "a project", err, errlen);
  if (!text) {
    return 0;
  }
  char why[128];
  CTUI_JSON *root = ctui_json_parse(text, why, sizeof why);
  free(text);
  if (!root) {
    snprintf(err, errlen, "not a project: %s", why);
    return 0;
  }
  const CTUI_JSON *tv = ctui_json_get(root, "tracks");
  const int count = tv && tv->type == CTUI_JSON_ARRAY ? tv->count : 0;
  size_t cap = 0;
  int ok = 1, found = 1;
  if (!at[0]) {
    /* the tracks, a group's a step in from it; the master last */
    int *depth = calloc((size_t)count + 1, sizeof(*depth));
    ok = depth != NULL;
    for (int i = 0; ok && i < count; i++) {
      const CTUI_JSON *t = &tv->items[i];
      const int parent = ctui_json_int(ctui_json_get(t, "parent"), -1);
      depth[i] = parent >= 0 && parent < i ? depth[parent] + 1 : 0;
      const char *kind = ctui_json_str(ctui_json_get(t, "kind"), "midi");
      ok = add(out, n, &cap, ctui_json_str(ctui_json_get(t, "name"), ""),
               !strcmp(kind, "group")    ? DAW_OUTLINE_GROUP
               : !strcmp(kind, "return") ? DAW_OUTLINE_RETURN
                                         : DAW_OUTLINE_TRACK,
               depth[i], i);
    }
    free(depth);
    ok = ok && add(out, n, &cap, "Master", DAW_OUTLINE_MASTER, 0, -1);
  } else {
    int track;
    size_t path[64];
    const int depth = parse_at(at, &track, path, 64);
    const CTUI_JSON *v = depth < 0   ? NULL
                         : track < 0 ? ctui_json_get(root, "master")
                         : track < count
                             ? ctui_json_get(&tv->items[track], "chain")
                             : NULL;
    /* down the path: device, chain, device, ... */
    for (int i = 0; v && i < depth; i++) {
      const CTUI_JSON *a = ctui_json_get(v, i % 2 ? "chains" : "devices");
      v = a && a->type == CTUI_JSON_ARRAY && path[i] < (size_t)a->count
              ? &a->items[path[i]]
              : NULL;
    }
    if (!v) {
      snprintf(err, errlen, "nothing at %s in %s", at, dir);
      ok = found = 0;
    } else if (depth % 2) { /* a rack: its chains */
      const CTUI_JSON *a = ctui_json_get(v, "chains");
      for (int i = 0; ok && a && a->type == CTUI_JSON_ARRAY && i < a->count;
           i++) {
        const char *name =
            ctui_json_str(ctui_json_get(&a->items[i], "name"), "");
        char shown[64];
        snprintf(shown, sizeof shown, "Chain %d", i + 1);
        ok = add(out, n, &cap, name[0] ? name : shown, DAW_OUTLINE_CHAIN, 0, i);
      }
    } else { /* a chain: its devices */
      const CTUI_JSON *a = ctui_json_get(v, "devices");
      for (int i = 0; ok && a && a->type == CTUI_JSON_ARRAY && i < a->count;
           i++) {
        ok = add(out, n, &cap, daw_project_device_name(&a->items[i]),
                 is_rack(&a->items[i]) ? DAW_OUTLINE_RACK : DAW_OUTLINE_DEVICE,
                 0, i);
      }
    }
  }
  if (!ok && found) {
    snprintf(err, errlen, "out of memory");
  }
  ctui_json_free(root);
  if (!ok) {
    daw_project_outline_free(*out, *n);
    *out = NULL;
    *n = 0;
  }
  return ok;
}

void daw_project_outline_free(DAW_OUTLINE_ITEM *items, size_t n) {
  for (size_t i = 0; i < n; i++) {
    free(items[i].name);
  }
  free(items);
}
