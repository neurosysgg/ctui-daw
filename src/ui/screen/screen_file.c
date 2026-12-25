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
  DAW_PROJECT *project = daw_project_new(48000);
  if (!project) {
    return NULL;
  }

  DAW_TRACK *synth_track = daw_track_add(project, "Synth", DAW_TRACK_MIDI, -1);
  DAW_TRACK *layers_track =
      daw_track_add(project, "Layers", DAW_TRACK_MIDI, -1);

  if (!synth_track || !layers_track) {
    daw_project_free(project);
    return NULL;
  }

  synth_track->chain.mixer.volume = 0.5f;
  daw_chain_add(&synth_track->chain, "daw.synth");
  DAW_DEVICE *udsp_delay = daw_chain_add(&synth_track->chain, "udsp.delay");

  daw_device_set(udsp_delay, "mix", 0.2f);

  layers_track->chain.mixer.volume = 0.4f;
  DAW_DEVICE *rack = daw_chain_add(&layers_track->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *a = rack ? daw_rack_add_chain(rack, "Sine") : NULL;
  DAW_CHAIN *b = rack ? daw_rack_add_chain(rack, "Square") : NULL;

  if (a && b) {
    daw_chain_add(a, "utrk.voice");
    udsp_delay = daw_chain_add(b, "utrk.voice");
    daw_device_set(udsp_delay, "wave", 1.0f); /* square */
    udsp_delay = daw_chain_add(b, "udsp.svf");
    daw_device_set(udsp_delay, "cutoff", 800.0f);
    b->mixer.volume = 0.5f;
  }

  daw_chain_add(&layers_track->chain, "udsp.delay");
  return project;
}

static void restored(SCREEN *screen) {
  screen->drag = screen->rebuild = 0;
  screen->typing = 0;
  screen->gesture++;
  daw_screen_all_notes_off(screen);

  /* the track selected where it is now, if it's still there */
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    if (screen->p->tracks[i]->id == screen->sel_id) {
      screen->track = (int)i;
    }
  }

  if (screen->track >= (int)screen->p->n_tracks) {
    screen->track = screen->p->n_tracks ? (int)screen->p->n_tracks - 1 : 0;
  }

  daw_screen_tracks_one(screen);
  screen->cd.on = screen->nd.on = 0;
  daw_screen_range_clear(screen);
  screen->fill.on = 0;
  daw_roll_sel_clear(&screen->rsel); /* the flags are by position */
  screen->sel_id =
      screen->p->n_tracks ? screen->p->tracks[screen->track]->id : 0;
  daw_screen_route(screen);
  screen->focus = -1;
  screen->dev_sel = 0;
  screen->n_shown = 0;
  daw_screen_reinstall(screen);
  daw_engine_loop(screen->e, screen->p->looping, screen->p->loop[0],
                  screen->p->loop[1]);
}

void daw_screen_undo(SCREEN *screen, int redo) {
  daw_screen_tracks_one(screen); /* what's picked may be what comes back */
  const char *what =
      redo ? daw_history_redo(screen->h) : daw_history_undo(screen->h);

  if (!what) {
    snprintf(screen->msg, sizeof screen->msg, "Nothing to %s.",
             redo ? "redo" : "undo");
    return;
  }

  snprintf(screen->msg, sizeof screen->msg, "%s: %s", redo ? "Redid" : "Undid",
           what);
  screen->quit_asked = screen->new_asked = 0;
  restored(screen);
}

/* where a typed folder goes: ~ for home; a bare name under the
 * projects folder (config.json's "projects", ~/Music/ctui-daw) */
static void folder_of(const char *typed, char *out, size_t cap) {
  const char *home = daw_os_home();
  if (typed[0] == '~' && home) {
    snprintf(out, cap, "%s%s", home, typed + 1);
  }

  else if (!strchr(typed, '/')) {
    char root[4096];
    daw_screen_projects_root(root, sizeof root);
    snprintf(out, cap, "%.3800s/%s", root, typed);
  }

  else {
    snprintf(out, cap, "%s", typed);
  }
}

