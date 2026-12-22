#define _POSIX_C_SOURCE 200809L
#include "engine/device.h"
#include "import/autosave.h"
#include "import/files.h"
#include "import/pack.h"
#include "import/smf/smf.h"
#include "io/cpu.h"
#include "io/livehint.h"
#include "os/os.h"
#include "screen.h"
#include "screen_internal.h"
#include "ui/recent.h"
#include <sys/stat.h>

/* the starter project (screen.h) */
DAW_PROJECT *daw_screen_starter(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  if (!p) {
    return NULL;
  }
  DAW_TRACK *t = daw_track_add(p, "Synth", DAW_TRACK_MIDI, -1);
  DAW_TRACK *l = daw_track_add(p, "Layers", DAW_TRACK_MIDI, -1);
  if (!t || !l) {
    daw_project_free(p);
    return NULL;
  }
  t->chain.mixer.volume = 0.5f;
  daw_chain_add(&t->chain, "daw.synth");
  DAW_DEVICE *d = daw_chain_add(&t->chain, "udsp.delay");
  daw_device_set(d, "mix", 0.2f);

  l->chain.mixer.volume = 0.4f;
  DAW_DEVICE *rack = daw_chain_add(&l->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *a = rack ? daw_rack_add_chain(rack, "Sine") : NULL;
  DAW_CHAIN *b = rack ? daw_rack_add_chain(rack, "Square") : NULL;
  if (a && b) {
    daw_chain_add(a, "utrk.voice");
    d = daw_chain_add(b, "utrk.voice");
    daw_device_set(d, "wave", 1.0f); /* square */
    d = daw_chain_add(b, "udsp.svf");
    daw_device_set(d, "cutoff", 800.0f);
    b->mixer.volume = 0.5f;
  }
  daw_chain_add(&l->chain, "udsp.delay");
  return p;
}

static void restored(SCREEN *s) {
  s->drag = s->rebuild = 0;
  s->typing = 0;
  s->gesture++;
  daw_screen_all_notes_off(s);
  /* the track selected where it is now, if it's still there */
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    if (s->p->tracks[i]->id == s->sel_id) {
      s->track = (int)i;
    }
  }
  if (s->track >= (int)s->p->n_tracks) {
    s->track = s->p->n_tracks ? (int)s->p->n_tracks - 1 : 0;
  }
  daw_screen_tracks_one(s);
  s->cd.on = s->nd.on = 0;
  daw_screen_range_clear(s);
  s->fill.on = 0;
  daw_roll_sel_clear(&s->rsel); /* the flags are by position */
  s->sel_id = s->p->n_tracks ? s->p->tracks[s->track]->id : 0;
  daw_screen_route(s);
  s->focus = -1;
  s->dev_sel = 0;
  s->n_shown = 0;
  daw_screen_reinstall(s);
  daw_engine_loop(s->e, s->p->looping, s->p->loop[0], s->p->loop[1]);
}

void daw_screen_undo(SCREEN *s, int redo) {
  daw_screen_tracks_one(s); /* what's picked may be what comes back */
  const char *what = redo ? daw_history_redo(s->h) : daw_history_undo(s->h);
  if (!what) {
    snprintf(s->msg, sizeof s->msg, "Nothing to %s.", redo ? "redo" : "undo");
    return;
  }
  snprintf(s->msg, sizeof s->msg, "%s: %s", redo ? "Redid" : "Undid", what);
  s->quit_asked = s->new_asked = 0;
  restored(s);
}

/* where a typed folder goes: ~ for home; a bare name under the
 * projects folder (config.json's "projects", ~/Music/ctui-daw) */
static void folder_of(const char *typed, char *out, size_t cap) {
  const char *home = daw_os_home();
  if (typed[0] == '~' && home) {
    snprintf(out, cap, "%s%s", home, typed + 1);
  } else if (!strchr(typed, '/')) {
    char root[4096];
    daw_screen_projects_root(root, sizeof root);
    snprintf(out, cap, "%.3800s/%s", root, typed);
  } else {
    snprintf(out, cap, "%s", typed);
  }
}

