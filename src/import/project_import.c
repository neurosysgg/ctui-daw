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

/* whether the file's tempo (at rate) puts every tick on the frame p's
 * does */
static int same_time(DAW_PROJECT *p, uint32_t rate, const CTUI_JSON *tempo) {
  if (rate != p->rate) {
    return 0;
  }
  DAW_PROJECT *q = daw_project_new(rate);
  char err[128];
  READER r;
  daw_reader_init(&r, q, NULL, 0, err, sizeof err, NULL, 0);
  int same = q && daw_reader_tempo(&r, tempo) && q->tempo.n == p->tempo.n;
  for (size_t i = 0; same && i < q->tempo.n; i++) {
    const DAW_TEMPO_SEG *a = &q->tempo.segs[i], *b = &p->tempo.segs[i];
    same =
        a->tick == b->tick && (unsigned __int128)a->rate.num * b->rate.den ==
                                  (unsigned __int128)b->rate.num * a->rate.den;
  }
  daw_project_free(q);
  return same;
}

/* p's return by name, its order; -1 none */
static int return_named(const DAW_PROJECT *p, const char *name) {
  for (int k = 0; k < daw_project_returns(p); k++) {
    const DAW_TRACK *t = p->tracks[daw_return_track(p, k)];
    if (t->name && !strcmp(t->name, name)) {
      return k;
    }
  }
  return -1;
}

/* what was read taken out again, newest first */
static void undo_added(READER *r, DAW_PROJECT *p) {
  for (size_t i = r->n_added; i-- > 0;) {
    DAW_TRACK *t = daw_track_detach(p, (size_t)daw_track_index(p, r->added[i]));
    if (t) {
      daw_track_free(t);
    }
  }
  daw_project_prune(p);
  free(r->added);
  r->added = NULL;
  r->n_added = 0;
}

static int import_tracks(DAW_PROJECT *p, const char *src, const size_t *which,
                         size_t n, uint64_t head, int sound, DAW_TRACK ***added,
                         char *err, size_t errlen, char *warn, size_t warnlen) {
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
  const CTUI_JSON *tv = ctui_json_get(root, "tracks");
  const int count = tv && tv->type == CTUI_JSON_ARRAY ? tv->count : 0;
  unsigned char *take = calloc((size_t)count + 1, 1);
  int *at_of = malloc(((size_t)count + 1) * sizeof(*at_of));
  READER r;
  daw_reader_init(&r, p, dir, head, err, errlen, warn, warnlen);
  int ok = take && at_of;
  if (!ok) {
    snprintf(err, errlen, "out of memory");
  }
  for (size_t i = 0; ok && i < n; i++) {
    if (which[i] >= (size_t)count) {
      snprintf(err, errlen, "no track %zu in %s", which[i], dir);
      ok = 0;
    } else {
      take[which[i]] = 1;
    }
  }
  /* a group brings its tracks (a group comes before them) */
  int returns = 0, taken_returns = 0, room = DAW_SENDS - daw_project_returns(p);
  for (int i = 0; ok && i < count; i++) {
    const int parent =
        ctui_json_int(ctui_json_get(&tv->items[i], "parent"), -1);
    take[i] |= parent >= 0 && parent < i && take[parent];
    at_of[i] = -1;
    const char *kind = ctui_json_str(ctui_json_get(&tv->items[i], "kind"), "");
    if (!strcmp(kind, "return") && returns < DAW_SENDS) {
      const char *name =
          ctui_json_str(ctui_json_get(&tv->items[i], "name"), "");
      /* its sends: into the return when it comes too, else into p's of
       * its name */
      r.send_map[returns++] = take[i] ? daw_project_returns(p) + taken_returns
                                      : return_named(p, name);
      taken_returns += take[i];
    }
  }
  for (int k = returns; k < DAW_SENDS; k++) {
    r.send_map[k] = -1;
  }
  if (ok && taken_returns > room) {
    snprintf(err, errlen, "%d returns more than the %d there's room for",
             taken_returns, room);
    ok = 0;
  }
  r.take = take;
  r.at_of = at_of;
  r.preset = sound;
  r.keep_frozen = ok && same_time(p, rate, ctui_json_get(root, "tempo"));
  ok = ok && daw_reader_tracks(&r, tv);
  if (ok) {
    daw_reader_inputs(&r);
    for (int k = 0; k < returns; k++) {
      if (r.dropped & (1u << k)) {
        int i = 0, seen = -1;
        while (i < count && seen < k) {
          seen +=
              !strcmp(ctui_json_str(ctui_json_get(&tv->items[i++], "kind"), ""),
                      "return");
        }
        daw_reader_warn(
            &r, "sends into %s dropped: no return of that name here%s\n",
            ctui_json_str(ctui_json_get(&tv->items[i - 1], "name"), ""), "");
      }
    }
  } else {
    undo_added(&r, p);
  }
  free(r.devices);
  free(r.tracks);
  free(r.inputs);
  free(take);
  free(at_of);
  ctui_json_free(root);
  *added = r.added;
  return ok ? (int)r.n_added : -1;
}

