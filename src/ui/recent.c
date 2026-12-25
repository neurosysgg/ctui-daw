#include "recent.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "import/files.h"
#include "import/project.h"
#include "os/os.h"
#include "json/json.h"

int daw_recent_file(char *out, size_t cap) {
  char state[4096];
  if (!daw_os_folder(DAW_OS_STATE, state, sizeof state)) {
    return 0;
  }

  return snprintf(out, cap, "%s/ctui-daw/recent.json", state) < (int)cap;
}

int daw_recent_parse(DAW_RECENT *recent, const char *text) {
  memset(recent, 0, sizeof *recent);
  char why[256];
  CTUI_JSON *value = ctui_json_parse(text, why, sizeof why);

  if (!value) {
    return 0;
  }

  const CTUI_JSON *list = ctui_json_get(value, "recent");
  for (int i = 0; list && list->type == CTUI_JSON_ARRAY && i < list->count &&
                  recent->n < DAW_RECENT_MAX;
       i++) {
    const CTUI_JSON *item = &list->items[i];
    const char *path = ctui_json_str(ctui_json_get(item, "path"), "");

    if (!path[0]) {
      continue;
    }

    DAW_RECENT_ENTRY *entry = &recent->e[recent->n++];
    snprintf(entry->path, sizeof entry->path, "%s", path);
    const char *slash = strrchr(path, '/');

    snprintf(
        entry->name, sizeof entry->name, "%s",
        ctui_json_str(ctui_json_get(item, "name"), slash ? slash + 1 : path));
    entry->when = ctui_json_llong(ctui_json_get(item, "when"), 0);
  }

  ctui_json_free(value);
  return 1;
}

char *daw_recent_text(const DAW_RECENT *recent) {
  CTUI_BUF buf = {0};
  ctui_buf_add(&buf, "{\"recent\": [", 12);

  for (int i = 0; i < recent->n; i++) {
    ctui_buf_add(&buf, i ? ",\n  {\"path\": " : "\n  {\"path\": ", i ? 13 : 12);
    ctui_json_quote(&buf, recent->e[i].path);
    ctui_buf_add(&buf, ", \"name\": ", 10);
    ctui_json_quote(&buf, recent->e[i].name);
    ctui_buf_printf(&buf, ", \"when\": %lld}", (long long)recent->e[i].when);
  }

  ctui_buf_add(&buf, recent->n ? "\n]}\n" : "]}\n", recent->n ? 4 : 3);
  return buf.s;
}

void daw_recent_load(DAW_RECENT *recent, const char *path) {
  char why[256];
  char *text =
      daw_file_text(path, 1 << 20, "the recent projects", why, sizeof why);

  if (!text || !daw_recent_parse(recent, text)) {
    memset(recent, 0, sizeof *recent);
  }

  free(text);
}

int daw_recent_save(const DAW_RECENT *recent, const char *path, char *err,
                    size_t cap) {
  char dir[4096];
  snprintf(dir, sizeof dir, "%s", path);
  char *slash = strrchr(dir, '/');

  if (slash) {
    *slash = '\0';
    if (!daw_file_mkdirs(dir)) {
      snprintf(err, cap, "can't make %s", dir);
      return 0;
    }
  }

  char *text = daw_recent_text(recent);
  if (!text) {
    snprintf(err, cap, "out of memory");
    return 0;
  }

  const int ok = daw_file_put(path, text, err, cap);
  free(text);
  return ok;
}

void daw_recent_add(DAW_RECENT *recent, const char *path, const char *name,
                    int64_t when) {
  for (int i = 0; i < recent->n; i++) {
    if (!strcmp(recent->e[i].path, path)) {
      daw_recent_drop(recent, i--);
    }
  }

  const int keep = recent->n < DAW_RECENT_MAX ? recent->n : DAW_RECENT_MAX - 1;
  memmove(&recent->e[1], &recent->e[0], (size_t)keep * sizeof recent->e[0]);
  recent->n = keep + 1;
  DAW_RECENT_ENTRY *entry = &recent->e[0];

  memset(entry, 0, sizeof *entry);
  snprintf(entry->path, sizeof entry->path, "%s", path);
  snprintf(entry->name, sizeof entry->name, "%s", name);
  entry->when = when;
}

void daw_recent_drop(DAW_RECENT *recent, int i) {
  if (i < 0 || i >= recent->n) {
    return;
  }

  memmove(&recent->e[i], &recent->e[i + 1],
          (size_t)(recent->n - i - 1) * sizeof recent->e[0]);
  recent->n--;
}

void daw_recent_check(DAW_RECENT *recent) {
  for (int i = 0; i < recent->n; i++) {
    char dir[4096];
    recent->e[i].missing = !daw_project_is(recent->e[i].path, dir, sizeof dir);
  }
}

int daw_recent_note(const char *path, const char *name, int64_t when, char *err,
                    size_t cap) {
  char file[4096];
  if (!daw_recent_file(file, sizeof file)) {
    snprintf(err, cap, "no home folder");
    return 0;
  }

  DAW_RECENT recent;
  daw_recent_load(&recent, file);
  daw_recent_add(&recent, path, name, when);

  return daw_recent_save(&recent, file, err, cap);
}
