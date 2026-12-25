#ifndef DAW_PROJECT_INTERNAL_H
#define DAW_PROJECT_INTERNAL_H

#include <stddef.h>

#include "devjson.h"
#include "engine/model.h"
#include "json/json.h"

/* the project file's two halves' shared state (CLAUDE.md "Files"):
 * project_write.c the writing (daw_project_text), project.c the
 * reading, project_import.c the library's, project_files.c the files */

#define FORMAT "project"
#define VERSION 1
#define DAW_TRACK_PRESET_FORMAT "track"
#define FILE_NAME "project.json"
#define SAMPLES "samples"
#define PLUGINS "plugins" /* a placeholder's state file (d3e) */
/* a plugin's state file (d6c3), named by its bytes in PLUGINS/ */
#define STATE_EXT ".vst3state"
#define MAX_STATE (256u << 20)
/* the most a project's text may be: ~400k notes */
#define MAX_TEXT (64u << 20)
/* an autosave's: its plugins' states inline, as base64 */
#define MAX_AUTOSAVE (1u << 30)

/* a JSON number as a float, what's past one held at the edge (the cast of 1e300
 * is undefined); NaN: fallback */
float daw_reader_float(const CTUI_JSON *value, float fallback);

static const char *const LEARN_KINDS[] = {[DAW_LEARN_CC] = "cc",
                                          [DAW_LEARN_CC14] = "cc14",
                                          [DAW_LEARN_NOTE] = "note"};
static const char *const TAPS[] = {[DAW_TAP_POST_FX] = "post-fx",
                                   [DAW_TAP_POST_MIXER] = "post-mixer"};

/* project.c */
int daw_project_is_voice(const DAW_DEVICE_TYPE *type);
int daw_project_is_missing(const DAW_DEVICE_TYPE *type);

typedef struct {
  uint32_t file;
  void *obj;
} IDMAP;

typedef struct {
  DAW_DEVICE *d;
  const CTUI_JSON *inputs;
  uint32_t notes_from; /* the file's track id, 0 none (d13b) */
} PENDING_INPUTS;

typedef struct {
  DAW_DEVJSON j;
  const char *dir;
  IDMAP *devices, *tracks;
  size_t n_devices, cap_devices, n_tracks, cap_tracks;
  PENDING_INPUTS *inputs;
  size_t n_inputs, cap_inputs;
  /* an import (daw_project_import; NULL take: a whole project): the
   * file's tracks read, by index; each one's new index (-1 not read);
   * the file's returns' orders as p's (-1 dropped); a frozen track kept
   * frozen (the same rate and tempo); the tracks added, in order */
  const unsigned char *take;
  int *at_of;
  int send_map[DAW_SENDS];
  int keep_frozen;
  int preset; /* a track preset: its sends by name, read after */
  DAW_TRACK **added;
  size_t n_added, cap_added;
  unsigned dropped; /* the file's returns sent to but not in p */
} READER;

void daw_reader_warn(READER *reader, const char *fmt, const char *arg,
                     const char *text);
int daw_reader_tempo(READER *reader, const CTUI_JSON *value);
int daw_reader_tracks(READER *reader, const CTUI_JSON *value);
void daw_reader_inputs(READER *reader);
/* `reader` reading into `project`, the file's relative paths from dir */
void daw_reader_init(READER *reader, DAW_PROJECT *project, const char *dir,
                     uint64_t head, char *err, size_t errlen, char *warn,
                     size_t warnlen);
/* a project's text parsed and checked: its root, its rate; NULL with
 * the reason in err */
CTUI_JSON *daw_reader_root(const char *text, uint32_t *rate, char *err,
                           size_t errlen);
/* project_outline.c */
const char *daw_project_device_name(const CTUI_JSON *value);
/* project_write.c */
int daw_project_grow(void *arr, size_t *cap, size_t count, size_t elem);

#endif
