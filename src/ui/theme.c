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
  int count = 0;
  for (int i = 0; i < N_BUILTIN && count < cap; i++, count++) {
    snprintf(out[count].name, sizeof out[count].name, "%s", BUILTIN[i].name);
    out[count].path[0] = '\0';
  }

  char dir[4096];
  DAW_OS_DIR *folder =
      daw_theme_dir(dir, sizeof dir) ? daw_os_opendir(dir) : NULL;
  const int first = count;
  const DAW_OS_DIRENT *entry;

  while (folder && (entry = daw_os_readdir(folder)) != NULL) {
    const size_t len = strlen(entry->d_name);
    if (len <= 5 || len - 5 >= sizeof out[0].name ||
        strcmp(entry->d_name + len - 5, ".json") || entry->d_name[0] == '.') {
      continue;
    }

    char name[64];
    snprintf(name, sizeof name, "%.*s", (int)(len - 5), entry->d_name);
    int at = -1;

    for (int i = 0; i < count; i++) {
      if (!strcmp(out[i].name, name)) {
        at = i; /* over the built-in */
      }
    }

    if (at < 0 && count >= cap) {
      continue;
    }

    if (at < 0) {
      at = count++;
    }

    snprintf(out[at].name, sizeof out[at].name, "%s", name);
    snprintf(out[at].path, sizeof out[at].path, "%.4000s/%s", dir,
             entry->d_name);
  }

  if (folder) {
    daw_os_closedir(folder);
  }

  qsort(out + first, (size_t)(count - first), sizeof *out, by_name);
  return count;
}

/* a copy of `value`, written and read back (NULL for NULL) */
static CTUI_JSON *copy(const CTUI_JSON *value) {
  if (!value) {
    return NULL;
  }

  CTUI_BUF buf = {0};
  ctui_json_write(&buf, value);
  char err[64];
  CTUI_JSON *out = buf.s ? ctui_json_parse(buf.s, err, sizeof err) : NULL;

  free(buf.s);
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

static int palette_from(const CTUI_JSON *value, DAW_UI_PALETTE *palette,
                        char *err, size_t cap) {
  if (!value) {
    return 1;
  }

  if (value->type != CTUI_JSON_OBJECT) {
    snprintf(err, cap, "\"palette\" isn't an object");
    return 0;
  }

  for (int i = 0; i < value->count; i++) {
    const char *key = value->keys[i];
    const CTUI_JSON *item = &value->items[i];

    if (!strcmp(key, "tracks")) {
      if (item->type != CTUI_JSON_ARRAY || item->count > DAW_PAL_TRACKS) {
        snprintf(err, cap, "\"tracks\": a list of up to %d colours",
                 DAW_PAL_TRACKS);
        return 0;
      }

      for (int track_index = 0; track_index < item->count; track_index++) {
        if (!daw_ui_pal_hex(ctui_json_str(&item->items[track_index], ""),
                            palette->track[track_index])) {
          snprintf(err, cap, "\"tracks\" item %d isn't \"#rrggbb\"",
                   track_index + 1);
          return 0;
        }
      }

      continue;
    }

    const int idx = role_of(key);
    if (idx < 0) {
      snprintf(err, cap, "no colour \"%.60s\" in the palette", key);
      return 0;
    }

    if (!daw_ui_pal_hex(ctui_json_str(item, ""), palette->role[idx])) {
      snprintf(err, cap, "\"%s\" isn't \"#rrggbb\"", key);
      return 0;
    }
  }

  return 1;
}

int daw_theme_parse(const char *text, DAW_UI_PALETTE *palette, CTUI_JSON **look,
                    char *err, size_t cap) {
  char why[256];
  CTUI_JSON *value = ctui_json_parse(text, why, sizeof why);

  if (!value || value->type != CTUI_JSON_OBJECT) {
    snprintf(err, cap, "%s", value ? "not a JSON object" : why);
    ctui_json_free(value);
    return 0;
  }

  DAW_UI_PALETTE other_palette = daw_ui_palette_default;
  const int ok =
      palette_from(ctui_json_get(value, "palette"), &other_palette, err, cap);

  if (ok) {
    *palette = other_palette;
    *look = copy(ctui_json_get(value, "look"));
  }

  ctui_json_free(value);
  return ok;
}

int daw_theme_load(const char *name, DAW_UI_PALETTE *palette, CTUI_JSON **look,
                   char *err, size_t cap) {
  DAW_THEME_ENTRY list[DAW_THEMES];
  const int count = daw_theme_list(list, DAW_THEMES);

  for (int i = 0; i < count; i++) {
    if (strcmp(list[i].name, name)) {
      continue;
    }

    if (!list[i].path[0]) {
      for (int b = 0; b < N_BUILTIN; b++) {
        if (!strcmp(BUILTIN[b].name, name)) {
          return daw_theme_parse(BUILTIN[b].text, palette, look, err, cap);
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
    const int ok = daw_theme_parse(text, palette, look, perr, sizeof perr);

    free(text);
    if (!ok) {
      snprintf(err, cap, "%.200s: %s", list[i].path, perr);
    }

    return ok;
  }

  snprintf(err, cap, "no theme \"%.60s\"", name);
  return 0;
}
