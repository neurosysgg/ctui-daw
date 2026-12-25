#define _DEFAULT_SOURCE /* strdup */

/* daw_dawproject_import: the zip's members behind dawproject.c's file
 * hooks -- extracted under the work folder once, the audio converted
 * as an audio clip's is (audio_clip.h). */

#include "dawproject.h"
#include "import/audio_clip.h"
#include "import/files.h"
#include "import/zip.h"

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
  size_t len = strlen(path);
  size_t text_len = strlen(".dawproject");
  return len > text_len &&
         strcasecmp(path + len - text_len, ".dawproject") == 0;
}

int daw_dawproject_work_dir(const char *path, char *buf, size_t cap) {
  return daw_file_work_dir(path, "dawproject", ".dawproject", buf, cap);
}

/* a member's name safe to put under the work folder: relative, no ".."
 * part, no empty part */
static int safe(const char *name) {
  if (!name[0] || name[0] == '/') {
    return 0;
  }

  for (const char *cur = name; *cur;) {
    const char *slash = strchr(cur, '/');
    size_t len = slash ? (size_t)(slash - cur) : strlen(cur);

    if (len == 0 || (len == 2 && cur[0] == '.' && cur[1] == '.') ||
        (len == 1 && cur[0] == '.')) {
      return 0;
    }

    cur += len + (slash != NULL);
  }

  return 1;
}

/* the member called name extracted under work (kept if it's there at its
 * size already) into out; 0 with err */
static int extract(FILES *files, const char *name, char *out, size_t cap,
                   char *err, size_t errlen) {
  const DAW_ZIP_ENTRY *entry = daw_zip_find(&files->zip, name);
  if (!entry) {
    snprintf(err, errlen, "not in the file");
    return 0;
  }

  if (!safe(name) ||
      snprintf(out, cap, "%s/%s", files->work, name) >= (int)cap) {
    snprintf(err, errlen, "an odd name");
    return 0;
  }

  struct stat file_info;
  if (stat(out, &file_info) == 0 &&
      (uint64_t)file_info.st_size == entry->usize) {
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

  return daw_zip_extract(&files->zip, entry, out, err, errlen);
}

/* an external file's path: as it is when absolute, else from the
 * .dawproject's folder */
static void external(const FILES *files, const char *path, char *out,
                     size_t cap) {
  if (path[0] == '/') {
    snprintf(out, cap, "%s", path);
  }

  else {
    snprintf(out, cap, "%s/%s", files->folder, path);
  }
}

static DAW_SAMPLE *sample(void *user, DAW_PROJECT *project, const char *path,
                          int ext, char *err, size_t errlen) {
  FILES *files = user;
  char local[8192];

  if (ext) {
    external(files, path, local, sizeof local);
  }

  else if (!extract(files, path, local, sizeof local, err, errlen)) {
    return NULL;
  }

  return daw_clip_sample(project, local, files->cache, files->head, err,
                         errlen);
}

static char *state(void *user, const char *path, int ext) {
  FILES *files = user;
  char local[8192];
  char err[256];

  if (ext) {
    external(files, path, local, sizeof local);
    struct stat file_info;

    if (stat(local, &file_info) != 0) {
      return NULL;
    }
  }

  else if (!extract(files, path, local, sizeof local, err, sizeof err)) {
    return NULL;
  }

  return strdup(local);
}

DAW_PROJECT *daw_dawproject_import(const char *path, uint32_t rate,
                                   const char *work, const char *cache,
                                   uint64_t head, char **report, char *err,
                                   size_t errlen) {
  *report = NULL;
  FILES other_files = {.work = work, .cache = cache, .head = head};
  snprintf(other_files.folder, sizeof other_files.folder, "%s", path);
  char *slash = strrchr(other_files.folder, '/');

  if (slash) {
    *slash = '\0';
  }

  else {
    snprintf(other_files.folder, sizeof other_files.folder, ".");
  }

  if (!daw_zip_open(&other_files.zip, path, err, errlen)) {
    return NULL;
  }

  const DAW_ZIP_ENTRY *entry = daw_zip_find(&other_files.zip, "project.xml");
  if (!entry) {
    snprintf(err, errlen, "%s: no project.xml in it", path);
    daw_zip_close(&other_files.zip);
    return NULL;
  }

  size_t len;
  char *xml = daw_zip_read(&other_files.zip, entry, XML_MAX, &len, err, errlen);

  if (!xml) {
    daw_zip_close(&other_files.zip);
    return NULL;
  }

  if (!daw_file_mkdirs(work)) {
    snprintf(err, errlen, "%s: %s", work, strerror(errno));
    free(xml);
    daw_zip_close(&other_files.zip);

    return NULL;
  }

  DAW_DP_FILES files = {sample, state, &other_files};
  DAW_PROJECT *project =
      daw_dawproject_parse(xml, len, rate, &files, report, err, errlen);
  free(xml);
  const DAW_ZIP_ENTRY *meta =
      project ? daw_zip_find(&other_files.zip, "metadata.xml") : NULL;
  char merr[256];
  char *mxml = meta ? daw_zip_read(&other_files.zip, meta, XML_MAX, &len, merr,
                                   sizeof merr)
                    : NULL;

  if (mxml && !daw_dawproject_metadata(project, mxml, len)) {
    snprintf(err, errlen, "out of memory");
    daw_project_free(project);
    project = NULL;
  }

  free(mxml);
  daw_zip_close(&other_files.zip);
  return project;
}
