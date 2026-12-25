#define _POSIX_C_SOURCE 200809L

/* The library's reading (notes/daw-library.md): another
 * project's tracks and devices brought into this one, track presets. */

#include "project.h"
#include "project_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devjson.h"
#include "files.h"

/* the project in src read: its root, its folder into dir; NULL with the
 * reason in err */
static CTUI_JSON *source(const char *src, char *dir, size_t cap, uint32_t *rate,
                         char *err, size_t errlen) {
  char file[4200];
  if (!daw_project_is(src, dir, cap)) {
    snprintf(err, errlen, "%s: no %s in it", src, FILE_NAME);
    return NULL;
  }

  snprintf(file, sizeof file, "%s/%s", dir, FILE_NAME);
  char *text = daw_file_text(file, MAX_TEXT, "a project", err, errlen);

  if (!text) {
    return NULL;
  }

  CTUI_JSON *root = daw_reader_root(text, rate, err, errlen);
  free(text);
  return root;
}

/* whether the file's tempo (at rate) puts every tick on the frame `project`'s
 * does */
static int same_time(DAW_PROJECT *project, uint32_t rate,
                     const CTUI_JSON *tempo) {
  if (rate != project->rate) {
    return 0;
  }

  DAW_PROJECT *other = daw_project_new(rate);
  char err[128];
  READER reader;
  daw_reader_init(&reader, other, NULL, 0, err, sizeof err, NULL, 0);

  int same = other && daw_reader_tempo(&reader, tempo) &&
             other->tempo.n == project->tempo.n;
  for (size_t i = 0; same && i < other->tempo.n; i++) {
    const DAW_TEMPO_SEG *a = &other->tempo.segs[i];
    const DAW_TEMPO_SEG *b = &project->tempo.segs[i];

    same =
        a->tick == b->tick && (unsigned __int128)a->rate.num * b->rate.den ==
                                  (unsigned __int128)b->rate.num * a->rate.den;
  }

  daw_project_free(other);
  return same;
}

/* `project`'s return by name, its order; -1 none */
static int return_named(const DAW_PROJECT *project, const char *name) {
  for (int k = 0; k < daw_project_returns(project); k++) {
    const DAW_TRACK *track = project->tracks[daw_return_track(project, k)];
    if (track->name && !strcmp(track->name, name)) {
      return k;
    }
  }

  return -1;
}

/* what was read taken out again, newest first */
static void undo_added(READER *reader, DAW_PROJECT *project) {
  for (size_t i = reader->n_added; i-- > 0;) {
    DAW_TRACK *track = daw_track_detach(
        project, (size_t)daw_track_index(project, reader->added[i]));
    if (track) {
      daw_track_free(track);
    }
  }

  daw_project_prune(project);
  free(reader->added);
  reader->added = NULL;
  reader->n_added = 0;
}

