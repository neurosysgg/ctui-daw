#ifndef DAW_UI_RECENT_H
#define DAW_UI_RECENT_H

#include <stddef.h>
#include <stdint.h>

/* Recent projects (notes/settings.md st4): the last DAW_RECENT_MAX opened
 * or saved from the screen, newest first, in
 * $XDG_STATE_HOME/ctui-daw/recent.json (~/.local/state/...):
 *
 *   {"recent": [{"path": "/home/me/Music/ctui-daw/song", "name": "song",
 *                "when": 1798000000}, ...]}
 *
 * A project's folder each (an import or a package opened is the folder it
 * went into). Read and written whole from the UI thread; each change reads
 * the file again first, so two sessions' opens both stay. */

#define DAW_RECENT_MAX 20

typedef struct {
  char name[256];
  char path[4096];
  int64_t when; /* opened or saved, seconds since 1970 */
  int missing;  /* daw_recent_check(): no project there now */
} DAW_RECENT_ENTRY;

typedef struct {
  DAW_RECENT_ENTRY e[DAW_RECENT_MAX];
  int n;
} DAW_RECENT;

/* the file's path: 1, 0 with no home */
int daw_recent_file(char *out, size_t cap);

/* text (recent.json's) into `recent`: 1, or 0 when it doesn't parse (`recent`
 * empty); entries without a path skipped, past DAW_RECENT_MAX dropped */
int daw_recent_parse(DAW_RECENT *recent, const char *text);
/* `recent` as recent.json's text (malloc'd; NULL out of memory) */
char *daw_recent_text(const DAW_RECENT *recent);

/* path (the file's: daw_recent_file()) read into `recent`: a missing or broken
 * file is an empty list */
void daw_recent_load(DAW_RECENT *recent, const char *path);
/* `recent` written to path (its folder made): 1, 0 with why in err */
int daw_recent_save(const DAW_RECENT *recent, const char *path, char *err,
                    size_t cap);

/* path put first (named name, at when), an earlier entry of it taken
 * out, the oldest dropped past DAW_RECENT_MAX */
void daw_recent_add(DAW_RECENT *recent, const char *path, const char *name,
                    int64_t when);
/* entry i taken out */
void daw_recent_drop(DAW_RECENT *recent, int i);
/* each entry's missing set: whether its folder holds a project no more */
void daw_recent_check(DAW_RECENT *recent);

/* the file read, path added and written back: what the screen does on an
 * open or a save (1, 0 with why in err) */
int daw_recent_note(const char *path, const char *name, int64_t when, char *err,
                    size_t cap);

#endif