void daw_screen_save_project(SCREEN *s, const char *folder) {
  char dir[4096], err[512];
  folder_of(folder, dir, sizeof dir);
  if (!dir[0]) {
    snprintf(s->msg, sizeof s->msg, "A project needs a folder.");
    return;
  }
  char found[4096];
  const int other = strcmp(dir, s->dir) && strcmp(dir, s->save_over);
  if (other && daw_project_is(dir, found, sizeof found)) {
    snprintf(s->save_over, sizeof s->save_over, "%s", dir);
    snprintf(s->msg, sizeof s->msg,
             "%.500s holds a project: Enter again replaces it, Esc keeps it.",
             dir);
    return; /* the name still being typed */
  }
  if (other && daw_folder_used(dir)) { /* files, not a project's */
    snprintf(s->save_over, sizeof s->save_over, "%s", dir);
    snprintf(s->msg, sizeof s->msg,
             "%.500s isn't empty: Enter again saves the project in among "
             "its files, Esc keeps it.",
             dir);
    return;
  }
  s->save_over[0] = '\0';
  s->typing = 0;
  daw_screen_loads_wait(s); /* what's read behind, whole first */
  daw_plugins_keep(s->p, daw_engine_plan(s->e), 1); /* their states now */
  if (!daw_project_save(s->p, dir, err, sizeof err)) {
    daw_screen_fail(s, "Not saved: %s", err);
    return;
  }
  daw_history_saved(s->h);
  daw_screen_autosave_drop(s);
  s->quit_asked = s->new_asked = 0;
  if (strcmp(dir, s->dir)) {
    snprintf(s->dir, sizeof s->dir, "%s", dir);
    const char *slash = strrchr(dir, '/');
    snprintf(s->title, sizeof s->title, "%.255s", slash ? slash + 1 : dir);
  }
  daw_screen_recent_note(s);
  snprintf(s->msg, sizeof s->msg, "Saved %.600s/project.json", dir);
}

/* the live pool's count worked out as the project plays, from the one
 * it ran on when it was left (p3: the folder's hint; none, one) */
void daw_screen_live_start(SCREEN *s) {
  if (!s->live) {
    return;
  }
  const unsigned hint =
      s->dir[0] ? daw_live_hint(s->dir, s->quantum, daw_pool_threads(s->live))
                : 0;
  daw_engine_threads(s->e, hint ? hint : 1, 1);
}

/* the project left: the count it ran on, its hint for next time */
void daw_screen_live_end(SCREEN *s) {
  DAW_ENGINE_STATE st;
  if (s->live && s->dir[0] && daw_engine_state(s->e, &st) && st.threads) {
    daw_live_hint_save(s->dir, s->quantum, st.threads);
  }
}

void daw_screen_recent_note(SCREEN *s) {
  char err[256];
  if (s->dir[0]) { /* a failure isn't worth a line: the list is a help */
    daw_recent_note(s->dir, s->title, (int64_t)time(NULL), err, sizeof err);
  }
}

void daw_screen_new_project(SCREEN *s) {
  DAW_PROJECT *p = daw_screen_starter();
  if (!p) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  if (daw_screen_open_project(s, p, "new project", NULL)) {
    snprintf(s->msg, sizeof s->msg, "A new project.");
  }
}

