#define _DEFAULT_SOURCE /* strdup, strcasecmp */

/* daw_flp_import: an .flp, or FL's zipped package of one, behind
 * flp.c's file hooks -- a sample found by its file name (FL's paths are
 * Windows ones) among the zip's members, else beside the .flp; members
 * extracted under the work folder once, an audio clip's sample converted
 * as an audio clip's is (audio_clip.h). */

#include "flp_internal.h"

#include "import/audio_clip.h"
#include "import/files.h"
#include "import/folder.h"
#include "import/impulses.h"
#include "import/sample_load.h"
#include "import/zip.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/* an .flp at most (a large project's is 4 MB) */
#define FLP_MAX ((uint64_t)256 << 20)

typedef struct {
  DAW_ZIP zip;
  int zipped;
  const char *work, *cache;
  char folder[4096]; /* the file's own */
  uint64_t head;
  /* the states kept so far, by name: a name given again gets a number
   * (two snap-ins of one kind, two plugins of one name) */
  char **kept;
  size_t n_kept;
} FILES;

/* the part after the last '/' or '\\' */
static const char *base_of(const char *path) {
  const char *text = path;
  for (const char *c = path; *c; c++) {
    if (*c == '\\' || *c == '/') {
      text = c + 1;
    }
  }

  return text;
}

/* the zip's .flp: the one named as the zip is, else the first */
static const DAW_ZIP_ENTRY *zip_flp(const DAW_ZIP *zip, const char *path) {
  const char *stem = base_of(path);
  size_t sl = strlen(stem) - (daw_file_has_ext(stem, ".zip") ? 4 : 0);
  const DAW_ZIP_ENTRY *first = NULL;

  for (size_t i = 0; i < zip->n; i++) {
    const char *name = zip->e[i].name;
    if (!daw_file_has_ext(name, ".flp")) {
      continue;
    }

    const char *text = base_of(name);
    if (strlen(text) == sl + 4 && strncasecmp(text, stem, sl) == 0) {
      return &zip->e[i];
    }

    first = first ? first : &zip->e[i];
  }

  return first;
}

int daw_flp_is(const char *path) {
  if (daw_file_has_ext(path, ".flp")) {
    return 1;
  }

  if (!daw_file_has_ext(path, ".zip")) {
    return 0;
  }

  DAW_ZIP zip;
  char err[256];

  if (!daw_zip_open(&zip, path, err, sizeof err)) {
    return 0;
  }

  int is = zip_flp(&zip, path) != NULL;
  daw_zip_close(&zip);
  return is;
}

int daw_flp_work_dir(const char *path, char *buf, size_t cap) {
  return daw_file_work_dir(
      path, "flp", daw_file_has_ext(path, ".zip") ? ".zip" : ".flp", buf, cap);
}

/* FL's whole path re-rooted (session 90): the drive FL saw is mounted
 * here, so its path less the drive letter is tried below each folder
 * the .flp is in, nearest first ("C:\\samples\\a\\x.wav" as
 * /mnt/disk/samples/a/x.wav for an .flp under
 * /mnt/disk); then with its leading folders dropped one at a
 * time, down to a folder and the file -- never the bare name, which
 * another project's "SNARE (consolidated).wav" would answer */