int daw_project_import(DAW_PROJECT *p, const char *src, const size_t *which,
                       size_t n, uint64_t head, DAW_TRACK ***added, char *err,
                       size_t errlen, char *warn, size_t warnlen) {
  return import_tracks(p, src, which, n, head, 0, added, err, errlen, warn,
                       warnlen);
}

int daw_project_import_sound(DAW_PROJECT *p, const char *src,
                             const size_t *which, size_t n, uint64_t head,
                             DAW_TRACK ***added, char *err, size_t errlen,
                             char *warn, size_t warnlen) {
  return import_tracks(p, src, which, n, head, 1, added, err, errlen, warn,
                       warnlen);
}

/* --- track presets (the library, l2) ------------------------------------- */

/* each track's "sends" into p's returns of those names; the names found
 * no return for each a line in warn */
static void preset_sends(READER *r, DAW_PROJECT *p, const CTUI_JSON *tv) {
  for (size_t i = 0; i < r->n_added; i++) {
    const CTUI_JSON *s = ctui_json_get(&tv->items[i], "sends");
    for (int k = 0; s && s->type == CTUI_JSON_OBJECT && k < s->count; k++) {
      const int at = return_named(p, s->keys[k]);
      if (at >= 0) {
        r->added[i]->chain.mixer.send[at] =
            daw_reader_float(&s->items[k], 0.0f);
      } else {
        daw_reader_warn(r, "a send into %s dropped: no return of that name%s\n",
                        s->keys[k], "");
      }
    }
  }
}

int daw_track_preset_is(const char *text) {
  CTUI_JSON *root = ctui_json_parse(text, NULL, 0);
  const int is = !strcmp(ctui_json_str(ctui_json_get(root, "ctui-daw"), ""),
                         DAW_TRACK_PRESET_FORMAT);
  ctui_json_free(root);
  return is;
}

int daw_track_preset_load(DAW_PROJECT *p, const char *text, uint64_t head,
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
  const CTUI_JSON *tv = ctui_json_get(root, "tracks");
  const int count = tv && tv->type == CTUI_JSON_ARRAY ? tv->count : 0;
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
  READER r;
  daw_reader_init(&r, p, NULL, head, err, errlen, warn, warnlen);
  int returns = 0;
  for (int i = 0; ok && i < count; i++) {
    take[i] = 1;
    at_of[i] = -1;
    returns += !strcmp(ctui_json_str(ctui_json_get(&tv->items[i], "kind"), ""),
                       "return");
  }
  if (ok && returns > DAW_SENDS - daw_project_returns(p)) {
    snprintf(err, errlen, "%d returns more than the %d there's room for",
             returns, DAW_SENDS - daw_project_returns(p));
    ok = 0;
  }
  r.take = take;
  r.at_of = at_of;
  r.preset = 1;
  ok = ok && daw_reader_tracks(&r, tv);
  if (ok) {
    daw_reader_inputs(&r);
    preset_sends(&r, p, tv);
  } else {
    undo_added(&r, p);
  }
  free(r.devices);
  free(r.tracks);
  free(r.inputs);
  free(take);
  free(at_of);
  ctui_json_free(root);
  *added = r.added;
  return ok ? (int)r.n_added : -1;
}

/* whether the device in v makes or shapes notes (an instrument, a MIDI
 * effect, their racks; a plugin not installed by what it was) */
static int plays_notes(const CTUI_JSON *v) {
  const char *id = ctui_json_str(ctui_json_get(v, "type"), "");
  const DAW_DEVICE_TYPE *t = daw_device_type(id);
  if (!t) {
    return ctui_json_bool(
        ctui_json_get(ctui_json_get(v, "plugin"), "instrument"), 0);
  }
  return t->role == DAW_ROLE_INSTRUMENT || t->role == DAW_ROLE_MIDI ||
         (t->role == DAW_ROLE_RACK && strcmp(t->id, DAW_EFFECT_RACK));
}

