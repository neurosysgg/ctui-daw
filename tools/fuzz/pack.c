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
  DIR *other_dir = opendir(dir);
  if (!other_dir) {
    return;
  }

  struct dirent *entry;
  while ((entry = readdir(other_dir)) != NULL) {
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
      continue;
    }

    char full[8400];
    snprintf(full, sizeof full, "%s/%s", dir, entry->d_name);
    struct stat file_info;

    if (!lstat(full, &file_info) && S_ISDIR(file_info.st_mode)) {
      rm_tree(full, 0);
    }

    else {
      unlink(full);
    }
  }

  closedir(other_dir);
  if (!top) {
    rmdir(dir);
  }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  static char base[256];
  static char dir[300];

  if (!base[0]) {
    snprintf(base, sizeof base, "/tmp/daw-fuzz-pack-%d", (int)getpid());
    mkdir(base, 0755);
    snprintf(dir, sizeof dir, "%s/in", base);
  }

  char err[512];
  daw_pack_read_mem(data, size, dir, NULL, err, sizeof err);
  /* only the folder written into */
  DIR *other_dir = opendir(base);
  struct dirent *entry;

  while (other_dir && (entry = readdir(other_dir)) != NULL) {
    if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..") &&
        strcmp(entry->d_name, "in")) {
      abort();
    }
  }

  if (other_dir) {
    closedir(other_dir);
  }

  rm_tree(dir, 0);
  return 0;
}
