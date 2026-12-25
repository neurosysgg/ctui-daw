#define _POSIX_C_SOURCE 200809L

/* The library in the browser (notes/daw-library.md): another
 * project's tracks and devices brought in, track presets loaded, the
 * Library place's scan, candidates brought in and saved. */

#include "screen_internal.h"

#include <unistd.h>

static void added_tracks(SCREEN *screen, const char *name, const char *from,
                         int len, DAW_TRACK **added, const char *err,
                         const char *warn);
static void say_warned(SCREEN *screen, const char *what, const char *warn);

/* a track preset's tracks at the end; one undo step */
void daw_screen_load_track_preset(SCREEN *screen, const char *path,
                                  const char *text) {
  char name[256];
  char err[512];
  char warn[2048];
  char label[320];
  snprintf(name, sizeof name, "%s", daw_screen_base_name(path));
  char *dot = strrchr(name, '.');

  if (dot && dot != name) {
    *dot = '\0';
  }

  snprintf(label, sizeof label, "Load %.120s", name);
  daw_screen_edit(screen, label);
  DAW_TRACK **added;
  const int count =
      daw_track_preset_load(screen->p, text, DAW_SAMPLE_HEAD, &added, err,
                            sizeof err, warn, sizeof warn);

  added_tracks(screen, name, "its preset", count, added, err, warn);
}

/* a track preset's devices into the selected track: after the device in
 * focus, else at its end; onto a MIDI track without an instrument the
 * whole chain, else its effects alone. One undo step */
void daw_screen_load_track_preset_into(SCREEN *screen, const char *path,
                                       const char *text) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track) {
    daw_screen_fail(screen, "No track to load it into.");
    return;
  }

  char name[256];
  char err[512];
  char warn[2048];
  char label[320];
  snprintf(name, sizeof name, "%s", daw_screen_base_name(path));
  char *dot = strrchr(name, '.');

  if (dot && dot != name) {
    *dot = '\0';
  }

  const int notes =
      track->kind == DAW_TRACK_MIDI && !daw_ui_has_instrument(&track->chain);
  DAW_DEVICE *device = notes ? NULL : daw_screen_selected(screen);
  size_t at = 0;
  int owner;
  DAW_CHAIN *chain =
      device ? daw_project_find(screen->p, device, &at, &owner) : NULL;

  at = chain ? at + 1 : 0;
  if (!chain) {
    chain = &track->chain;
    at = notes ? daw_ui_midi_end(chain) : chain->n_devices;
  }

  snprintf(label, sizeof label, "Load %.120s into %.60s", name, track->name);
  daw_screen_edit(screen, label);
  const int count =
      daw_track_preset_chain(screen->p, text, DAW_SAMPLE_HEAD, chain, at, notes,
                             err, sizeof err, warn, sizeof warn);
  int ok = count > 0;

  for (int i = 0; ok && i < count; i++) {
    ok = daw_edit_inserted(screen->h, chain, at + (size_t)i);
  }

  if (!ok) {
    daw_edit_cancel(screen->h);
    if (count < 0) {
      daw_screen_fail(screen, "%s", err);
    }

    else if (count == 0) {
      say_warned(screen, "Nothing to load", warn);
    }

    else {
      daw_screen_fail(screen, "Out of memory.");
    }

    return;
  }

  daw_screen_done(screen);
  screen->focus_dev = chain->devices[at + (size_t)count - 1]->id;
  daw_screen_reinstall(screen);
  snprintf(label, sizeof label, "%.120s: %d device%s into %.60s", name, count,
           count == 1 ? "" : "s", track->name);
  say_warned(screen, label, warn);
}

/* --- from another project (the library, l1) ------------------------------ */

/* warn's first line into the message after what (the rest's in the log) */
static void say_warned(SCREEN *screen, const char *what, const char *warn) {
  const char *nl = strchr(warn, '\n');
  if (warn[0]) {
    snprintf(screen->msg, sizeof screen->msg, "%s; %.*s", what,
             (int)(nl ? nl - warn : (ptrdiff_t)strlen(warn)), warn);
    ctui_logf(1, "[DAW:LIBRARY] %s: %s", what, warn);
  }

  else {
    snprintf(screen->msg, sizeof screen->msg, "%s", what);
  }
}

