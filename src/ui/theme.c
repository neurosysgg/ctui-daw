#define _POSIX_C_SOURCE 200809L

#include "theme.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "import/files.h"
#include "os/os.h"
#include "json/json.h"

/* the built-ins: "default" has no look of its own (config.json's, the
 * desktop shell's, else nt-dark), the others name one; dusk and ember
 * move the palette too */
static const struct {
  const char *name, *text;
} BUILTIN[] = {
    {DAW_THEME_DEFAULT, "{}"},
    {"classic", "{\"look\": \"win95\"}"},
    {"flat", "{\"look\": \"flat\"}"},
    {"dusk",
     "{\"look\": {\"base\": \"nt-dark\", \"colors\": {\"accent\": "
     "\"#8a6ad8\"}},"
     " \"palette\": {\"bg\": \"#100c16\", \"grid\": \"#241e2e\","
     " \"mid\": \"#443a52\", \"line\": \"#d4cce0\", \"panel\": \"#1a1620\","
     " \"dark\": \"#120e18\", \"grey\": \"#746c80\", \"off\": \"#625c74\","
     " \"cold\": \"#8a6ad8\", \"deep\": \"#5a4890\","
     " \"frozen\": \"#c0b8f0\"}}"},
    {"ember",
     "{\"look\": {\"base\": \"nt-dark\", \"colors\": {\"accent\": "
     "\"#e09030\"}},"
     " \"palette\": {\"bg\": \"#120e0c\", \"grid\": \"#2a221e\","
     " \"mid\": \"#4c403a\", \"line\": \"#e0d4c8\", \"panel\": \"#1c1816\","
     " \"cold\": \"#e09030\", \"deep\": \"#a05a28\", \"hot\": \"#4090d0\","
     " \"amber\": \"#f0c060\", \"orange\": \"#f0a050\","
     " \"frozen\": \"#f0d8a8\"}}"},
};
#define N_BUILTIN ((int)(sizeof BUILTIN / sizeof *BUILTIN))

int daw_theme_dir(char *out, size_t cap) {
  char data[3900];
  if (!daw_os_folder(DAW_OS_DATA, data, sizeof data)) {
    return 0;
  }
  snprintf(out, cap, "%s/ctui-daw/themes", data);
  return 1;
}

static int by_name(const void *a, const void *b) {
  return strcmp(((const DAW_THEME_ENTRY *)a)->name,
                ((const DAW_THEME_ENTRY *)b)->name);
}

int daw_theme_list(DAW_THEME_ENTRY *out, int cap) {
  int n = 0;
  for (int i = 0; i < N_BUILTIN && n < cap; i++, n++) {
    snprintf(out[n].name, sizeof out[n].name, "%s", BUILTIN[i].name);
    out[n].path[0] = '\0';
  }
  char dir[4096];
  DAW_OS_DIR *d = daw_theme_dir(dir, sizeof dir) ? daw_os_opendir(dir) : NULL;
  const int first = n;
  const DAW_OS_DIRENT *de;
  while (d && (de = daw_os_readdir(d)) != NULL) {
    const size_t len = strlen(de->d_name);
    if (len <= 5 || len - 5 >= sizeof out[0].name ||
        strcmp(de->d_name + len - 5, ".json") || de->d_name[0] == '.') {
      continue;
    }
    char name[64];
    snprintf(name, sizeof name, "%.*s", (int)(len - 5), de->d_name);
    int at = -1;
    for (int i = 0; i < n; i++) {
      if (!strcmp(out[i].name, name)) {
        at = i; /* over the built-in */
      }
    }
    if (at < 0 && n >= cap) {
      continue;
    }
    if (at < 0) {
      at = n++;
    }
    snprintf(out[at].name, sizeof out[at].name, "%s", name);
    snprintf(out[at].path, sizeof out[at].path, "%.4000s/%s", dir, de->d_name);
  }
  if (d) {
    daw_os_closedir(d);
  }
  qsort(out + first, (size_t)(n - first), sizeof *out, by_name);
  return n;
}

