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

static int add(DAW_OUTLINE_ITEM **item, size_t *count, size_t *cap,
               const char *name, DAW_OUTLINE_KIND kind, int depth, int index) {
  if (!daw_project_grow(item, cap, *count, sizeof(**item))) {
    return 0;
  }

  char *copy = strdup(name);
  if (!copy) {
    return 0;
  }

  DAW_OUTLINE_ITEM *other_item = &(*item)[(*count)++];
  other_item->name = copy;
  other_item->kind = kind;
  other_item->depth = depth;
  other_item->index = index;

  return 1;
}

/* a device's name as the screen titles it: its type's, a plugin's not
 * here by its own, else its type's id */
const char *daw_project_device_name(const CTUI_JSON *value) {
  const char *id = ctui_json_str(ctui_json_get(value, "type"), "");
  const DAW_DEVICE_TYPE *type = daw_device_type(id);

  if (type && strcmp(type->id, "daw.missing") &&
      strcmp(type->id, "daw.missing_instrument")) {
    return type->name;
  }

  const char *plugin =
      ctui_json_str(ctui_json_get(ctui_json_get(value, "plugin"), "name"), "");
  return plugin[0] ? plugin : id;
}

static int is_rack(const CTUI_JSON *value) {
  const CTUI_JSON *chains = ctui_json_get(value, "chains");
  return chains && chains->type == CTUI_JSON_ARRAY && chains->count > 0;
}

/* at's numbers into path (at most cap): "m" or a track, then "/n"s; the
 * count, -1 when it isn't one */
static int parse_at(const char *at, int *track, size_t *path, size_t cap) {
  if (!strcmp(at, "m") || !strncmp(at, "m/", 2)) {
    *track = -1;
    at++;
  }

  else {
    char *end;
    long value = strtol(at, &end, 10);

    if (end == at || value < 0 || value > 1 << 20) {
      return -1;
    }

    *track = (int)value;
    at = end;
  }

  size_t count = 0;
  while (*at == '/') {
    char *end;
    long value = strtol(at + 1, &end, 10);

    if (end == at + 1 || value < 0 || value > 1 << 20 || count == cap) {
      return -1;
    }

    path[count++] = (size_t)value;
    at = end;
  }

  return *at ? -1 : (int)count;
}

int daw_project_at(const char *at, int *track, size_t *path, size_t cap) {
  return parse_at(at, track, path, cap);
}

int daw_project_outline(const char *dir, const char *at,
                        DAW_OUTLINE_ITEM **item, size_t *total, char *err,
                        size_t errlen) {
  *item = NULL;
  *total = 0;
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

  const CTUI_JSON *tracks = ctui_json_get(root, "tracks");
  const int count =
      tracks && tracks->type == CTUI_JSON_ARRAY ? tracks->count : 0;
  size_t cap = 0;
  int ok = 1;
  int found = 1;

  if (!at[0]) {
    /* the tracks, a group's a step in from it; the master last */
    int *depth = calloc((size_t)count + 1, sizeof(*depth));
    ok = depth != NULL;

    for (int i = 0; ok && i < count; i++) {
      const CTUI_JSON *entry = &tracks->items[i];
      const int parent = ctui_json_int(ctui_json_get(entry, "parent"), -1);
      depth[i] = parent >= 0 && parent < i ? depth[parent] + 1 : 0;
      const char *kind = ctui_json_str(ctui_json_get(entry, "kind"), "midi");

      ok = add(item, total, &cap,
               ctui_json_str(ctui_json_get(entry, "name"), ""),
               !strcmp(kind, "group")    ? DAW_OUTLINE_GROUP
               : !strcmp(kind, "return") ? DAW_OUTLINE_RETURN
                                         : DAW_OUTLINE_TRACK,
               depth[i], i);
    }

    free(depth);
    ok = ok && add(item, total, &cap, "Master", DAW_OUTLINE_MASTER, 0, -1);
  }

  else {
    int track;
    size_t path[64];
    const int depth = parse_at(at, &track, path, 64);
    const CTUI_JSON *entry = depth < 0   ? NULL
                             : track < 0 ? ctui_json_get(root, "master")
                             : track < count
                                 ? ctui_json_get(&tracks->items[track], "chain")
                                 : NULL;

    /* down the path: device, chain, device, ... */
    for (int i = 0; entry && i < depth; i++) {
      const CTUI_JSON *array =
          ctui_json_get(entry, i % 2 ? "chains" : "devices");
      entry = array && array->type == CTUI_JSON_ARRAY &&
                      path[i] < (size_t)array->count
                  ? &array->items[path[i]]
                  : NULL;
    }

    if (!entry) {
      snprintf(err, errlen, "nothing at %s in %s", at, dir);
      ok = found = 0;
    }

    else if (depth % 2) {
      /* a rack: its chains */
      const CTUI_JSON *chains = ctui_json_get(entry, "chains");
      for (int i = 0;
           ok && chains && chains->type == CTUI_JSON_ARRAY && i < chains->count;
           i++) {
        const char *name =
            ctui_json_str(ctui_json_get(&chains->items[i], "name"), "");
        char shown[64];

        snprintf(shown, sizeof shown, "Chain %d", i + 1);
        ok = add(item, total, &cap, name[0] ? name : shown, DAW_OUTLINE_CHAIN,
                 0, i);
      }
    }

    else {
      /* a chain: its devices */
      const CTUI_JSON *devices = ctui_json_get(entry, "devices");
      for (int i = 0; ok && devices && devices->type == CTUI_JSON_ARRAY &&
                      i < devices->count;
           i++) {
        ok = add(item, total, &cap, daw_project_device_name(&devices->items[i]),
                 is_rack(&devices->items[i]) ? DAW_OUTLINE_RACK
                                             : DAW_OUTLINE_DEVICE,
                 0, i);
      }
    }
  }

  if (!ok && found) {
    snprintf(err, errlen, "out of memory");
  }

  ctui_json_free(root);
  if (!ok) {
    daw_project_outline_free(*item, *total);
    *item = NULL;
    *total = 0;
  }

  return ok;
}

void daw_project_outline_free(DAW_OUTLINE_ITEM *items, size_t count) {
  for (size_t i = 0; i < count; i++) {
    free(items[i].name);
  }

  free(items);
}