int daw_screen_open_project(SCREEN *s, DAW_PROJECT *p, const char *title,
                            const char *dir) {
  char err[256];
  DAW_HISTORY *h = daw_history_new(p, UNDO_STEPS);
  DAW_PROJECT **r =
      realloc(s->retired, (s->n_retired + 1) * sizeof *s->retired);
  if (r) {
    s->retired = r; /* grown even when h failed: the old block is gone */
  }
  if (!h || !r) {
    daw_history_free(h);
    daw_project_free(p);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return 0;
  }
  daw_screen_live_end(s);
  daw_screen_all_notes_off(s);
  daw_engine_stop(s->e);
  daw_screen_record_stop(s); /* its take finds no tracks: dropped */
  if (!daw_engine_install(s->e, p, err, sizeof err)) {
    daw_history_free(h);
    daw_project_free(p);
    daw_screen_fail(s, "%s", err);
    return 0;
  }
  s->retired[s->n_retired++] = s->p;
  daw_history_free(s->h);
  s->h = h;
  s->p = p;
  daw_screen_automated_knobs(s);
  daw_screen_reinstall(s); /* again: its inputs patched */
  daw_engine_loop(s->e, p->looping, p->loop[0], p->loop[1]); /* its own */
  snprintf(s->title, sizeof s->title, "%s", title);
  snprintf(s->dir, sizeof s->dir, "%s", dir ? dir : "");
  daw_screen_recent_note(s);
  daw_screen_live_start(s);
  s->quit_asked = s->new_asked = 0;
  s->auto_file[0] = '\0'; /* the old one's, if left: offered when it opens */
  s->auto_serial = 0;
  /* nothing points into the old project any more */
  daw_clip_free(s->board);
  s->board = NULL;
  daw_screen_range_board_free(s);
  daw_screen_range_clear(s);
  s->fill.on = 0;
  s->detail = DETAIL_DEVICES;
  s->roll_clip = NULL;
  daw_roll_sel_free(&s->rsel);
  s->cd.on = s->nd.on = s->drag = s->rebuild = 0;
  s->typing = s->learning = s->picking = s->in_picking = 0;
  s->n_shown = 0;
  s->focus = -1;
  s->focus_dev = 0;
  s->dev_sel = 0;
  s->dev_drag = 0;
  s->scroll = 0;
  s->track = 0;
  s->lane_take = -1;
  daw_screen_tracks_one(s);
  s->cursor = 0;
  s->pane = PANE_ARRANGE;
  daw_arr_view_init(&s->view);
  s->view.grid = p->grid_arrange; /* the views' grids, as saved */
  s->roll.time.grid = p->grid_roll;
  s->sel_id = p->n_tracks ? p->tracks[0]->id : 0;
  daw_screen_route(s);
  return 1;
}

/* a .dawproject or an FL Studio project imported behind (u1f, fl1):
 * converted, saved into a folder
 * of its own and loaded on the loader's thread -- the song playing on
 * meanwhile -- then swapped in; Esc cancels it */
typedef struct {
  DAW_JOB job;
  char path[4096], work[4096], cache[4096];
  uint32_t rate;
  int flp;      /* an FL Studio project's (flp.h), else a .dawproject's */
  int smf;      /* a MIDI file's (smf.h): no samples, so no work folder */
  int open;     /* a project's folder (or a package) opened, not imported */
  int recover;  /* path is an autosave's, of dir, named name */
  int untitled; /* a template's folder: opened as a new project */
  char name[256], dir[4096];
  DAW_PROJECT *p; /* the one loaded */
  size_t lines;   /* what didn't come across */
  int saved;
  char err[640];
  char warn[8192]; /* what the load left to say */
} IMPORT_JOB;

void daw_screen_load_warnings(SCREEN *s, const char *warn) {
  size_t n = 0;
  const char *shown = warn; /* the first; a sample gone before a plugin */
  int shown_len = 0, sample = 0;
  for (const char *l = warn; *l;) {
    const char *end = strchr(l, '\n');
    const int len = end ? (int)(end - l) : (int)strlen(l);
    ctui_logf(E_WRN, "[DAW:LOAD] %.*s\n", len, l);
    const int gone = daw_os_memmem(l, (size_t)len, "missing", 7) != NULL;
    if (!n || (gone && !sample)) {
      shown = l;
      shown_len = len;
      sample = gone;
    }
    n++;
    l += len + (end != NULL);
  }
  if (n) {
    snprintf(s->msg, sizeof s->msg, "Loaded, %zu problem%s: %.*s%s", n,
             n == 1 ? "" : "s", shown_len < 500 ? shown_len : 500, shown,
             n > 1 ? " ... (all in the log)" : "");
  }
}

/* the project an import loaded, swapped in */
void daw_screen_open_imported(SCREEN *s) {
  DAW_PROJECT *p = s->opened;
  s->opened = NULL;
  if (!p) {
    return;
  }
  daw_plugins_resolve(p, NULL, 0); /* its VST3s, those installed */
  const int recovered = s->opened_recovered;
  s->opened_recovered = 0;
  if (s->opened_untitled) {
    s->opened_untitled = 0;
    if (daw_screen_open_project(s, p, "new project", NULL)) {
      snprintf(s->msg, sizeof s->msg, "A new project from the template %.300s.",
               s->opened_name);
      daw_screen_load_warnings(s, s->opened_warn);
    }
    return;
  }
  if (daw_screen_open_project(s, p, s->opened_name, s->opened_dir)) {
    if (recovered) {
      daw_autosave_answered(s->auto_old);
      daw_history_unsaved(s->h);
      s->auto_serial = UINT64_MAX; /* written again before any edit */
      snprintf(s->msg, sizeof s->msg, "Restored: not saved yet (ctrl+S).");
      daw_screen_load_warnings(s, s->opened_warn);
      return;
    }
    if (daw_screen_autosave_offer(s)) {
      return; /* its question on the line */
    }
    if (s->opened_as_is) {
      snprintf(s->msg, sizeof s->msg, "Opened %.500s", s->opened_dir);
    } else if (s->opened_lines) {
      snprintf(s->msg, sizeof s->msg,
               "Imported into %.400s: %zu thing%s didn't come across "
               "(import.txt there)",
               s->opened_dir, s->opened_lines, s->opened_lines == 1 ? "" : "s");
    } else {
      snprintf(s->msg, sizeof s->msg, "Imported into %.500s", s->opened_dir);
    }
    daw_screen_load_warnings(s, s->opened_warn);
  }
}