/* an open undo step's `len` tracks recorded and shown (added let go), or
 * the step cancelled */
static void added_tracks(SCREEN *screen, const char *name, const char *from,
                         int len, DAW_TRACK **added, const char *err,
                         const char *warn) {
  int ok = len > 0;
  /* by their places, lowest first: undone from the last */
  for (int i = 0; ok && i < len; i++) {
    ok = daw_edit_track_added(screen->h,
                              (size_t)daw_track_index(screen->p, added[i]));
  }

  if (!ok) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "%s",
             len < 0 ? err : "Nothing imported.");
    free(added);

    return;
  }

  daw_screen_done(screen);
  daw_screen_took(screen, added[0]);
  char line[320];

  snprintf(line, sizeof line, "%.120s: %d track%s from %.120s", name, len,
           len == 1 ? "" : "s", from);
  say_warned(screen, line, warn);
  free(added);
}

/* a track of another project (a group with its tracks) brought whole,
 * at the end; one undo step */
static void import_track(SCREEN *screen, const char *dir, int track,
                         const char *name) {
  char err[512];
  char warn[2048];
  char label[320];

  snprintf(label, sizeof label, "Import %.120s", name);
  daw_screen_edit(screen, label);
  DAW_TRACK **added;
  const size_t which = (size_t)track;
  const int count =
      daw_project_import(screen->p, dir, &which, 1, DAW_SAMPLE_HEAD, &added,
                         err, sizeof err, warn, sizeof warn);

  added_tracks(screen, name, daw_screen_base_name(dir), count, added, err,
               warn);
}

/* a device (a rack) of another project's: after the device in focus,
 * else at the end of the selected track's chain, else on a track of its
 * own */
static void import_device(SCREEN *screen, const char *dir, int track,
                          const size_t *path, size_t depth, const char *name) {
  char err[512];
  char warn[2048];
  char label[320];

  snprintf(label, sizeof label, "Load %.120s", name);
  daw_screen_edit(screen, label);
  DAW_DEVICE *device = daw_screen_selected(screen);
  DAW_DEVICE *dev = NULL;
  DAW_TRACK *other_track = daw_screen_track(screen);
  size_t at = 0;
  int owner;
  int reused = 0;
  DAW_CHAIN *chain =
      device ? daw_project_find(screen->p, device, &at, &owner) : NULL;

  at = chain ? at + 1 : 0;
  if (!chain && other_track) {
    chain = &other_track->chain;
    at = chain->n_devices;
  }

  if (!chain && (other_track = daw_screen_add_track(screen, name, &reused))) {
    chain = &other_track->chain;
    at = chain->n_devices;
  }

  dev = chain ? daw_project_import_device(screen->p, dir, track, path, depth,
                                          chain, at, DAW_SAMPLE_HEAD, err,
                                          sizeof err, warn, sizeof warn)
              : NULL;
  if (!chain) {
    snprintf(err, sizeof err, "No track to put it on.");
  }

  if (!dev || !daw_edit_inserted(screen->h, chain, at)) {
    daw_edit_cancel(screen->h);
    daw_screen_fail(screen, "%s", dev ? "Out of memory." : err);
    return;
  }

  daw_screen_done(screen);
  screen->focus_dev = dev->id;
  daw_screen_reinstall(screen);
  snprintf(label, sizeof label, "%.120s from %.120s", name,
           daw_screen_base_name(dir));
  say_warned(screen, label, warn);
}

/* path inside a project (ui/browser.h's DAW_BROWSER_INSIDE): a track
 * imported, a device built */
void daw_screen_load_inside(SCREEN *screen, const char *path) {
  size_t data_len;
  const char *at = daw_browser_inside(path, &data_len);
  char dir[4096];
  snprintf(dir, sizeof dir, "%.*s", (int)data_len, path);
  int track;
  size_t picks[64];
  const int depth = daw_project_at(at, &track, picks, 64);
  const DAW_BROWSER_ENTRY *entry =
      screen->br.n ? &screen->br.e[screen->br.cursor] : NULL;
  const DAW_LIB_CANDIDATE *cand = daw_browser_candidate(&screen->br);
  const char *name = cand ? cand->name : entry ? entry->name : "it";

  if (depth == 0 && track >= 0) {
    import_track(screen, dir, track, name);
  }

  else if (depth > 0 && depth % 2) {
    import_device(screen, dir, track, picks, (size_t)depth, name);
  }
}

