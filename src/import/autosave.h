#ifndef DAW_AUTOSAVE_H
#define DAW_AUTOSAVE_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "engine/model.h"

/* Autosave: the project's text beside nothing of it -- one file a project
 * under $XDG_STATE_HOME/ctui-daw/autosave, named by its folder's hash, so
 * project.json stays what the user saved. Nothing is collected: the text
 * names the samples where the model has them, plugins' states inline. A
 * file left there means a session that didn't end by saving or quitting. */

/* the file for the project in dir (NULL or "": one with no folder yet);
 * 0 without a home */
int daw_autosave_path(const char *dir, char *out, size_t cap);
/* `project` written to path (its folders made), whole or not at all */
int daw_autosave_write(const DAW_PROJECT *project, const char *path, char *err,
                       size_t errlen);
/* an autosave of dir's newer than its project.json: moved aside to
 * "<name>.old.json", so what's written from now on can't touch it, and
 * found there again until daw_autosave_answered; that path in out, its
 * time in when. 0 none */
int daw_autosave_pending(const char *dir, char *out, size_t cap, time_t *when);
/* the question about pending's file answered, either way: out of its way
 * as "<name>.kept.json", the last one, for a hand to take back */
void daw_autosave_answered(const char *old);
/* the project in an autosave's file */
/* the autosave at path (daw_autosave_path's) moved to NAME.kept.json: unsaved
 * work left on purpose can still be taken back by hand */
void daw_autosave_keep(const char *path);

DAW_PROJECT *daw_autosave_load(const char *file, uint64_t head, char *err,
                               size_t errlen, char *warn, size_t warnlen);

#endif
