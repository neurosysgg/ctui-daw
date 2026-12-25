#define _POSIX_C_SOURCE 200809L

/* The browser (ctrl+B): its column drawn, its keys, and what it loads
 * -- samples, SFZs, folders, presets -- onto tracks and pads; a .syx to
 * the librarian (m5b). */

#include "screen_internal.h"

#include <errno.h>
#include <unistd.h>

#include "engine/instruments/granular.h"
#include "engine/instruments/sampler_device.h"
#include "import/files.h"
#include "os/os.h"

const char *daw_screen_base_name(const char *path) {
  const char *slash = strrchr(path, '/');
  return slash ? slash + 1 : path;
}

/* the browser's rows of entries (row 3 to the one over the help row) */
int daw_screen_browser_rows(int rows) { return rows - 4 > 1 ? rows - 4 : 1; }

/* the browser: where it is, its entries, the cursor (the selection's
 * colour while it has the keys) */
void daw_screen_browser_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows) {
  DAW_BROWSER *browser = &screen->br;
  const char *where = browser->path[0] ? browser->path : "Places";
  /* inside a project: its folder, then where in it */
  char inside[4096];
  size_t data_len;
  const char *at = daw_browser_inside(where, &data_len);

  if (at) {
    snprintf(inside, sizeof inside, "%.*s%s%s", (int)data_len, where,
             at[0] ? " ▸ " : "", at);
    where = inside;
  }

  /* home as ~ */
  const char *home = daw_os_home();
  char tilde[4096];
  const size_t len = home ? strlen(home) : 0;

  if (len > 1 && !strncmp(where, home, len) &&
      (where[len] == '/' || where[len] == '\0')) {
    snprintf(tilde, sizeof tilde, "~%s", where + len);
    where = tilde;
  }

  int w = ctui_utf8_width(where);
  char shown[BROWSER_W * 4];

  if (w > BROWSER_W - 2) {
    /* the path's end: the folder you're in */
    const char *text = where + strlen(where);
    int n_rows = 0;

    while (text > where && n_rows < BROWSER_W - 4) {
      text--;
      n_rows += ((unsigned char)*text & 0xc0) != 0x80;
    }

    snprintf(shown, sizeof shown, "…%s", text);
    where = shown;
  }

  if (browser->searching) {
    char box[256];
    snprintf(box, sizeof box, "/ %s%s", browser->query,
             screen->br_typing ? "▏" : "");
    daw_screen_fill(screen, comp, 2, 1, BROWSER_W - 2, " ", &screen->text);
    daw_screen_put_cut(screen, comp, 2, 1, box, BROWSER_W - 2, &screen->accent);
  }

  else {
    daw_screen_put_cut(screen, comp, 2, 1, where, BROWSER_W - 2, &screen->dim);
  }

  int n_rows = daw_screen_browser_rows(rows);
  daw_browser_move(browser, 0, n_rows);
  static const char *const MARK[] = {"⌂ ", "↑ ", "▸ ", "  ", "♪ ", "◆ ",
                                     "▣ ", "◇ ", "◈ ", "≡ ", "◆ ", "▤ ",
                                     "▸ ", "★ ", "· ", "  ", "▦ ", "♫ "};
  int first = browser->scroll;
  const int drawn =
      daw_screen_list_glide(screen, comp, &screen->br_glide, browser->scroll, 3,
                            0, n_rows, BROWSER_W, (int)browser->n, &first);

  for (int i = 0; i < drawn && first + i < (int)browser->n; i++) {
    const DAW_BROWSER_ENTRY *entry = &browser->e[first + i];
    int cur = first + i == browser->cursor;
    const CTUI_CELL *style = cur && screen->br_focus ? &screen->sel
                             : cur                   ? &screen->accent
                             : entry->kind == DAW_BROWSER_AUDIO ? &screen->text
                             : entry->kind == DAW_BROWSER_SFZ ||
                                     entry->kind == DAW_BROWSER_PRESET ||
                                     entry->kind == DAW_BROWSER_PROJECT ||
                                     entry->kind == DAW_BROWSER_PLUGIN ||
                                     entry->kind == DAW_BROWSER_SONG ||
                                     entry->kind == DAW_BROWSER_CANDIDATE ||
                                     entry->kind == DAW_BROWSER_SYSEX ||
                                     entry->kind == DAW_BROWSER_MIDI
                                 ? &screen->accent
                                 : &screen->text;

    if (cur && screen->br_focus) {
      daw_screen_fill(screen, comp, 3 + i, 0, BROWSER_W, " ", style);
    }

    char line[512];
    const char *base = browser->searching ? strrchr(entry->name, '/') : NULL;

    if (base) {
      /* a result: its name first, where it is after it */
      snprintf(line, sizeof line, "%s%s  %.*s", MARK[entry->kind], base + 1,
               (int)(base - entry->name), entry->name);
    }

    else {
      snprintf(line, sizeof line, "%*s%s%s",
               2 * (entry->depth < 8 ? entry->depth : 8), "", MARK[entry->kind],
               entry->name);
    }

    daw_screen_put_cut(screen, comp, 3 + i, 1, line, BROWSER_W - 2, style);
  }

  daw_screen_list_layer(screen, comp, &screen->br_glide);
  for (int r = 2; r < rows - 1; r++) {
    daw_screen_put(screen, comp, r, BROWSER_W, "│", &screen->frame);
  }

  daw_screen_put(screen, comp, 1, BROWSER_W, "┬", &screen->frame);
}

/* the track a load goes onto, selected once the song's in: the selected
 * one when it's an empty MIDI track (ctrl+T's: named after what's loaded
 * while it has its new name; *reused set), else a new one at the end --
 * inside a command, what's built on a new one goes with it */
DAW_TRACK *daw_screen_add_track(SCREEN *screen, const char *name, int *reused) {
  DAW_TRACK *track = daw_screen_track(screen);
  *reused = track && track->kind == DAW_TRACK_MIDI && !track->chain.n_devices;

  if (*reused) {
    if (daw_screen_default_name(track)) {
      daw_edit_name(screen->h, &track->name, name);
    }

    return track;
  }

  track = daw_track_add(screen->p, name, DAW_TRACK_MIDI, -1);
  return track && daw_edit_track_added(screen->h, screen->p->n_tracks - 1)
             ? track
             : NULL;
}

/* the device a load just put on `track` (its last) recorded when `track` was
 * there before; 0 if it couldn't be */
static int loaded(SCREEN *screen, DAW_TRACK *track, int reused) {
  return !reused || daw_edit_inserted(screen->h, &track->chain,
                                      track->chain.n_devices - 1);
}