/* --- the Library place (l5) ---------------------------------------------- */

/* the projects scanned (their cache used) and shown */
void daw_screen_library_scan(SCREEN *screen) {
  char root[4096];
  char cache[4096];
  char err[512];
  daw_screen_projects_root(root, sizeof root);
  const int cached = daw_library_cache(cache, sizeof cache);
  DAW_LIBRARY *library =
      daw_library_scan(root, cached ? cache : NULL, err, sizeof err);

  if (!library) {
    daw_screen_fail(screen, "%s", err);
    return;
  }

  daw_browser_set_library(&screen->br, library);
  daw_library_free(screen->library);
  screen->library = library;
  snprintf(screen->msg, sizeof screen->msg,
           "%zu candidates in %zu projects (%zu read)", library->n,
           library->projects, library->read);
}

/* opening the place: what a scan left is there without one */
void daw_screen_library_open(SCREEN *screen) {
  char cache[4096];
  if (!screen->library && daw_library_cache(cache, sizeof cache) &&
      !access(cache, R_OK)) {
    daw_screen_library_scan(screen);
  }
}

/* `candidate`'s preset saved as name; in dir, its macros said */
static int library_preset(SCREEN *screen, const DAW_LIB_CANDIDATE *candidate,
                          const char *dir, const char *name, char *path,
                          size_t cap) {
  char err[512];
  char warn[2048];
  DAW_LIB_VARY vary;

  if (!daw_library_vary(candidate, &vary, err, sizeof err)) {
    daw_screen_fail(screen, "%s", err);
    return 0;
  }

  const int ok = daw_library_save(candidate, &vary, dir, name, path, cap, err,
                                  sizeof err, warn, sizeof warn);
  if (!ok) {
    daw_screen_fail(screen, "%s", err);
  }

  else if (warn[0]) {
    ctui_logf(1, "[DAW:LIBRARY] %s: %s", name, warn);
  }

  daw_library_vary_free(&vary);
  return ok;
}

/* a run has no one place to bring it from: built as the rack it'd save */
void daw_screen_library_run(SCREEN *screen,
                            const DAW_LIB_CANDIDATE *candidate) {
  char cache[4096];
  char path[4200];

  if (!daw_library_cache(cache, sizeof cache)) {
    snprintf(screen->msg, sizeof screen->msg,
             "No cache folder ($HOME isn't set).");
    return;
  }

  char *slash = strrchr(cache, '/');
  *slash = '\0';

  if (library_preset(screen, candidate, cache, candidate->name, path,
                     sizeof path)) {
    daw_screen_load_preset(screen, path);
    unlink(path);
  }
}

void daw_screen_library_ask(SCREEN *screen) {
  const DAW_LIB_CANDIDATE *candidate = daw_browser_candidate(&screen->br);
  if (candidate) {
    snprintf(screen->text_in, sizeof screen->text_in, "%s", candidate->name);
    screen->typing = 1;
    screen->typing_for = TYPE_LIBRARY_PRESET;
  }
}

void daw_screen_library_save(SCREEN *screen, const char *name) {
  const DAW_LIB_CANDIDATE *candidate = daw_browser_candidate(&screen->br);
  char dir[2048];
  char path[4096];

  if (!candidate) {
    return;
  }

  if (!daw_preset_dir(dir, sizeof dir)) {
    snprintf(screen->msg, sizeof screen->msg, "No home to save presets in.");
  }

  else if (library_preset(screen, candidate, dir, name, path, sizeof path)) {
    daw_browser_add_place(&screen->br, "Presets", dir);
    snprintf(screen->msg, sizeof screen->msg, "Saved as Presets/%.512s",
             path + strlen(dir) + 1);
  }
}

void daw_screen_library_free(SCREEN *screen) {
  daw_library_free(screen->library);
  screen->library = NULL;
}
