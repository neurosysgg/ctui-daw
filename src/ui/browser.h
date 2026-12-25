#ifndef DAW_UI_BROWSER_H
#define DAW_UI_BROWSER_H

#include <stddef.h>

#include "import/library.h"

/* The browser pane's logic (d2e; decided): places, then folders
 * listed -- subfolders first, then the audio files, SFZ instruments,
 * presets (.json) and SysEx (.syx), each by name ignoring case, hidden ones
 * left out -- a cursor through them, kept in view. No drawing (screen.c draws
 * it, the suites check it); reading folders is all it does. */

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
  /* the library (l1): a ctui-daw project's folder, opened as its tracks;
   * inside it a track (a group, a return; Enter imports it, its devices
   * to the right), a device (Enter builds it into the chain in focus), a
   * rack (the same; its chains to the right), a rack's chain or the
   * master's (opened) */
  DAW_BROWSER_SONG,
  DAW_BROWSER_TRACK,
  DAW_BROWSER_DEVICE,
  DAW_BROWSER_RACK,
  DAW_BROWSER_CHAIN,
  /* the Library place (l5): what recurs through the projects, a
   * candidate's uses to the right of it; what to do when nothing's
   * scanned */
  DAW_BROWSER_CANDIDATE,
  DAW_BROWSER_USE,
  DAW_BROWSER_NOTE,
  DAW_BROWSER_SYSEX, /* a .syx (m5b): Enter sends it to a synth */
  DAW_BROWSER_MIDI,  /* a MIDI file (m6): Enter puts it into the song */
} DAW_BROWSER_KIND;

typedef struct {
  char *name; /* shown; a place's its own name */
  DAW_BROWSER_KIND kind;
  const char *id; /* a plugin's (DAW_BROWSER_PLUGIN): its class id */
  /* inside a project: its index there (a track's, -1 the master; a
   * device's, a chain's), a track's groups above it */
  int index, depth;
} DAW_BROWSER_ENTRY;

/* the plugins the Plugins place lists (decided, d6c: Ableton's
 * Plug-Ins -- Instruments / Effects, the vendor, the plugin), the
 * caller's (io/plugins/plugins.c's list, as the screen hands it over) */
typedef struct {
  const char *name, *vendor, *id;
  int instrument;
  const char *sub; /* its VST3 subcategories (the picker's category) */
  int midi;        /* a note effect (m8b): a MIDI effect */
} DAW_BROWSER_PLUGIN_INFO;

/* the Plugins place's path: not a folder, the plugins listed under it as
 * "vst3:Instruments/VENDOR" */
#define DAW_BROWSER_PLUGINS "vst3:"

/* the Library place's path: "library:Racks" a kind's candidates, best
 * first, "library:Racks/12" the uses of that candidate (import/library.h) */
#define DAW_BROWSER_LIBRARY "library:"

/* inside a project: "DIR" DAW_BROWSER_INSIDE "AT", AT what
 * import/project.h's daw_project_outline takes ("" its tracks, "3" track
 * 3's devices, "3/0" device 0's chains, ...) */
#define DAW_BROWSER_INSIDE "/project.json:"

/* where path is inside a project: its AT (after the separator), the
 * project's folder's length in *dir_len; NULL when it isn't */
const char *daw_browser_inside(const char *path, size_t *dir_len);

/* the files under a folder, for a search (a walk: the loader's) */
typedef struct {
  char **path; /* from the folder searched; absolute over the places */
  uint8_t *kind;
  size_t n;
} DAW_BROWSER_INDEX;

/* at most this many files indexed, and results listed */
#define DAW_BROWSER_INDEX_MAX 300000
#define DAW_BROWSER_RESULTS 2000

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
  const DAW_LIBRARY *library; /* the Library place's: the caller's */
  /* a search (/): what's under path listed in its place, by the words of
   * query, the folder's list back once it ends; index NULL while the walk
   * is still going */
  int searching;
  char query[128];
  DAW_BROWSER_INDEX *index;
} DAW_BROWSER;

/* at the places: home (and ~/Music when there is one) */
void daw_browser_init(DAW_BROWSER *browser);
void daw_browser_free(DAW_BROWSER *browser);

/* a place more (a config's); 0 when full or path isn't a folder (or
 * DAW_BROWSER_PLUGINS) */
int daw_browser_add_place(DAW_BROWSER *browser, const char *name,
                          const char *path);

/* the plugins the Plugins place shows (kept, not copied); a list under
 * it shown again from them */
void daw_browser_set_plugins(DAW_BROWSER *browser,
                             const DAW_BROWSER_PLUGIN_INFO *plugins,
                             size_t count);

/* the scan the Library place shows (kept, not copied; NULL none); its
 * list shown again from it */
void daw_browser_set_library(DAW_BROWSER *browser, const DAW_LIBRARY *library);

/* the candidate the cursor is on or in; NULL elsewhere */
const DAW_LIB_CANDIDATE *daw_browser_candidate(const DAW_BROWSER *browser);

/* path listed ("" the places), the cursor on its first entry -- or on
 * select's name when it's there (coming back up); 0 if it won't open */
int daw_browser_open(DAW_BROWSER *browser, const char *path,
                     const char *select);

/* the files under roots' folders, hidden ones and project folders left
 * out, links to folders not followed; names from the folder with one
 * root, whole with several. cancelled (may be NULL) stops it */
DAW_BROWSER_INDEX *daw_browser_index(const char *const *roots, size_t count,
                                     const _Atomic int *cancelled);
void daw_browser_index_free(DAW_BROWSER_INDEX *index_of);
/* a search begun over the folder listed; 0 where there's no walking it
 * (the Plugins and Library places, inside a project) */
int daw_browser_search_begin(DAW_BROWSER *browser);
/* the walk's result (taken; freed if the search has ended) */
void daw_browser_search_index(DAW_BROWSER *browser,
                              DAW_BROWSER_INDEX *index_of);
/* the list: names holding every word of query, any case */
void daw_browser_search(DAW_BROWSER *browser, const char *query);
/* the folder's own list back */
void daw_browser_search_end(DAW_BROWSER *browser);

/* the cursor moved by delta, kept in the list and in rows rows of view */
void daw_browser_move(DAW_BROWSER *browser, int delta, int rows);

/* the entry under the cursor as a full path into buf ("" for the
 * places' list itself); its kind, or -1 when the list is empty */
int daw_browser_selected(const DAW_BROWSER *browser, char *buf, size_t cap);

/* Enter on the cursor: a place, a folder or ".." opened (1); a file left
 * to the caller (0, its path in buf); -1 nothing there */
int daw_browser_enter(DAW_BROWSER *browser, char *buf, size_t cap);

/* the folder above (at a place's own folder: the places), the cursor
 * on where it came from */
void daw_browser_up(DAW_BROWSER *browser);

/* right on the cursor: into a folder, a place, a project, a track's
 * devices, a rack's chains, a chain (1); 0 when it has no inside */
int daw_browser_into(DAW_BROWSER *browser);

#endif