/* a copy of v, written and read back (NULL for NULL) */
static CTUI_JSON *copy(const CTUI_JSON *v) {
  if (!v) {
    return NULL;
  }
  CTUI_BUF b = {0};
  ctui_json_write(&b, v);
  char err[64];
  CTUI_JSON *out = b.s ? ctui_json_parse(b.s, err, sizeof err) : NULL;
  free(b.s);
  return out;
}

static int role_of(const char *name) {
  for (int k = 0; k < DAW_PAL_ROLES; k++) {
    if (!strcmp(daw_ui_palette_names[k], name)) {
      return k;
    }
  }
  return -1;
}

static int palette_from(const CTUI_JSON *v, DAW_UI_PALETTE *pal, char *err,
                        size_t cap) {
  if (!v) {
    return 1;
  }
  if (v->type != CTUI_JSON_OBJECT) {
    snprintf(err, cap, "\"palette\" isn't an object");
    return 0;
  }
  for (int i = 0; i < v->count; i++) {
    const char *key = v->keys[i];
    const CTUI_JSON *item = &v->items[i];
    if (!strcmp(key, "tracks")) {
      if (item->type != CTUI_JSON_ARRAY || item->count > DAW_PAL_TRACKS) {
        snprintf(err, cap, "\"tracks\": a list of up to %d colours",
                 DAW_PAL_TRACKS);
        return 0;
      }
      for (int t = 0; t < item->count; t++) {
        if (!daw_ui_pal_hex(ctui_json_str(&item->items[t], ""),
                            pal->track[t])) {
          snprintf(err, cap, "\"tracks\" item %d isn't \"#rrggbb\"", t + 1);
          return 0;
        }
      }
      continue;
    }
    const int k = role_of(key);
    if (k < 0) {
      snprintf(err, cap, "no colour \"%.60s\" in the palette", key);
      return 0;
    }
    if (!daw_ui_pal_hex(ctui_json_str(item, ""), pal->role[k])) {
      snprintf(err, cap, "\"%s\" isn't \"#rrggbb\"", key);
      return 0;
    }
  }
  return 1;
}

int daw_theme_parse(const char *text, DAW_UI_PALETTE *pal, CTUI_JSON **look,
                    char *err, size_t cap) {
  char why[256];
  CTUI_JSON *v = ctui_json_parse(text, why, sizeof why);
  if (!v || v->type != CTUI_JSON_OBJECT) {
    snprintf(err, cap, "%s", v ? "not a JSON object" : why);
    ctui_json_free(v);
    return 0;
  }
  DAW_UI_PALETTE p = daw_ui_palette_default;
  const int ok = palette_from(ctui_json_get(v, "palette"), &p, err, cap);
  if (ok) {
    *pal = p;
    *look = copy(ctui_json_get(v, "look"));
  }
  ctui_json_free(v);
  return ok;
}

int daw_theme_load(const char *name, DAW_UI_PALETTE *pal, CTUI_JSON **look,
                   char *err, size_t cap) {
  DAW_THEME_ENTRY list[DAW_THEMES];
  const int n = daw_theme_list(list, DAW_THEMES);
  for (int i = 0; i < n; i++) {
    if (strcmp(list[i].name, name)) {
      continue;
    }
    if (!list[i].path[0]) {
      for (int b = 0; b < N_BUILTIN; b++) {
        if (!strcmp(BUILTIN[b].name, name)) {
          return daw_theme_parse(BUILTIN[b].text, pal, look, err, cap);
        }
      }
    }
    char why[512];
    char *text = daw_file_text(list[i].path, 1 << 20, "theme", why, sizeof why);
    if (!text) {
      snprintf(err, cap, "%s", why);
      return 0;
    }
    char perr[300];
    const int ok = daw_theme_parse(text, pal, look, perr, sizeof perr);
    free(text);
    if (!ok) {
      snprintf(err, cap, "%.200s: %s", list[i].path, perr);
    }
    return ok;
  }
  snprintf(err, cap, "no theme \"%.60s\"", name);
  return 0;
}
