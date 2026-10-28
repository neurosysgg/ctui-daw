#ifndef DAW_UI_BROWSER_H
#define DAW_UI_BROWSER_H

#include <stddef.h>

/* The browser pane's logic (d2e; the user's call): places, then folders
 * listed -- subfolders first, then the audio files, SFZ instruments and
 * presets (.json), each by name ignoring case, hidden ones left out -- a
 * cursor through them, kept in view. No drawing (screen.c draws it, the
 * suites check it); reading folders is all it does. */

#define DAW_BROWSER_PLACES 16

typedef enum {
  DAW_BROWSER_PLACE, /* the top level's */
  DAW_BROWSER_UP,    /* ".." */
  DAW_BROWSER_DIR,
  DAW_BROWSER_AUDIO,
  DAW_BROWSER_SFZ,
  DAW_BROWSER_PRESET, /* a .json: a device's preset (import/preset.h) */
  /* a .dawproject (d3e), an .flp or FL's zip of one (fl1): imported as a
   * new project */
  DAW_BROWSER_PROJECT,
  DAW_BROWSER_PLUGIN, /* a VST3 plugin (d6c): its id the entry's */
} DAW_BROWSER_KIND;

typedef struct {
  char *name; /* shown; a place's its own name */
  DAW_BROWSER_KIND kind;
  const char *id; /* a plugin's (DAW_BROWSER_PLUGIN): its class id */
} DAW_BROWSER_ENTRY;

/* the plugins the Plugins place lists (the user's call, d6c: Ableton's
 * Plug-Ins -- Instruments / Effects, the vendor, the plugin), the
 * caller's (io/plugins/plugins.c's list, as the screen hands it over) */
typedef struct {
  const char *name, *vendor, *id;
  int instrument;
} DAW_BROWSER_PLUGIN_INFO;

/* the Plugins place's path: not a folder, the plugins listed under it as
 * "vst3:Instruments/VENDOR" */
#define DAW_BROWSER_PLUGINS "vst3:"

typedef struct {
  char path[4096]; /* the folder listed; "" the places */
  DAW_BROWSER_ENTRY *e;
  size_t n, cap;
  int cursor, scroll;
  int n_places;
  char place_name[DAW_BROWSER_PLACES][64];
  char place_path[DAW_BROWSER_PLACES][1024];
  const DAW_BROWSER_PLUGIN_INFO *plugins;
  size_t n_plugins;
} DAW_BROWSER;

/* at the places: home (and ~/Music when there is one) */
void daw_browser_init(DAW_BROWSER *b);
void daw_browser_free(DAW_BROWSER *b);

/* a place more (a config's); 0 when full or path isn't a folder (or
 * DAW_BROWSER_PLUGINS) */
int daw_browser_add_place(DAW_BROWSER *b, const char *name, const char *path);

/* the plugins the Plugins place shows (kept, not copied); a list under
 * it shown again from them */
void daw_browser_set_plugins(DAW_BROWSER *b,
                             const DAW_BROWSER_PLUGIN_INFO *plugins, size_t n);

/* path listed ("" the places), the cursor on its first entry -- or on
 * select's name when it's there (coming back up); 0 if it won't open */
int daw_browser_open(DAW_BROWSER *b, const char *path, const char *select);

/* the cursor moved by delta, kept in the list and in rows rows of view */
void daw_browser_move(DAW_BROWSER *b, int delta, int rows);

/* the entry under the cursor as a full path into buf ("" for the
 * places' list itself); its kind, or -1 when the list is empty */
int daw_browser_selected(const DAW_BROWSER *b, char *buf, size_t cap);

/* Enter on the cursor: a place, a folder or ".." opened (1); a file left
 * to the caller (0, its path in buf); -1 nothing there */
int daw_browser_enter(DAW_BROWSER *b, char *buf, size_t cap);

/* the folder above (at a place's own folder: the places), the cursor
 * on where it came from */
void daw_browser_up(DAW_BROWSER *b);

#endif
