/* libFuzzer on the package reader (src/import/pack.c): a .tar.gz from
 * outside (a project packed elsewhere). `tools/fuzz.py pack` builds and
 * runs it (seeds in tools/fuzz/seeds/pack/). Each input unpacks into a
 * folder of the process's own, emptied after; nothing may land outside
 * it. */

#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "import/pack.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void rm_tree(const char *dir, int top) {
  DIR *d = opendir(dir);
  if (!d) {
    return;
  }
  struct dirent *de;
  while ((de = readdir(d)) != NULL) {
    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) {
      continue;
    }
    char full[8400];
    snprintf(full, sizeof full, "%s/%s", dir, de->d_name);
    struct stat s;
    if (!lstat(full, &s) && S_ISDIR(s.st_mode)) {
      rm_tree(full, 0);
    } else {
      unlink(full);
    }
  }
  closedir(d);
  if (!top) {
    rmdir(dir);
  }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  static char base[256], dir[300];
  if (!base[0]) {
    snprintf(base, sizeof base, "/tmp/daw-fuzz-pack-%d", (int)getpid());
    mkdir(base, 0755);
    snprintf(dir, sizeof dir, "%s/in", base);
  }
  char err[512];
  daw_pack_read_mem(data, size, dir, NULL, err, sizeof err);
  /* only the folder written into */
  DIR *d = opendir(base);
  struct dirent *de;
  while (d && (de = readdir(d)) != NULL) {
    if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..") &&
        strcmp(de->d_name, "in")) {
      abort();
    }
  }
  if (d) {
    closedir(d);
  }
  rm_tree(dir, 0);
  return 0;
}