/* a project's folder loaded as it is -- a package's, the folder beside
 * it, unpacked into first when it isn't there */
static void open_run(IMPORT_JOB *m) {
  char err[512];
  char *warn = m->warn;
  const size_t warnlen = sizeof m->warn;
  if (m->recover) {
    m->p = daw_autosave_load(m->path, DAW_SAMPLE_HEAD, err, sizeof err, warn,
                             warnlen);
    if (!m->p) {
      snprintf(m->err, sizeof m->err, "Not restored: %.600s", err);
    }
    return;
  }
  if (daw_pack_is(m->path)) {
    if (!daw_pack_open_beside(m->path, m->dir, sizeof m->dir, err,
                              sizeof err)) {
      snprintf(m->err, sizeof m->err, "Not unpacked: %.600s", err);
      return;
    }
  } else {
    snprintf(m->dir, sizeof m->dir, "%s", m->path);
  }
  const char *base = strrchr(m->dir, '/');
  snprintf(m->name, sizeof m->name, "%.255s", base ? base + 1 : m->dir);
  if (atomic_load(&m->job.cancelled)) {
    return;
  }
  m->p =
      daw_project_load(m->dir, DAW_SAMPLE_HEAD, err, sizeof err, warn, warnlen);
  if (!m->p) {
    snprintf(m->err, sizeof m->err, "Not opened: %.600s", err);
  }
}

static void import_run(DAW_JOB *j) {
  IMPORT_JOB *m = (IMPORT_JOB *)j;
  if (m->open) {
    open_run(m);
    return;
  }
  char err[512], *report = NULL;
  DAW_PROJECT *p;
  if (m->smf) { /* its warnings, a line each, the report */
    report = calloc(1, 4096);
    p = report ? daw_smf_import(m->path, m->rate, err, sizeof err, report, 4096)
               : NULL;
    if (!report) {
      snprintf(err, sizeof err, "out of memory");
    }
  } else if (m->flp) {
    p = daw_flp_import(m->path, m->rate, m->work, m->cache, DAW_SAMPLE_HEAD, 0,
                       &report, err, sizeof err);
  } else {
    p = daw_dawproject_import(m->path, m->rate, m->work, m->cache,
                              DAW_SAMPLE_HEAD, &report, err, sizeof err);
  }
  if (!p) {
    snprintf(m->err, sizeof m->err, "Not imported: %.600s", err);
    free(report);
    return;
  }
  if (atomic_load(&j->cancelled)) {
    daw_project_free(p);
    free(report);
    return;
  }
  /* a new folder named after the file, numbered past those there */
  const char *base = strrchr(m->path, '/');
  base = base ? base + 1 : m->path;
  const char *dot = strrchr(base, '.');
  snprintf(m->name, sizeof m->name, "%.*s",
           (int)(dot && dot != base ? dot - base : (int)strlen(base)), base);
  struct stat st;
  for (int n = 1;; n++) {
    char typed[300];
    if (n == 1) {
      snprintf(typed, sizeof typed, "%.255s", m->name);
    } else {
      snprintf(typed, sizeof typed, "%.255s-%d", m->name, n);
    }
    folder_of(typed, m->dir, sizeof m->dir);
    if (stat(m->dir, &st) != 0) {
      break;
    }
  }
  m->saved = daw_project_save(p, m->dir, err, sizeof err);
  daw_project_free(p);
  if (m->saved && report && report[0]) {
    char file[4200];
    snprintf(file, sizeof file, "%s/import.txt", m->dir);
    daw_file_put(file, report, err, sizeof err);
  }
  for (const char *c = report; c && *c; c++) {
    m->lines += *c == '\n';
  }
  free(report);
  if (!m->saved) {
    snprintf(m->err, sizeof m->err, "Not imported: %.600s", err);
    return;
  }
  if (atomic_load(&j->cancelled)) {
    return; /* the folder's there; not opened */
  }
  m->p = daw_project_load(m->dir, DAW_SAMPLE_HEAD, err, sizeof err, m->warn,
                          sizeof m->warn);
  if (!m->p) {
    snprintf(m->err, sizeof m->err, "Imported, not opened: %.500s", err);
  }
}