void daw_screen_took(SCREEN *screen, DAW_TRACK *track) {
  daw_screen_reinstall(screen);
  daw_screen_select_track(screen, daw_track_index(screen->p, track));
}

/* shift+Enter on a track preset: its devices into the selected track;
 * 0 when path isn't one (loaded as Enter loads it) */
static int into_track(SCREEN *screen, const char *path) {
  const size_t len = strlen(path);
  if (len <= 5 || strcasecmp(path + len - 5, ".json")) {
    return 0;
  }

  char err[512];
  char *text = daw_preset_read(path, err, sizeof err);
  const int is = text && daw_track_preset_is(text);

  if (is) {
    daw_screen_load_track_preset_into(screen, path, text);
  }

  free(text);
  return is;
}

/* a preset from the browser: a track preset as new tracks; onto the
 * focused device when it's the same
 * type (in its place), else an effect after it, an instrument on a track
 * of its own */
void daw_screen_load_preset(SCREEN *screen, const char *path) {
  char err[512];
  char type[64];
  char *text = daw_preset_read(path, err, sizeof err);

  if (text && daw_track_preset_is(text)) {
    daw_screen_load_track_preset(screen, path, text);
    free(text);
    return;
  }

  const DAW_DEVICE_TYPE *device_type = NULL;
  if (text && daw_preset_type(text, type, sizeof type)) {
    device_type = daw_device_type(type);
    snprintf(err, sizeof err, "%s: no such device here", type);
  }

  else if (text) {
    snprintf(err, sizeof err, "%s: not a preset", daw_screen_base_name(path));
  }

  if (!device_type) {
    daw_screen_fail(screen, "%s", err);
    free(text);
    return;
  }

  char name[256];
  snprintf(name, sizeof name, "%s", daw_screen_base_name(path));
  char *dot = strrchr(name, '.');

  if (dot && dot != name) {
    *dot = '\0';
  }

  DAW_DEVICE *device = daw_screen_selected(screen);
  DAW_DEVICE *dev = NULL;
  DAW_TRACK *track = daw_screen_track(screen);
  size_t at = 0;
  int owner;
  const int effect = device_type->role == DAW_ROLE_EFFECT ||
                     !strcmp(device_type->id, DAW_EFFECT_RACK);
  char label[320];

  snprintf(label, sizeof label, "Load %s", name);
  daw_screen_edit(screen, label);

  if (device && device->type == device_type) {
    DAW_CHAIN *chain = daw_project_find(screen->p, device, &at, &owner);
    dev = daw_preset_build(screen->p, chain, at, text, DAW_SAMPLE_HEAD, err,
                           sizeof err);

    if (dev && daw_edit_inserted(screen->h, chain, at)) {
      daw_edit_remove(screen->h, chain, at + 1); /* the one it replaces */
    }
  }

  else if (daw_type_midi(device_type)) {
    /* d11 */
    DAW_CHAIN *chain = daw_screen_midi_place(screen, track, device, &at);
    dev = chain ? daw_preset_build(screen->p, chain, at, text, DAW_SAMPLE_HEAD,
                                   err, sizeof err)
                : NULL;
    dev = dev && daw_edit_inserted(screen->h, chain, at) ? dev : NULL;

    if (!chain) {
      snprintf(err, sizeof err, "MIDI effects go on a MIDI track.");
    }
  }

  else if (effect && (device || track)) {
    DAW_CHAIN *chain = device ? daw_project_find(screen->p, device, &at, &owner)
                              : &track->chain;
    at = device ? at + 1 : chain->n_devices;
    dev = daw_preset_build(screen->p, chain, at, text, DAW_SAMPLE_HEAD, err,
                           sizeof err);
    dev = dev && daw_edit_inserted(screen->h, chain, at) ? dev : NULL;
  }

  else if (!effect) {
    int reused;
    DAW_TRACK *new_track = daw_screen_add_track(screen, name, &reused);

    dev = new_track ? daw_preset_build(screen->p, &new_track->chain, 0, text,
                                       DAW_SAMPLE_HEAD, err, sizeof err)
                    : NULL;
    dev = dev && loaded(screen, new_track, reused) ? dev : NULL;

    if (dev) {
      daw_screen_done(screen);
      free(text);
      screen->focus_dev = dev->id;
      daw_screen_took(screen, new_track);
      snprintf(screen->msg, sizeof screen->msg, "%s: %s", name,
               device_type->name);

      return;
    }
  }

  else {
    snprintf(err, sizeof err, "No track to put it on.");
  }

  free(text);
  if (!dev) {
    daw_edit_cancel(screen->h); /* a track made for it goes again */
    daw_screen_fail(screen, "%s", err);
    return;
  }

  daw_screen_done(screen);
  screen->focus_dev = dev->id;
  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg, "%s: %s", name, device_type->name);
}

/* the selected track's drum rack (its first device that is one), NULL */
static DAW_DEVICE *drum_rack(SCREEN *screen) {
  DAW_TRACK *track = daw_screen_track(screen);
  for (size_t i = 0; track && i < track->chain.n_devices; i++) {
    if (!strcmp(track->chain.devices[i]->type->id, DAW_DRUM_RACK)) {
      return track->chain.devices[i];
    }
  }

  return NULL;
}

/* --- a sampler's instrument read behind (u1c) ---------------------------- */

enum { MAP_SFZ, MAP_SINGLE, MAP_PAD };

typedef struct {
  DAW_JOB job;
  DAW_PROJECT *p;   /* whose placeholder it is */
  DAW_KEYMAP *into; /* it */
  int kind;         /* MAP_* */
  uint32_t rate;
  char path[4096];
  DAW_PROJECT *q; /* the loader's thread's own: what it read */
  DAW_KEYMAP *k;  /* in q */
  size_t missing;
  char err[512];
} MAP_JOB;

static void map_run(DAW_JOB *job) {
  MAP_JOB *this_job = (MAP_JOB *)job;
  this_job->q = daw_project_new(this_job->rate);

  if (!this_job->q) {
    snprintf(this_job->err, sizeof this_job->err, "out of memory");
  }

  else if (this_job->kind == MAP_SFZ) {
    this_job->k =
        daw_sfz_load(this_job->q, this_job->path, DAW_SAMPLE_HEAD,
                     &this_job->missing, this_job->err, sizeof this_job->err);
  }

  else {
    this_job->k = daw_folder_single(this_job->q, this_job->path,
                                    DAW_SAMPLE_HEAD, this_job->kind == MAP_PAD,
                                    this_job->err, sizeof this_job->err);
  }
}

/* the file's envelope (SFZ's ampeg_*) onto the sampler `device`, on the knobs
 * not moved from their defaults */
