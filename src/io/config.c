#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "import/files.h"
#include "os/os.h"
#include "json/json.h"
#include "json/jsonedit.h"

int daw_config_path(const char *app, char *out, size_t cap) {
  char dir[3900];
  if (!daw_os_folder(DAW_OS_CONFIG, dir, sizeof dir)) {
    return 0;
  }
  snprintf(out, cap, "%s/%s/config.json", dir, app);
  return 1;
}

static void unload(DAW_CONFIG *c) {
  free(c->text);
  ctui_json_free(c->v);
  c->text = NULL;
  c->v = NULL;
  c->error[0] = '\0';
}

static int parse(DAW_CONFIG *c) {
  char err[256];
  c->v = ctui_json_parse(c->text, err, sizeof err);
  if (!c->v) {
    snprintf(c->error, sizeof c->error, "%.300s", err);
    return 0;
  }
  if (c->v->type != CTUI_JSON_OBJECT) {
    ctui_json_free(c->v);
    c->v = NULL;
    snprintf(c->error, sizeof c->error, "not a JSON object");
    return 0;
  }
  return 1;
}

int daw_config_load(DAW_CONFIG *c, const char *path) {
  memset(c, 0, sizeof *c);
  snprintf(c->path, sizeof c->path, "%s", path);
  char err[256];
  c->text = ctui_json_edit_load(path, err, sizeof err);
  return !c->text || parse(c);
}

void daw_config_free(DAW_CONFIG *c) {
  unload(c);
  for (int i = 0; i < c->n_held; i++) {
    ctui_json_free(c->held[i].v);
  }
  c->n_held = 0;
}

static int held_at(const DAW_CONFIG *c, const char *key) {
  for (int i = 0; i < c->n_held; i++) {
    if (!strcmp(c->held[i].key, key)) {
      return i;
    }
  }
  return -1;
}

const CTUI_JSON *daw_config_get(const DAW_CONFIG *c, const char *key) {
  const int h = held_at(c, key);
  return h >= 0 ? c->held[h].v : ctui_json_get(c->v, key);
}

int daw_config_has(const DAW_CONFIG *c, const char *key) {
  return daw_config_get(c, key) != NULL;
}

double daw_config_number(const DAW_CONFIG *c, const char *key,
                         double fallback) {
  return ctui_json_num(daw_config_get(c, key), fallback);
}

int daw_config_bool(const DAW_CONFIG *c, const char *key, int fallback) {
  return ctui_json_bool(daw_config_get(c, key), fallback);
}

const char *daw_config_str(const DAW_CONFIG *c, const char *key,
                           const char *fallback) {
  return ctui_json_str(daw_config_get(c, key), fallback);
}

/* v's own copy (written and read back): NULL for NULL */
static CTUI_JSON *copy(const CTUI_JSON *v) {
  if (!v) {
    return NULL;
  }
  CTUI_BUF b = {0};
  ctui_json_write(&b, v);
  char err[64];
  CTUI_JSON *out = b.s ? ctui_json_parse(b.s, err, sizeof err) : NULL;
  free(b.s);
  return out;
}

/* the change kept for the session: 1, 0 when there's no room */
static int hold(DAW_CONFIG *c, const char *key, const CTUI_JSON *v) {
  int h = held_at(c, key);
  if (h < 0) {
    if (c->n_held >= DAW_CONFIG_HELD || strlen(key) >= sizeof c->held[0].key) {
      return 0;
    }
    h = c->n_held++;
    snprintf(c->held[h].key, sizeof c->held[h].key, "%s", key);
    c->held[h].v = NULL;
  }
  ctui_json_free(c->held[h].v);
  c->held[h].v = copy(v);
  return 1;
}

static void unhold(DAW_CONFIG *c, const char *key) {
  const int h = held_at(c, key);
  if (h >= 0) {
    ctui_json_free(c->held[h].v);
    c->held[h] = c->held[--c->n_held];
  }
}

/* the file's folder made when missing */
static void make_folder(const char *path) {
  char dir[4096];
  snprintf(dir, sizeof dir, "%s", path);
  char *slash = strrchr(dir, '/');
  if (slash && slash != dir) {
    *slash = '\0';
    daw_file_mkdirs(dir);
  }
}

int daw_config_set(DAW_CONFIG *c, const char *key, const CTUI_JSON *v,
                   char *err, size_t cap) {
  if (c->error[0] || !c->path[0]) {
    hold(c, key, v);
    if (c->path[0]) {
      snprintf(err, cap,
               "%.200s doesn't parse (%.200s): changed for this "
               "session only",
               c->path, c->error);
    } else {
      snprintf(err, cap,
               "no config folder (no home): changed for this "
               "session only");
    }
    return 0;
  }
  char parts[sizeof c->held[0].key];
  const char *path[5] = {key, NULL};
  if (strchr(key, '.') && strlen(key) < sizeof parts) {
    snprintf(parts, sizeof parts, "%s", key); /* "keys.save": a member's */
    int n = 0;
    for (char *at = parts; at && n < 4; n++) {
      path[n] = at;
      at = strchr(at, '.');
      if (at) {
        *at++ = '\0';
      }
    }
    path[n] = NULL;
  }
  const char *text = c->text ? c->text : "{\n}\n";
  char why[256];
  char *next = v ? ctui_json_edit_set(text, path, v, why, sizeof why)
                 : ctui_json_edit_remove(text, path, why, sizeof why);
  if (next) {
    make_folder(c->path);
    if (ctui_json_edit_save(c->path, next, why, sizeof why) != 0) {
      free(next);
      next = NULL;
    }
  }
  if (!next) {
    hold(c, key, v);
    snprintf(err, cap, "%.300s: changed for this session only", why);
    return 0;
  }
  unload(c);
  c->text = next;
  parse(c);
  unhold(c, key);
  return 1;
}

int daw_config_set_number(DAW_CONFIG *c, const char *key, double n, char *err,
                          size_t cap) {
  const CTUI_JSON v = {.type = CTUI_JSON_NUMBER, .number = n};
  return daw_config_set(c, key, &v, err, cap);
}

int daw_config_set_bool(DAW_CONFIG *c, const char *key, int b, char *err,
                        size_t cap) {
  const CTUI_JSON v = {.type = CTUI_JSON_BOOL, .boolean = b != 0};
  return daw_config_set(c, key, &v, err, cap);
}

int daw_config_set_str(DAW_CONFIG *c, const char *key, const char *s, char *err,
                       size_t cap) {
  const CTUI_JSON v = {.type = CTUI_JSON_STRING, .string = (char *)s};
  return daw_config_set(c, key, &v, err, cap);
}

static DAW_CONFIG user, shell;
static int user_read, shell_read;

DAW_CONFIG *daw_config_user(void) {
  if (!user_read) {
    char path[4096] = "";
    user_read = 1;
    if (daw_config_path("ctui-daw", path, sizeof path)) {
      daw_config_load(&user, path);
    } else {
      memset(&user, 0, sizeof user);
    }
  }
  return &user;
}

const DAW_CONFIG *daw_config_shell(void) {
  if (!shell_read) {
    char path[4096] = "";
    shell_read = 1;
    if (daw_config_path("ctui-wm", path, sizeof path)) {
      daw_config_load(&shell, path);
    } else {
      memset(&shell, 0, sizeof shell);
    }
  }
  return &shell;
}
