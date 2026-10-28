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

/* an .flp at most (who_are_u_idea_2's is 4 MB) */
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

static int has_ext(const char *path, const char *ext) {
  size_t n = strlen(path), k = strlen(ext);
  return n > k && strcasecmp(path + n - k, ext) == 0;
}

/* the part after the last '/' or '\\' */
static const char *base_of(const char *path) {
  const char *s = path;
  for (const char *c = path; *c; c++) {
    if (*c == '\\' || *c == '/') {
      s = c + 1;
    }
  }
  return s;
}

/* the zip's .flp: the one named as the zip is, else the first */
static const DAW_ZIP_ENTRY *zip_flp(const DAW_ZIP *z, const char *path) {
  const char *stem = base_of(path);
  size_t sl = strlen(stem) - (has_ext(stem, ".zip") ? 4 : 0);
  const DAW_ZIP_ENTRY *first = NULL;
  for (size_t i = 0; i < z->n; i++) {
    const char *name = z->e[i].name;
    if (!has_ext(name, ".flp")) {
      continue;
    }
    const char *b = base_of(name);
    if (strlen(b) == sl + 4 && strncasecmp(b, stem, sl) == 0) {
      return &z->e[i];
    }
    first = first ? first : &z->e[i];
  }
  return first;
}

int daw_flp_is(const char *path) {
  if (has_ext(path, ".flp")) {
    return 1;
  }
  if (!has_ext(path, ".zip")) {
    return 0;
  }
  DAW_ZIP z;
  char err[256];
  if (!daw_zip_open(&z, path, err, sizeof err)) {
    return 0;
  }
  int is = zip_flp(&z, path) != NULL;
  daw_zip_close(&z);
  return is;
}

int daw_flp_work_dir(const char *path, char *buf, size_t cap) {
  return daw_file_work_dir(path, "flp", has_ext(path, ".zip") ? ".zip" : ".flp",
                           buf, cap);
}

/* FL's whole path re-rooted (session 90): the drive FL saw is mounted
 * here, so its path less the drive letter is tried below each folder
 * the .flp is in, nearest first ("C:\\tekk samples\\a\\x.wav" as
 * /run/media/me/nvme/tekk samples/a/x.wav for an .flp under
 * /run/media/me/nvme); then with its leading folders dropped one at a
 * time, down to a folder and the file -- never the bare name, which
 * another project's "SNARE (consolidated).wav" would answer */