static void envelope_onto_one(DAW_DEVICE *device, const DAW_KEYMAP *keymap) {
  static const char *const KNOB[] = {"attack", "decay", "sustain", "release"};
  const float values[] = {keymap->attack * 1000.0f, keymap->decay * 1000.0f,
                          keymap->sustain, keymap->release * 1000.0f};
  const float asked[] = {keymap->attack, keymap->decay, keymap->sustain,
                         keymap->release};

  for (int e = 0; e < 4; e++) {
    const int at = daw_param_index(device->type, KNOB[e]);
    if (asked[e] >= 0.0f && at >= 0 &&
        device->params[at] == device->type->params[at].def) {
      device->params[at] =
          daw_param_clamp(&device->type->params[at], values[e]);
    }
  }
}

/* ... onto the samplers playing `keymap` */
static void envelope_onto(DAW_CHAIN *chain, const DAW_KEYMAP *keymap) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    DAW_DEVICE *device = chain->devices[i];
    for (size_t r = 0; r < daw_rack_inner_n(device); r++) {
      envelope_onto(daw_rack_inner(device, r), keymap);
    }

    if (device->data == keymap && device->type == &daw_sampler_type) {
      envelope_onto_one(device, keymap);
    }
  }
}

static void map_apply(DAW_JOB *job, void *ui) {
  MAP_JOB *this_job = (MAP_JOB *)job;
  SCREEN *screen = ui;

  if (this_job->p != screen->p) {
    return; /* another project opened meanwhile */
  }

  if (!this_job->k) {
    daw_screen_fail(screen, "%s", this_job->err);
    return; /* left silent */
  }

  if (!daw_keymap_take(screen->p, this_job->into, this_job->q, this_job->k)) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  for (size_t track_index = 0; track_index < screen->p->n_tracks;
       track_index++) {
    envelope_onto(&screen->p->tracks[track_index]->chain, this_job->into);
  }

  daw_screen_reinstall(screen);
  const DAW_KEYMAP *keymap = this_job->into;

  if (this_job->kind == MAP_SFZ) {
    snprintf(screen->msg, sizeof screen->msg, "%s: %zu regions%s", keymap->name,
             keymap->n_regions,
             this_job->missing ? ", some samples missing" : "");
  }

  else if (this_job->kind == MAP_SINGLE && keymap->n_regions) {
    char root[8];
    daw_keys_name(keymap->regions[0].root, root, sizeof root);
    snprintf(screen->msg, sizeof screen->msg, "%s: rooted on %s", keymap->name,
             root);
  }

  else {
    snprintf(screen->msg, sizeof screen->msg, "%s on its pad", keymap->name);
  }
}

static void map_free(DAW_JOB *job) {
  MAP_JOB *this_job = (MAP_JOB *)job;
  daw_project_free(this_job->q);
  free(this_job);
}

/* path's keymap for a sampler: read now with no loader, else a
 * placeholder (named after the file, loading) the loader fills; NULL
 * with the reason shown */
static DAW_KEYMAP *map_of(SCREEN *screen, const char *path, int kind) {
  char err[512];
  DAW_KEYMAP *keymap = NULL;

  if (!screen->loader) {
    size_t missing = 0;
    keymap = kind == MAP_SFZ
                 ? daw_sfz_load(screen->p, path, DAW_SAMPLE_HEAD, &missing, err,
                                sizeof err)
                 : daw_folder_single(screen->p, path, DAW_SAMPLE_HEAD,
                                     kind == MAP_PAD, err, sizeof err);

    if (!keymap) {
      daw_screen_fail(screen, "%s", err);
    }

    return keymap;
  }

  if (access(path, R_OK) != 0) {
    daw_screen_fail(screen, "%s: %s", path, strerror(errno));
    return NULL;
  }

  char name[256];
  snprintf(name, sizeof name, "%s", daw_screen_base_name(path));
  char *dot = strrchr(name, '.');

  if (dot && dot != name) {
    *dot = '\0';
  }

  MAP_JOB *job = calloc(1, sizeof(*job));
  keymap = job ? daw_keymap_add(screen->p, name) : NULL;

  if (!keymap) {
    free(job);
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return NULL;
  }

  keymap->loading = 1;
  job->job.run = map_run;
  job->job.apply = map_apply;
  job->job.free = map_free;
  job->p = screen->p;
  job->into = keymap;
  job->kind = kind;
  job->rate = screen->p->rate;
  snprintf(job->path, sizeof job->path, "%s", path);
  daw_loader_post(screen->loader, &job->job);

  return keymap;
}

/* --- an impulse response read behind (u1c) ------------------------------- */

typedef struct {
  DAW_JOB job;
  DAW_PROJECT *p;
  DAW_SAMPLE *into;
  float *frames;
  uint64_t n;
  DAW_AUDIO_INFO in;
  int ok;
  char err[512];
} IR_JOB;

static void ir_run(DAW_JOB *job) {
  IR_JOB *this_job = (IR_JOB *)job;
  this_job->ok =
      daw_audio_load_all(this_job->into->path, &this_job->frames, &this_job->n,
                         &this_job->in, this_job->err, sizeof this_job->err);
}

static const char *const IR_LAYOUT[] = {"", "mono", "stereo", "stereo",
                                        "true stereo"};

static void ir_say(SCREEN *screen, const DAW_SAMPLE *sample, const char *path) {
  const uint32_t ch = sample->channels;
  snprintf(screen->msg, sizeof screen->msg, "%s: %.2f s, %s%s",
           daw_screen_base_name(path),
           sample->rate ? (double)sample->total / sample->rate : 0.0,
           ch <= 4   ? IR_LAYOUT[ch]
           : ch <= 8 ? "its first two channels"
                     : "too many channels",
           sample->loading ? ", loading" : "");
}

static void ir_apply(DAW_JOB *job, void *ui) {
  IR_JOB *this_job = (IR_JOB *)job;
  SCREEN *screen = ui;

  if (this_job->p != screen->p) {
    return;
  }

  if (!this_job->ok) {
    daw_screen_fail(screen, "%s", this_job->err);
    return;
  }

  daw_sample_ir_fill(this_job->into, this_job->frames, this_job->n,
                     this_job->in.rate, this_job->in.channels);
  this_job->frames = NULL;
  daw_screen_reinstall(screen);
  ir_say(screen, this_job->into, this_job->into->path);
}

static void ir_free(DAW_JOB *job) {
  free(((IR_JOB *)job)->frames);
  free(job);
}

/* path's response for a convolver: as load_impulse had it, read behind
 * when there's a loader; NULL with the reason shown */
