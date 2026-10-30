#define _POSIX_C_SOURCE 200809L

#include "preset.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "devjson.h"
#include "files.h"

#define FORMAT "preset"
#define VERSION 1

char *daw_preset_text(const DAW_DEVICE *d) {
  CTUI_BUF b = {0};
  ctui_buf_printf(&b,
                  "{\n  \"ctui-daw\": \"%s\",\n  \"version\": %d,\n"
                  "  \"device\": ",
                  FORMAT, VERSION);
  DAW_DEVJSON j = {0};
  daw_devjson_device(&j, &b, d, 1);
  ctui_buf_printf(&b, "\n}\n");
  return b.s;
}

static CTUI_JSON *parse(const char *text, char *err, size_t errlen) {
  char why[128];
  CTUI_JSON *root = ctui_json_parse(text, why, sizeof why);
  if (!root) {
    snprintf(err, errlen, "not a preset: %s", why);
    return NULL;
  }
  if (strcmp(ctui_json_str(ctui_json_get(root, "ctui-daw"), ""), FORMAT) ||
      !ctui_json_get(root, "device")) {
    snprintf(err, errlen, "not a ctui-daw preset");
    ctui_json_free(root);
    return NULL;
  }
  if (ctui_json_int(ctui_json_get(root, "version"), 0) > VERSION) {
    snprintf(err, errlen, "a preset from a newer ctui-daw (version %d)",
             ctui_json_int(ctui_json_get(root, "version"), 0));
    ctui_json_free(root);
    return NULL;
  }
  return root;
}

DAW_DEVICE *daw_preset_build(DAW_PROJECT *p, DAW_CHAIN *c, size_t at,
                             const char *text, uint64_t head, char *err,
                             size_t errlen) {
  CTUI_JSON *root = parse(text, err, errlen);
  if (!root) {
    return NULL;
  }
  at = at > c->n_devices ? c->n_devices : at;
  DAW_DEVJSON r = {.p = p, .head = head, .err = err, .errlen = errlen};
  const size_t before = c->n_devices;
  DAW_DEVICE *d =
      daw_devjson_build(&r, c, at, ctui_json_get(root, "device"), 0);
  ctui_json_free(root);
  if (!d && c->n_devices > before) {
    daw_chain_remove(c, at); /* what was built of it */
    daw_project_prune(p);
  }
  return d;
}

int daw_preset_type(const char *text, char *type, size_t cap) {
  char err[160];
  CTUI_JSON *root = parse(text, err, sizeof err);
  if (!root) {
    return 0;
  }
  snprintf(
      type, cap, "%s",
      ctui_json_str(ctui_json_get(ctui_json_get(root, "device"), "type"), ""));
  ctui_json_free(root);
  return type[0] != '\0';
}

/* --- files ------------------------------------------------------------- */

int daw_preset_dir(char *out, size_t cap) {
  const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
  int n;
  if (xdg && xdg[0] == '/') {
    n = snprintf(out, cap, "%s/ctui-daw/presets", xdg);
  } else if (home && home[0]) {
    n = snprintf(out, cap, "%s/.local/share/ctui-daw/presets", home);
  } else {
    return 0;
  }
  return n > 0 && (size_t)n < cap;
}

int daw_preset_factory_dir(char *out, size_t cap) {
  const char *env = getenv("CTUI_DAW_FACTORY");
  if (env && env[0]) {
    const int n = snprintf(out, cap, "%s", env);
    return n > 0 && (size_t)n < cap;
  }
  char exe[4096];
  const ssize_t len = readlink("/proc/self/exe", exe, sizeof exe - 1);
  if (len <= 0) {
    return 0;
  }
  exe[len] = '\0';
  char *slash = strrchr(exe, '/');
  if (!slash) {
    return 0;
  }
  *slash = '\0';
  const int n = snprintf(out, cap, "%s/presets", exe);
  struct stat st;
  return n > 0 && (size_t)n < cap && stat(out, &st) == 0 && S_ISDIR(st.st_mode);
}

int daw_preset_path(const char *dir, const char *sub, const char *name,
                    char *path, size_t cap, char *err, size_t errlen) {
  /* a name is one file's: no folders, not hidden */
  char safe[128];
  size_t n = 0;
  for (const char *s = name; *s && n + 1 < sizeof safe; s++) {
    safe[n++] = *s == '/' ? '-' : *s;
  }
  safe[n] = '\0';
  while (safe[0] == '.') {
    memmove(safe, safe + 1, strlen(safe));
  }
  if (!safe[0]) {
    snprintf(err, errlen, "a preset needs a name");
    return 0;
  }
  char folder[4096];
  snprintf(folder, sizeof folder, "%s/%s", dir, sub);
  int w = snprintf(path, cap, "%s/%s.json", folder, safe);
  if (w < 0 || (size_t)w >= cap) {
    snprintf(err, errlen, "the path is too long");
    return 0;
  }
  if (!daw_file_mkdirs(folder)) {
    snprintf(err, errlen, "%s: %s", folder, strerror(errno));
    return 0;
  }
  return 1;
}

int daw_preset_save(const DAW_DEVICE *d, const char *dir, const char *name,
                    char *path, size_t cap, char *err, size_t errlen) {
  if (!daw_preset_path(dir, d->type->id, name, path, cap, err, errlen)) {
    return 0;
  }
  char *text = daw_preset_text(d);
  if (!text) {
    snprintf(err, errlen, "out of memory");
    return 0;
  }
  int ok = daw_file_put(path, text, err, errlen);
  free(text);
  return ok;
}

char *daw_preset_read(const char *path, char *err, size_t errlen) {
  return daw_file_text(path, 1u << 24, "a preset", err, errlen);
}