static int rerooted(const FILES *files, const char *fl_path, char *out,
                    size_t cap) {
  const char *parts[64];
  size_t lens[64];
  size_t count = 0;

  for (const char *c = fl_path; *c && count < 64;) {
    while (*c == '\\' || *c == '/') {
      c++;
    }

    const char *end = c;
    while (*end && *end != '\\' && *end != '/') {
      end++;
    }

    if (end > c) {
      parts[count] = c;
      lens[count++] = (size_t)(end - c);
    }

    c = end;
  }

  size_t from = count && lens[0] == 2 && parts[0][1] == ':' ? 1 : 0;
  for (size_t i = from; i < count; i++) {
    if ((lens[i] == 2 && !strncmp(parts[i], "..", 2)) ||
        (lens[i] == 1 && parts[i][0] == '.')) {
      return 0;
    }
  }

  for (size_t k = from; k + 2 <= count; k++) {
    char tail[4096];
    size_t text_len = 0;

    for (size_t i = k; i < count && text_len + lens[i] + 2 < sizeof tail; i++) {
      tail[text_len++] = '/';
      memcpy(tail + text_len, parts[i], lens[i]);
      text_len += lens[i];
    }

    tail[text_len] = '\0';
    char at[4096];

    snprintf(at, sizeof at, "%s", files->folder);
    for (;;) {
      struct stat file_info;
      if (snprintf(out, cap, "%s%s", at, tail) < (int)cap &&
          stat(out, &file_info) == 0 && S_ISREG(file_info.st_mode)) {
        return 1;
      }

      char *slash = strrchr(at, '/');
      if (!slash || slash == at) {
        break; /* not the filesystem's root itself */
      }

      *slash = '\0';
    }
  }

  return 0;
}

/* FL's path for a file, found: a zip's member by its file name (extracted
 * under work), else that name beside the .flp, else FL's path re-rooted
 * (rerooted); 0 with err */
static int find(FILES *files, const char *fl_path, char *out, size_t cap,
                char *err, size_t errlen) {
  const char *want = base_of(fl_path);
  if (!want[0] || !strcmp(want, ".") || !strcmp(want, "..")) {
    snprintf(err, errlen, "no file name");
    return 0;
  }

  for (size_t i = 0; files->zipped && i < files->zip.n; i++) {
    const DAW_ZIP_ENTRY *entry = &files->zip.e[i];
    if (strcasecmp(base_of(entry->name), want) != 0) {
      continue;
    }

    if (snprintf(out, cap, "%s/samples/%s", files->work, want) >= (int)cap) {
      snprintf(err, errlen, "an odd name");
      return 0;
    }

    struct stat file_info;
    if (stat(out, &file_info) == 0 &&
        (uint64_t)file_info.st_size == entry->usize) {
      return 1;
    }

    char dir[4200];
    snprintf(dir, sizeof dir, "%s/samples", files->work);

    if (!daw_file_mkdirs(dir)) {
      snprintf(err, errlen, "%s: %s", dir, strerror(errno));
      return 0;
    }

    return daw_zip_extract(&files->zip, entry, out, err, errlen);
  }

  struct stat file_info;
  if (snprintf(out, cap, "%s/%s", files->folder, want) < (int)cap &&
      stat(out, &file_info) == 0 && S_ISREG(file_info.st_mode)) {
    return 1;
  }

  if (rerooted(files, fl_path, out, cap)) {
    return 1;
  }

  snprintf(err, errlen,
           files->zipped ? "not in the zip, nor at its path"
                         : "not beside the .flp, nor at its path");
  return 0;
}

static DAW_SAMPLE *clip(void *user, DAW_PROJECT *project, const char *path,
                        char *err, size_t errlen) {
  FILES *files = user;
  char local[8192];

  if (!find(files, path, local, sizeof local, err, errlen)) {
    return NULL;
  }

  return daw_clip_sample(project, local, files->cache, files->head, err,
                         errlen);
}

static DAW_KEYMAP *keymap(void *user, DAW_PROJECT *project, const char *path,
                          int one_shot, char *err, size_t errlen) {
  FILES *files = user;
  char local[8192];

  if (!find(files, path, local, sizeof local, err, errlen)) {
    return NULL;
  }

  return daw_folder_single(project, local, files->head, one_shot, err, errlen);
}

static DAW_SAMPLE *impulse(void *user, DAW_PROJECT *project, const char *path,
                           int factory, char *err, size_t errlen) {
  (void)user;
  char dir[4096];
  char full[8400];

  if (!factory) {
    return daw_sample_load_ir(project, path, err, errlen);
  }

  if (!daw_impulses_dir(dir, sizeof dir) ||
      snprintf(full, sizeof full, "%s/User/Kilohearts/%s", dir, path) >=
          (int)sizeof full) {
    snprintf(err, errlen, "no Impulses folder");
    return NULL;
  }

  return daw_sample_load_ir(project, full, err, errlen);
}

