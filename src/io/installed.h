#ifndef DAW_INSTALLED_H
#define DAW_INSTALLED_H

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "os/os.h"

/* A file that comes with the program: beside the binary (the build tree),
 * else under its prefix as `make install` lays it out -- BIN/../SUB/ctui-daw
 * (SUB "lib" or "share"). The path in out; 0 not there. No I/O beyond the
 * checks, and in a header: the helper links none of src/io/ (src/os/ only). */
static inline int daw_installed(const char *sub, const char *name, char *out,
                                size_t cap) {
  char self[4096];
  if (!daw_os_exe_path(self, sizeof self)) {
    return 0;
  }

  char *slash = strrchr(self, '/');
  if (!slash) {
    return 0;
  }

  *slash = '\0';
  if (snprintf(out, cap, "%s/%s", self, name) < (int)cap &&
      access(out, F_OK) == 0) {
    return 1;
  }

  return snprintf(out, cap, "%s/../%s/ctui-daw/%s", self, sub, name) <
             (int)cap &&
         access(out, F_OK) == 0;
}

#endif
