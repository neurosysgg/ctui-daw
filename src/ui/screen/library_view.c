#define _POSIX_C_SOURCE 200809L

/* The library in the browser (notes/daw-library.md): another
 * project's tracks and devices brought in, track presets loaded, the
 * Library place's scan, candidates brought in and saved. */

#include "screen_internal.h"

#include <unistd.h>

static void added_tracks(SCREEN *s, const char *name, const char *from, int n,
                         DAW_TRACK **added, const char *err, const char *warn);
static void say_warned(SCREEN *s, const char *what, const char *warn);

/* a track preset's tracks at the end; one undo step */
void daw_screen_load_track_preset(SCREEN *s, const char *path,
                                  const char *text) {
  char name[256], err[512], warn[2048], label[320];
  snprintf(name, sizeof name, "%s", daw_screen_base_name(path));
  char *dot = strrchr(name, '.');
  if (dot && dot != name) {
    *dot = '\0';
  }
  snprintf(label, sizeof label, "Load %.120s", name);
  daw_screen_edit(s, label);
  DAW_TRACK **added;
  const int n = daw_track_preset_load(s->p, text, DAW_SAMPLE_HEAD, &added, err,
                                      sizeof err, warn, sizeof warn);
  added_tracks(s, name, "its preset", n, added, err, warn);
}

/* a track preset's devices into the selected track: after the device in
 * focus, else at its end; onto a MIDI track without an instrument the
 * whole chain, else its effects alone. One undo step */
void daw_screen_load_track_preset_into(SCREEN *s, const char *path,
                                       const char *text) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t) {
    daw_screen_fail(s, "No track to load it into.");
    return;
  }
  char name[256], err[512], warn[2048], label[320];
  snprintf(name, sizeof name, "%s", daw_screen_base_name(path));
  char *dot = strrchr(name, '.');
  if (dot && dot != name) {
    *dot = '\0';
  }
  const int notes =
      t->kind == DAW_TRACK_MIDI && !daw_ui_has_instrument(&t->chain);
  DAW_DEVICE *f = notes ? NULL : daw_screen_selected(s);
  size_t at = 0;
  int owner;
  DAW_CHAIN *c = f ? daw_project_find(s->p, f, &at, &owner) : NULL;
  at = c ? at + 1 : 0;
  if (!c) {
    c = &t->chain;
    at = notes ? daw_ui_midi_end(c) : c->n_devices;
  }
  snprintf(label, sizeof label, "Load %.120s into %.60s", name, t->name);
  daw_screen_edit(s, label);
  const int n =
      daw_track_preset_chain(s->p, text, DAW_SAMPLE_HEAD, c, at, notes, err,
                             sizeof err, warn, sizeof warn);
  int ok = n > 0;
  for (int i = 0; ok && i < n; i++) {
    ok = daw_edit_inserted(s->h, c, at + (size_t)i);
  }
  if (!ok) {
    daw_edit_cancel(s->h);
    if (n < 0) {
      daw_screen_fail(s, "%s", err);
    } else if (n == 0) {
      say_warned(s, "Nothing to load", warn);
    } else {
      daw_screen_fail(s, "Out of memory.");
    }
    return;
  }
  daw_screen_done(s);
  s->focus_dev = c->devices[at + (size_t)n - 1]->id;
  daw_screen_reinstall(s);
  snprintf(label, sizeof label, "%.120s: %d device%s into %.60s", name, n,
           n == 1 ? "" : "s", t->name);
  say_warned(s, label, warn);
}

/* --- from another project (the library, l1) ------------------------------ */

/* warn's first line into the message after what (the rest's in the log) */
static void say_warned(SCREEN *s, const char *what, const char *warn) {
  const char *nl = strchr(warn, '\n');
  if (warn[0]) {
    snprintf(s->msg, sizeof s->msg, "%s; %.*s", what,
             (int)(nl ? nl - warn : (ptrdiff_t)strlen(warn)), warn);
    ctui_logf(1, "[DAW:LIBRARY] %s: %s", what, warn);
  } else {
    snprintf(s->msg, sizeof s->msg, "%s", what);
  }
}