/* whether `files` kept a state called name already */
static int kept(const FILES *files, const char *name) {
  for (size_t i = 0; i < files->n_kept; i++) {
    if (strcmp(files->kept[i], name) == 0) {
      return 1;
    }
  }

  return 0;
}

/* name, or the first of "stem 2.ext", "stem 3.ext", ... not kept yet,
 * into out */
static void unique(const FILES *files, const char *name, char *out,
                   size_t cap) {
  snprintf(out, cap, "%s", name);
  const char *dot = strrchr(name, '.');
  const int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);

  for (unsigned k = 2; kept(files, out) && k < 100000; k++) {
    snprintf(out, cap, "%.*s %u%s", stem, name, k, name + stem);
  }
}

static char *state(void *user, const char *name, const void *data, size_t len) {
  FILES *files = user;
  char dir[4200];
  char path[8400];
  char err[256];
  char file[600];
  unique(files, name, file, sizeof file);
  char *own = strdup(file);
  char **more =
      own ? realloc(files->kept, (files->n_kept + 1) * sizeof *more) : NULL;

  if (!more) {
    free(own);
    return NULL;
  }

  files->kept = more;
  files->kept[files->n_kept++] = own;
  snprintf(dir, sizeof dir, "%s/states", files->work);

  if (!daw_file_mkdirs(dir) ||
      snprintf(path, sizeof path, "%s/%s", dir, file) >= (int)sizeof path ||
      !daw_file_write(path, data, len, err, sizeof err)) {
    return NULL;
  }

  return strdup(path);
}

DAW_PROJECT *daw_flp_import(const char *path, uint32_t rate, const char *work,
                            const char *cache, uint64_t head, unsigned flags,
                            char **report, char *err, size_t errlen) {
  return daw_flp_import_map(path, rate, work, cache, head, flags, report, NULL,
                            err, errlen);
}

DAW_PROJECT *daw_flp_import_map(const char *path, uint32_t rate,
                                const char *work, const char *cache,
                                uint64_t head, unsigned flags, char **report,
                                char **map, char *err, size_t errlen) {
  *report = NULL;
  if (map) {
    *map = NULL;
  }

  FILES other_files = {.work = work, .cache = cache, .head = head};
  snprintf(other_files.folder, sizeof other_files.folder, "%s", path);
  char *slash = strrchr(other_files.folder, '/');

  if (slash) {
    *slash = '\0';
  }

  else {
    snprintf(other_files.folder, sizeof other_files.folder, ".");
  }

  char *data;
  size_t len;

  if (daw_file_has_ext(path, ".zip")) {
    if (!daw_zip_open(&other_files.zip, path, err, errlen)) {
      return NULL;
    }

    other_files.zipped = 1;
    const DAW_ZIP_ENTRY *entry = zip_flp(&other_files.zip, path);

    data = entry ? daw_zip_read(&other_files.zip, entry, FLP_MAX, &len, err,
                                errlen)
                 : NULL;
    if (!entry) {
      snprintf(err, errlen, "%s: no .flp in it", path);
    }
  }

  else {
    data = daw_file_bytes(path, FLP_MAX, &len, "an FL Studio project", err,
                          errlen);
  }

  DAW_PROJECT *project = NULL;
  if (data && !daw_file_mkdirs(work)) {
    snprintf(err, errlen, "%s: %s", work, strerror(errno));
  }

  else if (data) {
    DAW_FLP_FILES files = {clip,    keymap,
                           state,   &other_files,
                           impulse, (flags & DAW_FLP_KEEP_PLUGINS) != 0,
                           map,     (flags & DAW_FLP_LIVE) != 0};
    project = daw_flp_parse(data, len, rate, &files, report, err, errlen);
  }

  free(data);
  for (size_t i = 0; i < other_files.n_kept; i++) {
    free(other_files.kept[i]);
  }

  free(other_files.kept);
  if (other_files.zipped) {
    daw_zip_close(&other_files.zip);
  }

  return project;
}