static void import_apply(DAW_JOB *j, void *ui) {
  IMPORT_JOB *m = (IMPORT_JOB *)j;
  SCREEN *s = ui;
  if (!m->p) {
    daw_screen_fail(s, "%s", m->err);
    return;
  }
  DAW_PROJECT *p = m->p;
  m->p = NULL;                 /* the screen's, or freed by it */
  daw_project_free(s->opened); /* an earlier one held: this one instead */
  s->opened = p;
  snprintf(s->opened_name, sizeof s->opened_name, "%s", m->name);
  snprintf(s->opened_dir, sizeof s->opened_dir, "%s", m->dir);
  s->opened_lines = m->lines;
  snprintf(s->opened_warn, sizeof s->opened_warn, "%s", m->warn);
  s->opened_as_is = m->open;
  s->opened_recovered = m->recover;
  s->opened_untitled = m->untitled;
  if (!s->in_wait) {
    daw_screen_open_imported(s);
  }
}

static void import_free(DAW_JOB *j) {
  daw_project_free(((IMPORT_JOB *)j)->p);
  free(j);
}

/* an import, or a project opened as it is (open), posted behind */
static void post(SCREEN *s, const char *path, int open, int untitled) {
  if (daw_loader_has(s->loader, IMPORT_KEY)) {
    snprintf(s->msg, sizeof s->msg, "Already opening one (Esc stops it).");
    return;
  }
  IMPORT_JOB *m = calloc(1, sizeof(*m));
  if (!m) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  m->open = open;
  m->untitled = untitled;
  m->smf = !open && daw_smf_is(path);
  m->flp = !open && !m->smf && !daw_dawproject_is(path);
  if (!open && !m->smf &&
      (!(m->flp ? daw_flp_work_dir(path, m->work, sizeof m->work)
                : daw_dawproject_work_dir(path, m->work, sizeof m->work)) ||
       !daw_clip_cache_dir(m->cache, sizeof m->cache))) {
    free(m);
    snprintf(s->msg, sizeof s->msg, "No cache folder to import into.");
    return;
  }
  snprintf(m->path, sizeof m->path, "%s", path);
  m->rate = s->p->rate;
  m->job.run = import_run;
  m->job.apply = import_apply;
  m->job.free = import_free;
  m->job.key = IMPORT_KEY;
  if (!s->loader) { /* none: at once, as it was */
    import_run(&m->job);
    import_apply(&m->job, s);
    import_free(&m->job);
    return;
  }
  daw_loader_post(s->loader, &m->job);
  const char *base = strrchr(path, '/');
  snprintf(s->msg, sizeof s->msg, "%s %.500s (Esc stops it)",
           !open               ? "Importing"
           : daw_pack_is(path) ? "Unpacking and opening"
                               : "Opening",
           base ? base + 1 : path);
}

void daw_screen_import(SCREEN *s, const char *path) { post(s, path, 0, 0); }

void daw_screen_open_folder(SCREEN *s, const char *path) {
  post(s, path, 1, 0);
}

void daw_screen_open_template(SCREEN *s, const char *path) {
  post(s, path, 1, 1);
}

void daw_screen_begin_template(SCREEN *s) {
  s->tpl_over[0] = '\0';
  snprintf(s->text_in, sizeof s->text_in, "%.255s", s->title);
  char *dot = strrchr(s->text_in, '.');
  if (dot && dot != s->text_in) {
    *dot = '\0'; /* a .utrk's name */
  }
  s->typing = 1;
  s->typing_for = TYPE_TEMPLATE;
}