/* an open undo step's n tracks recorded and shown (added let go), or
 * the step cancelled */
static void added_tracks(SCREEN *s, const char *name, const char *from, int n,
                         DAW_TRACK **added, const char *err, const char *warn) {
  int ok = n > 0;
  /* by their places, lowest first: undone from the last */
  for (int i = 0; ok && i < n; i++) {
    ok = daw_edit_track_added(s->h, (size_t)daw_track_index(s->p, added[i]));
  }
  if (!ok) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "%s", n < 0 ? err : "Nothing imported.");
    free(added);
    return;
  }
  daw_screen_done(s);
  daw_screen_took(s, added[0]);
  char line[320];
  snprintf(line, sizeof line, "%.120s: %d track%s from %.120s", name, n,
           n == 1 ? "" : "s", from);
  say_warned(s, line, warn);
  free(added);
}

/* a track of another project (a group with its tracks) brought whole,
 * at the end; one undo step */
static void import_track(SCREEN *s, const char *dir, int track,
                         const char *name) {
  char err[512], warn[2048], label[320];
  snprintf(label, sizeof label, "Import %.120s", name);
  daw_screen_edit(s, label);
  DAW_TRACK **added;
  const size_t which = (size_t)track;
  const int n = daw_project_import(s->p, dir, &which, 1, DAW_SAMPLE_HEAD,
                                   &added, err, sizeof err, warn, sizeof warn);
  added_tracks(s, name, daw_screen_base_name(dir), n, added, err, warn);
}

/* a device (a rack) of another project's: after the device in focus,
 * else at the end of the selected track's chain, else on a track of its
 * own */
static void import_device(SCREEN *s, const char *dir, int track,
                          const size_t *path, size_t depth, const char *name) {
  char err[512], warn[2048], label[320];
  snprintf(label, sizeof label, "Load %.120s", name);
  daw_screen_edit(s, label);
  DAW_DEVICE *f = daw_screen_selected(s), *d = NULL;
  DAW_TRACK *tr = daw_screen_track(s);
  size_t at = 0;
  int owner, reused = 0;
  DAW_CHAIN *c = f ? daw_project_find(s->p, f, &at, &owner) : NULL;
  at = c ? at + 1 : 0;
  if (!c && tr) {
    c = &tr->chain;
    at = c->n_devices;
  }
  if (!c && (tr = daw_screen_add_track(s, name, &reused))) {
    c = &tr->chain;
    at = c->n_devices;
  }
  d = c ? daw_project_import_device(s->p, dir, track, path, depth, c, at,
                                    DAW_SAMPLE_HEAD, err, sizeof err, warn,
                                    sizeof warn)
        : NULL;
  if (!c) {
    snprintf(err, sizeof err, "No track to put it on.");
  }
  if (!d || !daw_edit_inserted(s->h, c, at)) {
    daw_edit_cancel(s->h);
    daw_screen_fail(s, "%s", d ? "Out of memory." : err);
    return;
  }
  daw_screen_done(s);
  s->focus_dev = d->id;
  daw_screen_reinstall(s);
  snprintf(label, sizeof label, "%.120s from %.120s", name,
           daw_screen_base_name(dir));
  say_warned(s, label, warn);
}

/* path inside a project (ui/browser.h's DAW_BROWSER_INSIDE): a track
 * imported, a device built */
void daw_screen_load_inside(SCREEN *s, const char *path) {
  size_t dl;
  const char *at = daw_browser_inside(path, &dl);
  char dir[4096];
  snprintf(dir, sizeof dir, "%.*s", (int)dl, path);
  int track;
  size_t p[64];
  const int depth = daw_project_at(at, &track, p, 64);
  const DAW_BROWSER_ENTRY *e = s->br.n ? &s->br.e[s->br.cursor] : NULL;
  const DAW_LIB_CANDIDATE *cand = daw_browser_candidate(&s->br);
  const char *name = cand ? cand->name : e ? e->name : "it";
  if (depth == 0 && track >= 0) {
    import_track(s, dir, track, name);
  } else if (depth > 0 && depth % 2) {
    import_device(s, dir, track, p, (size_t)depth, name);
  }
}

