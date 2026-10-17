#define _DEFAULT_SOURCE /* st_mtim, strdup */

/* daw_dawproject_import: the zip's members behind dawproject.c's file
 * hooks -- extracted under the work folder once, the audio converted
 * as an audio clip's is (audio_clip.h). */

#include "audio_clip.h"
#include "dawproject.h"
#include "files.h"
#include "zip.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/* project.xml at most (a big project's is a few MB) */
#define XML_MAX ((uint64_t)256 << 20)

typedef struct {
  DAW_ZIP zip;
  const char *work, *cache;
  char folder[4096]; /* the .dawproject's own, for external files */
  uint64_t head;
} FILES;

int daw_dawproject_is(const char *path) {
  size_t n = strlen(path), k = strlen(".dawproject");
  return n > k && strcasecmp(path + n - k, ".dawproject") == 0;
}

int daw_dawproject_work_dir(const char *path, char *buf, size_t cap) {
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
  int stem = (int)strlen(name) - (int)strlen(".dawproject");
  stem = stem > 0 && daw_dawproject_is(name) ? stem : (int)strlen(name);
  int n = xdg && *xdg
              ? snprintf(buf, cap, "%s/ctui-daw/dawproject/%.*s-%016llx", xdg,
                         stem, name, (unsigned long long)h)
              : snprintf(buf, cap, "%s/.cache/ctui-daw/dawproject/%.*s-%016llx",
                         home, stem, name, (unsigned long long)h);
  return n > 0 && (size_t)n < cap;
}

/* a member's name safe to put under the work folder: relative, no ".."
 * part, no empty part */
static int safe(const char *name) {
  if (!name[0] || name[0] == '/') {
    return 0;
  }
  for (const char *p = name; *p;) {
    const char *e = strchr(p, '/');
    size_t len = e ? (size_t)(e - p) : strlen(p);
    if (len == 0 || (len == 2 && p[0] == '.' && p[1] == '.') ||
        (len == 1 && p[0] == '.')) {
      return 0;
    }
    p += len + (e != NULL);
  }
  return 1;
}

/* the member called name extracted under work (kept if it's there at its
 * size already) into out; 0 with err */
static int extract(FILES *f, const char *name, char *out, size_t cap, char *err,
                   size_t errlen) {
  const DAW_ZIP_ENTRY *e = daw_zip_find(&f->zip, name);
  if (!e) {
    snprintf(err, errlen, "not in the file");
    return 0;
  }
  if (!safe(name) || snprintf(out, cap, "%s/%s", f->work, name) >= (int)cap) {
    snprintf(err, errlen, "an odd name");
    return 0;
  }
  struct stat st;
  if (stat(out, &st) == 0 && (uint64_t)st.st_size == e->usize) {
    return 1;
  }
  char dir[4096];
  snprintf(dir, sizeof dir, "%s", out);
  char *slash = strrchr(dir, '/');
  if (slash) {
    *slash = '\0';
  }
  if (!daw_file_mkdirs(dir)) {
    snprintf(err, errlen, "%s: %s", dir, strerror(errno));
    return 0;
  }
  return daw_zip_extract(&f->zip, e, out, err, errlen);
}

/* an external file's path: as it is when absolute, else from the
 * .dawproject's folder */
static void external(const FILES *f, const char *path, char *out, size_t cap) {
  if (path[0] == '/') {
    snprintf(out, cap, "%s", path);
  } else {
    snprintf(out, cap, "%s/%s", f->folder, path);
  }
}

static DAW_SAMPLE *sample(void *user, DAW_PROJECT *p, const char *path, int ext,
                          char *err, size_t errlen) {
  FILES *f = user;
  char local[8192];
  if (ext) {
    external(f, path, local, sizeof local);
  } else if (!extract(f, path, local, sizeof local, err, errlen)) {
    return NULL;
  }
  return daw_clip_sample(p, local, f->cache, f->head, err, errlen);
}

static char *state(void *user, const char *path, int ext) {
  FILES *f = user;
  char local[8192], err[256];
  if (ext) {
    external(f, path, local, sizeof local);
    struct stat st;
    if (stat(local, &st) != 0) {
      return NULL;
    }
  } else if (!extract(f, path, local, sizeof local, err, sizeof err)) {
    return NULL;
  }
  return strdup(local);
}

DAW_PROJECT *daw_dawproject_import(const char *path, uint32_t rate,
                                   const char *work, const char *cache,
                                   uint64_t head, char **report, char *err,
                                   size_t errlen) {
  *report = NULL;
  FILES f = {.work = work, .cache = cache, .head = head};
  snprintf(f.folder, sizeof f.folder, "%s", path);
  char *slash = strrchr(f.folder, '/');
  if (slash) {
    *slash = '\0';
  } else {
    snprintf(f.folder, sizeof f.folder, ".");
  }
  if (!daw_zip_open(&f.zip, path, err, errlen)) {
    return NULL;
  }
  const DAW_ZIP_ENTRY *e = daw_zip_find(&f.zip, "project.xml");
  if (!e) {
    snprintf(err, errlen, "%s: no project.xml in it", path);
    daw_zip_close(&f.zip);
    return NULL;
  }
  size_t n;
  char *xml = daw_zip_read(&f.zip, e, XML_MAX, &n, err, errlen);
  if (!xml) {
    daw_zip_close(&f.zip);
    return NULL;
  }
  if (!daw_file_mkdirs(work)) {
    snprintf(err, errlen, "%s: %s", work, strerror(errno));
    free(xml);
    daw_zip_close(&f.zip);
    return NULL;
  }
  DAW_DP_FILES files = {sample, state, &f};
  DAW_PROJECT *p =
      daw_dawproject_parse(xml, n, rate, &files, report, err, errlen);
  free(xml);
  daw_zip_close(&f.zip);
  return p;
}
