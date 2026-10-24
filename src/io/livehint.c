#define _GNU_SOURCE /* realpath */
#include "livehint.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "json/json.h"

/* the hint's file for project, its real path in real; 0 without one */
static int hint_path(const char *project, char *out, size_t cap, char *real,
                     size_t real_cap) {
  char *r = project && *project ? realpath(project, NULL) : NULL;
  if (!r || strlen(r) >= real_cap) {
    free(r);
    return 0;
  }
  snprintf(real, real_cap, "%s", r);
  free(r);
  uint64_t h = 0xcbf29ce484222325ull; /* FNV-1a */
  for (const char *c = real; *c; c++) {
    h = (h ^ (uint8_t)*c) * 0x100000001b3ull;
  }
  const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
  int n = -1;
  if (xdg && *xdg == '/') {
    n = snprintf(out, cap, "%s/ctui-daw/live/%016llx.json", xdg,
                 (unsigned long long)h);
  } else if (home && *home) {
    n = snprintf(out, cap, "%s/.cache/ctui-daw/live/%016llx.json", home,
                 (unsigned long long)h);
  }
  return n > 0 && (size_t)n < cap;
}

unsigned daw_live_hint(const char *project, unsigned quantum, unsigned most) {
  char path[4096], real[4096], text[8192];
  if (!hint_path(project, path, sizeof path, real, sizeof real)) {
    return 0;
  }
  FILE *f = fopen(path, "rb");
  if (!f) {
    return 0;
  }
  const size_t n = fread(text, 1, sizeof text - 1, f);
  fclose(f);
  text[n] = '\0';
  char err[128];
  CTUI_JSON *root = ctui_json_parse(text, err, sizeof err);
  const int64_t threads =
      strcmp(ctui_json_str(ctui_json_get(root, "project"), ""), real) == 0 &&
              ctui_json_int(ctui_json_get(root, "quantum"), 0) ==
                  (int64_t)quantum
          ? ctui_json_int(ctui_json_get(root, "threads"), 0)
          : 0;
  ctui_json_free(root);
  return threads >= 1 && threads <= (int64_t)most ? (unsigned)threads : 0;
}

void daw_live_hint_save(const char *project, unsigned quantum,
                        unsigned threads) {
  char path[4096], real[4096], tmp[4200];
  if (!hint_path(project, path, sizeof path, real, sizeof real)) {
    return;
  }
  /* the folders up to it */
  for (char *s = path + 1; *s; s++) {
    if (*s == '/') {
      *s = '\0';
      mkdir(path, 0755);
      *s = '/';
    }
  }
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen(tmp, "wb");
  if (!f) {
    return;
  }
  CTUI_BUF b = {0};
  ctui_buf_printf(&b, "{\"project\": ");
  ctui_json_quote(&b, real);
  ctui_buf_printf(&b, ", \"quantum\": %u, \"threads\": %u}\n", quantum,
                  threads);
  int ok = b.s && fwrite(b.s, 1, b.len, f) == b.len;
  ok = fclose(f) == 0 && ok;
  free(b.s);
  if (!ok || rename(tmp, path) != 0) {
    unlink(tmp);
  }
}