static DAW_SAMPLE *ir_of(SCREEN *screen, const char *path) {
  char err[512];
  DAW_SAMPLE *sample;

  if (!screen->loader) {
    sample = daw_sample_load_ir(screen->p, path, err, sizeof err);
  }

  else {
    int fresh;
    sample =
        daw_sample_ir_placeholder(screen->p, path, &fresh, err, sizeof err);

    IR_JOB *job = sample && fresh ? calloc(1, sizeof(*job)) : NULL;
    if (job) {
      job->job.run = ir_run;
      job->job.apply = ir_apply;
      job->job.free = ir_free;
      job->p = screen->p;
      job->into = sample;
      daw_loader_post(screen->loader, &job->job);
    }

    else if (sample && fresh) {
      snprintf(err, sizeof err, "out of memory");
      sample = NULL; /* the placeholder stays, silent */
    }
  }

  if (!sample) {
    daw_screen_fail(screen, "%s", err);
  }

  return sample;
}

/* a sample onto a pad of the selected track's drum rack: the empty one
 * picked, else the one shown; 0 if there's no rack */
static int load_pad(SCREEN *screen, const char *path) {
  DAW_DEVICE *rack = drum_rack(screen);
  if (!rack) {
    return 0;
  }

  DAW_KEYMAP *keymap = map_of(screen, path, MAP_PAD);
  if (!keymap) {
    return 1;
  }

  int at = screen->pad_note >= 0 ? daw_ui_pad_chain(rack, screen->pad_note)
                                 : daw_screen_shown_chain(screen, rack);
  DAW_CHAIN *chain = NULL;
  char label[320];

  snprintf(label, sizeof label, "Load %s", keymap->name);
  daw_screen_edit(screen, label);

  if (screen->pad_note >= 0 && at < 0) {
    chain = daw_rack_add_pad(rack, keymap->name, (uint8_t)screen->pad_note);
    at = (int)rack->n_chains - 1;
    chain = chain && daw_edit_chain_added(screen->h, rack, (size_t)at) ? chain
                                                                       : NULL;
  }

  else if (at >= 0 && at < (int)rack->n_chains) {
    chain = rack->chains[at];
  }

  if (!chain) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Pick a pad first (click one).");
    return 1;
  }

  DAW_DEVICE *smp = NULL;
  for (size_t i = 0; i < chain->n_devices && !smp; i++) {
    smp = !strcmp(chain->devices[i]->type->id, "daw.sampler")
              ? chain->devices[i]
              : NULL;
  }

  if (smp) {
    daw_edit_touch(screen->h, &smp->data, sizeof smp->data);
    smp->data = keymap;
  }

  else if (daw_sampler_add(chain, keymap)) {
    daw_edit_inserted(screen->h, chain, chain->n_devices - 1);
  }

  daw_edit_name(screen->h, &chain->name, keymap->name);
  daw_screen_done(screen);
  daw_screen_show_chain(screen, rack, at);
  screen->pad_note = -1;
  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg, "%s on its pad%s", keymap->name,
           keymap->loading ? ", loading" : "");

  return 1;
}

/* a clip's sample read behind (u1b): its placeholder filled once done */
typedef struct {
  DAW_JOB job;
  DAW_PROJECT *p; /* whose placeholder it is */
  DAW_CLIP_LOAD *load;
  char name[256];
  int converted; /* to the project's rate */
} CLIP_JOB;

static void clip_run(DAW_JOB *job) {
  CLIP_JOB *this_job = (CLIP_JOB *)job;
  daw_clip_load_run(this_job->load, &job->cancelled, &job->progress);
}

static void clip_apply(DAW_JOB *job, void *ui) {
  CLIP_JOB *this_job = (CLIP_JOB *)job;
  SCREEN *screen = ui;

  if (this_job->p != screen->p) {
    return; /* another project opened meanwhile */
  }

  if (!daw_clip_load_apply(this_job->load)) {
    snprintf(screen->msg, sizeof screen->msg, "%s: %s", this_job->name,
             daw_clip_load_error(this_job->load));
    return;
  }

  daw_screen_clips_changed(screen); /* the song with it */
  const DAW_SAMPLE *sample = daw_clip_load_sample(this_job->load);

  snprintf(screen->msg, sizeof screen->msg, "%s: %.1f s%s", this_job->name,
           (double)sample->total / screen->p->rate,
           this_job->converted ? ", converted to the project's rate" : "");
}

static void clip_free(DAW_JOB *job) {
  CLIP_JOB *this_job = (CLIP_JOB *)job;
  daw_clip_load_free(this_job->load);
  free(this_job);
}

/* path's sample for a clip: at once when it's in the project already,
 * else a placeholder (u1b) read behind -- or read now with no loader;
 * NULL with the reason shown */
static DAW_SAMPLE *clip_sample(SCREEN *screen, const char *path,
                               const char *cache, const char *name) {
  char err[512];
  DAW_SAMPLE *sample;

  if (!screen->loader) {
    sample = daw_clip_sample(screen->p, path, cache, DAW_SAMPLE_HEAD, err,
                             sizeof err);
  }

  else {
    DAW_CLIP_LOAD *load;
    sample = daw_clip_placeholder(screen->p, path, cache, DAW_SAMPLE_HEAD,
                                  &load, err, sizeof err);

    CLIP_JOB *job = load ? calloc(1, sizeof(*job)) : NULL;
    if (load && !job) {
      daw_clip_load_free(load);
      sample = NULL;
      snprintf(err, sizeof err, "out of memory");
    }

    else if (job) {
      job->job.run = clip_run;
      job->job.apply = clip_apply;
      job->job.free = clip_free;
      job->p = screen->p;
      job->load = load;
      snprintf(job->name, sizeof job->name, "%s", name);
      job->converted = strcmp(sample->path, path) != 0;
      daw_loader_post(screen->loader, &job->job);
    }
  }

  if (!sample) {
    daw_screen_fail(screen, "%s", err);
  }

  return sample;
}

/* an audio file onto the selected audio track: a clip of all of it from
 * the grid line at the cursor (Ableton's drop), the file converted to
 * the project's rate first when it's at another (into the cache:
 * import/audio_clip.h) -- behind, the clip there at once, silent until
 * read (u1b); 0 when the selected track isn't an audio one */
