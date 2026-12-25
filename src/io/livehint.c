#include "livehint.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "engine/hash.h"
#include "os/os.h"
#include "json/json.h"

/* the hint's file for project, its real path in real; 0 without one */
static int hint_path(const char *project, char *out, size_t cap, char *real,
                     size_t real_cap) {
  char *rest = project && *project ? daw_os_realpath(project) : NULL;
  if (!rest || strlen(rest) >= real_cap) {
    free(rest);
    return 0;
  }

  snprintf(real, real_cap, "%s", rest);
  free(rest);
  const uint64_t hash = daw_fnv_str(DAW_FNV_BASIS, real);
  char cache[4096];

  if (!daw_os_folder(DAW_OS_CACHE, cache, sizeof cache)) {
    return 0;
  }

  const int written = snprintf(out, cap, "%s/ctui-daw/live/%016llx.json", cache,
                               (unsigned long long)hash);
  return written > 0 && (size_t)written < cap;
}

unsigned daw_live_hint(const char *project, unsigned quantum, unsigned most) {
  char path[4096];
  char real[4096];
  char text[8192];

  if (!hint_path(project, path, sizeof path, real, sizeof real)) {
    return 0;
  }

  FILE *file = fopen(path, "rb");
  if (!file) {
    return 0;
  }

  const size_t got = fread(text, 1, sizeof text - 1, file);
  fclose(file);
  text[got] = '\0';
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
  char path[4096];
  char real[4096];
  char tmp[4200];

  if (!hint_path(project, path, sizeof path, real, sizeof real)) {
    return;
  }

  /* the folders up to it */
  for (char *text = path + 1; *text; text++) {
    if (*text == '/') {
      *text = '\0';
      daw_os_mkdir(path, 0755);
      *text = '/';
    }
  }

  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *file = fopen(tmp, "wb");

  if (!file) {
    return;
  }

  CTUI_BUF buf = {0};
  ctui_buf_printf(&buf, "{\"project\": ");
  ctui_json_quote(&buf, real);
  ctui_buf_printf(&buf, ", \"quantum\": %u, \"threads\": %u}\n", quantum,
                  threads);
  int ok = buf.s && fwrite(buf.s, 1, buf.len, file) == buf.len;

  ok = fclose(file) == 0 && ok;
  free(buf.s);

  if (!ok || daw_os_rename(tmp, path) != 0) {
    unlink(tmp);
  }
}