/* --- the Library place (l5) ---------------------------------------------- */

/* the projects scanned (their cache used) and shown */
void daw_screen_library_scan(SCREEN *s) {
  char root[4096], cache[4096], err[512];
  daw_screen_projects_root(root, sizeof root);
  const int cached = daw_library_cache(cache, sizeof cache);
  DAW_LIBRARY *l =
      daw_library_scan(root, cached ? cache : NULL, err, sizeof err);
  if (!l) {
    daw_screen_fail(s, "%s", err);
    return;
  }
  daw_browser_set_library(&s->br, l);
  daw_library_free(s->library);
  s->library = l;
  snprintf(s->msg, sizeof s->msg, "%zu candidates in %zu projects (%zu read)",
           l->n, l->projects, l->read);
}

/* opening the place: what a scan left is there without one */
void daw_screen_library_open(SCREEN *s) {
  char cache[4096];
  if (!s->library && daw_library_cache(cache, sizeof cache) &&
      !access(cache, R_OK)) {
    daw_screen_library_scan(s);
  }
}

/* c's preset saved as name; in dir, its macros said */
static int library_preset(SCREEN *s, const DAW_LIB_CANDIDATE *c,
                          const char *dir, const char *name, char *path,
                          size_t cap) {
  char err[512], warn[2048];
  DAW_LIB_VARY v;
  if (!daw_library_vary(c, &v, err, sizeof err)) {
    daw_screen_fail(s, "%s", err);
    return 0;
  }
  const int ok = daw_library_save(c, &v, dir, name, path, cap, err, sizeof err,
                                  warn, sizeof warn);
  if (!ok) {
    daw_screen_fail(s, "%s", err);
  } else if (warn[0]) {
    ctui_logf(1, "[DAW:LIBRARY] %s: %s", name, warn);
  }
  daw_library_vary_free(&v);
  return ok;
}

/* a run has no one place to bring it from: built as the rack it'd save */
void daw_screen_library_run(SCREEN *s, const DAW_LIB_CANDIDATE *c) {
  char cache[4096], path[4200];
  if (!daw_library_cache(cache, sizeof cache)) {
    snprintf(s->msg, sizeof s->msg, "No cache folder ($HOME isn't set).");
    return;
  }
  char *slash = strrchr(cache, '/');
  *slash = '\0';
  if (library_preset(s, c, cache, c->name, path, sizeof path)) {
    daw_screen_load_preset(s, path);
    unlink(path);
  }
}

void daw_screen_library_ask(SCREEN *s) {
  const DAW_LIB_CANDIDATE *c = daw_browser_candidate(&s->br);
  if (c) {
    snprintf(s->text_in, sizeof s->text_in, "%s", c->name);
    s->typing = 1;
    s->typing_for = TYPE_LIBRARY_PRESET;
  }
}

void daw_screen_library_save(SCREEN *s, const char *name) {
  const DAW_LIB_CANDIDATE *c = daw_browser_candidate(&s->br);
  char dir[2048], path[4096];
  if (!c) {
    return;
  }
  if (!daw_preset_dir(dir, sizeof dir)) {
    snprintf(s->msg, sizeof s->msg, "No home to save presets in.");
  } else if (library_preset(s, c, dir, name, path, sizeof path)) {
    daw_browser_add_place(&s->br, "Presets", dir);
    snprintf(s->msg, sizeof s->msg, "Saved as Presets/%.512s",
             path + strlen(dir) + 1);
  }
}

void daw_screen_library_free(SCREEN *s) {
  daw_library_free(s->library);
  s->library = NULL;
}
