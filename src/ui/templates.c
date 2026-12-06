#include "templates.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "import/project.h"
#include "os/os.h"

int daw_templates_dir(char *out, size_t cap) {
  char data[4096];
  if (!daw_os_folder(DAW_OS_DATA, data, sizeof data)) {
    return 0;
  }
  return snprintf(out, cap, "%s/ctui-daw/templates", data) < (int)cap;
}

static int by_name(const void *a, const void *b) {
  return strcasecmp(((const DAW_TEMPLATE *)a)->name,
                    ((const DAW_TEMPLATE *)b)->name);
}

int daw_templates_list(DAW_TEMPLATE *out, int cap) {
  char dir[4096];
  DAW_OS_DIR *d =
      daw_templates_dir(dir, sizeof dir) ? daw_os_opendir(dir) : NULL;
  int n = 0;
  for (const DAW_OS_DIRENT *e; d && n < cap && (e = daw_os_readdir(d));) {
    if (e->d_name[0] == '.') {
      continue;
    }
    char path[4096], found[4096];
    if (snprintf(path, sizeof path, "%s/%s", dir, e->d_name) >=
            (int)sizeof path ||
        !daw_project_is(path, found, sizeof found)) {
      continue;
    }
    snprintf(out[n].name, sizeof out[n].name, "%s", e->d_name);
    snprintf(out[n].path, sizeof out[n].path, "%s", path);
    n++;
  }
  if (d) {
    daw_os_closedir(d);
  }
  qsort(out, (size_t)n, sizeof *out, by_name);
  return n;
}

int daw_templates_name_ok(const char *name) {
  const size_t n = strlen(name);
  return n && n <= 200 && name[0] != '.' && !strchr(name, '/') &&
         !strchr(name, '\\');
}
