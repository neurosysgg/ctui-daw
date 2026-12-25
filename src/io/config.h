#ifndef DAW_IO_CONFIG_H
#define DAW_IO_CONFIG_H

#include <stddef.h>

/* ctui's JSON tree (json/json.h), named only: the command line includes
 * this without ctui on its path */
typedef struct CTUI_JSON CTUI_JSON;

/* The config file (docs/config.md; notes/settings.md st1): read once,
 * its keys looked up in memory, and written back a key at a time by the
 * settings -- in place (ctui's jsonedit: the member's bytes only, the
 * user's comments and layout kept), the old file kept as config.json.bak.
 * A file that doesn't parse is never written over: a change stays the
 * session's (the value held beside the file's).
 *
 * Read and written from the UI thread (the screen's, a command's main). */

#define DAW_CONFIG_HELD 32

typedef struct {
  char path[4096];
  char *text;      /* the file's, NULL when there's none */
  CTUI_JSON *v;    /* text parsed: NULL when missing or broken */
  char error[320]; /* why it didn't parse, "" otherwise */
  /* changes that couldn't go into the file (it's broken, or a write
   * failed): the session's, looked up before the file */
  struct {
    char key[48];
    CTUI_JSON *v; /* NULL: back to the default */
  } held[DAW_CONFIG_HELD];
  int n_held;
} DAW_CONFIG;

/* path read into `config`: 1 (a missing file is an empty config), 0 when it
 * doesn't parse (why in config->error; its keys read as missing) */
int daw_config_load(DAW_CONFIG *config, const char *path);
void daw_config_free(DAW_CONFIG *config);

/* key's value, NULL when it isn't set */
const CTUI_JSON *daw_config_get(const DAW_CONFIG *config, const char *key);
/* key set at all (not a default) */
int daw_config_has(const DAW_CONFIG *config, const char *key);
double daw_config_number(const DAW_CONFIG *config, const char *key,
                         double fallback);
int daw_config_bool(const DAW_CONFIG *config, const char *key, int fallback);
const char *daw_config_str(const DAW_CONFIG *config, const char *key,
                           const char *fallback);

/* key set to `value` (NULL: removed, the default again; "a.b": a's member b, a
 * made when missing) and the file written
 * (made, its folder too, when there was none): 1, or 0 with why in err
 * -- the change then held for the session */
int daw_config_set(DAW_CONFIG *config, const char *key, const CTUI_JSON *value,
                   char *err, size_t cap);
int daw_config_set_number(DAW_CONFIG *config, const char *key, double n,
                          char *err, size_t cap);
int daw_config_set_bool(DAW_CONFIG *config, const char *key, int b, char *err,
                        size_t cap);
int daw_config_set_str(DAW_CONFIG *config, const char *key, const char *text,
                       char *err, size_t cap);

/* $XDG_CONFIG_HOME/APP/config.json (else ~/.config/...): 1, 0 with no
 * home */
int daw_config_path(const char *app, char *out, size_t cap);

/* ctui-daw's own, loaded on the first call; the desktop shell's
 * (ctui-wm's: `look` and `browser.places` when ours has none),
 * read only */
DAW_CONFIG *daw_config_user(void);
const DAW_CONFIG *daw_config_shell(void);

#endif
