#define _POSIX_C_SOURCE 200809L

#include "files.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "os/os.h"

char *daw_file_bytes(const char *path, size_t max, size_t *len,
                     const char *what, char *err, size_t errlen) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    snprintf(err, errlen, "%s: %s", path, strerror(errno));
    return NULL;
  }

  char *text = NULL;
  size_t count = 0;
  size_t cap = 0;

  for (;;) {
    if (count + 4096 + 1 > cap) {
      const size_t most = max + 4096 + 1;
      cap = cap ? cap * 2 : 8192;
      cap = cap < most ? cap : most;
      char *buf = count + 4096 + 1 <= cap ? realloc(text, cap) : NULL;

      if (!buf) {
        snprintf(err, errlen, "%s: too big for %s", path, what);
        free(text);
        fclose(file);

        return NULL;
      }

      text = buf;
    }

    size_t got = fread(text + count, 1, 4096, file);
    count += got;

    if (got < 4096) {
      break;
    }
  }

  const int bad = ferror(file);
  fclose(file);

  if (bad || count > max) {
    snprintf(err, errlen, "%s: %s", path,
             bad ? "couldn't be read whole" : "too big");
    free(text);
    return NULL;
  }

  text[count] = '\0';
  if (len) {
    *len = count;
  }

  return text;
}

char *daw_file_text(const char *path, size_t max, const char *what, char *err,
                    size_t errlen) {
  return daw_file_bytes(path, max, NULL, what, err, errlen);
}

int daw_file_mkdirs(const char *path) {
  char file_path[4096];
  if (snprintf(file_path, sizeof file_path, "%s", path) >=
      (int)sizeof file_path) {
    errno = ENAMETOOLONG;
    return 0;
  }

  for (char *text = file_path + 1; *text; text++) {
    if (*text == '/') {
      *text = '\0';
      if (daw_os_mkdir(file_path, 0755) && errno != EEXIST) {
        return 0;
      }

      *text = '/';
    }
  }

  return !daw_os_mkdir(file_path, 0755) || errno == EEXIST;
}

int daw_file_put(const char *path, const char *text, char *err, size_t errlen) {
  return daw_file_write(path, text, strlen(text), err, errlen);
}

/* written beside path, a name no other process is writing */
static void tmp_of(const char *path, char *tmp, size_t cap) {
  snprintf(tmp, cap, "%.4096s.%ld.tmp", path, (long)getpid());
}

/* `file`'s bytes on the disk, `file` closed: a rename after this can't leave an
 * empty file behind a power cut */
static int finish(FILE *file, int ok) {
  ok = ok && !fflush(file) && !daw_os_fsync(fileno(file));
  return !fclose(file) && ok;
}

/* a rename made to last too (a folder that won't sync is no error: not
 * every filesystem can) */
static void sync_folder(const char *path) {
  char dir[4096];
  snprintf(dir, sizeof dir, "%s", path);
  char *slash = strrchr(dir, '/');

  if (slash) {
    *slash = '\0';
  }

  daw_os_sync_dir(slash ? dir : ".");
}

int daw_file_write(const char *path, const void *data, size_t len, char *err,
                   size_t errlen) {
  char tmp[4200];
  tmp_of(path, tmp, sizeof tmp);
  FILE *file = fopen(tmp, "wb");
  const int ok = file && finish(file, fwrite(data, 1, len, file) == len);

  if (!ok || daw_os_rename(tmp, path)) {
    snprintf(err, errlen, "%s: %s", path, strerror(errno));
    remove(tmp);
    return 0;
  }

  sync_folder(path);
  return 1;
}

int daw_file_copy(const char *src, const char *dst, char *err, size_t errlen) {
  char tmp[4200];
  tmp_of(dst, tmp, sizeof tmp);
  FILE *in = fopen(src, "rb");

  if (!in) {
    snprintf(err, errlen, "%s: %s", src, strerror(errno));
    return 0;
  }

  FILE *out = fopen(tmp, "wb");
  int ok = out != NULL;
  char buf[65536];
  size_t got;

  while (ok && (got = fread(buf, 1, sizeof buf, in)) > 0) {
    ok = fwrite(buf, 1, got, out) == got;
  }

  ok = ok && !ferror(in);
  fclose(in);
  ok = out && finish(out, ok);

  if (!ok || daw_os_rename(tmp, dst)) {
    snprintf(err, errlen, "%s: %s", dst, strerror(errno));
    remove(tmp);
    return 0;
  }

  sync_folder(dst);
  return 1;
}

int daw_file_has_ext(const char *path, const char *ext) {
  const size_t len = strlen(path);
  const size_t text_len = strlen(ext);
  return len > text_len && strcasecmp(path + len - text_len, ext) == 0;
}

int daw_file_same(const char *path, const char *file_path) {
  struct stat file_info;
  struct stat sb;

  if (stat(path, &file_info) || stat(file_path, &sb) ||
      file_info.st_size != sb.st_size) {
    return 0;
  }

  if (daw_os_same_file(path, file_path)) {
    return 1;
  }

  FILE *fa = fopen(path, "rb");
  FILE *fb = fopen(file_path, "rb");
  int same = fa && fb;
  char ba[65536];
  char bb[65536];

  while (same) {
    size_t got = fread(ba, 1, sizeof ba, fa);
    size_t got_len = fread(bb, 1, sizeof bb, fb);

    same = got == got_len && !memcmp(ba, bb, got);
    if (got < sizeof ba) {
      break;
    }
  }

  if (fa) {
    fclose(fa);
  }

  if (fb) {
    fclose(fb);
  }

  return same;
}

int daw_file_work_dir(const char *path, const char *kind, const char *ext,
                      char *buf, size_t cap) {
  struct stat file_info;
  char cache[4096];

  if (stat(path, &file_info) != 0 ||
      !daw_os_folder(DAW_OS_CACHE, cache, sizeof cache)) {
    return 0;
  }

  struct timespec mt = {0, 0};
  daw_os_mtime(path, &mt);
  uint64_t hash = 1469598103934665603ull;

  for (const char *c = path; *c; c++) {
    hash = (hash ^ (unsigned char)*c) * 1099511628211ull;
  }

  const uint64_t more[3] = {(uint64_t)file_info.st_size, (uint64_t)mt.tv_sec,
                            (uint64_t)mt.tv_nsec};
  for (int i = 0; i < 3; i++) {
    for (int k = 0; k < 8; k++) {
      hash = (hash ^ ((more[i] >> (8 * k)) & 0xff)) * 1099511628211ull;
    }
  }

  const char *name = strrchr(path, '/');
  name = name ? name + 1 : path;
  int stem = (int)strlen(name);
  int len = (int)strlen(ext);

  if (stem > len && strcasecmp(name + stem - len, ext) == 0) {
    stem -= len;
  }

  int written = snprintf(buf, cap, "%s/ctui-daw/%s/%.*s-%016llx", cache, kind,
                         stem, name, (unsigned long long)hash);
  return written > 0 && (size_t)written < cap;
}