static int load_clip(SCREEN *screen, const char *path) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track || track->kind != DAW_TRACK_AUDIO) {
    return 0;
  }

  char cache[4096];
  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    snprintf(screen->msg, sizeof screen->msg,
             "No cache folder ($HOME isn't set).");
    return 1;
  }

  char name[256];
  snprintf(name, sizeof name, "%s", daw_screen_base_name(path));
  char *dot = strrchr(name, '.');

  if (dot && dot != name) {
    *dot = '\0';
  }

  DAW_SAMPLE *sample = clip_sample(screen, path, cache, name);
  if (!sample) {
    return 1;
  }

  int64_t at = daw_arr_snap(screen->p, daw_arr_grid(screen->p, &screen->view),
                            screen->cursor, -1);
  const int fill =
      daw_screen_range_fill(screen, track, &at); /* the selection's */
  char label[320];

  snprintf(label, sizeof label, "Insert %s", name);
  daw_screen_edit(screen, label);
  DAW_CLIP *clip = daw_arr_new_audio(screen->h, screen->p, track, at, sample);

  if (!clip) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return 1;
  }

  if (fill) {
    daw_screen_range_filled(screen, track, clip);
  }

  if (daw_screen_default_name(track)) {
    daw_edit_name(screen->h, &track->name,
                  name); /* named after its first clip */
  }

  daw_screen_done(screen);
  screen->cursor = at;
  screen->reveal = 1;
  daw_screen_clips_changed(screen);

  if (sample->loading) {
    snprintf(screen->msg, sizeof screen->msg, "%s: %.1f s, loading%s", name,
             (double)sample->total / screen->p->rate,
             strcmp(sample->path, path) ? " (converted to the project's rate)"
                                        : "");
  }

  else {
    snprintf(screen->msg, sizeof screen->msg, "%s: %.1f s%s", name,
             (double)sample->total / screen->p->rate,
             strcmp(sample->path, path) ? ", converted to the project's rate"
                                        : "");
  }

  return 1;
}

/* the browser's Enter on a file, shift+Enter on a folder */
/* a plugin from the Plugins place (d6c): an effect after the focused
 * device (else at the selected track's end), an instrument on a track
 * of its own. Its values are read back once the plan has made it
 * (daw_plugins_adopt, in the reinstall): the scan's defaults aren't its
 * patch */
static void load_plugin(SCREEN *screen, const char *cid, const char *name) {
  char id[64];
  snprintf(id, sizeof id, "%s%s", DAW_VST3_TYPE_PREFIX, cid);
  const DAW_DEVICE_TYPE *type = daw_device_type(id);

  if (!type) {
    snprintf(screen->msg, sizeof screen->msg, "%s: not known (yet)", name);
    return;
  }

  char label[320];
  snprintf(label, sizeof label, "Add %s", name);
  daw_screen_edit(screen, label);
  DAW_DEVICE *device = daw_screen_selected(screen);
  DAW_DEVICE *dev = NULL;
  DAW_TRACK *track = daw_screen_track(screen);
  DAW_TRACK *new_track = NULL;
  size_t at = 0;
  int owner;

  if (type->role == DAW_ROLE_EFFECT && (device || track)) {
    DAW_CHAIN *chain = device ? daw_project_find(screen->p, device, &at, &owner)
                              : &track->chain;
    at = device ? at + 1 : chain->n_devices;
    dev = daw_chain_insert(chain, at, id);
    dev = dev && daw_edit_inserted(screen->h, chain, at) ? dev : NULL;
  }

  else if (type->role == DAW_ROLE_INSTRUMENT) {
    int reused;
    new_track = daw_screen_add_track(screen, name, &reused);
    dev = new_track ? daw_chain_insert(&new_track->chain, 0, id) : NULL;
    dev = dev && loaded(screen, new_track, reused) ? dev : NULL;
  }

  DAW_BRIDGE_DATA *data = dev ? daw_bridge_data_add(screen->p, NULL, 0) : NULL;
  if (!data) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "%s",
             dev || type->role == DAW_ROLE_INSTRUMENT
                 ? "Out of memory."
                 : "No track to put it on.");
    return;
  }

  dev->data = data;
  daw_screen_done(screen);
  screen->focus_dev = dev->id;

  if (new_track) {
    daw_screen_took(screen, new_track);
  }

  else {
    daw_screen_reinstall(screen);
  }

  const DAW_PLAN *plan = daw_engine_plan(screen->e);
  const DAW_PLUGIN_STATUS status = daw_plugins_status(dev, plan, NULL);

  if (status == DAW_PLUGIN_LOADING) {
    snprintf(screen->msg, sizeof screen->msg, "%s: loading", name); /* u1d */
  }

  else if (status == DAW_PLUGIN_RUNNING) {
    snprintf(screen->msg, sizeof screen->msg, "%s: %u parameters", name,
             type->n_params);
  }

  else {
    snprintf(screen->msg, sizeof screen->msg, "%s",
             daw_plugins_error(0)[0] ? daw_plugins_error(0)
                                     : "It didn't load.");
  }
}

void daw_screen_plugins(SCREEN *screen) {
  const DAW_VST3_PLUGINS *plugins = daw_plugins_list();
  size_t count = 0;

  for (uint32_t i = 0; i < plugins->n; i++) {
    count += plugins->bundles[i].n_classes;
  }

  DAW_BROWSER_PLUGIN_INFO *info = calloc(count ? count : 1, sizeof(*info));
  if (!info) {
    return;
  }

  count = 0;
  for (uint32_t i = 0; i < plugins->n; i++) {
    const DAW_VST3_BUNDLE *bundle = &plugins->bundles[i];
    for (uint32_t k = 0; k < bundle->n_classes; k++) {
      const DAW_VST3_CLASS *class_info = &bundle->classes[k];
      if (!class_info->error) {
        info[count++] = (DAW_BROWSER_PLUGIN_INFO){
            class_info->name,
            class_info->vendor && class_info->vendor[0] ? class_info->vendor
                                                        : bundle->vendor,
            class_info->cid,
            class_info->instrument,
            class_info->sub,
            daw_vst3_class_note_fx(class_info)};
      }
    }
  }

  if (count) {
    daw_browser_add_place(&screen->br, "Plugins", DAW_BROWSER_PLUGINS);
  }

  daw_browser_set_plugins(&screen->br, info, count);
  /* placeholders for plugins found only now: played, while nothing's
   * been edited (no undo step may hold the device they replace) */
  int loaded = !daw_history_undos(screen->h) && !daw_history_redos(screen->h)
                   ? daw_plugins_resolve(screen->p, NULL, 0)
                   : 0;

  if (loaded) {
    daw_screen_reinstall(screen);
    snprintf(screen->msg, sizeof screen->msg, "%d plugin%s found, loaded.",
             loaded, loaded == 1 ? "" : "s");
  }

  free(screen->plugin_info);
  screen->plugin_info = info;
  screen->n_plugin_info = count;
}

/* an impulse response (d12): onto the focused Convolver, in its place
 * (an undo step), or -- a file under the Impulses folder -- a new one
 * after the focused device, else at the track's end; 0 if it's neither */
