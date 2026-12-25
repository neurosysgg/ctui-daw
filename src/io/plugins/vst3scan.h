#ifndef DAW_VST3SCAN_H
#define DAW_VST3SCAN_H

/* The VST3 plugins there are, as the DAW knows them: each bundle
 * scanned by `ctui-daw-vst3 scan` in a process of its own (a plugin
 * crashing or hanging at load fails its own scan, nothing else), with a
 * timeout on its silence, and the results cached by the module's mtime and size
 * -- $XDG_CACHE_HOME/ctui-daw/vst3.json, a failure cached too until the module
 * changes. */

#include <stddef.h>
#include <stdint.h>

typedef struct {
  char *name;
  int aux; /* a sidechain */
  uint32_t channels;
  int active; /* by default */
} DAW_VST3_BUS;

/* VST3's ParameterInfo flags the DAW reads */
enum {
  DAW_VST3_CAN_AUTOMATE = 1 << 0,
  DAW_VST3_READ_ONLY = 1 << 1,
  DAW_VST3_IS_LIST = 1 << 3,
  DAW_VST3_HIDDEN = 1 << 4,
  DAW_VST3_PROGRAM_CHANGE = 1 << 15,
  DAW_VST3_BYPASS = 1 << 16,
};

typedef struct {
  uint32_t id;
  char *title, *short_title, *units;
  int32_t steps; /* 0 continuous, 1 a switch, n + 1 values */
  double def;    /* normalized */
  int32_t unit;
  uint32_t flags;
} DAW_VST3_PARAM;

typedef struct {
  int32_t id, parent;
  char *name;
} DAW_VST3_UNIT;

/* a controller the plugin's IMidiMapping gives a parameter (VST3's:
 * 0-127 a CC, 128 pressure, 129 pitch bend) */
typedef struct {
  uint8_t channel, controller;
  uint32_t id;
} DAW_VST3_MIDI;

typedef struct {
  char cid[33]; /* hex */
  char *name, *vendor, *version, *sub;
  char *error;    /* it wouldn't be made: the rest is empty */
  int instrument; /* "Instrument" among its subcategories */
  DAW_VST3_BUS *inputs, *outputs;
  uint32_t n_inputs, n_outputs;
  uint32_t events;     /* event (MIDI) inputs */
  uint32_t events_out; /* event outputs (m8b; scan version 3) */
  DAW_VST3_PARAM *params;
  uint32_t n_params;
  DAW_VST3_UNIT *units;
  uint32_t n_units;
  DAW_VST3_MIDI *midi;
  uint32_t n_midi;
} DAW_VST3_CLASS;

typedef struct {
  char *path;
  char *error; /* it didn't load, crashed or timed out: no classes */
  char *vendor;
  DAW_VST3_CLASS *classes;
  uint32_t n_classes;
} DAW_VST3_BUNDLE;

typedef struct {
  DAW_VST3_BUNDLE *bundles;
  uint32_t n;
} DAW_VST3_PLUGINS;

typedef struct {
  const char *helper; /* the ctui-daw-vst3 binary */
  const char *cache;  /* the cache file; NULL: none */
  /* a scan is killed after this long without output (it writes a class
   * at a time); 0: 20 s */
  unsigned timeout_ms;
  /* only what the cache has as it is: a bundle it doesn't is left out,
   * no helper run, the cache not written (a start's, before the scan
   * behind it) */
  int cache_only;
} DAW_VST3_SCAN_OPTS;

/* every bundle's scan, from the cache where its module is as it was
 * (its mtime and size), else by the helper; the cache written back when
 * anything was scanned. *scanned (if not NULL): how many ran the helper.
 * 0 only for no memory */
int daw_vst3_scan_bundles(DAW_VST3_PLUGINS *out, const char *const *bundles,
                          const DAW_VST3_SCAN_OPTS *opts, uint32_t *scanned);
void daw_vst3_plugins_free(DAW_VST3_PLUGINS *plugins);
/* m8b: whether `class_info` is a note effect -- not an instrument, MIDI in
 * and out, no audio out: a MIDI effect */
int daw_vst3_class_note_fx(const DAW_VST3_CLASS *class_info);

/* one scan's JSON (the helper's output) read into `bundle`; 0 and why into err
 * if it isn't one */
int daw_vst3_parse_scan(const char *json, DAW_VST3_BUNDLE *bundle, char *err,
                        size_t cap);
void daw_vst3_bundle_free(DAW_VST3_BUNDLE *bundle);

/* $CTUI_DAW_VST3, else ctui-daw-vst3 beside this program; 0 if neither */
int daw_vst3_helper_path(char *out, size_t cap);
/* $XDG_CACHE_HOME/ctui-daw/vst3.json (~/.cache without it); 0 if no
 * home */
int daw_vst3_cache_path(char *out, size_t cap);

/* a class by its hex id across the bundles, NULL none */
const DAW_VST3_CLASS *daw_vst3_class(const DAW_VST3_PLUGINS *plugins,
                                     const char *cid,
                                     const DAW_VST3_BUNDLE **bundle);

#endif