static int import_tracks(DAW_PROJECT *project, const char *src,
                         const size_t *which, size_t total, uint64_t head,
                         int sound, DAW_TRACK ***added, char *err,
                         size_t errlen, char *warn, size_t warnlen) {
  if (warnlen) {
    warn[0] = '\0';
  }

  *added = NULL;
  char dir[4096];
  uint32_t rate;
  CTUI_JSON *root = source(src, dir, sizeof dir, &rate, err, errlen);

  if (!root) {
    return -1;
  }

  const CTUI_JSON *tracks = ctui_json_get(root, "tracks");
  const int count =
      tracks && tracks->type == CTUI_JSON_ARRAY ? tracks->count : 0;
  unsigned char *take = calloc((size_t)count + 1, 1);
  int *at_of = malloc(((size_t)count + 1) * sizeof(*at_of));
  READER reader;
  daw_reader_init(&reader, project, dir, head, err, errlen, warn, warnlen);

  int ok = take && at_of;
  if (!ok) {
    snprintf(err, errlen, "out of memory");
  }

  for (size_t i = 0; ok && i < total; i++) {
    if (which[i] >= (size_t)count) {
      snprintf(err, errlen, "no track %zu in %s", which[i], dir);
      ok = 0;
    }

    else {
      take[which[i]] = 1;
    }
  }

  /* a group brings its tracks (a group comes before them) */
  int returns = 0;
  int taken_returns = 0;
  int room = DAW_SENDS - daw_project_returns(project);

  for (int i = 0; ok && i < count; i++) {
    const int parent =
        ctui_json_int(ctui_json_get(&tracks->items[i], "parent"), -1);
    take[i] |= parent >= 0 && parent < i && take[parent];
    at_of[i] = -1;
    const char *kind =
        ctui_json_str(ctui_json_get(&tracks->items[i], "kind"), "");

    if (!strcmp(kind, "return") && returns < DAW_SENDS) {
      const char *name =
          ctui_json_str(ctui_json_get(&tracks->items[i], "name"), "");
      /* its sends: into the return when it comes too, else into `project`'s of
       * its name */
      reader.send_map[returns++] =
          take[i] ? daw_project_returns(project) + taken_returns
                  : return_named(project, name);
      taken_returns += take[i];
    }
  }

  for (int k = returns; k < DAW_SENDS; k++) {
    reader.send_map[k] = -1;
  }

  if (ok && taken_returns > room) {
    snprintf(err, errlen, "%d returns more than the %d there's room for",
             taken_returns, room);
    ok = 0;
  }

  reader.take = take;
  reader.at_of = at_of;
  reader.preset = sound;
  reader.keep_frozen =
      ok && same_time(project, rate, ctui_json_get(root, "tempo"));
  ok = ok && daw_reader_tracks(&reader, tracks);

  if (ok) {
    daw_reader_inputs(&reader);
    for (int k = 0; k < returns; k++) {
      if (reader.dropped & (1u << k)) {
        int i = 0;
        int seen = -1;

        while (i < count && seen < k) {
          seen += !strcmp(
              ctui_json_str(ctui_json_get(&tracks->items[i++], "kind"), ""),
              "return");
        }

        daw_reader_warn(
            &reader, "sends into %s dropped: no return of that name here%s\n",
            ctui_json_str(ctui_json_get(&tracks->items[i - 1], "name"), ""),
            "");
      }
    }
  }

  else {
    undo_added(&reader, project);
  }

  free(reader.devices);
  free(reader.tracks);
  free(reader.inputs);
  free(take);
  free(at_of);
  ctui_json_free(root);
  *added = reader.added;

  return ok ? (int)reader.n_added : -1;
}

int daw_project_import(DAW_PROJECT *project, const char *src,
                       const size_t *which, size_t count, uint64_t head,
                       DAW_TRACK ***added, char *err, size_t errlen, char *warn,
                       size_t warnlen) {
  return import_tracks(project, src, which, count, head, 0, added, err, errlen,
                       warn, warnlen);
}

int daw_project_import_sound(DAW_PROJECT *project, const char *src,
                             const size_t *which, size_t count, uint64_t head,
                             DAW_TRACK ***added, char *err, size_t errlen,
                             char *warn, size_t warnlen) {
  return import_tracks(project, src, which, count, head, 1, added, err, errlen,
                       warn, warnlen);
}

/* --- track presets (the library, l2) ------------------------------------- */

/* each track's "sends" into `project`'s returns of those names; the names found
 * no return for each a line in warn */
static void preset_sends(READER *reader, DAW_PROJECT *project,
                         const CTUI_JSON *track_json) {
  for (size_t i = 0; i < reader->n_added; i++) {
    const CTUI_JSON *sends = ctui_json_get(&track_json->items[i], "sends");
    for (int k = 0;
         sends && sends->type == CTUI_JSON_OBJECT && k < sends->count; k++) {
      const int at = return_named(project, sends->keys[k]);
      if (at >= 0) {
        reader->added[i]->chain.mixer.send[at] =
            daw_reader_float(&sends->items[k], 0.0f);
      }

      else {
        daw_reader_warn(reader,
                        "a send into %s dropped: no return of that name%s\n",
                        sends->keys[k], "");
      }
    }
  }
}

int daw_track_preset_is(const char *text) {
  CTUI_JSON *root = ctui_json_parse(text, NULL, 0);
  const int order = !strcmp(ctui_json_str(ctui_json_get(root, "ctui-daw"), ""),
                            DAW_TRACK_PRESET_FORMAT);

  ctui_json_free(root);
  return order;
}

