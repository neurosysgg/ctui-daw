#include "sysex.h"

#include "os/os.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

int daw_ui_dump_add(DAW_UI_DUMP *dump, const uint8_t *bytes, size_t len) {
  if (dump->n + len > dump->cap) {
    const size_t cap = (dump->n + len) * 2 > 4096 ? (dump->n + len) * 2 : 4096;
    uint8_t *a = realloc(dump->bytes, cap);

    if (!a) {
      return 0;
    }

    dump->bytes = a;
    dump->cap = cap;
  }

  memcpy(dump->bytes + dump->n, bytes, len);
  dump->n += len;
  dump->msgs++;

  return 1;
}

void daw_ui_dump_clear(DAW_UI_DUMP *dump) {
  free(dump->bytes);
  memset(dump, 0, sizeof *dump);
}

int daw_ui_sysex_dir(char *out, size_t cap) {
  const char *env = getenv("CTUI_DAW_SYSEX");
  const char *home = daw_os_home();
  int count;

  if (env && daw_os_is_absolute(env)) {
    count = snprintf(out, cap, "%s", env);
  }

  else if (home && home[0]) {
    count = snprintf(out, cap, "%s/Documents/ctui-daw/SysEx", home);
  }

  else {
    return 0;
  }

  return count > 0 && (size_t)count < cap;
}

int daw_ui_sysex_path(const char *dir, const char *name, char *buf,
                      size_t cap) {
  char clean[256];
  snprintf(clean, sizeof clean, "%s", name && name[0] ? name : "Dump");

  for (char *c = clean; *c; c++) {
    *c = *c == '/' ? '-' : *c;
  }

  const size_t len = strlen(clean);
  const int has = len > 4 && !strcasecmp(clean + len - 4, ".syx");
  const int written =
      snprintf(buf, cap, "%s/%s%s", dir, clean, has ? "" : ".syx");

  return written > 0 && (size_t)written < cap;
}

int daw_ui_sysex_files(const char *dir, char (*names)[DAW_UI_SYSEX_NAME],
                       int max) {
  DAW_OS_DIR *folder = daw_os_opendir(dir);
  int count = 0;

  for (const DAW_OS_DIRENT *entry;
       folder && max > 0 && (entry = daw_os_readdir(folder));) {
    const size_t len = strlen(entry->d_name);
    if (entry->d_name[0] == '.' || len <= 4 || len >= DAW_UI_SYSEX_NAME ||
        strcasecmp(entry->d_name + len - 4, ".syx")) {
      continue;
    }

    /* the first max by name, kept in order */
    int idx = count < max ? count : max - 1;
    if (count == max && strcasecmp(entry->d_name, names[idx]) >= 0) {
      continue;
    }

    for (; idx > 0 && strcasecmp(entry->d_name, names[idx - 1]) < 0; idx--) {
      memcpy(names[idx], names[idx - 1], DAW_UI_SYSEX_NAME);
    }

    memcpy(names[idx], entry->d_name, len + 1);
    count += count < max;
  }

  if (folder) {
    daw_os_closedir(folder);
  }

  return count;
}
