#ifndef DAW_DEVJSON_H
#define DAW_DEVJSON_H

#include <stddef.h>
#include <stdint.h>

#include "json/json.h"

#include "engine/model.h"

/* A device as JSON, both ways: what a preset holds (preset.h has the
 * format) and what the project file writes for each of its devices
 * (project.h). Private to src/import/ (it takes ctui's JSON).
 *
 * The hooks are the project's: NULL ones do what a preset does. */

typedef struct DAW_DEVJSON DAW_DEVJSON;
struct DAW_DEVJSON {
  /* writing: more fields of d's, each written as ",\n<indent>\"k\": v" */
  void (*extra)(DAW_DEVJSON *j, CTUI_BUF *b, const DAW_DEVICE *d, int in);
  /* the path a keymap's source is written as (into buf); NULL for its
   * own */
  const char *(*path_out)(DAW_DEVJSON *j, const DAW_KEYMAP *k, char *buf,
                          size_t cap);
  /* the path a device's sample (a convolver's response) is written as
   * (into buf); NULL for its own */
  const char *(*sample_out)(DAW_DEVJSON *j, const DAW_SAMPLE *s, char *buf,
                            size_t cap);
  /* a plugin's state (d6c3) put in a file of its own, the path it's
   * written as (into buf); NULL, or no hook: the state inline, as
   * base64 ("state64": a preset's) */
  const char *(*state_out)(DAW_DEVJSON *j, const DAW_DEVICE *d, const void *st,
                           size_t len, char *buf, size_t cap);

  /* reading: into p, samples' heads of head frames, failures' reasons in
   * err */
  DAW_PROJECT *p;
  uint64_t head;
  char *err;
  size_t errlen;
  /* a keymap or a sample that won't load: with warn, a line there and
   * the device built on an empty one (its path kept, saved again as it
   * was); without, the device fails */
  char *warn;
  size_t warnlen;
  /* a written path as the one to load (into buf) */
  const char *(*path_in)(DAW_DEVJSON *j, const char *path, char *buf,
                         size_t cap);
  /* a plugin's state file's bytes (malloc'd; their number in *len),
   * NULL if it won't read (a line in warn: the plugin starts from its
   * values alone) */
  void *(*state_in)(DAW_DEVJSON *j, const char *path, size_t *len);
  /* a plugin not installed here built as a placeholder (missing.h: the
   * project's built hook gives it its DAW_PLUGIN), a line in warn;
   * without, the device fails */
  int placeholders;
  /* d built from v, before its chains are (0: fail, with err set) */
  int (*built)(DAW_DEVJSON *j, DAW_DEVICE *d, const CTUI_JSON *v);
  void *user;
};

/* a float as the shortest text that reads back to the same bits */
void daw_devjson_number(CTUI_BUF *b, float v);
/* d (and what's in it) at indent depth in */
void daw_devjson_device(DAW_DEVJSON *j, CTUI_BUF *b, const DAW_DEVICE *d,
                        int in);
/* a chain: its name, mixer, zones and devices */
void daw_devjson_chain(DAW_DEVJSON *j, CTUI_BUF *b, const DAW_CHAIN *c, int in);

/* the device in v built into c at index at (racks nested at most 16
 * deep from depth); NULL with the reason in j->err (what was built of
 * it stays in c: the caller takes it out) */
DAW_DEVICE *daw_devjson_build(DAW_DEVJSON *j, DAW_CHAIN *c, size_t at,
                              const CTUI_JSON *v, int depth);
/* a chain's fields and its devices from v */
int daw_devjson_chain_fields(DAW_DEVJSON *j, DAW_CHAIN *ch, const CTUI_JSON *v,
                             int depth);

#endif