int daw_track_preset_load(DAW_PROJECT *project, const char *text, uint64_t head,
                          DAW_TRACK ***added, char *err, size_t errlen,
                          char *warn, size_t warnlen) {
  if (warnlen) {
    warn[0] = '\0';
  }

  *added = NULL;
  char why[128];
  CTUI_JSON *root = ctui_json_parse(text, why, sizeof why);

  if (!root) {
    snprintf(err, errlen, "not a preset: %s", why);
    return -1;
  }

  const CTUI_JSON *tracks = ctui_json_get(root, "tracks");
  const int count =
      tracks && tracks->type == CTUI_JSON_ARRAY ? tracks->count : 0;
  int ok = !strcmp(ctui_json_str(ctui_json_get(root, "ctui-daw"), ""),
                   DAW_TRACK_PRESET_FORMAT) &&
           ctui_json_int(ctui_json_get(root, "version"), 0) <= VERSION &&
           count > 0;

  if (!ok) {
    snprintf(err, errlen, "not a track preset of this ctui-daw");
  }

  unsigned char *take = malloc((size_t)count + 1);
  int *at_of = malloc(((size_t)count + 1) * sizeof(*at_of));

  if (ok && (!take || !at_of)) {
    snprintf(err, errlen, "out of memory");
    ok = 0;
  }

  READER reader;
  daw_reader_init(&reader, project, NULL, head, err, errlen, warn, warnlen);

  int returns = 0;
  for (int i = 0; ok && i < count; i++) {
    take[i] = 1;
    at_of[i] = -1;
    returns += !strcmp(
        ctui_json_str(ctui_json_get(&tracks->items[i], "kind"), ""), "return");
  }

  if (ok && returns > DAW_SENDS - daw_project_returns(project)) {
    snprintf(err, errlen, "%d returns more than the %d there's room for",
             returns, DAW_SENDS - daw_project_returns(project));
    ok = 0;
  }

  reader.take = take;
  reader.at_of = at_of;
  reader.preset = 1;
  ok = ok && daw_reader_tracks(&reader, tracks);

  if (ok) {
    daw_reader_inputs(&reader);
    preset_sends(&reader, project, tracks);
  }

  else {
    undo_added(&reader, project);
  }

  free(reader.devices);
  free(reader.tracks);
  free(reader.inputs);
  free(take);
  free(at_of);
  ctui_json_free(root);
  *added = reader.added;

  return ok ? (int)reader.n_added : -1;
}

/* whether the device in `value` makes or shapes notes (an instrument, a MIDI
 * effect, their racks; a plugin not installed by what it was) */
static int plays_notes(const CTUI_JSON *value) {
  const char *id = ctui_json_str(ctui_json_get(value, "type"), "");
  const DAW_DEVICE_TYPE *type = daw_device_type(id);

  if (!type) {
    return ctui_json_bool(
        ctui_json_get(ctui_json_get(value, "plugin"), "instrument"), 0);
  }

  return type->role == DAW_ROLE_INSTRUMENT || type->role == DAW_ROLE_MIDI ||
         (type->role == DAW_ROLE_RACK && strcmp(type->id, DAW_EFFECT_RACK));
}

