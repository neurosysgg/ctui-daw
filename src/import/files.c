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

char *daw_file_bytes(const char *path, size_t max, size_t *len,
                     const char *what, char *err, size_t errlen) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    snprintf(err, errlen, "%s: %s", path, strerror(errno));
    return NULL;
  }
  char *text = NULL;
  size_t n = 0, cap = 0;
  for (;;) {
    if (n + 4096 + 1 > cap) {
      const size_t most = max + 4096 + 1;
      cap = cap ? cap * 2 : 8192;
      cap = cap < most ? cap : most;
      char *t = n + 4096 + 1 <= cap ? realloc(text, cap) : NULL;
      if (!t) {
        snprintf(err, errlen, "%s: too big for %s", path, what);
        free(text);
        fclose(f);
        return NULL;
      }
      text = t;
    }
    size_t got = fread(text + n, 1, 4096, f);
    n += got;
    if (got < 4096) {
      break;
    }
  }
  const int bad = ferror(f);
  fclose(f);
  if (bad || n > max) {
    snprintf(err, errlen, "%s: %s", path,
             bad ? "couldn't be read whole" : "too big");
    free(text);
    return NULL;
  }
  text[n] = '\0';
  if (len) {
    *len = n;
  }
  return text;
}

char *daw_file_text(const char *path, size_t max, const char *what, char *err,
                    size_t errlen) {
  return daw_file_bytes(path, max, NULL, what, err, errlen);
}

int daw_file_mkdirs(const char *path) {
  char p[4096];
  if (snprintf(p, sizeof p, "%s", path) >= (int)sizeof p) {
    errno = ENAMETOOLONG;
    return 0;
  }
  for (char *s = p + 1; *s; s++) {
    if (*s == '/') {
      *s = '\0';
      if (mkdir(p, 0755) && errno != EEXIST) {
        return 0;
      }
      *s = '/';
    }
  }
  return !mkdir(p, 0755) || errno == EEXIST;
}

int daw_file_put(const char *path, const char *text, char *err, size_t errlen) {
  return daw_file_write(path, text, strlen(text), err, errlen);
}

/* written beside path, a name no other process is writing */
static void tmp_of(const char *path, char *tmp, size_t cap) {
  snprintf(tmp, cap, "%.4096s.%ld.tmp", path, (long)getpid());
}

/* f's bytes on the disk, f closed: a rename after this can't leave an
 * empty file behind a power cut */
static int finish(FILE *f, int ok) {
  ok = ok && !fflush(f) && !fsync(fileno(f));
  return !fclose(f) && ok;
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
  const int fd = open(slash ? dir : ".", O_RDONLY | O_DIRECTORY);
  if (fd >= 0) {
    fsync(fd);
    close(fd);
  }
}

int daw_file_write(const char *path, const void *data, size_t len, char *err,
                   size_t errlen) {
  char tmp[4200];
  tmp_of(path, tmp, sizeof tmp);
  FILE *f = fopen(tmp, "wb");
  const int ok = f && finish(f, fwrite(data, 1, len, f) == len);
  if (!ok || rename(tmp, path)) {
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
  if (!ok || rename(tmp, dst)) {
    snprintf(err, errlen, "%s: %s", dst, strerror(errno));
    remove(tmp);
    return 0;
  }
  sync_folder(dst);
  return 1;
}

int daw_file_has_ext(const char *path, const char *ext) {
  const size_t n = strlen(path), e = strlen(ext);
  return n > e && strcasecmp(path + n - e, ext) == 0;
}

int daw_file_same(const char *a, const char *b) {
  struct stat sa, sb;
  if (stat(a, &sa) || stat(b, &sb) || sa.st_size != sb.st_size) {
    return 0;
  }
  if (sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino) {
    return 1;
  }
  FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
  int same = fa && fb;
  char ba[65536], bb[65536];
  while (same) {
    size_t na = fread(ba, 1, sizeof ba, fa), nb = fread(bb, 1, sizeof bb, fb);
    same = na == nb && !memcmp(ba, bb, na);
    if (na < sizeof ba) {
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
  struct stat st;
  const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
  if (stat(path, &st) != 0 || (!(xdg && *xdg) && !(home && *home))) {
    return 0;
  }
  uint64_t h = 1469598103934665603ull;
  for (const char *c = path; *c; c++) {
    h = (h ^ (unsigned char)*c) * 1099511628211ull;
  }
  const uint64_t more[3] = {(uint64_t)st.st_size, (uint64_t)st.st_mtim.tv_sec,
                            (uint64_t)st.st_mtim.tv_nsec};
  for (int i = 0; i < 3; i++) {
    for (int k = 0; k < 8; k++) {
      h = (h ^ ((more[i] >> (8 * k)) & 0xff)) * 1099511628211ull;
    }
  }
  const char *name = strrchr(path, '/');
  name = name ? name + 1 : path;
  int stem = (int)strlen(name), e = (int)strlen(ext);
  if (stem > e && strcasecmp(name + stem - e, ext) == 0) {
    stem -= e;
  }
  int n = xdg && *xdg ? snprintf(buf, cap, "%s/ctui-daw/%s/%.*s-%016llx", xdg,
                                 kind, stem, name, (unsigned long long)h)
                      : snprintf(buf, cap, "%s/.cache/ctui-daw/%s/%.*s-%016llx",
                                 home, kind, stem, name, (unsigned long long)h);
  return n > 0 && (size_t)n < cap;
}
