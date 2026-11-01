#ifndef DAW_INSTALLED_H
#define DAW_INSTALLED_H

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE /* readlink under -std=c11 */
#endif

#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* A file that comes with the program: beside the binary (the build tree),
 * else under its prefix as `make install` lays it out -- BIN/../SUB/ctui-daw
 * (SUB "lib" or "share"). The path in out; 0 not there. No I/O beyond the
 * checks, and in a header: the helper links none of src/io/. */
static inline int daw_installed(const char *sub, const char *name, char *out,
                                size_t cap) {
  char self[4096];
  const ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
  if (n <= 0) {
    return 0;
  }
  self[n] = '\0';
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
