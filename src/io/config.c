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

static void unload(DAW_CONFIG *config) {
  free(config->text);
  ctui_json_free(config->v);
  config->text = NULL;
  config->v = NULL;
  config->error[0] = '\0';
}

static int parse(DAW_CONFIG *config) {
  char err[256];
  config->v = ctui_json_parse(config->text, err, sizeof err);

  if (!config->v) {
    snprintf(config->error, sizeof config->error, "%.300s", err);
    return 0;
  }

  if (config->v->type != CTUI_JSON_OBJECT) {
    ctui_json_free(config->v);
    config->v = NULL;
    snprintf(config->error, sizeof config->error, "not a JSON object");

    return 0;
  }

  return 1;
}

int daw_config_load(DAW_CONFIG *config, const char *path) {
  memset(config, 0, sizeof *config);
  snprintf(config->path, sizeof config->path, "%s", path);
  char err[256];

  config->text = ctui_json_edit_load(path, err, sizeof err);
  return !config->text || parse(config);
}

void daw_config_free(DAW_CONFIG *config) {
  unload(config);
  for (int i = 0; i < config->n_held; i++) {
    ctui_json_free(config->held[i].v);
  }

  config->n_held = 0;
}

static int held_at(const DAW_CONFIG *config, const char *key) {
  for (int i = 0; i < config->n_held; i++) {
    if (!strcmp(config->held[i].key, key)) {
      return i;
    }
  }

  return -1;
}

const CTUI_JSON *daw_config_get(const DAW_CONFIG *config, const char *key) {
  const int h = held_at(config, key);
  return h >= 0 ? config->held[h].v : ctui_json_get(config->v, key);
}

int daw_config_has(const DAW_CONFIG *config, const char *key) {
  return daw_config_get(config, key) != NULL;
}

double daw_config_number(const DAW_CONFIG *config, const char *key,
                         double fallback) {
  return ctui_json_num(daw_config_get(config, key), fallback);
}

int daw_config_bool(const DAW_CONFIG *config, const char *key, int fallback) {
  return ctui_json_bool(daw_config_get(config, key), fallback);
}

const char *daw_config_str(const DAW_CONFIG *config, const char *key,
                           const char *fallback) {
  return ctui_json_str(daw_config_get(config, key), fallback);
}

/* `value`'s own copy (written and read back): NULL for NULL */
static CTUI_JSON *copy(const CTUI_JSON *value) {
  if (!value) {
    return NULL;
  }

  CTUI_BUF buf = {0};
  ctui_json_write(&buf, value);
  char err[64];
  CTUI_JSON *out = buf.s ? ctui_json_parse(buf.s, err, sizeof err) : NULL;

  free(buf.s);
  return out;
}

/* the change kept for the session: 1, 0 when there's no room */
static int hold(DAW_CONFIG *config, const char *key, const CTUI_JSON *value) {
  int h = held_at(config, key);
  if (h < 0) {
    if (config->n_held >= DAW_CONFIG_HELD ||
        strlen(key) >= sizeof config->held[0].key) {
      return 0;
    }

    h = config->n_held++;
    snprintf(config->held[h].key, sizeof config->held[h].key, "%s", key);
    config->held[h].v = NULL;
  }

  ctui_json_free(config->held[h].v);
  config->held[h].v = copy(value);
  return 1;
}

static void unhold(DAW_CONFIG *config, const char *key) {
  const int h = held_at(config, key);
  if (h >= 0) {
    ctui_json_free(config->held[h].v);
    config->held[h] = config->held[--config->n_held];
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

int daw_config_set(DAW_CONFIG *config, const char *key, const CTUI_JSON *value,
                   char *err, size_t cap) {
  if (config->error[0] || !config->path[0]) {
    hold(config, key, value);
    if (config->path[0]) {
      snprintf(err, cap,
               "%.200s doesn't parse (%.200s): changed for this "
               "session only",
               config->path, config->error);
    }

    else {
      snprintf(err, cap,
               "no config folder (no home): changed for this "
               "session only");
    }

    return 0;
  }

  char parts[sizeof config->held[0].key];
  const char *path[5] = {key, NULL};

  if (strchr(key, '.') && strlen(key) < sizeof parts) {
    snprintf(parts, sizeof parts, "%s", key); /* "keys.save": a member's */
    int count = 0;

    for (char *at = parts; at && count < 4; count++) {
      path[count] = at;
      at = strchr(at, '.');

      if (at) {
        *at++ = '\0';
      }
    }

    path[count] = NULL;
  }

  const char *text = config->text ? config->text : "{\n}\n";
  char why[256];
  char *next = value ? ctui_json_edit_set(text, path, value, why, sizeof why)
                     : ctui_json_edit_remove(text, path, why, sizeof why);

  if (next) {
    make_folder(config->path);
    if (ctui_json_edit_save(config->path, next, why, sizeof why) != 0) {
      free(next);
      next = NULL;
    }
  }

  if (!next) {
    hold(config, key, value);
    snprintf(err, cap, "%.300s: changed for this session only", why);
    return 0;
  }

  unload(config);
  config->text = next;
  parse(config);
  unhold(config, key);

  return 1;
}

int daw_config_set_number(DAW_CONFIG *config, const char *key, double n,
                          char *err, size_t cap) {
  const CTUI_JSON value = {.type = CTUI_JSON_NUMBER, .number = n};
  return daw_config_set(config, key, &value, err, cap);
}

int daw_config_set_bool(DAW_CONFIG *config, const char *key, int b, char *err,
                        size_t cap) {
  const CTUI_JSON value = {.type = CTUI_JSON_BOOL, .boolean = b != 0};
  return daw_config_set(config, key, &value, err, cap);
}

int daw_config_set_str(DAW_CONFIG *config, const char *key, const char *text,
                       char *err, size_t cap) {
  const CTUI_JSON value = {.type = CTUI_JSON_STRING, .string = (char *)text};
  return daw_config_set(config, key, &value, err, cap);
}

static DAW_CONFIG user, shell;
static int user_read, shell_read;

DAW_CONFIG *daw_config_user(void) {
  if (!user_read) {
    char path[4096] = "";
    user_read = 1;

    if (daw_config_path("ctui-daw", path, sizeof path)) {
      daw_config_load(&user, path);
    }

    else {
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
    }

    else {
      memset(&shell, 0, sizeof shell);
    }
  }

  return &shell;
}