void daw_screen_save_project(SCREEN *screen, const char *folder) {
  char dir[4096];
  char err[512];

  folder_of(folder, dir, sizeof dir);
  if (!dir[0]) {
    snprintf(screen->msg, sizeof screen->msg, "A project needs a folder.");
    return;
  }

  char found[4096];
  const int other = strcmp(dir, screen->dir) && strcmp(dir, screen->save_over);

  if (other && daw_project_is(dir, found, sizeof found)) {
    snprintf(screen->save_over, sizeof screen->save_over, "%s", dir);
    snprintf(screen->msg, sizeof screen->msg,
             "%.500s holds a project: Enter again replaces it, Esc keeps it.",
             dir);
    return; /* the name still being typed */
  }

  if (other && daw_folder_used(dir)) {
    /* files, not a project's */
    snprintf(screen->save_over, sizeof screen->save_over, "%s", dir);
    snprintf(screen->msg, sizeof screen->msg,
             "%.500s isn't empty: Enter again saves the project in among "
             "its files, Esc keeps it.",
             dir);
    return;
  }

  screen->save_over[0] = '\0';
  screen->typing = 0;
  daw_screen_loads_wait(screen); /* what's read behind, whole first */
  daw_plugins_keep(screen->p, daw_engine_plan(screen->e),
                   1); /* their states now */

  if (!daw_project_save(screen->p, dir, err, sizeof err)) {
    daw_screen_fail(screen, "Not saved: %s", err);
    return;
  }

  daw_history_saved(screen->h);
  daw_screen_autosave_drop(screen);
  screen->quit_asked = screen->new_asked = 0;

  if (strcmp(dir, screen->dir)) {
    snprintf(screen->dir, sizeof screen->dir, "%s", dir);
    const char *slash = strrchr(dir, '/');

    snprintf(screen->title, sizeof screen->title, "%.255s",
             slash ? slash + 1 : dir);
  }

  daw_screen_recent_note(screen);
  snprintf(screen->msg, sizeof screen->msg, "Saved %.600s/project.json", dir);
}

/* the live pool's count worked out as the project plays, from the one
 * it ran on when it was left (p3: the folder's hint; none, one) */
void daw_screen_live_start(SCREEN *screen) {
  if (!screen->live) {
    return;
  }

  const unsigned hint = screen->dir[0]
                            ? daw_live_hint(screen->dir, screen->quantum,
                                            daw_pool_threads(screen->live))
                            : 0;
  daw_engine_threads(screen->e, hint ? hint : 1, 1);
}

/* the project left: the count it ran on, its hint for next time */
void daw_screen_live_end(SCREEN *screen) {
  DAW_ENGINE_STATE state;
  if (screen->live && screen->dir[0] && daw_engine_state(screen->e, &state) &&
      state.threads) {
    daw_live_hint_save(screen->dir, screen->quantum, state.threads);
  }
}

void daw_screen_recent_note(SCREEN *screen) {
  char err[256];
  if (screen->dir[0]) {
    /* a failure isn't worth a line: the list is a help */
    daw_recent_note(screen->dir, screen->title, (int64_t)time(NULL), err,
                    sizeof err);
  }
}

void daw_screen_new_project(SCREEN *screen) {
  DAW_PROJECT *project = daw_screen_starter();
  if (!project) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  if (daw_screen_open_project(screen, project, "new project", NULL)) {
    snprintf(screen->msg, sizeof screen->msg, "A new project.");
  }
}

