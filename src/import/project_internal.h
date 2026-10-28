#ifndef DAW_PROJECT_INTERNAL_H
#define DAW_PROJECT_INTERNAL_H

#include <stddef.h>

#include "engine/model.h"

/* the project file's two halves' shared state (CLAUDE.md "Files"):
 * project_write.c the writing (daw_project_text), project.c the
 * reading and the files */

#define FORMAT "project"
#define VERSION 1
#define FILE_NAME "project.json"
#define SAMPLES "samples"
#define PLUGINS "plugins" /* a placeholder's state file (d3e) */
/* a plugin's state file (d6c3), named by its bytes in PLUGINS/ */
#define STATE_EXT ".vst3state"
#define MAX_STATE (256u << 20)
/* the most a project's text may be: ~400k notes */
#define MAX_TEXT (64u << 20)

static const char *const LEARN_KINDS[] = {[DAW_LEARN_CC] = "cc",
                                          [DAW_LEARN_CC14] = "cc14",
                                          [DAW_LEARN_NOTE] = "note"};
static const char *const TAPS[] = {[DAW_TAP_POST_FX] = "post-fx",
                                   [DAW_TAP_POST_MIXER] = "post-mixer"};

/* project.c */
int daw_project_is_voice(const DAW_DEVICE_TYPE *t);
int daw_project_is_missing(const DAW_DEVICE_TYPE *t);
/* project_write.c */
int daw_project_grow(void *arr, size_t *cap, size_t n, size_t elem);

#endif