static int load_impulse(SCREEN *screen, const char *path) {
  DAW_DEVICE *device = daw_screen_selected(screen);
  const int onto = device && device->type == &daw_convolver_type;
  char dir[4096];
  const size_t len = daw_impulses_dir(dir, sizeof dir) ? strlen(dir) : 0;
  const int under = len && !strncmp(path, dir, len) && path[len] == '/';
  DAW_TRACK *track = daw_screen_track(screen);

  if (!onto && !(under && (device || track))) {
    return 0;
  }

  DAW_SAMPLE *sample = ir_of(screen, path);
  if (!sample) {
    return 1;
  }

  char label[320];
  snprintf(label, sizeof label, "Load %s", daw_screen_base_name(path));
  daw_screen_edit(screen, label);
  DAW_DEVICE *dev = device;

  if (onto) {
    daw_edit_touch(screen->h, &device->data, sizeof device->data);
    device->data = sample;
  }

  else {
    /* an audio effect: after the focused one, at the end past MIDI ones */
    size_t at = 0;
    int owner;
    DAW_CHAIN *chain = NULL;

    if (device && !daw_type_midi(device->type)) {
      chain = daw_project_find(screen->p, device, &at, &owner);
      at++;
    }

    else if (track) {
      chain = &track->chain;
      at = chain->n_devices;
    }

    dev = chain ? daw_chain_insert(chain, at, daw_convolver_type.id) : NULL;
    if (dev) {
      dev->data = sample;
    }

    if (!dev || !daw_edit_inserted(screen->h, chain, at)) {
      daw_edit_cancel(screen->h);
      snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
      return 1;
    }
  }

  daw_screen_done(screen);
  screen->focus_dev = dev->id;
  daw_screen_reinstall(screen);
  ir_say(screen, sample, path);

  return 1;
}

/* an audio file onto the focused Granular, in its place (an undo step);
 * 0 with none focused */
static int load_grains(SCREEN *screen, const char *path) {
  DAW_DEVICE *device = daw_screen_selected(screen);
  if (!device || device->type != &daw_granular_type) {
    return 0;
  }

  DAW_SAMPLE *sample = ir_of(screen, path);
  if (!sample) {
    return 1;
  }

  char label[320];
  snprintf(label, sizeof label, "Load %s", daw_screen_base_name(path));
  daw_screen_edit(screen, label);
  daw_edit_touch(screen->h, &device->data, sizeof device->data);
  device->data = sample;
  daw_screen_done(screen);
  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg, "%s on the Granular",
           daw_screen_base_name(path));

  return 1;
}

/* an audio file or an SFZ onto the selected Sampler, in its place (an undo
 * step; its knobs as they were turned); 0 with none selected, or in a drum
 * rack (its pads take samples: load_pad) */
static int load_sampler(SCREEN *screen, const char *path, int kind) {
  DAW_DEVICE *device = daw_screen_selected(screen);
  if (!device || device->type != &daw_sampler_type || drum_rack(screen)) {
    return 0;
  }

  DAW_KEYMAP *keymap = map_of(screen, path, kind);
  if (!keymap) {
    return 1;
  }

  char label[320];
  snprintf(label, sizeof label, "Load %s", keymap->name);
  daw_screen_edit(screen, label);
  daw_edit_touch(screen->h, &device->data, sizeof device->data);
  device->data = keymap;

  if (!keymap->loading) {
    /* else once it's read (map_apply) */
    daw_edit_touch_params(screen->h, device);
    envelope_onto_one(device, keymap);
  }

  daw_screen_done(screen);
  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg, "%s on the Sampler%s", keymap->name,
           keymap->loading ? ", loading" : "");

  return 1;
}

/* a Sampler made on a track of its own: not selected, so the next file
 * makes another (a click on it, and the next goes onto it) */
static void took_sampler(SCREEN *screen, DAW_TRACK *track) {
  screen->focus = -1;
  screen->dev_sel = 0;
  daw_screen_took(screen, track);
}

/* a MIDI file into the song at the cursor (m6: ui/midifile.h) */
static void load_midi(SCREEN *screen, const char *path) {
  char err[512];
  char warn[2048];
  DAW_PROJECT *from =
      daw_smf_import(path, screen->p->rate, err, sizeof err, warn, sizeof warn);

  if (!from) {
    daw_screen_fail(screen, "%.500s", err);
    return;
  }

  const int64_t at = daw_arr_snap(
      screen->p, daw_arr_grid(screen->p, &screen->view), screen->cursor, -1);
  char label[320];

  snprintf(label, sizeof label, "Insert %s", daw_screen_base_name(path));
  daw_screen_edit(screen, label);
  DAW_TRACK *first;
  const size_t tracks = from->n_tracks;
  const int n_rows = daw_ui_midi_into(screen->h, screen->p, from,
                                      daw_screen_track(screen), at, &first);

  daw_project_free(from);
  if (n_rows < 0 || !first) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  daw_screen_done(screen);
  screen->cursor = at;
  screen->reveal = 1;
  daw_screen_took(screen, first);
  char *nl = strchr(warn, '\n');

  if (nl) {
    *nl = '\0';
  }

  snprintf(screen->msg, sizeof screen->msg, "%s: %zu track%s%s%.200s",
           daw_screen_base_name(path), tracks, tracks == 1 ? "" : "s",
           warn[0] ? "; " : "", warn);
}

/* a .dawproject, an FL project, or (shift+Enter) a MIDI file imported
 * into a new project and opened -- loaded again to drop unsaved changes */
static void import_open(SCREEN *screen, const char *path) {
  if (daw_history_dirty(screen->h) && strcmp(screen->import_ask, path)) {
    snprintf(screen->import_ask, sizeof screen->import_ask, "%s", path);
    snprintf(screen->msg, sizeof screen->msg,
             "Unsaved changes: load it again to import without them.");
    return;
  }

  screen->import_ask[0] = '\0';
  daw_screen_import(screen, path);
}