static int rerooted(const FILES *f, const char *fl_path, char *out,
                    size_t cap) {
  const char *parts[64];
  size_t lens[64], n = 0;
  for (const char *c = fl_path; *c && n < 64;) {
    while (*c == '\\' || *c == '/') {
      c++;
    }
    const char *e = c;
    while (*e && *e != '\\' && *e != '/') {
      e++;
    }
    if (e > c) {
      parts[n] = c;
      lens[n++] = (size_t)(e - c);
    }
    c = e;
  }
  size_t from = n && lens[0] == 2 && parts[0][1] == ':' ? 1 : 0;
  for (size_t i = from; i < n; i++) {
    if ((lens[i] == 2 && !strncmp(parts[i], "..", 2)) ||
        (lens[i] == 1 && parts[i][0] == '.')) {
      return 0;
    }
  }
  for (size_t k = from; k + 2 <= n; k++) {
    char tail[4096];
    size_t tl = 0;
    for (size_t i = k; i < n && tl + lens[i] + 2 < sizeof tail; i++) {
      tail[tl++] = '/';
      memcpy(tail + tl, parts[i], lens[i]);
      tl += lens[i];
    }
    tail[tl] = '\0';
    char at[4096];
    snprintf(at, sizeof at, "%s", f->folder);
    for (;;) {
      struct stat st;
      if (snprintf(out, cap, "%s%s", at, tail) < (int)cap &&
          stat(out, &st) == 0 && S_ISREG(st.st_mode)) {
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
static int find(FILES *f, const char *fl_path, char *out, size_t cap, char *err,
                size_t errlen) {
  const char *want = base_of(fl_path);
  if (!want[0] || !strcmp(want, ".") || !strcmp(want, "..")) {
    snprintf(err, errlen, "no file name");
    return 0;
  }
  for (size_t i = 0; f->zipped && i < f->zip.n; i++) {
    const DAW_ZIP_ENTRY *e = &f->zip.e[i];
    if (strcasecmp(base_of(e->name), want) != 0) {
      continue;
    }
    if (snprintf(out, cap, "%s/samples/%s", f->work, want) >= (int)cap) {
      snprintf(err, errlen, "an odd name");
      return 0;
    }
    struct stat st;
    if (stat(out, &st) == 0 && (uint64_t)st.st_size == e->usize) {
      return 1;
    }
    char dir[4200];
    snprintf(dir, sizeof dir, "%s/samples", f->work);
    if (!daw_file_mkdirs(dir)) {
      snprintf(err, errlen, "%s: %s", dir, strerror(errno));
      return 0;
    }
    return daw_zip_extract(&f->zip, e, out, err, errlen);
  }
  struct stat st;
  if (snprintf(out, cap, "%s/%s", f->folder, want) < (int)cap &&
      stat(out, &st) == 0 && S_ISREG(st.st_mode)) {
    return 1;
  }
  if (rerooted(f, fl_path, out, cap)) {
    return 1;
  }
  snprintf(err, errlen,
           f->zipped ? "not in the zip, nor at its path"
                     : "not beside the .flp, nor at its path");
  return 0;
}

static DAW_SAMPLE *clip(void *user, DAW_PROJECT *p, const char *path, char *err,
                        size_t errlen) {
  FILES *f = user;
  char local[8192];
  if (!find(f, path, local, sizeof local, err, errlen)) {
    return NULL;
  }
  return daw_clip_sample(p, local, f->cache, f->head, err, errlen);
}

static DAW_KEYMAP *keymap(void *user, DAW_PROJECT *p, const char *path,
                          int one_shot, char *err, size_t errlen) {
  FILES *f = user;
  char local[8192];
  if (!find(f, path, local, sizeof local, err, errlen)) {
    return NULL;
  }
  return daw_folder_single(p, local, f->head, one_shot, err, errlen);
}

static DAW_SAMPLE *impulse(void *user, DAW_PROJECT *p, const char *path,
                           int factory, char *err, size_t errlen) {
  (void)user;
  char dir[4096], full[8400];
  if (!factory) {
    return daw_sample_load_ir(p, path, err, errlen);
  }
  if (!daw_impulses_dir(dir, sizeof dir) ||
      snprintf(full, sizeof full, "%s/User/Kilohearts/%s", dir, path) >=
          (int)sizeof full) {
    snprintf(err, errlen, "no Impulses folder");
    return NULL;
  }
  return daw_sample_load_ir(p, full, err, errlen);
}

/* whether f kept a state called name already */
static int kept(const FILES *f, const char *name) {
  for (size_t i = 0; i < f->n_kept; i++) {
    if (strcmp(f->kept[i], name) == 0) {
      return 1;
    }
  }
  return 0;
}

/* name, or the first of "stem 2.ext", "stem 3.ext", ... not kept yet,
 * into out */
static void unique(const FILES *f, const char *name, char *out, size_t cap) {
  snprintf(out, cap, "%s", name);
  const char *dot = strrchr(name, '.');
  const int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
  for (unsigned k = 2; kept(f, out) && k < 100000; k++) {
    snprintf(out, cap, "%.*s %u%s", stem, name, k, name + stem);
  }
}

static char *state(void *user, const char *name, const void *data, size_t len) {
  FILES *f = user;
  char dir[4200], path[8400], err[256], file[600];
  unique(f, name, file, sizeof file);
  char *own = strdup(file);
  char **more = own ? realloc(f->kept, (f->n_kept + 1) * sizeof *more) : NULL;
  if (!more) {
    free(own);
    return NULL;
  }
  f->kept = more;
  f->kept[f->n_kept++] = own;
  snprintf(dir, sizeof dir, "%s/states", f->work);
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
  FILES f = {.work = work, .cache = cache, .head = head};
  snprintf(f.folder, sizeof f.folder, "%s", path);
  char *slash = strrchr(f.folder, '/');
  if (slash) {
    *slash = '\0';
  } else {
    snprintf(f.folder, sizeof f.folder, ".");
  }
  char *data;
  size_t n;
  if (has_ext(path, ".zip")) {
    if (!daw_zip_open(&f.zip, path, err, errlen)) {
      return NULL;
    }
    f.zipped = 1;
    const DAW_ZIP_ENTRY *e = zip_flp(&f.zip, path);
    data = e ? daw_zip_read(&f.zip, e, FLP_MAX, &n, err, errlen) : NULL;
    if (!e) {
      snprintf(err, errlen, "%s: no .flp in it", path);
    }
  } else {
    data =
        daw_file_bytes(path, FLP_MAX, &n, "an FL Studio project", err, errlen);
  }
  DAW_PROJECT *p = NULL;
  if (data && !daw_file_mkdirs(work)) {
    snprintf(err, errlen, "%s: %s", work, strerror(errno));
  } else if (data) {
    DAW_FLP_FILES files = {clip,    keymap,
                           state,   &f,
                           impulse, (flags & DAW_FLP_KEEP_PLUGINS) != 0,
                           map,     (flags & DAW_FLP_LIVE) != 0};
    p = daw_flp_parse(data, n, rate, &files, report, err, errlen);
  }
  free(data);
  for (size_t i = 0; i < f.n_kept; i++) {
    free(f.kept[i]);
  }
  free(f.kept);
  if (f.zipped) {
    daw_zip_close(&f.zip);
  }
  return p;
}
