#include "sysex.h"

#include "os/os.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

int daw_ui_dump_add(DAW_UI_DUMP *d, const uint8_t *b, size_t n) {
  if (d->n + n > d->cap) {
    const size_t cap = (d->n + n) * 2 > 4096 ? (d->n + n) * 2 : 4096;
    uint8_t *a = realloc(d->bytes, cap);
    if (!a) {
      return 0;
    }
    d->bytes = a;
    d->cap = cap;
  }
  memcpy(d->bytes + d->n, b, n);
  d->n += n;
  d->msgs++;
  return 1;
}

void daw_ui_dump_clear(DAW_UI_DUMP *d) {
  free(d->bytes);
  memset(d, 0, sizeof *d);
}

int daw_ui_sysex_dir(char *out, size_t cap) {
  const char *env = getenv("CTUI_DAW_SYSEX"), *home = daw_os_home();
  int n;
  if (env && daw_os_is_absolute(env)) {
    n = snprintf(out, cap, "%s", env);
  } else if (home && home[0]) {
    n = snprintf(out, cap, "%s/Documents/ctui-daw/SysEx", home);
  } else {
    return 0;
  }
  return n > 0 && (size_t)n < cap;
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
  const int n = snprintf(buf, cap, "%s/%s%s", dir, clean, has ? "" : ".syx");
  return n > 0 && (size_t)n < cap;
}

int daw_ui_sysex_files(const char *dir, char (*names)[DAW_UI_SYSEX_NAME],
                       int max) {
  DAW_OS_DIR *d = daw_os_opendir(dir);
  int n = 0;
  for (const DAW_OS_DIRENT *e; d && max > 0 && (e = daw_os_readdir(d));) {
    const size_t len = strlen(e->d_name);
    if (e->d_name[0] == '.' || len <= 4 || len >= DAW_UI_SYSEX_NAME ||
        strcasecmp(e->d_name + len - 4, ".syx")) {
      continue;
    }
    /* the first max by name, kept in order */
    int k = n < max ? n : max - 1;
    if (n == max && strcasecmp(e->d_name, names[k]) >= 0) {
      continue;
    }
    for (; k > 0 && strcasecmp(e->d_name, names[k - 1]) < 0; k--) {
      memcpy(names[k], names[k - 1], DAW_UI_SYSEX_NAME);
    }
    memcpy(names[k], e->d_name, len + 1);
    n += n < max;
  }
  if (d) {
    daw_os_closedir(d);
  }
  return n;
}