void daw_screen_load_path(SCREEN *screen, const char *path, int folder) {
  char err[512];
  size_t len = strlen(path);

  if (!folder && daw_file_has_ext(path, ".syx")) {
    daw_screen_sysex_send_open(screen, path); /* m5b: to a synth */
    return;
  }

  if (folder && daw_smf_is(path)) {
    import_open(screen, path); /* m6: a MIDI file as a project of its own */
    return;
  }

  if (daw_screen_frozen(screen, daw_screen_track(screen))) {
    return; /* its devices and clips locked (d9e) */
  }

  if (daw_browser_inside(path, NULL)) {
    daw_screen_load_inside(screen, path);
    return;
  }

  if (!folder && daw_smf_is(path)) {
    load_midi(screen, path);
    return;
  }

  if (!strncmp(path, DAW_BROWSER_PLUGINS, strlen(DAW_BROWSER_PLUGINS))) {
    const DAW_BROWSER_ENTRY *entry =
        screen->br.n ? &screen->br.e[screen->br.cursor] : NULL;
    if (entry && entry->kind == DAW_BROWSER_PLUGIN) {
      load_plugin(screen, entry->id, entry->name);
    }

    return;
  }

  if (folder) {
    DAW_FOLDER other_folder;
    if (!daw_folder_load(screen->p, path, DAW_SAMPLE_HEAD, &other_folder, err,
                         sizeof err)) {
      daw_screen_fail(screen, "%s", err);
      return;
    }

    daw_screen_edit(screen, "Load a folder");
    int reused;
    DAW_TRACK *track =
        daw_screen_add_track(screen, daw_screen_base_name(path), &reused);

    if (track && daw_folder_add_device(&track->chain, &other_folder) &&
        loaded(screen, track, reused)) {
      daw_screen_done(screen);
      daw_screen_took(screen, track);

      if (other_folder.kind == DAW_FOLDER_KIT) {
        snprintf(screen->msg, sizeof screen->msg, "%s: a kit of %zu pads",
                 track->name, other_folder.n_pads);
      }

      else {
        snprintf(screen->msg, sizeof screen->msg,
                 "%s: %zu samples across the keys", track->name,
                 other_folder.map->n_regions);
      }
    }

    else {
      daw_edit_cancel(screen->h);
    }

    daw_folder_free(&other_folder);
    return;
  }

  if (len > 5 && !strcasecmp(path + len - 5, ".json")) {
    daw_screen_load_preset(screen, path);
    return;
  }

  if (daw_dawproject_is(path) || daw_flp_is(path)) {
    import_open(screen, path);
    return;
  }

  if (len > 4 && !strcasecmp(path + len - 4, ".sfz")) {
    if (load_sampler(screen, path, MAP_SFZ)) {
      return;
    }

    DAW_KEYMAP *keymap = map_of(screen, path, MAP_SFZ);
    daw_screen_edit(screen, "Load an SFZ");
    int reused = 0;
    DAW_TRACK *track =
        keymap ? daw_screen_add_track(screen, keymap->name, &reused) : NULL;

    if (track && daw_sampler_add(&track->chain, keymap) &&
        loaded(screen, track, reused)) {
      daw_screen_done(screen);
      took_sampler(screen, track);

      if (keymap->loading) {
        snprintf(screen->msg, sizeof screen->msg, "%s: loading", keymap->name);
      }

      else {
        snprintf(screen->msg, sizeof screen->msg, "%s: %zu regions",
                 keymap->name, keymap->n_regions);
      }
    }

    else {
      daw_edit_cancel(screen->h);
    }

    return;
  }

  if (load_grains(screen, path) || load_impulse(screen, path) ||
      load_clip(screen, path) || load_pad(screen, path) ||
      load_sampler(screen, path, MAP_SINGLE)) {
    return;
  }

  DAW_KEYMAP *keymap = map_of(screen, path, MAP_SINGLE);
  daw_screen_edit(screen, "Load a sample");
  int reused = 0;
  DAW_TRACK *track =
      keymap ? daw_screen_add_track(screen, keymap->name, &reused) : NULL;

  if (track && daw_sampler_add(&track->chain, keymap) &&
      loaded(screen, track, reused)) {
    daw_screen_done(screen);
    took_sampler(screen, track);

    if (keymap->loading) {
      snprintf(screen->msg, sizeof screen->msg, "%s: loading", keymap->name);
    }

    else {
      char root[8];
      daw_keys_name(keymap->regions[0].root, root, sizeof root);
      snprintf(screen->msg, sizeof screen->msg, "%s: rooted on %s",
               keymap->name, root);
    }
  }

  else {
    daw_edit_cancel(screen->h);
  }
}

/* the file under the browser's cursor played beside the song */
static void preview(SCREEN *screen) {
  char path[4096];
  if (daw_browser_selected(&screen->br, path, sizeof path) !=
      DAW_BROWSER_AUDIO) {
    daw_engine_preview(screen->e, NULL);
    return;
  }

  DAW_PREVIEW *preview = malloc(sizeof(*preview));
  float *frame;
  uint64_t count;
  DAW_AUDIO_INFO info;
  char err[256];

  if (!preview || !daw_audio_load(path, (uint64_t)PREVIEW_S * 48000, &frame,
                                  &count, NULL, &info, err, sizeof err)) {
    free(preview);
    daw_screen_fail(screen, "%s", preview ? err : "Out of memory.");
    return;
  }

  *preview = (DAW_PREVIEW){frame, (uint32_t)count, info.rate, info.channels};
  if (daw_engine_preview(screen->e, preview)) {
    screen->preview_until =
        daw_screen_now_ms() + (long long)count * 1000 / info.rate + 100;
    daw_screen_activity(screen);
  }
}

/* a search's walk, behind */
typedef struct {
  DAW_JOB job;
  char roots[DAW_BROWSER_PLACES][1024];
  size_t n;
  DAW_BROWSER_INDEX *x;
} SEARCH_JOB;

static void search_run(DAW_JOB *job) {
  SEARCH_JOB *this_job = (SEARCH_JOB *)job;
  const char *roots[DAW_BROWSER_PLACES] = {0};

  for (size_t i = 0; i < this_job->n; i++) {
    roots[i] = this_job->roots[i];
  }

  this_job->x = daw_browser_index(roots, this_job->n, &job->cancelled);
}

static void search_apply(DAW_JOB *job, void *ui) {
  SEARCH_JOB *this_job = (SEARCH_JOB *)job;
  SCREEN *screen = ui;
  DAW_BROWSER_INDEX *index_of = this_job->x;

  this_job->x = NULL;
  daw_browser_search_index(&screen->br, index_of);

  if (screen->br.searching && index_of) {
    snprintf(screen->msg, sizeof screen->msg, "%zu files to search.",
             index_of->n);
  }
}

static void search_free(DAW_JOB *job) {
  daw_browser_index_free(((SEARCH_JOB *)job)->x);
  free(job);
}

