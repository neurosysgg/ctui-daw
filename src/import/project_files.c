#define _POSIX_C_SOURCE 200809L

/* The project's files (d3a): what's a project, its folder saved and
 * loaded, peeked at for the Projects view. The reading and writing of
 * its text are project.c's and project_write.c's. */

#include "project.h"
#include "project_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "files.h"
#include "os/os.h"
#include "json/json.h"

int daw_project_is(const char *path, char *dir, size_t cap) {
  struct stat st;
  char file[4200];
  size_t n = strlen(path);
  while (n > 1 && path[n - 1] == '/') {
    n--;
  }
  const size_t name = strlen(FILE_NAME);
  if (n > name && path[n - name - 1] == '/' &&
      !strncmp(path + n - name, FILE_NAME, name)) {
    snprintf(dir, cap, "%.*s", (int)(n - name - 1), path);
  } else {
    snprintf(dir, cap, "%.*s", (int)n, path);
  }
  snprintf(file, sizeof file, "%s/%s", dir, FILE_NAME);
  return !stat(file, &st) && S_ISREG(st.st_mode);
}

int daw_folder_used(const char *path) {
  DAW_OS_DIR *d = daw_os_opendir(path);
  if (!d) {
    return 0;
  }
  const DAW_OS_DIRENT *e;
  int used = 0;
  while (!used && (e = daw_os_readdir(d))) {
    used = strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
  }
  daw_os_closedir(d);
  return used;
}

/* the plugins' state files neither the project's text nor the one saved
 * before it (project.json.bak: "one step back") names removed; that one
 * can't be read: none */
static void prune_states(const char *dir, const char *text, const char *bak) {
  char why[256];
  char *before = daw_file_text(bak, MAX_TEXT, "a project", why, sizeof why);
  if (!before && !access(bak, F_OK)) {
    return;
  }
  char folder[4096];
  snprintf(folder, sizeof folder, "%s/%s", dir, PLUGINS);
  DAW_OS_DIR *dp = daw_os_opendir(folder);
  const DAW_OS_DIRENT *e;
  while (dp && (e = daw_os_readdir(dp))) {
    size_t n = strlen(e->d_name), x = strlen(STATE_EXT);
    char quoted[600], file[4096 + 300];
    if (n <= x || strcmp(e->d_name + n - x, STATE_EXT) ||
        n > sizeof quoted - sizeof PLUGINS - 4) {
      continue;
    }
    snprintf(quoted, sizeof quoted, "\"%s/%s\"", PLUGINS, e->d_name);
    if (!strstr(text, quoted) && !(before && strstr(before, quoted))) {
      snprintf(file, sizeof file, "%s/%s", folder, e->d_name);
      remove(file);
    }
  }
  if (dp) {
    daw_os_closedir(dp);
  }
  free(before);
}

int daw_project_save(const DAW_PROJECT *p, const char *dir, char *err,
                     size_t errlen) {
  char file[4200];
  if (snprintf(file, sizeof file, "%s/%s", dir, FILE_NAME) >=
      (int)sizeof file) {
    snprintf(err, errlen, "the path is too long");
    return 0;
  }
  if (!daw_file_mkdirs(dir)) {
    snprintf(err, errlen, "%s: %s", dir, strerror(errno));
    return 0;
  }
  char *text = daw_project_text(p, dir, err, errlen);
  if (!text) {
    return 0;
  }
  if (strlen(text) > MAX_TEXT) {
    snprintf(err, errlen, "the project's text is past what can be read back");
    free(text);
    return 0;
  }
  /* the last one saved, for a hand to take back */
  struct stat st;
  char bak[4200 + 8];
  snprintf(bak, sizeof bak, "%s.bak", file);
  int ok = stat(file, &st) || daw_file_copy(file, bak, err, errlen);
  ok = ok && daw_file_put(file, text, err, errlen);
  if (ok) {
    prune_states(dir, text, bak);
  }
  free(text);
  return ok;
}

int daw_project_peek(const char *dir, DAW_PROJECT_INFO *out, char *err,
                     size_t errlen) {
  char file[4200];
  snprintf(file, sizeof file, "%s/%s", dir, FILE_NAME);
  char *text = daw_file_text(file, MAX_TEXT, "a project", err, errlen);
  if (!text) {
    return 0;
  }
  char why[256] = "";
  CTUI_JSON *v = ctui_json_parse(text, why, sizeof why);
  free(text);
  if (!v ||
      strcmp(ctui_json_str(ctui_json_get(v, "ctui-daw"), ""), "project")) {
    snprintf(err, errlen, "%s: not a project", file);
    ctui_json_free(v);
    return 0;
  }
  *out = (DAW_PROJECT_INFO){0};
  out->rate = ctui_json_uint(ctui_json_get(v, "rate"), 48000);
  out->length = ctui_json_llong(ctui_json_get(v, "length"), 0);
  const CTUI_JSON *tempo = ctui_json_get(v, "tempo");
  const int n = tempo && tempo->type == CTUI_JSON_ARRAY ? tempo->count : 0;
  double frames = 0;
  for (int i = 0; i < n; i++) {
    const CTUI_JSON *seg = &tempo->items[i];
    const DAW_TEMPO t = {
        strtoull(ctui_json_str(ctui_json_get(seg, "num"), "0"), NULL, 10),
        strtoull(ctui_json_str(ctui_json_get(seg, "den"), "0"), NULL, 10)};
    if (!t.num || !t.den) {
      continue;
    }
    const int64_t from = ctui_json_llong(ctui_json_get(seg, "tick"), 0);
    int64_t to =
        i + 1 < n
            ? ctui_json_llong(ctui_json_get(&tempo->items[i + 1], "tick"), 0)
            : out->length;
    to = to < out->length ? to : out->length;
    if (i == 0) {
      out->bpm_milli = daw_tempo_bpm_milli(t, out->rate);
      out->beats = ctui_json_uint(ctui_json_get(seg, "beats"), 4);
    }
    if (to > from) {
      frames += (double)t.num / (double)t.den * (double)(to - from);
    }
  }
  out->seconds = out->rate ? frames / out->rate : 0;
  const CTUI_JSON *tracks = ctui_json_get(v, "tracks");
  for (int i = 0;
       tracks && tracks->type == CTUI_JSON_ARRAY && i < tracks->count; i++) {
    out->tracks++;
    const CTUI_JSON *c = ctui_json_get(&tracks->items[i], "clips");
    out->clips += c && c->type == CTUI_JSON_ARRAY ? (size_t)c->count : 0;
  }
  ctui_json_free(v);
  return 1;
}

DAW_PROJECT *daw_project_load(const char *path, uint64_t head, char *err,
                              size_t errlen, char *warn, size_t warnlen) {
  char dir[4096], file[4200];
  if (!daw_project_is(path, dir, sizeof dir)) {
    snprintf(err, errlen, "%s: no %s in it", path, FILE_NAME);
    return NULL;
  }
  snprintf(file, sizeof file, "%s/%s", dir, FILE_NAME);
  char *text = daw_file_text(file, MAX_TEXT, "a project", err, errlen);
  if (!text) {
    return NULL;
  }
  DAW_PROJECT *p =
      daw_project_parse(text, dir, head, err, errlen, warn, warnlen);
  free(text);
  return p;
}
