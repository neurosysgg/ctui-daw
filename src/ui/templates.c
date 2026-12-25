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
  DAW_OS_DIR *folder =
      daw_templates_dir(dir, sizeof dir) ? daw_os_opendir(dir) : NULL;
  int count = 0;

  for (const DAW_OS_DIRENT *entry;
       folder && count < cap && (entry = daw_os_readdir(folder));) {
    if (entry->d_name[0] == '.') {
      continue;
    }

    char path[4096];
    char found[4096];

    if (snprintf(path, sizeof path, "%s/%s", dir, entry->d_name) >=
            (int)sizeof path ||
        !daw_project_is(path, found, sizeof found)) {
      continue;
    }

    snprintf(out[count].name, sizeof out[count].name, "%s", entry->d_name);
    snprintf(out[count].path, sizeof out[count].path, "%s", path);
    count++;
  }

  if (folder) {
    daw_os_closedir(folder);
  }

  qsort(out, (size_t)count, sizeof *out, by_name);
  return count;
}

int daw_templates_name_ok(const char *name) {
  const size_t len = strlen(name);
  return len && len <= 200 && name[0] != '.' && !strchr(name, '/') &&
         !strchr(name, '\\');
}
