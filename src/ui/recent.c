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

int daw_recent_parse(DAW_RECENT *r, const char *text) {
  memset(r, 0, sizeof *r);
  char why[256];
  CTUI_JSON *v = ctui_json_parse(text, why, sizeof why);
  if (!v) {
    return 0;
  }
  const CTUI_JSON *list = ctui_json_get(v, "recent");
  for (int i = 0; list && list->type == CTUI_JSON_ARRAY && i < list->count &&
                  r->n < DAW_RECENT_MAX;
       i++) {
    const CTUI_JSON *item = &list->items[i];
    const char *path = ctui_json_str(ctui_json_get(item, "path"), "");
    if (!path[0]) {
      continue;
    }
    DAW_RECENT_ENTRY *e = &r->e[r->n++];
    snprintf(e->path, sizeof e->path, "%s", path);
    const char *slash = strrchr(path, '/');
    snprintf(
        e->name, sizeof e->name, "%s",
        ctui_json_str(ctui_json_get(item, "name"), slash ? slash + 1 : path));
    e->when = ctui_json_llong(ctui_json_get(item, "when"), 0);
  }
  ctui_json_free(v);
  return 1;
}

char *daw_recent_text(const DAW_RECENT *r) {
  CTUI_BUF b = {0};
  ctui_buf_add(&b, "{\"recent\": [", 12);
  for (int i = 0; i < r->n; i++) {
    ctui_buf_add(&b, i ? ",\n  {\"path\": " : "\n  {\"path\": ", i ? 13 : 12);
    ctui_json_quote(&b, r->e[i].path);
    ctui_buf_add(&b, ", \"name\": ", 10);
    ctui_json_quote(&b, r->e[i].name);
    ctui_buf_printf(&b, ", \"when\": %lld}", (long long)r->e[i].when);
  }
  ctui_buf_add(&b, r->n ? "\n]}\n" : "]}\n", r->n ? 4 : 3);
  return b.s;
}

void daw_recent_load(DAW_RECENT *r, const char *path) {
  char why[256];
  char *text =
      daw_file_text(path, 1 << 20, "the recent projects", why, sizeof why);
  if (!text || !daw_recent_parse(r, text)) {
    memset(r, 0, sizeof *r);
  }
  free(text);
}

int daw_recent_save(const DAW_RECENT *r, const char *path, char *err,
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
  char *text = daw_recent_text(r);
  if (!text) {
    snprintf(err, cap, "out of memory");
    return 0;
  }
  const int ok = daw_file_put(path, text, err, cap);
  free(text);
  return ok;
}

void daw_recent_add(DAW_RECENT *r, const char *path, const char *name,
                    int64_t when) {
  for (int i = 0; i < r->n; i++) {
    if (!strcmp(r->e[i].path, path)) {
      daw_recent_drop(r, i--);
    }
  }
  const int keep = r->n < DAW_RECENT_MAX ? r->n : DAW_RECENT_MAX - 1;
  memmove(&r->e[1], &r->e[0], (size_t)keep * sizeof r->e[0]);
  r->n = keep + 1;
  DAW_RECENT_ENTRY *e = &r->e[0];
  memset(e, 0, sizeof *e);
  snprintf(e->path, sizeof e->path, "%s", path);
  snprintf(e->name, sizeof e->name, "%s", name);
  e->when = when;
}

void daw_recent_drop(DAW_RECENT *r, int i) {
  if (i < 0 || i >= r->n) {
    return;
  }
  memmove(&r->e[i], &r->e[i + 1], (size_t)(r->n - i - 1) * sizeof r->e[0]);
  r->n--;
}

void daw_recent_check(DAW_RECENT *r) {
  for (int i = 0; i < r->n; i++) {
    char dir[4096];
    r->e[i].missing = !daw_project_is(r->e[i].path, dir, sizeof dir);
  }
}

int daw_recent_note(const char *path, const char *name, int64_t when, char *err,
                    size_t cap) {
  char file[4096];
  if (!daw_recent_file(file, sizeof file)) {
    snprintf(err, cap, "no home folder");
    return 0;
  }
  DAW_RECENT r;
  daw_recent_load(&r, file);
  daw_recent_add(&r, path, name, when);
  return daw_recent_save(&r, file, err, cap);
}
