#ifndef DAW_TEST_H
#define DAW_TEST_H

/* the suites' assert / summary pair and their scratch files' helpers: the
 * engine's tests link no ctui */

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "os/os.h"

#ifndef M_PI /* not ISO C's: mingw's math.h has it only outside -std=c11 */
#define M_PI 3.14159265358979323846
#endif

static int daw_test_pass = 0;
static int daw_test_fail = 0;

#define DAW_TEST_ASSERT(cond, ...)                                             \
  do {                                                                         \
    if (cond) {                                                                \
      daw_test_pass++;                                                         \
      printf("  ok  " __VA_ARGS__);                                            \
      printf("\n");                                                            \
    }                                                                          \
    else {                                                                     \
      daw_test_fail++;                                                         \
      printf("FAIL  " __VA_ARGS__);                                            \
      printf("  (%s:%d)\n", __FILE__, __LINE__);                               \
    }                                                                          \
  } while (0)

static inline int daw_test_summary(void) {
  printf("%d passed, %d failed\n", daw_test_pass, daw_test_fail);
  return daw_test_fail == 0 ? 0 : 1;
}

/* path removed with all it holds, as `rm -rf` (no shell: Windows has
 * none of ours): 0, else -1. A link is removed, not followed */
static inline int daw_test_rm_rf(const char *path) {
  struct stat file_info;
  if (daw_os_lstat(path, &file_info) != 0) {
    return errno == ENOENT ? 0 : -1;
  }

  if (!S_ISDIR(file_info.st_mode) || daw_os_is_link(&file_info)) {
    return remove(path) == 0 ? 0 : -1;
  }

  DAW_OS_DIR *folder = daw_os_opendir(path);
  if (!folder) {
    return -1;
  }

  int rc = 0;
  for (const DAW_OS_DIRENT *entry; (entry = daw_os_readdir(folder));) {
    if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) {
      char sub[4096];
      snprintf(sub, sizeof sub, "%s/%s", path, entry->d_name);
      rc |= daw_test_rm_rf(sub);
    }
  }

  daw_os_closedir(folder);
  return rmdir(path) == 0 && rc == 0 ? 0 : -1;
}

#ifdef _WIN32
/* what the suites take from POSIX that Windows spells otherwise (the
 * library's own go through src/os/); mingw has mkdtemp */
static inline int setenv(const char *name, const char *value, int over) {
  return !over && getenv(name) ? 0 : _putenv_s(name, value);
}
static inline int unsetenv(const char *name) { return _putenv_s(name, ""); }
#endif

#endif