int daw_screen_open_project(SCREEN *screen, DAW_PROJECT *project,
                            const char *title, const char *dir) {
  char err[256];
  DAW_HISTORY *history = daw_history_new(project, UNDO_STEPS);
  DAW_PROJECT **grown = realloc(screen->retired, (screen->n_retired + 1) *
                                                     sizeof *screen->retired);

  if (grown) {
    screen->retired =
        grown; /* grown even when `history` failed: the old block is gone */
  }

  if (!history || !grown) {
    daw_history_free(history);
    daw_project_free(project);
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");

    return 0;
  }

  daw_screen_live_end(screen);
  daw_screen_all_notes_off(screen);
  daw_engine_stop(screen->e);
  daw_screen_record_stop(screen); /* its take finds no tracks: dropped */

  if (!daw_engine_install(screen->e, project, err, sizeof err)) {
    daw_history_free(history);
    daw_project_free(project);
    daw_screen_fail(screen, "%s", err);

    return 0;
  }

  screen->retired[screen->n_retired++] = screen->p;
  daw_history_free(screen->h);
  screen->h = history;
  screen->p = project;
  daw_screen_automated_knobs(screen);
  daw_screen_reinstall(screen); /* again: its inputs patched */
  daw_engine_loop(screen->e, project->looping, project->loop[0],
                  project->loop[1]); /* its own */
  snprintf(screen->title, sizeof screen->title, "%s", title);
  snprintf(screen->dir, sizeof screen->dir, "%s", dir ? dir : "");
  daw_screen_recent_note(screen);
  daw_screen_live_start(screen);
  screen->quit_asked = screen->new_asked = 0;
  screen->auto_file[0] =
      '\0'; /* the old one's, if left: offered when it opens */
  screen->auto_serial = 0;
  /* nothing points into the old project any more */
  daw_clip_free(screen->board);
  screen->board = NULL;
  daw_screen_range_board_free(screen);
  daw_screen_range_clear(screen);
  screen->fill.on = 0;
  screen->detail = DETAIL_DEVICES;
  screen->roll_clip = NULL;
  daw_roll_sel_free(&screen->rsel);
  screen->cd.on = screen->nd.on = screen->drag = screen->rebuild = 0;
  screen->typing = screen->learning = screen->picking = screen->in_picking = 0;
  screen->n_shown = 0;
  screen->focus = -1;
  screen->focus_dev = 0;
  screen->dev_sel = 0;
  screen->dev_drag = 0;
  screen->scroll = 0;
  screen->track = 0;
  screen->lane_take = -1;
  daw_screen_tracks_one(screen);
  screen->cursor = 0;
  screen->pane = PANE_ARRANGE;
  daw_arr_view_init(&screen->view);
  screen->view.grid = project->grid_arrange; /* the views' grids, as saved */
  screen->roll.time.grid = project->grid_roll;
  screen->sel_id = project->n_tracks ? project->tracks[0]->id : 0;
  daw_screen_route(screen);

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

void daw_screen_load_warnings(SCREEN *screen, const char *warn) {
  size_t count = 0;
  const char *shown = warn; /* the first; a sample gone before a plugin */
  int shown_len = 0;
  int sample = 0;

  for (const char *line = warn; *line;) {
    const char *end = strchr(line, '\n');
    const int len = end ? (int)(end - line) : (int)strlen(line);
    ctui_logf(E_WRN, "[DAW:LOAD] %.*s\n", len, line);
    const int gone = daw_os_memmem(line, (size_t)len, "missing", 7) != NULL;

    if (!count || (gone && !sample)) {
      shown = line;
      shown_len = len;
      sample = gone;
    }

    count++;
    line += len + (end != NULL);
  }

  if (count) {
    snprintf(screen->msg, sizeof screen->msg, "Loaded, %zu problem%s: %.*s%s",
             count, count == 1 ? "" : "s", shown_len < 500 ? shown_len : 500,
             shown, count > 1 ? " ... (all in the log)" : "");
  }
}

/* the project an import loaded, swapped in */
void daw_screen_open_imported(SCREEN *screen) {
  DAW_PROJECT *project = screen->opened;
  screen->opened = NULL;

  if (!project) {
    return;
  }

  daw_plugins_resolve(project, NULL, 0); /* its VST3s, those installed */
  const int recovered = screen->opened_recovered;

  screen->opened_recovered = 0;
  if (screen->opened_untitled) {
    screen->opened_untitled = 0;
    if (daw_screen_open_project(screen, project, "new project", NULL)) {
      snprintf(screen->msg, sizeof screen->msg,
               "A new project from the template %.300s.", screen->opened_name);
      daw_screen_load_warnings(screen, screen->opened_warn);
    }

    return;
  }

  if (daw_screen_open_project(screen, project, screen->opened_name,
                              screen->opened_dir)) {
    if (recovered) {
      daw_autosave_answered(screen->auto_old);
      daw_history_unsaved(screen->h);
      screen->auto_serial = UINT64_MAX; /* written again before any edit */
      snprintf(screen->msg, sizeof screen->msg,
               "Restored: not saved yet (ctrl+S).");
      daw_screen_load_warnings(screen, screen->opened_warn);

      return;
    }

    if (daw_screen_autosave_offer(screen)) {
      return; /* its question on the line */
    }

    if (screen->opened_as_is) {
      snprintf(screen->msg, sizeof screen->msg, "Opened %.500s",
               screen->opened_dir);
    }

    else if (screen->opened_lines) {
      snprintf(screen->msg, sizeof screen->msg,
               "Imported into %.400s: %zu thing%s didn't come across "
               "(import.txt there)",
               screen->opened_dir, screen->opened_lines,
               screen->opened_lines == 1 ? "" : "s");
    }

    else {
      snprintf(screen->msg, sizeof screen->msg, "Imported into %.500s",
               screen->opened_dir);
    }

    daw_screen_load_warnings(screen, screen->opened_warn);
  }
}

/* a project's folder loaded as it is -- a package's, the folder beside
 * it, unpacked into first when it isn't there */
static void open_run(IMPORT_JOB *job) {
  char err[512];
  char *warn = job->warn;
  const size_t warnlen = sizeof job->warn;

  if (job->recover) {
    job->p = daw_autosave_load(job->path, DAW_SAMPLE_HEAD, err, sizeof err,
                               warn, warnlen);
    if (!job->p) {
      snprintf(job->err, sizeof job->err, "Not restored: %.600s", err);
    }

    return;
  }

  if (daw_pack_is(job->path)) {
    if (!daw_pack_open_beside(job->path, job->dir, sizeof job->dir, err,
                              sizeof err)) {
      snprintf(job->err, sizeof job->err, "Not unpacked: %.600s", err);
      return;
    }
  }

  else {
    snprintf(job->dir, sizeof job->dir, "%s", job->path);
  }

  const char *base = strrchr(job->dir, '/');
  snprintf(job->name, sizeof job->name, "%.255s", base ? base + 1 : job->dir);

  if (atomic_load(&job->job.cancelled)) {
    return;
  }

  job->p = daw_project_load(job->dir, DAW_SAMPLE_HEAD, err, sizeof err, warn,
                            warnlen);
  if (!job->p) {
    snprintf(job->err, sizeof job->err, "Not opened: %.600s", err);
  }
}

static void import_run(DAW_JOB *job) {
  IMPORT_JOB *this_job = (IMPORT_JOB *)job;
  if (this_job->open) {
    open_run(this_job);
    return;
  }

  char err[512];
  char *report = NULL;
  DAW_PROJECT *project;

  if (this_job->smf) {
    /* its warnings, a line each, the report */
    report = calloc(1, 4096);
    project = report ? daw_smf_import(this_job->path, this_job->rate, err,
                                      sizeof err, report, 4096)
                     : NULL;

    if (!report) {
      snprintf(err, sizeof err, "out of memory");
    }
  }

  else if (this_job->flp) {
    project = daw_flp_import(this_job->path, this_job->rate, this_job->work,
                             this_job->cache, DAW_SAMPLE_HEAD, 0, &report, err,
                             sizeof err);
  }

  else {
    project = daw_dawproject_import(this_job->path, this_job->rate,
                                    this_job->work, this_job->cache,
                                    DAW_SAMPLE_HEAD, &report, err, sizeof err);
  }

  if (!project) {
    snprintf(this_job->err, sizeof this_job->err, "Not imported: %.600s", err);
    free(report);
    return;
  }

  if (atomic_load(&job->cancelled)) {
    daw_project_free(project);
    free(report);
    return;
  }

  /* a new folder named after the file, numbered past those there */
  const char *base = strrchr(this_job->path, '/');
  base = base ? base + 1 : this_job->path;
  const char *dot = strrchr(base, '.');
  snprintf(this_job->name, sizeof this_job->name, "%.*s",
           (int)(dot && dot != base ? dot - base : (int)strlen(base)), base);
  struct stat file_info;

  for (int count = 1;; count++) {
    char typed[300];
    if (count == 1) {
      snprintf(typed, sizeof typed, "%.255s", this_job->name);
    }

    else {
      snprintf(typed, sizeof typed, "%.255s-%d", this_job->name, count);
    }

    folder_of(typed, this_job->dir, sizeof this_job->dir);
    if (stat(this_job->dir, &file_info) != 0) {
      break;
    }
  }

  this_job->saved = daw_project_save(project, this_job->dir, err, sizeof err);
  daw_project_free(project);

  if (this_job->saved && report && report[0]) {
    char file[4200];
    snprintf(file, sizeof file, "%s/import.txt", this_job->dir);
    daw_file_put(file, report, err, sizeof err);
  }

  for (const char *c = report; c && *c; c++) {
    this_job->lines += *c == '\n';
  }

  free(report);
  if (!this_job->saved) {
    snprintf(this_job->err, sizeof this_job->err, "Not imported: %.600s", err);
    return;
  }

  if (atomic_load(&job->cancelled)) {
    return; /* the folder's there; not opened */
  }

  this_job->p =
      daw_project_load(this_job->dir, DAW_SAMPLE_HEAD, err, sizeof err,
                       this_job->warn, sizeof this_job->warn);
  if (!this_job->p) {
    snprintf(this_job->err, sizeof this_job->err,
             "Imported, not opened: %.500s", err);
  }
}

static void import_apply(DAW_JOB *job, void *ui) {
  IMPORT_JOB *this_job = (IMPORT_JOB *)job;
  SCREEN *screen = ui;

  if (!this_job->p) {
    daw_screen_fail(screen, "%s", this_job->err);
    return;
  }

  DAW_PROJECT *project = this_job->p;
  this_job->p = NULL;               /* the screen's, or freed by it */
  daw_project_free(screen->opened); /* an earlier one held: this one instead */
  screen->opened = project;
  snprintf(screen->opened_name, sizeof screen->opened_name, "%s",
           this_job->name);
  snprintf(screen->opened_dir, sizeof screen->opened_dir, "%s", this_job->dir);
  screen->opened_lines = this_job->lines;
  snprintf(screen->opened_warn, sizeof screen->opened_warn, "%s",
           this_job->warn);
  screen->opened_as_is = this_job->open;
  screen->opened_recovered = this_job->recover;
  screen->opened_untitled = this_job->untitled;

  if (!screen->in_wait) {
    daw_screen_open_imported(screen);
  }
}

static void import_free(DAW_JOB *job) {
  daw_project_free(((IMPORT_JOB *)job)->p);
  free(job);
}

/* an import, or a project opened as it is (open), posted behind */
static void post(SCREEN *screen, const char *path, int open, int untitled) {
  if (daw_loader_has(screen->loader, IMPORT_KEY)) {
    snprintf(screen->msg, sizeof screen->msg,
             "Already opening one (Esc stops it).");
    return;
  }

  IMPORT_JOB *job = calloc(1, sizeof(*job));
  if (!job) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  job->open = open;
  job->untitled = untitled;
  job->smf = !open && daw_smf_is(path);
  job->flp = !open && !job->smf && !daw_dawproject_is(path);

  if (!open && !job->smf &&
      (!(job->flp
             ? daw_flp_work_dir(path, job->work, sizeof job->work)
             : daw_dawproject_work_dir(path, job->work, sizeof job->work)) ||
       !daw_clip_cache_dir(job->cache, sizeof job->cache))) {
    free(job);
    snprintf(screen->msg, sizeof screen->msg,
             "No cache folder to import into.");
    return;
  }

  snprintf(job->path, sizeof job->path, "%s", path);
  job->rate = screen->p->rate;
  job->job.run = import_run;
  job->job.apply = import_apply;
  job->job.free = import_free;
  job->job.key = IMPORT_KEY;

  if (!screen->loader) {
    /* none: at once, as it was */
    import_run(&job->job);
    import_apply(&job->job, screen);
    import_free(&job->job);

    return;
  }

  daw_loader_post(screen->loader, &job->job);
  const char *base = strrchr(path, '/');

  snprintf(screen->msg, sizeof screen->msg, "%s %.500s (Esc stops it)",
           !open               ? "Importing"
           : daw_pack_is(path) ? "Unpacking and opening"
                               : "Opening",
           base ? base + 1 : path);
}

void daw_screen_import(SCREEN *screen, const char *path) {
  post(screen, path, 0, 0);
}

void daw_screen_open_folder(SCREEN *screen, const char *path) {
  post(screen, path, 1, 0);
}

void daw_screen_open_template(SCREEN *screen, const char *path) {
  post(screen, path, 1, 1);
}

void daw_screen_begin_template(SCREEN *screen) {
  screen->tpl_over[0] = '\0';
  snprintf(screen->text_in, sizeof screen->text_in, "%.255s", screen->title);
  char *dot = strrchr(screen->text_in, '.');

  if (dot && dot != screen->text_in) {
    *dot = '\0'; /* a .utrk's name */
  }

  screen->typing = 1;
  screen->typing_for = TYPE_TEMPLATE;
}

void daw_screen_save_template(SCREEN *screen, const char *name) {
  char root[4096];
  char dir[4400];
  char found[4400];
  char err[512];

  if (!daw_templates_name_ok(name)) {
    snprintf(screen->msg, sizeof screen->msg,
             "A template's name: not empty, no /, not starting with a dot.");
    return; /* still being typed */
  }

  if (!daw_templates_dir(root, sizeof root)) {
    daw_screen_fail(screen, "No folder for templates (no home).");
    screen->typing = 0;
    return;
  }

  snprintf(dir, sizeof dir, "%s/%s", root, name);
  if (daw_project_is(dir, found, sizeof found) &&
      strcmp(name, screen->tpl_over)) {
    snprintf(screen->tpl_over, sizeof screen->tpl_over, "%s", name);
    snprintf(screen->msg, sizeof screen->msg,
             "There's a template %.300s: Enter again replaces it, Esc keeps "
             "it.",
             name);
    return;
  }

  screen->tpl_over[0] = '\0';
  screen->typing = 0;
  daw_screen_loads_wait(screen); /* what's read behind, whole first */
  daw_plugins_keep(screen->p, daw_engine_plan(screen->e),
                   1); /* their states now */

  if (!daw_project_save(screen->p, dir, err, sizeof err)) {
    daw_screen_fail(screen, "Template not saved: %s", err);
    return;
  }

  snprintf(screen->msg, sizeof screen->msg,
           "Saved as the template %.300s (the start screen lists it).", name);
}

/* the autosave in file as the project now, in its folder under its name */
void daw_screen_recover(SCREEN *screen, const char *file) {
  if (daw_loader_has(screen->loader, IMPORT_KEY)) {
    snprintf(screen->msg, sizeof screen->msg,
             "Already opening one (Esc stops it).");
    return;
  }

  IMPORT_JOB *job = calloc(1, sizeof(*job));
  if (!job) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  job->open = job->recover = 1;
  snprintf(job->path, sizeof job->path, "%s", file);
  snprintf(job->dir, sizeof job->dir, "%s", screen->dir);
  snprintf(job->name, sizeof job->name, "%.255s", screen->title);
  job->job.run = import_run;
  job->job.apply = import_apply;
  job->job.free = import_free;
  job->job.key = IMPORT_KEY;
  screen->pj_on = 0;

  if (!screen->loader) {
    import_run(&job->job);
    import_apply(&job->job, screen);
    import_free(&job->job);

    return;
  }

  daw_loader_post(screen->loader, &job->job);
  snprintf(screen->msg, sizeof screen->msg, "Restoring...");
}

/* ctrl+S: into its folder; the first time (or ctrl+shift+S) the folder
 * asked, a name under the projects folder offered */
void daw_screen_begin_save(SCREEN *screen, int as) {
  if (screen->dir[0] && !as) {
    daw_screen_save_project(screen, screen->dir);
    return;
  }

  screen->save_over[0] = '\0';
  if (screen->dir[0]) {
    snprintf(screen->text_in, sizeof screen->text_in, "%.1000s", screen->dir);
  }

  else {
    char name[256];
    snprintf(name, sizeof name, "%s", screen->title);
    char *dot = strrchr(name, '.');

    if (dot && dot != name) {
      *dot = '\0'; /* a .utrk's name */
    }

    char root[4096];
    char shown[4096];
    daw_screen_projects_root(root, sizeof root);
    const char *home = daw_os_home();
    const size_t len = home ? strlen(home) : 0;

    if (len && !strncmp(root, home, len) && root[len] == '/') {
      snprintf(shown, sizeof shown, "~%s", root + len); /* as typed */
    }

    else {
      snprintf(shown, sizeof shown, "%s", root);
    }

    snprintf(screen->text_in, sizeof screen->text_in, "%.700s/%.300s", shown,
             name);
  }

  screen->typing = 1;
  screen->typing_for = TYPE_SAVE;
}

/* q, ctrl+Q: with unsaved changes asked once */
int daw_screen_quit(SCREEN *screen) {
  if (daw_history_dirty(screen->h) && !screen->quit_asked) {
    screen->quit_asked = 1;
    snprintf(screen->msg, sizeof screen->msg,
             "Unsaved changes: ctrl+S saves, quitting again leaves without.");
    return 1;
  }

  if (daw_history_dirty(screen->h) && screen->auto_file[0]) {
    daw_autosave_keep(
        screen->auto_file); /* quit without saving: not lost yet */
    screen->auto_file[0] = '\0';
  }

  daw_screen_autosave_drop(screen); /* left by the user: not a crash */
  ctui_app_quit();
  return 0;
}