int daw_track_preset_chain(DAW_PROJECT *p, const char *text, uint64_t head,
                           DAW_CHAIN *c, size_t at, int notes, char *err,
                           size_t errlen, char *warn, size_t warnlen) {
  if (warnlen) {
    warn[0] = '\0';
  }
  char why[128];
  CTUI_JSON *root = ctui_json_parse(text, why, sizeof why);
  if (!root) {
    snprintf(err, errlen, "not a preset: %s", why);
    return -1;
  }
  const CTUI_JSON *tv = ctui_json_get(root, "tracks");
  const int count = tv && tv->type == CTUI_JSON_ARRAY ? tv->count : 0;
  if (strcmp(ctui_json_str(ctui_json_get(root, "ctui-daw"), ""),
             DAW_TRACK_PRESET_FORMAT) ||
      ctui_json_int(ctui_json_get(root, "version"), 0) > VERSION ||
      count <= 0) {
    snprintf(err, errlen, "not a track preset of this ctui-daw");
    ctui_json_free(root);
    return -1;
  }
  const CTUI_JSON *devs =
      ctui_json_get(ctui_json_get(&tv->items[0], "chain"), "devices");
  const int nd = devs && devs->type == CTUI_JSON_ARRAY ? devs->count : 0;
  READER r;
  daw_reader_init(&r, p, NULL, head, err, errlen, warn, warnlen);
  at = at > c->n_devices ? c->n_devices : at;
  int n = 0, left = 0, ok = 1;
  for (int i = 0; ok && i < nd; i++) {
    if (!notes && plays_notes(&devs->items[i])) {
      left++;
      continue;
    }
    const size_t before = c->n_devices;
    if (daw_devjson_build(&r.j, c, at + (size_t)n, &devs->items[i], 0)) {
      n++;
    } else {
      if (c->n_devices > before) {
        daw_chain_remove(c, at + (size_t)n); /* what was built of it */
      }
      ok = 0;
    }
  }
  if (!ok) { /* nothing of it stays */
    while (n > 0) {
      daw_chain_remove(c, at + (size_t)--n);
    }
    daw_project_prune(p);
  } else {
    if (r.n_inputs) {
      daw_reader_warn(&r, "its sidechains are dropped%s%s\n", "", "");
    }
    for (size_t i = 0; i < r.n_inputs; i++) {
      r.inputs[i].d->notes_from = 0;
    }
    char line[64];
    if (left) {
      snprintf(line, sizeof line, "%d", left);
      daw_reader_warn(&r, "%s device%s left out: they play notes\n", line,
                      left == 1 ? "" : "s");
    }
    if (count > 1) {
      snprintf(line, sizeof line, "%d", count - 1);
      daw_reader_warn(&r, "its other %s track%s left out\n", line,
                      count == 2 ? "" : "s");
    }
  }
  free(r.devices);
  free(r.tracks);
  free(r.inputs);
  ctui_json_free(root);
  return ok ? n : -1;
}

/* --- a device of another project's --------------------------------------- */

/* the device at path in a chain's JSON: device, chain, device, ... */
static const CTUI_JSON *device_at(const CTUI_JSON *chain, const size_t *path,
                                  size_t depth) {
  const CTUI_JSON *v = chain;
  for (size_t i = 0; v && i < depth; i++) {
    const CTUI_JSON *a = ctui_json_get(v, i % 2 ? "chains" : "devices");
    v = a && a->type == CTUI_JSON_ARRAY && path[i] < (size_t)a->count
            ? &a->items[path[i]]
            : NULL;
  }
  return v;
}

/* a chain's JSON in the file: track's (-1 the master) */
static const CTUI_JSON *track_chain(const CTUI_JSON *root, int track) {
  if (track < 0) {
    return ctui_json_get(root, "master");
  }
  const CTUI_JSON *tv = ctui_json_get(root, "tracks");
  return tv && tv->type == CTUI_JSON_ARRAY && track < tv->count
             ? ctui_json_get(&tv->items[track], "chain")
             : NULL;
}

DAW_DEVICE *daw_project_import_device(DAW_PROJECT *p, const char *src,
                                      int track, const size_t *path,
                                      size_t depth, DAW_CHAIN *c, size_t at,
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
  const CTUI_JSON *v =
      depth % 2 ? device_at(track_chain(root, track), path, depth) : NULL;
  DAW_DEVICE *d = NULL;
  if (!v) {
    snprintf(err, errlen, "no such device in %s", dir);
  } else {
    READER r;
    daw_reader_init(&r, p, dir, head, err, errlen, warn, warnlen);
    at = at > c->n_devices ? c->n_devices : at;
    const size_t before = c->n_devices;
    d = daw_devjson_build(&r.j, c, at, v, 0);
    if (d && r.n_inputs) {
      daw_reader_warn(
          &r, "its sidechains are dropped: their tracks are %s's%s\n", dir, "");
      for (size_t i = 0; i < r.n_inputs; i++) {
        r.inputs[i].d->notes_from = 0;
      }
    }
    if (!d && c->n_devices > before) {
      daw_chain_remove(c, at); /* what was built of it */
      daw_project_prune(p);
    }
    free(r.devices);
    free(r.tracks);
    free(r.inputs);
  }
  ctui_json_free(root);
  return d;
}