int daw_track_preset_chain(DAW_PROJECT *project, const char *text,
                           uint64_t head, DAW_CHAIN *chain, size_t at,
                           int notes, char *err, size_t errlen, char *warn,
                           size_t warnlen) {
  if (warnlen) {
    warn[0] = '\0';
  }

  char why[128];
  CTUI_JSON *root = ctui_json_parse(text, why, sizeof why);

  if (!root) {
    snprintf(err, errlen, "not a preset: %s", why);
    return -1;
  }

  const CTUI_JSON *tracks = ctui_json_get(root, "tracks");
  const int count =
      tracks && tracks->type == CTUI_JSON_ARRAY ? tracks->count : 0;

  if (strcmp(ctui_json_str(ctui_json_get(root, "ctui-daw"), ""),
             DAW_TRACK_PRESET_FORMAT) ||
      ctui_json_int(ctui_json_get(root, "version"), 0) > VERSION ||
      count <= 0) {
    snprintf(err, errlen, "not a track preset of this ctui-daw");
    ctui_json_free(root);
    return -1;
  }

  const CTUI_JSON *devs =
      ctui_json_get(ctui_json_get(&tracks->items[0], "chain"), "devices");
  const int device_count =
      devs && devs->type == CTUI_JSON_ARRAY ? devs->count : 0;
  READER reader;
  daw_reader_init(&reader, project, NULL, head, err, errlen, warn, warnlen);
  at = at > chain->n_devices ? chain->n_devices : at;
  int total = 0;
  int left = 0;
  int ok = 1;

  for (int i = 0; ok && i < device_count; i++) {
    if (!notes && plays_notes(&devs->items[i])) {
      left++;
      continue;
    }

    const size_t before = chain->n_devices;
    if (daw_devjson_build(&reader.j, chain, at + (size_t)total, &devs->items[i],
                          0)) {
      total++;
    }

    else {
      if (chain->n_devices > before) {
        daw_chain_remove(chain, at + (size_t)total); /* what was built of it */
      }

      ok = 0;
    }
  }

  if (!ok) {
    /* nothing of it stays */
    while (total > 0) {
      daw_chain_remove(chain, at + (size_t)--total);
    }

    daw_project_prune(project);
  }

  else {
    if (reader.n_inputs) {
      daw_reader_warn(&reader, "its sidechains are dropped%s%s\n", "", "");
    }

    for (size_t i = 0; i < reader.n_inputs; i++) {
      reader.inputs[i].d->notes_from = 0;
    }

    char line[64];
    if (left) {
      snprintf(line, sizeof line, "%d", left);
      daw_reader_warn(&reader, "%s device%s left out: they play notes\n", line,
                      left == 1 ? "" : "s");
    }

    if (count > 1) {
      snprintf(line, sizeof line, "%d", count - 1);
      daw_reader_warn(&reader, "its other %s track%s left out\n", line,
                      count == 2 ? "" : "s");
    }
  }

  free(reader.devices);
  free(reader.tracks);
  free(reader.inputs);
  ctui_json_free(root);

  return ok ? total : -1;
}

/* --- a device of another project's --------------------------------------- */

/* the device at path in a chain's JSON: device, chain, device, ... */
static const CTUI_JSON *device_at(const CTUI_JSON *chain, const size_t *path,
                                  size_t depth) {
  const CTUI_JSON *value = chain;
  for (size_t i = 0; value && i < depth; i++) {
    const CTUI_JSON *array = ctui_json_get(value, i % 2 ? "chains" : "devices");
    value = array && array->type == CTUI_JSON_ARRAY &&
                    path[i] < (size_t)array->count
                ? &array->items[path[i]]
                : NULL;
  }

  return value;
}

/* a chain's JSON in the file: track's (-1 the master) */
static const CTUI_JSON *track_chain(const CTUI_JSON *root, int track) {
  if (track < 0) {
    return ctui_json_get(root, "master");
  }

  const CTUI_JSON *tracks = ctui_json_get(root, "tracks");
  return tracks && tracks->type == CTUI_JSON_ARRAY && track < tracks->count
             ? ctui_json_get(&tracks->items[track], "chain")
             : NULL;
}

DAW_DEVICE *daw_project_import_device(DAW_PROJECT *project, const char *src,
                                      int track, const size_t *path,
                                      size_t depth, DAW_CHAIN *chain, size_t at,
                                      uint64_t head, char *err, size_t errlen,
                                      char *warn, size_t warnlen) {
  if (warnlen) {
    warn[0] = '\0';
  }

  char dir[4096];
  uint32_t rate;
  CTUI_JSON *root = source(src, dir, sizeof dir, &rate, err, errlen);

  if (!root) {
    return NULL;
  }

  const CTUI_JSON *value =
      depth % 2 ? device_at(track_chain(root, track), path, depth) : NULL;
  DAW_DEVICE *device = NULL;

  if (!value) {
    snprintf(err, errlen, "no such device in %s", dir);
  }

  else {
    READER reader;
    daw_reader_init(&reader, project, dir, head, err, errlen, warn, warnlen);
    at = at > chain->n_devices ? chain->n_devices : at;
    const size_t before = chain->n_devices;

    device = daw_devjson_build(&reader.j, chain, at, value, 0);
    if (device && reader.n_inputs) {
      daw_reader_warn(&reader,
                      "its sidechains are dropped: their tracks are %s's%s\n",
                      dir, "");
      for (size_t i = 0; i < reader.n_inputs; i++) {
        reader.inputs[i].d->notes_from = 0;
      }
    }

    if (!device && chain->n_devices > before) {
      daw_chain_remove(chain, at); /* what was built of it */
      daw_project_prune(project);
    }

    free(reader.devices);
    free(reader.tracks);
    free(reader.inputs);
  }

  ctui_json_free(root);
  return device;
}