void daw_screen_save_template(SCREEN *s, const char *name) {
  char root[4096], dir[4400], found[4400], err[512];
  if (!daw_templates_name_ok(name)) {
    snprintf(s->msg, sizeof s->msg,
             "A template's name: not empty, no /, not starting with a dot.");
    return; /* still being typed */
  }
  if (!daw_templates_dir(root, sizeof root)) {
    daw_screen_fail(s, "No folder for templates (no home).");
    s->typing = 0;
    return;
  }
  snprintf(dir, sizeof dir, "%s/%s", root, name);
  if (daw_project_is(dir, found, sizeof found) && strcmp(name, s->tpl_over)) {
    snprintf(s->tpl_over, sizeof s->tpl_over, "%s", name);
    snprintf(s->msg, sizeof s->msg,
             "There's a template %.300s: Enter again replaces it, Esc keeps "
             "it.",
             name);
    return;
  }
  s->tpl_over[0] = '\0';
  s->typing = 0;
  daw_screen_loads_wait(s); /* what's read behind, whole first */
  daw_plugins_keep(s->p, daw_engine_plan(s->e), 1); /* their states now */
  if (!daw_project_save(s->p, dir, err, sizeof err)) {
    daw_screen_fail(s, "Template not saved: %s", err);
    return;
  }
  snprintf(s->msg, sizeof s->msg,
           "Saved as the template %.300s (the start screen lists it).", name);
}

/* the autosave in file as the project now, in its folder under its name */
void daw_screen_recover(SCREEN *s, const char *file) {
  if (daw_loader_has(s->loader, IMPORT_KEY)) {
    snprintf(s->msg, sizeof s->msg, "Already opening one (Esc stops it).");
    return;
  }
  IMPORT_JOB *m = calloc(1, sizeof(*m));
  if (!m) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  m->open = m->recover = 1;
  snprintf(m->path, sizeof m->path, "%s", file);
  snprintf(m->dir, sizeof m->dir, "%s", s->dir);
  snprintf(m->name, sizeof m->name, "%.255s", s->title);
  m->job.run = import_run;
  m->job.apply = import_apply;
  m->job.free = import_free;
  m->job.key = IMPORT_KEY;
  s->pj_on = 0;
  if (!s->loader) {
    import_run(&m->job);
    import_apply(&m->job, s);
    import_free(&m->job);
    return;
  }
  daw_loader_post(s->loader, &m->job);
  snprintf(s->msg, sizeof s->msg, "Restoring...");
}

/* ctrl+S: into its folder; the first time (or ctrl+shift+S) the folder
 * asked, a name under the projects folder offered */
void daw_screen_begin_save(SCREEN *s, int as) {
  if (s->dir[0] && !as) {
    daw_screen_save_project(s, s->dir);
    return;
  }
  s->save_over[0] = '\0';
  if (s->dir[0]) {
    snprintf(s->text_in, sizeof s->text_in, "%.1000s", s->dir);
  } else {
    char name[256];
    snprintf(name, sizeof name, "%s", s->title);
    char *dot = strrchr(name, '.');
    if (dot && dot != name) {
      *dot = '\0'; /* a .utrk's name */
    }
    char root[4096], shown[4096];
    daw_screen_projects_root(root, sizeof root);
    const char *home = daw_os_home();
    const size_t hl = home ? strlen(home) : 0;
    if (hl && !strncmp(root, home, hl) && root[hl] == '/') {
      snprintf(shown, sizeof shown, "~%s", root + hl); /* as typed */
    } else {
      snprintf(shown, sizeof shown, "%s", root);
    }
    snprintf(s->text_in, sizeof s->text_in, "%.700s/%.300s", shown, name);
  }
  s->typing = 1;
  s->typing_for = TYPE_SAVE;
}

/* q, ctrl+Q: with unsaved changes asked once */
int daw_screen_quit(SCREEN *s) {
  if (daw_history_dirty(s->h) && !s->quit_asked) {
    s->quit_asked = 1;
    snprintf(s->msg, sizeof s->msg,
             "Unsaved changes: ctrl+S saves, quitting again leaves without.");
    return 1;
  }
  if (daw_history_dirty(s->h) && s->auto_file[0]) {
    daw_autosave_keep(s->auto_file); /* quit without saving: not lost yet */
    s->auto_file[0] = '\0';
  }
  daw_screen_autosave_drop(s); /* left by the user: not a crash */
  ctui_app_quit();
  return 0;
}
