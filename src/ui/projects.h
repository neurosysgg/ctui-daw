#ifndef DAW_PROJECTS_H
#define DAW_PROJECTS_H

#include <stddef.h>
#include <stdint.h>

#include "import/project.h"

/* The Projects view's logic (session 90; decided: a simple
 * project browser, a "deep" view later): the projects in the projects
 * folder (config.json's "projects", ~/Music/ctui-daw by default), a
 * row each -- a project's folder (its tempo, length, tracks, size, when
 * it was saved, whether its package beside it is up to date), a package
 * with no folder beside it (opened, it's unpacked there), a folder of
 * projects (a group: an EP's, entered). Groups first, then the newest
 * saved first or by name. */

typedef enum {
  DAW_PROJ_GROUP,   /* a folder holding projects */
  DAW_PROJ_FOLDER,  /* a project's folder */
  DAW_PROJ_PACKAGE, /* a package alone */
} DAW_PROJ_KIND;

typedef struct {
  char name[256];
  char path[4096]; /* the folder's, a package alone's */
  DAW_PROJ_KIND kind;
  int packed;   /* a folder: its package beside it */
  int stale;    /* ... saved since it was packed */
  int has_info; /* a folder's project.json read */
  DAW_PROJECT_INFO info;
  uint64_t bytes; /* a folder's files, a package's */
  int64_t mtime;  /* project.json's, a package's, a group's newest */
  size_t inside;  /* a group's projects */
} DAW_PROJ_ENTRY;

enum { DAW_PROJ_BY_DATE, DAW_PROJ_BY_NAME };

typedef struct {
  char root[4096]; /* the projects folder */
  char path[4096]; /* the folder listed: root or a group below it */
  DAW_PROJ_ENTRY *e;
  size_t n;
  int cursor, scroll, sort;
} DAW_PROJECTS;

/* the projects folder: config's "projects" given (NULL or "": the
 * default), ~ for home, into out */
void daw_projects_root(const char *configured, char *out, size_t cap);

/* path listed (root, or a group below it), the cursor on the entry
 * named select (NULL: the first); 0 if it can't be read (`projects` empty) */
int daw_projects_open(DAW_PROJECTS *projects, const char *root,
                      const char *path, const char *select);
void daw_projects_free(DAW_PROJECTS *projects);

/* the list again, the cursor kept on the same name */
void daw_projects_refresh(DAW_PROJECTS *projects);
/* sorted by date or name, the cursor kept */
void daw_projects_sort(DAW_PROJECTS *projects, int sort);

/* the cursor delta rows on, rows shown at a time (the scroll follows) */
void daw_projects_move(DAW_PROJECTS *projects, int delta, int rows);
/* the entry under the cursor, NULL when the list is empty */
const DAW_PROJ_ENTRY *daw_projects_selected(const DAW_PROJECTS *projects);
/* into the group under the cursor: 1, or 0 when it isn't one */
int daw_projects_enter(DAW_PROJECTS *projects);
/* to the group above (the cursor on the one left): 1, 0 at the root */
int daw_projects_up(DAW_PROJECTS *projects);

#endif
