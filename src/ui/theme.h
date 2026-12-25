#ifndef DAW_UI_THEME_H
#define DAW_UI_THEME_H

#include <stddef.h>

#include "palette.h"

/* Themes (notes/settings.md st2): a look (ctui's, as config.json's "look"
 * has it: a name or an object over one) and the DAW's palette (palette.h:
 * roles by name over the default palette, "#rrggbb" each; "tracks" a list
 * of up to eight). Built-ins compiled in; the user's are the .json files in
 * $XDG_DATA_HOME/ctui-daw/themes/ (~/.local/share/...), named by the file,
 * one of theirs over a built-in of the same name:
 *
 *   {"look": {"base": "nt-dark", "colors": {"accent": "#8a6ad8"}},
 *    "palette": {"bg": "#100c16", "cold": "#8a6ad8",
 *                "tracks": ["#e08a4f", "#d9b84a"]}} */

/* ctui's JSON tree (json/json.h), named only */
typedef struct CTUI_JSON CTUI_JSON;

#define DAW_THEMES 32
#define DAW_THEME_DEFAULT "default"

typedef struct {
  char name[64];
  char path[4096]; /* the user's file, "" for a built-in */
} DAW_THEME_ENTRY;

/* the built-ins, then the user's (sorted by name): their count, at most
 * cap */
int daw_theme_list(DAW_THEME_ENTRY *out, int cap);
/* the user's themes' folder (made or not): 1, 0 with no home */
int daw_theme_dir(char *out, size_t cap);

/* theme name into `palette` (over the default palette) and *look (a copy of its
 * "look", NULL when it has none; ctui_json_free() it): 1, or 0 with why in
 * err (`palette` and *look untouched) */
int daw_theme_load(const char *name, DAW_UI_PALETTE *palette, CTUI_JSON **look,
                   char *err, size_t cap);
/* a theme's text parsed the same way (what daw_theme_load does with the
 * file's) */
int daw_theme_parse(const char *text, DAW_UI_PALETTE *palette, CTUI_JSON **look,
                    char *err, size_t cap);

#endif