/* the folder listed, or every place, searched */
static void search_start(SCREEN *screen) {
  DAW_BROWSER *browser = &screen->br;
  SEARCH_JOB *job = calloc(1, sizeof *job);

  if (!job || !daw_browser_search_begin(browser)) {
    free(job);
    snprintf(screen->msg, sizeof screen->msg,
             "Search works in folders and places.");
    return;
  }

  if (browser->path[0]) {
    snprintf(job->roots[job->n++], sizeof job->roots[0], "%s", browser->path);
  }

  for (int i = 0; !browser->path[0] && i < browser->n_places; i++) {
    if (browser->place_path[i][0] == '/') {
      snprintf(job->roots[job->n++], sizeof job->roots[0], "%s",
               browser->place_path[i]);
    }
  }

  job->job.run = search_run;
  job->job.apply = search_apply;
  job->job.free = search_free;
  job->job.key = SEARCH_KEY;
  screen->br_typing = 1;

  if (!screen->loader) {
    search_run(&job->job);
    search_apply(&job->job, screen);
    search_free(&job->job);

    return;
  }

  daw_loader_cancel(screen->loader, SEARCH_KEY);
  daw_loader_post(screen->loader, &job->job);
}

static void search_end(SCREEN *screen) {
  screen->br_typing = 0;
  daw_loader_cancel(screen->loader, SEARCH_KEY);
  daw_browser_search_end(&screen->br);
}

/* the search box's keys; 1 taken */
static int search_key(SCREEN *screen,
                      const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  DAW_BROWSER *browser = &screen->br;
  if (keypress->type == CTUI_KEY_ESC) {
    search_end(screen);
    return 1;
  }

  if (keypress->type == CTUI_KEY_ENTER) {
    screen->br_typing = 0; /* the results' keys from here */
    return 1;
  }

  if (keypress->type != CTUI_KEY_CHAR || (keypress->mods & CTUI_MOD_CTRL)) {
    return 0;
  }

  char q[sizeof browser->query];
  snprintf(q, sizeof q, "%s", browser->query);
  size_t len = strlen(q);

  if (keypress->ch == 0x7f || keypress->ch == 8) {
    while (len && ((unsigned char)q[len - 1] & 0xc0) == 0x80) {
      len--;
    }

    q[len ? len - 1 : 0] = '\0';
  }

  else if (keypress->ch >= ' ' && len + 5 < sizeof q) {
    len += (size_t)ctui_utf8_encode(keypress->ch, q + len);
    q[len] = '\0';
  }

  daw_browser_search(browser, q);
  return 1;
}

/* the browser's keys while it has them; 0 for one it leaves to the rest
 * (the computer keyboard's notes play on) */
int daw_screen_browser_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress, int rows) {
  DAW_BROWSER *browser = &screen->br;
  const int page = daw_screen_browser_rows(rows) - 1;
  char path[4096];

  if (browser->searching && screen->br_typing && search_key(screen, keypress)) {
    return 1;
  }

  if (browser->searching &&
      (keypress->type == CTUI_KEY_ESC || keypress->type == CTUI_KEY_LEFT)) {
    search_end(screen);
    return 1;
  }

  if (keypress->type == CTUI_KEY_CHAR && keypress->ch == '/' &&
      !(keypress->mods & CTUI_MOD_CTRL)) {
    if (browser->searching) {
      screen->br_typing = 1;
    }

    else {
      search_start(screen);
    }

    return 1;
  }

  switch (keypress->type) {
  case CTUI_KEY_UP:
    daw_browser_move(browser, -1, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_DOWN:
    daw_browser_move(browser, 1, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_PGUP:
    daw_browser_move(browser, -page, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_PGDN:
    daw_browser_move(browser, page, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_HOME:
    daw_browser_move(browser, -(int)browser->n, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_END:
    daw_browser_move(browser, (int)browser->n, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_LEFT:
    daw_browser_up(browser);
    return 1;
  case CTUI_KEY_RIGHT:
    if (daw_browser_selected(browser, path, sizeof path) == DAW_BROWSER_PLACE &&
        !strcmp(path, DAW_BROWSER_LIBRARY)) {
      daw_screen_library_open(screen);
    }

    daw_browser_into(browser);
    return 1;
  case CTUI_KEY_ENTER: {
    int kind = daw_browser_selected(browser, path, sizeof path);
    if (kind == DAW_BROWSER_PLACE && !strcmp(path, DAW_BROWSER_LIBRARY)) {
      daw_screen_library_open(screen);
    }

    const DAW_LIB_CANDIDATE *cand = daw_browser_candidate(browser);
    if (cand && cand->kind == DAW_LIB_RUN) {
      daw_screen_library_run(screen, cand);
      return 1;
    }

    const int shift = (keypress->mods & (CTUI_MOD_SHIFT | CTUI_MOD_CTRL)) != 0;
    if (shift && (kind == DAW_BROWSER_DIR || kind == DAW_BROWSER_PLACE)) {
      daw_screen_load_path(screen, path, 1);
    }

    else if (daw_browser_enter(browser, path, sizeof path) == 0 &&
             !(shift && into_track(screen, path))) {
      /* shift+Enter on a MIDI file: opened as a project of its own */
      daw_screen_load_path(screen, path, shift && daw_smf_is(path));
    }

    return 1;
  }

  case CTUI_KEY_ESC:
    screen->br_focus = 0;
    return 1;
  case CTUI_KEY_CHAR:
    if (keypress->ch == 0x7f || keypress->ch == 8) {
      daw_browser_up(browser);
      return 1;
    }

    if (keypress->ch == ' ') {
      preview(screen);
      return 1;
    }

    if (!strncmp(browser->path, DAW_BROWSER_LIBRARY,
                 strlen(DAW_BROWSER_LIBRARY)) &&
        keypress->ch == 'r') {
      daw_screen_library_scan(screen);
      return 1;
    }

    if (daw_browser_candidate(browser) && keypress->ch == 's') {
      daw_screen_library_ask(screen);
      return 1;
    }

    return 0;
  default:
    return 0;
  }
}

/* the browser's places from the config ("browser": {"places": [{"name",
 * "path"}]}, ~ for home): ctui-daw's, else the desktop shell's */
void daw_screen_browser_places(DAW_BROWSER *browser) {
  const char *home = daw_os_home();
  const CTUI_JSON *pl =
      ctui_json_get(daw_screen_config_shared("browser"), "places");

  for (int k = 0; pl && pl->type == CTUI_JSON_ARRAY && k < pl->count; k++) {
    const char *name = ctui_json_str(ctui_json_get(&pl->items[k], "name"), "");
    const char *at = ctui_json_str(ctui_json_get(&pl->items[k], "path"), "");
    char full[1024];

    if (at[0] == '~' && home) {
      snprintf(full, sizeof full, "%s%s", home, at + 1);
    }

    else {
      snprintf(full, sizeof full, "%s", at);
    }

    daw_browser_add_place(browser, name[0] ? name : daw_screen_base_name(full),
                          full);
  }
}
