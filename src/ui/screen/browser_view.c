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
  const char *b = strrchr(path, '/');
  return b ? b + 1 : path;
}

/* the browser's rows of entries (row 3 to the one over the help row) */
int daw_screen_browser_rows(int rows) { return rows - 4 > 1 ? rows - 4 : 1; }

/* the browser: where it is, its entries, the cursor (the selection's
 * colour while it has the keys) */
void daw_screen_browser_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows) {
  DAW_BROWSER *b = &s->br;
  const char *where = b->path[0] ? b->path : "Places";
  /* inside a project: its folder, then where in it */
  char inside[4096];
  size_t dl;
  const char *at = daw_browser_inside(where, &dl);
  if (at) {
    snprintf(inside, sizeof inside, "%.*s%s%s", (int)dl, where,
             at[0] ? " ▸ " : "", at);
    where = inside;
  }
  /* home as ~ */
  const char *home = daw_os_home();
  char tilde[4096];
  const size_t hl = home ? strlen(home) : 0;
  if (hl > 1 && !strncmp(where, home, hl) &&
      (where[hl] == '/' || where[hl] == '\0')) {
    snprintf(tilde, sizeof tilde, "~%s", where + hl);
    where = tilde;
  }
  int w = ctui_utf8_width(where);
  char shown[BROWSER_W * 4];
  if (w > BROWSER_W - 2) {
    /* the path's end: the folder you're in */
    const char *t = where + strlen(where);
    int n = 0;
    while (t > where && n < BROWSER_W - 4) {
      t--;
      n += ((unsigned char)*t & 0xc0) != 0x80;
    }
    snprintf(shown, sizeof shown, "…%s", t);
    where = shown;
  }
  if (b->searching) {
    char box[256];
    snprintf(box, sizeof box, "/ %s%s", b->query, s->br_typing ? "▏" : "");
    daw_screen_fill(s, c, 2, 1, BROWSER_W - 2, " ", &s->text);
    daw_screen_put_cut(s, c, 2, 1, box, BROWSER_W - 2, &s->accent);
  } else {
    daw_screen_put_cut(s, c, 2, 1, where, BROWSER_W - 2, &s->dim);
  }
  int n = daw_screen_browser_rows(rows);
  daw_browser_move(b, 0, n);
  static const char *const MARK[] = {"⌂ ", "↑ ", "▸ ", "  ", "♪ ", "◆ ",
                                     "▣ ", "◇ ", "◈ ", "≡ ", "◆ ", "▤ ",
                                     "▸ ", "★ ", "· ", "  ", "▦ ", "♫ "};
  int first = b->scroll;
  const int drawn = daw_screen_list_glide(s, c, &s->br_glide, b->scroll, 3, 0,
                                          n, BROWSER_W, (int)b->n, &first);
  for (int i = 0; i < drawn && first + i < (int)b->n; i++) {
    const DAW_BROWSER_ENTRY *e = &b->e[first + i];
    int cur = first + i == b->cursor;
    const CTUI_CELL *st =
        cur && s->br_focus             ? &s->sel
        : cur                          ? &s->accent
        : e->kind == DAW_BROWSER_AUDIO ? &s->text
        : e->kind == DAW_BROWSER_SFZ || e->kind == DAW_BROWSER_PRESET ||
                e->kind == DAW_BROWSER_PROJECT ||
                e->kind == DAW_BROWSER_PLUGIN || e->kind == DAW_BROWSER_SONG ||
                e->kind == DAW_BROWSER_CANDIDATE ||
                e->kind == DAW_BROWSER_SYSEX || e->kind == DAW_BROWSER_MIDI
            ? &s->accent
            : &s->text;
    if (cur && s->br_focus) {
      daw_screen_fill(s, c, 3 + i, 0, BROWSER_W, " ", st);
    }
    char line[512];
    const char *base = b->searching ? strrchr(e->name, '/') : NULL;
    if (base) { /* a result: its name first, where it is after it */
      snprintf(line, sizeof line, "%s%s  %.*s", MARK[e->kind], base + 1,
               (int)(base - e->name), e->name);
    } else {
      snprintf(line, sizeof line, "%*s%s%s", 2 * (e->depth < 8 ? e->depth : 8),
               "", MARK[e->kind], e->name);
    }
    daw_screen_put_cut(s, c, 3 + i, 1, line, BROWSER_W - 2, st);
  }
  daw_screen_list_layer(s, c, &s->br_glide);
  for (int r = 2; r < rows - 1; r++) {
    daw_screen_put(s, c, r, BROWSER_W, "│", &s->frame);
  }
  daw_screen_put(s, c, 1, BROWSER_W, "┬", &s->frame);
}

/* the track a load goes onto, selected once the song's in: the selected
 * one when it's an empty MIDI track (ctrl+T's: named after what's loaded
 * while it has its new name; *reused set), else a new one at the end --
 * inside a command, what's built on a new one goes with it */
DAW_TRACK *daw_screen_add_track(SCREEN *s, const char *name, int *reused) {
  DAW_TRACK *t = daw_screen_track(s);
  *reused = t && t->kind == DAW_TRACK_MIDI && !t->chain.n_devices;
  if (*reused) {
    if (daw_screen_default_name(t)) {
      daw_edit_name(s->h, &t->name, name);
    }
    return t;
  }
  t = daw_track_add(s->p, name, DAW_TRACK_MIDI, -1);
  return t && daw_edit_track_added(s->h, s->p->n_tracks - 1) ? t : NULL;
}

/* the device a load just put on t (its last) recorded when t was there
 * before; 0 if it couldn't be */
static int loaded(SCREEN *s, DAW_TRACK *t, int reused) {
  return !reused || daw_edit_inserted(s->h, &t->chain, t->chain.n_devices - 1);
}

void daw_screen_took(SCREEN *s, DAW_TRACK *t) {
  daw_screen_reinstall(s);
  daw_screen_select_track(s, daw_track_index(s->p, t));
}

/* shift+Enter on a track preset: its devices into the selected track;
 * 0 when path isn't one (loaded as Enter loads it) */
static int into_track(SCREEN *s, const char *path) {
  const size_t len = strlen(path);
  if (len <= 5 || strcasecmp(path + len - 5, ".json")) {
    return 0;
  }
  char err[512];
  char *text = daw_preset_read(path, err, sizeof err);
  const int is = text && daw_track_preset_is(text);
  if (is) {
    daw_screen_load_track_preset_into(s, path, text);
  }
  free(text);
  return is;
}

/* a preset from the browser: a track preset as new tracks; onto the
 * focused device when it's the same
 * type (in its place), else an effect after it, an instrument on a track
 * of its own */
void daw_screen_load_preset(SCREEN *s, const char *path) {
  char err[512], type[64];
  char *text = daw_preset_read(path, err, sizeof err);
  if (text && daw_track_preset_is(text)) {
    daw_screen_load_track_preset(s, path, text);
    free(text);
    return;
  }
  const DAW_DEVICE_TYPE *t = NULL;
  if (text && daw_preset_type(text, type, sizeof type)) {
    t = daw_device_type(type);
    snprintf(err, sizeof err, "%s: no such device here", type);
  } else if (text) {
    snprintf(err, sizeof err, "%s: not a preset", daw_screen_base_name(path));
  }
  if (!t) {
    daw_screen_fail(s, "%s", err);
    free(text);
    return;
  }
  char name[256];
  snprintf(name, sizeof name, "%s", daw_screen_base_name(path));
  char *dot = strrchr(name, '.');
  if (dot && dot != name) {
    *dot = '\0';
  }
  DAW_DEVICE *f = daw_screen_selected(s), *d = NULL;
  DAW_TRACK *tr = daw_screen_track(s);
  size_t at = 0;
  int owner;
  const int effect =
      t->role == DAW_ROLE_EFFECT || !strcmp(t->id, DAW_EFFECT_RACK);
  char label[320];
  snprintf(label, sizeof label, "Load %s", name);
  daw_screen_edit(s, label);
  if (f && f->type == t) {
    DAW_CHAIN *c = daw_project_find(s->p, f, &at, &owner);
    d = daw_preset_build(s->p, c, at, text, DAW_SAMPLE_HEAD, err, sizeof err);
    if (d && daw_edit_inserted(s->h, c, at)) {
      daw_edit_remove(s->h, c, at + 1); /* the one it replaces */
    }
  } else if (daw_type_midi(t)) { /* d11 */
    DAW_CHAIN *c = daw_screen_midi_place(s, tr, f, &at);
    d = c ? daw_preset_build(s->p, c, at, text, DAW_SAMPLE_HEAD, err,
                             sizeof err)
          : NULL;
    d = d && daw_edit_inserted(s->h, c, at) ? d : NULL;
    if (!c) {
      snprintf(err, sizeof err, "MIDI effects go on a MIDI track.");
    }
  } else if (effect && (f || tr)) {
    DAW_CHAIN *c = f ? daw_project_find(s->p, f, &at, &owner) : &tr->chain;
    at = f ? at + 1 : c->n_devices;
    d = daw_preset_build(s->p, c, at, text, DAW_SAMPLE_HEAD, err, sizeof err);
    d = d && daw_edit_inserted(s->h, c, at) ? d : NULL;
  } else if (!effect) {
    int reused;
    DAW_TRACK *nt = daw_screen_add_track(s, name, &reused);
    d = nt ? daw_preset_build(s->p, &nt->chain, 0, text, DAW_SAMPLE_HEAD, err,
                              sizeof err)
           : NULL;
    d = d && loaded(s, nt, reused) ? d : NULL;
    if (d) {
      daw_screen_done(s);
      free(text);
      s->focus_dev = d->id;
      daw_screen_took(s, nt);
      snprintf(s->msg, sizeof s->msg, "%s: %s", name, t->name);
      return;
    }
  } else {
    snprintf(err, sizeof err, "No track to put it on.");
  }
  free(text);
  if (!d) {
    daw_edit_cancel(s->h); /* a track made for it goes again */
    daw_screen_fail(s, "%s", err);
    return;
  }
  daw_screen_done(s);
  s->focus_dev = d->id;
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%s: %s", name, t->name);
}

/* the selected track's drum rack (its first device that is one), NULL */
static DAW_DEVICE *drum_rack(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  for (size_t i = 0; t && i < t->chain.n_devices; i++) {
    if (!strcmp(t->chain.devices[i]->type->id, DAW_DRUM_RACK)) {
      return t->chain.devices[i];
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

static void map_run(DAW_JOB *j) {
  MAP_JOB *m = (MAP_JOB *)j;
  m->q = daw_project_new(m->rate);
  if (!m->q) {
    snprintf(m->err, sizeof m->err, "out of memory");
  } else if (m->kind == MAP_SFZ) {
    m->k = daw_sfz_load(m->q, m->path, DAW_SAMPLE_HEAD, &m->missing, m->err,
                        sizeof m->err);
  } else {
    m->k = daw_folder_single(m->q, m->path, DAW_SAMPLE_HEAD, m->kind == MAP_PAD,
                             m->err, sizeof m->err);
  }
}

/* the file's envelope (SFZ's ampeg_*) onto the sampler d, on the knobs
 * not moved from their defaults */
static void envelope_onto_one(DAW_DEVICE *d, const DAW_KEYMAP *k) {
  static const char *const KNOB[] = {"attack", "decay", "sustain", "release"};
  const float v[] = {k->attack * 1000.0f, k->decay * 1000.0f, k->sustain,
                     k->release * 1000.0f};
  const float asked[] = {k->attack, k->decay, k->sustain, k->release};
  for (int e = 0; e < 4; e++) {
    const int at = daw_param_index(d->type, KNOB[e]);
    if (asked[e] >= 0.0f && at >= 0 &&
        d->params[at] == d->type->params[at].def) {
      d->params[at] = daw_param_clamp(&d->type->params[at], v[e]);
    }
  }
}

/* ... onto the samplers playing k */
static void envelope_onto(DAW_CHAIN *c, const DAW_KEYMAP *k) {
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *d = c->devices[i];
    for (size_t r = 0; r < daw_rack_inner_n(d); r++) {
      envelope_onto(daw_rack_inner(d, r), k);
    }
    if (d->data == k && d->type == &daw_sampler_type) {
      envelope_onto_one(d, k);
    }
  }
}

static void map_apply(DAW_JOB *j, void *ui) {
  MAP_JOB *m = (MAP_JOB *)j;
  SCREEN *s = ui;
  if (m->p != s->p) {
    return; /* another project opened meanwhile */
  }
  if (!m->k) {
    daw_screen_fail(s, "%s", m->err);
    return; /* left silent */
  }
  if (!daw_keymap_take(s->p, m->into, m->q, m->k)) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  for (size_t t = 0; t < s->p->n_tracks; t++) {
    envelope_onto(&s->p->tracks[t]->chain, m->into);
  }
  daw_screen_reinstall(s);
  const DAW_KEYMAP *k = m->into;
  if (m->kind == MAP_SFZ) {
    snprintf(s->msg, sizeof s->msg, "%s: %zu regions%s", k->name, k->n_regions,
             m->missing ? ", some samples missing" : "");
  } else if (m->kind == MAP_SINGLE && k->n_regions) {
    char root[8];
    daw_keys_name(k->regions[0].root, root, sizeof root);
    snprintf(s->msg, sizeof s->msg, "%s: rooted on %s", k->name, root);
  } else {
    snprintf(s->msg, sizeof s->msg, "%s on its pad", k->name);
  }
}

static void map_free(DAW_JOB *j) {
  MAP_JOB *m = (MAP_JOB *)j;
  daw_project_free(m->q);
  free(m);
}

/* path's keymap for a sampler: read now with no loader, else a
 * placeholder (named after the file, loading) the loader fills; NULL
 * with the reason shown */
static DAW_KEYMAP *map_of(SCREEN *s, const char *path, int kind) {
  char err[512];
  DAW_KEYMAP *k = NULL;
  if (!s->loader) {
    size_t missing = 0;
    k = kind == MAP_SFZ ? daw_sfz_load(s->p, path, DAW_SAMPLE_HEAD, &missing,
                                       err, sizeof err)
                        : daw_folder_single(s->p, path, DAW_SAMPLE_HEAD,
                                            kind == MAP_PAD, err, sizeof err);
    if (!k) {
      daw_screen_fail(s, "%s", err);
    }
    return k;
  }
  if (access(path, R_OK) != 0) {
    daw_screen_fail(s, "%s: %s", path, strerror(errno));
    return NULL;
  }
  char name[256];
  snprintf(name, sizeof name, "%s", daw_screen_base_name(path));
  char *dot = strrchr(name, '.');
  if (dot && dot != name) {
    *dot = '\0';
  }
  MAP_JOB *m = calloc(1, sizeof(*m));
  k = m ? daw_keymap_add(s->p, name) : NULL;
  if (!k) {
    free(m);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return NULL;
  }
  k->loading = 1;
  m->job.run = map_run;
  m->job.apply = map_apply;
  m->job.free = map_free;
  m->p = s->p;
  m->into = k;
  m->kind = kind;
  m->rate = s->p->rate;
  snprintf(m->path, sizeof m->path, "%s", path);
  daw_loader_post(s->loader, &m->job);
  return k;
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

static void ir_run(DAW_JOB *j) {
  IR_JOB *r = (IR_JOB *)j;
  r->ok = daw_audio_load_all(r->into->path, &r->frames, &r->n, &r->in, r->err,
                             sizeof r->err);
}

static const char *const IR_LAYOUT[] = {"", "mono", "stereo", "stereo",
                                        "true stereo"};

static void ir_say(SCREEN *s, const DAW_SAMPLE *smp, const char *path) {
  const uint32_t ch = smp->channels;
  snprintf(s->msg, sizeof s->msg, "%s: %.2f s, %s%s",
           daw_screen_base_name(path),
           smp->rate ? (double)smp->total / smp->rate : 0.0,
           ch <= 4   ? IR_LAYOUT[ch]
           : ch <= 8 ? "its first two channels"
                     : "too many channels",
           smp->loading ? ", loading" : "");
}

static void ir_apply(DAW_JOB *j, void *ui) {
  IR_JOB *r = (IR_JOB *)j;
  SCREEN *s = ui;
  if (r->p != s->p) {
    return;
  }
  if (!r->ok) {
    daw_screen_fail(s, "%s", r->err);
    return;
  }
  daw_sample_ir_fill(r->into, r->frames, r->n, r->in.rate, r->in.channels);
  r->frames = NULL;
  daw_screen_reinstall(s);
  ir_say(s, r->into, r->into->path);
}

static void ir_free(DAW_JOB *j) {
  free(((IR_JOB *)j)->frames);
  free(j);
}

/* path's response for a convolver: as load_impulse had it, read behind
 * when there's a loader; NULL with the reason shown */
static DAW_SAMPLE *ir_of(SCREEN *s, const char *path) {
  char err[512];
  DAW_SAMPLE *smp;
  if (!s->loader) {
    smp = daw_sample_load_ir(s->p, path, err, sizeof err);
  } else {
    int fresh;
    smp = daw_sample_ir_placeholder(s->p, path, &fresh, err, sizeof err);
    IR_JOB *r = smp && fresh ? calloc(1, sizeof(*r)) : NULL;
    if (r) {
      r->job.run = ir_run;
      r->job.apply = ir_apply;
      r->job.free = ir_free;
      r->p = s->p;
      r->into = smp;
      daw_loader_post(s->loader, &r->job);
    } else if (smp && fresh) {
      snprintf(err, sizeof err, "out of memory");
      smp = NULL; /* the placeholder stays, silent */
    }
  }
  if (!smp) {
    daw_screen_fail(s, "%s", err);
  }
  return smp;
}

/* a sample onto a pad of the selected track's drum rack: the empty one
 * picked, else the one shown; 0 if there's no rack */
static int load_pad(SCREEN *s, const char *path) {
  DAW_DEVICE *rack = drum_rack(s);
  if (!rack) {
    return 0;
  }
  DAW_KEYMAP *k = map_of(s, path, MAP_PAD);
  if (!k) {
    return 1;
  }
  int at = s->pad_note >= 0 ? daw_ui_pad_chain(rack, s->pad_note)
                            : daw_screen_shown_chain(s, rack);
  DAW_CHAIN *ch = NULL;
  char label[320];
  snprintf(label, sizeof label, "Load %s", k->name);
  daw_screen_edit(s, label);
  if (s->pad_note >= 0 && at < 0) {
    ch = daw_rack_add_pad(rack, k->name, (uint8_t)s->pad_note);
    at = (int)rack->n_chains - 1;
    ch = ch && daw_edit_chain_added(s->h, rack, (size_t)at) ? ch : NULL;
  } else if (at >= 0 && at < (int)rack->n_chains) {
    ch = rack->chains[at];
  }
  if (!ch) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Pick a pad first (click one).");
    return 1;
  }
  DAW_DEVICE *smp = NULL;
  for (size_t i = 0; i < ch->n_devices && !smp; i++) {
    smp = !strcmp(ch->devices[i]->type->id, "daw.sampler") ? ch->devices[i]
                                                           : NULL;
  }
  if (smp) {
    daw_edit_touch(s->h, &smp->data, sizeof smp->data);
    smp->data = k;
  } else if (daw_sampler_add(ch, k)) {
    daw_edit_inserted(s->h, ch, ch->n_devices - 1);
  }
  daw_edit_name(s->h, &ch->name, k->name);
  daw_screen_done(s);
  daw_screen_show_chain(s, rack, at);
  s->pad_note = -1;
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%s on its pad%s", k->name,
           k->loading ? ", loading" : "");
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

static void clip_run(DAW_JOB *j) {
  CLIP_JOB *c = (CLIP_JOB *)j;
  daw_clip_load_run(c->load, &j->cancelled, &j->progress);
}

static void clip_apply(DAW_JOB *j, void *ui) {
  CLIP_JOB *c = (CLIP_JOB *)j;
  SCREEN *s = ui;
  if (c->p != s->p) {
    return; /* another project opened meanwhile */
  }
  if (!daw_clip_load_apply(c->load)) {
    snprintf(s->msg, sizeof s->msg, "%s: %s", c->name,
             daw_clip_load_error(c->load));
    return;
  }
  daw_screen_clips_changed(s); /* the song with it */
  const DAW_SAMPLE *smp = daw_clip_load_sample(c->load);
  snprintf(s->msg, sizeof s->msg, "%s: %.1f s%s", c->name,
           (double)smp->total / s->p->rate,
           c->converted ? ", converted to the project's rate" : "");
}

static void clip_free(DAW_JOB *j) {
  CLIP_JOB *c = (CLIP_JOB *)j;
  daw_clip_load_free(c->load);
  free(c);
}

/* path's sample for a clip: at once when it's in the project already,
 * else a placeholder (u1b) read behind -- or read now with no loader;
 * NULL with the reason shown */
static DAW_SAMPLE *clip_sample(SCREEN *s, const char *path, const char *cache,
                               const char *name) {
  char err[512];
  DAW_SAMPLE *smp;
  if (!s->loader) {
    smp = daw_clip_sample(s->p, path, cache, DAW_SAMPLE_HEAD, err, sizeof err);
  } else {
    DAW_CLIP_LOAD *load;
    smp = daw_clip_placeholder(s->p, path, cache, DAW_SAMPLE_HEAD, &load, err,
                               sizeof err);
    CLIP_JOB *c = load ? calloc(1, sizeof(*c)) : NULL;
    if (load && !c) {
      daw_clip_load_free(load);
      smp = NULL;
      snprintf(err, sizeof err, "out of memory");
    } else if (c) {
      c->job.run = clip_run;
      c->job.apply = clip_apply;
      c->job.free = clip_free;
      c->p = s->p;
      c->load = load;
      snprintf(c->name, sizeof c->name, "%s", name);
      c->converted = strcmp(smp->path, path) != 0;
      daw_loader_post(s->loader, &c->job);
    }
  }
  if (!smp) {
    daw_screen_fail(s, "%s", err);
  }
  return smp;
}

/* an audio file onto the selected audio track: a clip of all of it from
 * the grid line at the cursor (Ableton's drop), the file converted to
 * the project's rate first when it's at another (into the cache:
 * import/audio_clip.h) -- behind, the clip there at once, silent until
 * read (u1b); 0 when the selected track isn't an audio one */
static int load_clip(SCREEN *s, const char *path) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || t->kind != DAW_TRACK_AUDIO) {
    return 0;
  }
  char cache[4096];
  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    snprintf(s->msg, sizeof s->msg, "No cache folder ($HOME isn't set).");
    return 1;
  }
  char name[256];
  snprintf(name, sizeof name, "%s", daw_screen_base_name(path));
  char *dot = strrchr(name, '.');
  if (dot && dot != name) {
    *dot = '\0';
  }
  DAW_SAMPLE *smp = clip_sample(s, path, cache, name);
  if (!smp) {
    return 1;
  }
  int64_t at = daw_arr_snap(s->p, daw_arr_grid(s->p, &s->view), s->cursor, -1);
  const int fill = daw_screen_range_fill(s, t, &at); /* the selection's */
  char label[320];
  snprintf(label, sizeof label, "Insert %s", name);
  daw_screen_edit(s, label);
  DAW_CLIP *c = daw_arr_new_audio(s->h, s->p, t, at, smp);
  if (!c) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return 1;
  }
  if (fill) {
    daw_screen_range_filled(s, t, c);
  }
  if (daw_screen_default_name(t)) {
    daw_edit_name(s->h, &t->name, name); /* named after its first clip */
  }
  daw_screen_done(s);
  s->cursor = at;
  s->reveal = 1;
  daw_screen_clips_changed(s);
  if (smp->loading) {
    snprintf(s->msg, sizeof s->msg, "%s: %.1f s, loading%s", name,
             (double)smp->total / s->p->rate,
             strcmp(smp->path, path) ? " (converted to the project's rate)"
                                     : "");
  } else {
    snprintf(s->msg, sizeof s->msg, "%s: %.1f s%s", name,
             (double)smp->total / s->p->rate,
             strcmp(smp->path, path) ? ", converted to the project's rate"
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
static void load_plugin(SCREEN *s, const char *cid, const char *name) {
  char id[64];
  snprintf(id, sizeof id, "%s%s", DAW_VST3_TYPE_PREFIX, cid);
  const DAW_DEVICE_TYPE *t = daw_device_type(id);
  if (!t) {
    snprintf(s->msg, sizeof s->msg, "%s: not known (yet)", name);
    return;
  }
  char label[320];
  snprintf(label, sizeof label, "Add %s", name);
  daw_screen_edit(s, label);
  DAW_DEVICE *f = daw_screen_selected(s), *d = NULL;
  DAW_TRACK *tr = daw_screen_track(s);
  DAW_TRACK *nt = NULL;
  size_t at = 0;
  int owner;
  if (t->role == DAW_ROLE_EFFECT && (f || tr)) {
    DAW_CHAIN *c = f ? daw_project_find(s->p, f, &at, &owner) : &tr->chain;
    at = f ? at + 1 : c->n_devices;
    d = daw_chain_insert(c, at, id);
    d = d && daw_edit_inserted(s->h, c, at) ? d : NULL;
  } else if (t->role == DAW_ROLE_INSTRUMENT) {
    int reused;
    nt = daw_screen_add_track(s, name, &reused);
    d = nt ? daw_chain_insert(&nt->chain, 0, id) : NULL;
    d = d && loaded(s, nt, reused) ? d : NULL;
  }
  DAW_BRIDGE_DATA *bd = d ? daw_bridge_data_add(s->p, NULL, 0) : NULL;
  if (!bd) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "%s",
             d || t->role == DAW_ROLE_INSTRUMENT ? "Out of memory."
                                                 : "No track to put it on.");
    return;
  }
  d->data = bd;
  daw_screen_done(s);
  s->focus_dev = d->id;
  if (nt) {
    daw_screen_took(s, nt);
  } else {
    daw_screen_reinstall(s);
  }
  const DAW_PLAN *pl = daw_engine_plan(s->e);
  const DAW_PLUGIN_STATUS ps = daw_plugins_status(d, pl, NULL);
  if (ps == DAW_PLUGIN_LOADING) {
    snprintf(s->msg, sizeof s->msg, "%s: loading", name); /* u1d */
  } else if (ps == DAW_PLUGIN_RUNNING) {
    snprintf(s->msg, sizeof s->msg, "%s: %u parameters", name, t->n_params);
  } else {
    snprintf(s->msg, sizeof s->msg, "%s",
             daw_plugins_error(0)[0] ? daw_plugins_error(0)
                                     : "It didn't load.");
  }
}

void daw_screen_plugins(SCREEN *s) {
  const DAW_VST3_PLUGINS *l = daw_plugins_list();
  size_t n = 0;
  for (uint32_t i = 0; i < l->n; i++) {
    n += l->bundles[i].n_classes;
  }
  DAW_BROWSER_PLUGIN_INFO *info = calloc(n ? n : 1, sizeof(*info));
  if (!info) {
    return;
  }
  n = 0;
  for (uint32_t i = 0; i < l->n; i++) {
    const DAW_VST3_BUNDLE *b = &l->bundles[i];
    for (uint32_t k = 0; k < b->n_classes; k++) {
      const DAW_VST3_CLASS *c = &b->classes[k];
      if (!c->error) {
        info[n++] = (DAW_BROWSER_PLUGIN_INFO){
            c->name, c->vendor && c->vendor[0] ? c->vendor : b->vendor,
            c->cid,  c->instrument,
            c->sub,  daw_vst3_class_note_fx(c)};
      }
    }
  }
  if (n) {
    daw_browser_add_place(&s->br, "Plugins", DAW_BROWSER_PLUGINS);
  }
  daw_browser_set_plugins(&s->br, info, n);
  /* placeholders for plugins found only now: played, while nothing's
   * been edited (no undo step may hold the device they replace) */
  int loaded = !daw_history_undos(s->h) && !daw_history_redos(s->h)
                   ? daw_plugins_resolve(s->p, NULL, 0)
                   : 0;
  if (loaded) {
    daw_screen_reinstall(s);
    snprintf(s->msg, sizeof s->msg, "%d plugin%s found, loaded.", loaded,
             loaded == 1 ? "" : "s");
  }
  free(s->plugin_info);
  s->plugin_info = info;
  s->n_plugin_info = n;
}

/* an impulse response (d12): onto the focused Convolver, in its place
 * (an undo step), or -- a file under the Impulses folder -- a new one
 * after the focused device, else at the track's end; 0 if it's neither */
static int load_impulse(SCREEN *s, const char *path) {
  DAW_DEVICE *f = daw_screen_selected(s);
  const int onto = f && f->type == &daw_convolver_type;
  char dir[4096];
  const size_t dl = daw_impulses_dir(dir, sizeof dir) ? strlen(dir) : 0;
  const int under = dl && !strncmp(path, dir, dl) && path[dl] == '/';
  DAW_TRACK *tr = daw_screen_track(s);
  if (!onto && !(under && (f || tr))) {
    return 0;
  }
  DAW_SAMPLE *smp = ir_of(s, path);
  if (!smp) {
    return 1;
  }
  char label[320];
  snprintf(label, sizeof label, "Load %s", daw_screen_base_name(path));
  daw_screen_edit(s, label);
  DAW_DEVICE *d = f;
  if (onto) {
    daw_edit_touch(s->h, &f->data, sizeof f->data);
    f->data = smp;
  } else {
    /* an audio effect: after the focused one, at the end past MIDI ones */
    size_t at = 0;
    int owner;
    DAW_CHAIN *c = NULL;
    if (f && !daw_type_midi(f->type)) {
      c = daw_project_find(s->p, f, &at, &owner);
      at++;
    } else if (tr) {
      c = &tr->chain;
      at = c->n_devices;
    }
    d = c ? daw_chain_insert(c, at, daw_convolver_type.id) : NULL;
    if (d) {
      d->data = smp;
    }
    if (!d || !daw_edit_inserted(s->h, c, at)) {
      daw_edit_cancel(s->h);
      snprintf(s->msg, sizeof s->msg, "Out of memory.");
      return 1;
    }
  }
  daw_screen_done(s);
  s->focus_dev = d->id;
  daw_screen_reinstall(s);
  ir_say(s, smp, path);
  return 1;
}

/* an audio file onto the focused Granular, in its place (an undo step);
 * 0 with none focused */
static int load_grains(SCREEN *s, const char *path) {
  DAW_DEVICE *f = daw_screen_selected(s);
  if (!f || f->type != &daw_granular_type) {
    return 0;
  }
  DAW_SAMPLE *smp = ir_of(s, path);
  if (!smp) {
    return 1;
  }
  char label[320];
  snprintf(label, sizeof label, "Load %s", daw_screen_base_name(path));
  daw_screen_edit(s, label);
  daw_edit_touch(s->h, &f->data, sizeof f->data);
  f->data = smp;
  daw_screen_done(s);
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%s on the Granular",
           daw_screen_base_name(path));
  return 1;
}

/* an audio file or an SFZ onto the selected Sampler, in its place (an undo
 * step; its knobs as they were turned); 0 with none selected, or in a drum
 * rack (its pads take samples: load_pad) */
static int load_sampler(SCREEN *s, const char *path, int kind) {
  DAW_DEVICE *f = daw_screen_selected(s);
  if (!f || f->type != &daw_sampler_type || drum_rack(s)) {
    return 0;
  }
  DAW_KEYMAP *k = map_of(s, path, kind);
  if (!k) {
    return 1;
  }
  char label[320];
  snprintf(label, sizeof label, "Load %s", k->name);
  daw_screen_edit(s, label);
  daw_edit_touch(s->h, &f->data, sizeof f->data);
  f->data = k;
  if (!k->loading) { /* else once it's read (map_apply) */
    daw_edit_touch_params(s->h, f);
    envelope_onto_one(f, k);
  }
  daw_screen_done(s);
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%s on the Sampler%s", k->name,
           k->loading ? ", loading" : "");
  return 1;
}

/* a Sampler made on a track of its own: not selected, so the next file
 * makes another (a click on it, and the next goes onto it) */
static void took_sampler(SCREEN *s, DAW_TRACK *t) {
  s->focus = -1;
  s->dev_sel = 0;
  daw_screen_took(s, t);
}

/* a MIDI file into the song at the cursor (m6: ui/midifile.h) */
static void load_midi(SCREEN *s, const char *path) {
  char err[512], warn[2048];
  DAW_PROJECT *from =
      daw_smf_import(path, s->p->rate, err, sizeof err, warn, sizeof warn);
  if (!from) {
    daw_screen_fail(s, "%.500s", err);
    return;
  }
  const int64_t at =
      daw_arr_snap(s->p, daw_arr_grid(s->p, &s->view), s->cursor, -1);
  char label[320];
  snprintf(label, sizeof label, "Insert %s", daw_screen_base_name(path));
  daw_screen_edit(s, label);
  DAW_TRACK *first;
  const size_t tracks = from->n_tracks;
  const int n =
      daw_ui_midi_into(s->h, s->p, from, daw_screen_track(s), at, &first);
  daw_project_free(from);
  if (n < 0 || !first) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  daw_screen_done(s);
  s->cursor = at;
  s->reveal = 1;
  daw_screen_took(s, first);
  char *nl = strchr(warn, '\n');
  if (nl) {
    *nl = '\0';
  }
  snprintf(s->msg, sizeof s->msg, "%s: %zu track%s%s%.200s",
           daw_screen_base_name(path), tracks, tracks == 1 ? "" : "s",
           warn[0] ? "; " : "", warn);
}

/* a .dawproject, an FL project, or (shift+Enter) a MIDI file imported
 * into a new project and opened -- loaded again to drop unsaved changes */
static void import_open(SCREEN *s, const char *path) {
  if (daw_history_dirty(s->h) && strcmp(s->import_ask, path)) {
    snprintf(s->import_ask, sizeof s->import_ask, "%s", path);
    snprintf(s->msg, sizeof s->msg,
             "Unsaved changes: load it again to import without them.");
    return;
  }
  s->import_ask[0] = '\0';
  daw_screen_import(s, path);
}

void daw_screen_load_path(SCREEN *s, const char *path, int folder) {
  char err[512];
  size_t len = strlen(path);
  if (!folder && daw_file_has_ext(path, ".syx")) {
    daw_screen_sysex_send_open(s, path); /* m5b: to a synth */
    return;
  }
  if (folder && daw_smf_is(path)) {
    import_open(s, path); /* m6: a MIDI file as a project of its own */
    return;
  }
  if (daw_screen_frozen(s, daw_screen_track(s))) {
    return; /* its devices and clips locked (d9e) */
  }
  if (daw_browser_inside(path, NULL)) {
    daw_screen_load_inside(s, path);
    return;
  }
  if (!folder && daw_smf_is(path)) {
    load_midi(s, path);
    return;
  }
  if (!strncmp(path, DAW_BROWSER_PLUGINS, strlen(DAW_BROWSER_PLUGINS))) {
    const DAW_BROWSER_ENTRY *e = s->br.n ? &s->br.e[s->br.cursor] : NULL;
    if (e && e->kind == DAW_BROWSER_PLUGIN) {
      load_plugin(s, e->id, e->name);
    }
    return;
  }
  if (folder) {
    DAW_FOLDER f;
    if (!daw_folder_load(s->p, path, DAW_SAMPLE_HEAD, &f, err, sizeof err)) {
      daw_screen_fail(s, "%s", err);
      return;
    }
    daw_screen_edit(s, "Load a folder");
    int reused;
    DAW_TRACK *t = daw_screen_add_track(s, daw_screen_base_name(path), &reused);
    if (t && daw_folder_add_device(&t->chain, &f) && loaded(s, t, reused)) {
      daw_screen_done(s);
      daw_screen_took(s, t);
      if (f.kind == DAW_FOLDER_KIT) {
        snprintf(s->msg, sizeof s->msg, "%s: a kit of %zu pads", t->name,
                 f.n_pads);
      } else {
        snprintf(s->msg, sizeof s->msg, "%s: %zu samples across the keys",
                 t->name, f.map->n_regions);
      }
    } else {
      daw_edit_cancel(s->h);
    }
    daw_folder_free(&f);
    return;
  }
  if (len > 5 && !strcasecmp(path + len - 5, ".json")) {
    daw_screen_load_preset(s, path);
    return;
  }
  if (daw_dawproject_is(path) || daw_flp_is(path)) {
    import_open(s, path);
    return;
  }
  if (len > 4 && !strcasecmp(path + len - 4, ".sfz")) {
    if (load_sampler(s, path, MAP_SFZ)) {
      return;
    }
    DAW_KEYMAP *k = map_of(s, path, MAP_SFZ);
    daw_screen_edit(s, "Load an SFZ");
    int reused = 0;
    DAW_TRACK *t = k ? daw_screen_add_track(s, k->name, &reused) : NULL;
    if (t && daw_sampler_add(&t->chain, k) && loaded(s, t, reused)) {
      daw_screen_done(s);
      took_sampler(s, t);
      if (k->loading) {
        snprintf(s->msg, sizeof s->msg, "%s: loading", k->name);
      } else {
        snprintf(s->msg, sizeof s->msg, "%s: %zu regions", k->name,
                 k->n_regions);
      }
    } else {
      daw_edit_cancel(s->h);
    }
    return;
  }
  if (load_grains(s, path) || load_impulse(s, path) || load_clip(s, path) ||
      load_pad(s, path) || load_sampler(s, path, MAP_SINGLE)) {
    return;
  }
  DAW_KEYMAP *k = map_of(s, path, MAP_SINGLE);
  daw_screen_edit(s, "Load a sample");
  int reused = 0;
  DAW_TRACK *t = k ? daw_screen_add_track(s, k->name, &reused) : NULL;
  if (t && daw_sampler_add(&t->chain, k) && loaded(s, t, reused)) {
    daw_screen_done(s);
    took_sampler(s, t);
    if (k->loading) {
      snprintf(s->msg, sizeof s->msg, "%s: loading", k->name);
    } else {
      char root[8];
      daw_keys_name(k->regions[0].root, root, sizeof root);
      snprintf(s->msg, sizeof s->msg, "%s: rooted on %s", k->name, root);
    }
  } else {
    daw_edit_cancel(s->h);
  }
}

/* the file under the browser's cursor played beside the song */
static void preview(SCREEN *s) {
  char path[4096];
  if (daw_browser_selected(&s->br, path, sizeof path) != DAW_BROWSER_AUDIO) {
    daw_engine_preview(s->e, NULL);
    return;
  }
  DAW_PREVIEW *pv = malloc(sizeof(*pv));
  float *fr;
  uint64_t n;
  DAW_AUDIO_INFO in;
  char err[256];
  if (!pv || !daw_audio_load(path, (uint64_t)PREVIEW_S * 48000, &fr, &n, NULL,
                             &in, err, sizeof err)) {
    free(pv);
    daw_screen_fail(s, "%s", pv ? err : "Out of memory.");
    return;
  }
  *pv = (DAW_PREVIEW){fr, (uint32_t)n, in.rate, in.channels};
  if (daw_engine_preview(s->e, pv)) {
    s->preview_until =
        daw_screen_now_ms() + (long long)n * 1000 / in.rate + 100;
    daw_screen_activity(s);
  }
}

/* a search's walk, behind */
typedef struct {
  DAW_JOB job;
  char roots[DAW_BROWSER_PLACES][1024];
  size_t n;
  DAW_BROWSER_INDEX *x;
} SEARCH_JOB;

static void search_run(DAW_JOB *j) {
  SEARCH_JOB *m = (SEARCH_JOB *)j;
  const char *roots[DAW_BROWSER_PLACES] = {0};
  for (size_t i = 0; i < m->n; i++) {
    roots[i] = m->roots[i];
  }
  m->x = daw_browser_index(roots, m->n, &j->cancelled);
}

static void search_apply(DAW_JOB *j, void *ui) {
  SEARCH_JOB *m = (SEARCH_JOB *)j;
  SCREEN *s = ui;
  DAW_BROWSER_INDEX *x = m->x;
  m->x = NULL;
  daw_browser_search_index(&s->br, x);
  if (s->br.searching && x) {
    snprintf(s->msg, sizeof s->msg, "%zu files to search.", x->n);
  }
}

static void search_free(DAW_JOB *j) {
  daw_browser_index_free(((SEARCH_JOB *)j)->x);
  free(j);
}

/* the folder listed, or every place, searched */
static void search_start(SCREEN *s) {
  DAW_BROWSER *b = &s->br;
  SEARCH_JOB *m = calloc(1, sizeof *m);
  if (!m || !daw_browser_search_begin(b)) {
    free(m);
    snprintf(s->msg, sizeof s->msg, "Search works in folders and places.");
    return;
  }
  if (b->path[0]) {
    snprintf(m->roots[m->n++], sizeof m->roots[0], "%s", b->path);
  }
  for (int i = 0; !b->path[0] && i < b->n_places; i++) {
    if (b->place_path[i][0] == '/') {
      snprintf(m->roots[m->n++], sizeof m->roots[0], "%s", b->place_path[i]);
    }
  }
  m->job.run = search_run;
  m->job.apply = search_apply;
  m->job.free = search_free;
  m->job.key = SEARCH_KEY;
  s->br_typing = 1;
  if (!s->loader) {
    search_run(&m->job);
    search_apply(&m->job, s);
    search_free(&m->job);
    return;
  }
  daw_loader_cancel(s->loader, SEARCH_KEY);
  daw_loader_post(s->loader, &m->job);
}

static void search_end(SCREEN *s) {
  s->br_typing = 0;
  daw_loader_cancel(s->loader, SEARCH_KEY);
  daw_browser_search_end(&s->br);
}

/* the search box's keys; 1 taken */
static int search_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  DAW_BROWSER *b = &s->br;
  if (k->type == CTUI_KEY_ESC) {
    search_end(s);
    return 1;
  }
  if (k->type == CTUI_KEY_ENTER) {
    s->br_typing = 0; /* the results' keys from here */
    return 1;
  }
  if (k->type != CTUI_KEY_CHAR || (k->mods & CTUI_MOD_CTRL)) {
    return 0;
  }
  char q[sizeof b->query];
  snprintf(q, sizeof q, "%s", b->query);
  size_t n = strlen(q);
  if (k->ch == 0x7f || k->ch == 8) {
    while (n && ((unsigned char)q[n - 1] & 0xc0) == 0x80) {
      n--;
    }
    q[n ? n - 1 : 0] = '\0';
  } else if (k->ch >= ' ' && n + 5 < sizeof q) {
    n += (size_t)ctui_utf8_encode(k->ch, q + n);
    q[n] = '\0';
  }
  daw_browser_search(b, q);
  return 1;
}

/* the browser's keys while it has them; 0 for one it leaves to the rest
 * (the computer keyboard's notes play on) */
int daw_screen_browser_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k,
                           int rows) {
  DAW_BROWSER *b = &s->br;
  const int page = daw_screen_browser_rows(rows) - 1;
  char path[4096];
  if (b->searching && s->br_typing && search_key(s, k)) {
    return 1;
  }
  if (b->searching && (k->type == CTUI_KEY_ESC || k->type == CTUI_KEY_LEFT)) {
    search_end(s);
    return 1;
  }
  if (k->type == CTUI_KEY_CHAR && k->ch == '/' && !(k->mods & CTUI_MOD_CTRL)) {
    if (b->searching) {
      s->br_typing = 1;
    } else {
      search_start(s);
    }
    return 1;
  }
  switch (k->type) {
  case CTUI_KEY_UP:
    daw_browser_move(b, -1, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_DOWN:
    daw_browser_move(b, 1, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_PGUP:
    daw_browser_move(b, -page, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_PGDN:
    daw_browser_move(b, page, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_HOME:
    daw_browser_move(b, -(int)b->n, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_END:
    daw_browser_move(b, (int)b->n, daw_screen_browser_rows(rows));
    return 1;
  case CTUI_KEY_LEFT:
    daw_browser_up(b);
    return 1;
  case CTUI_KEY_RIGHT:
    if (daw_browser_selected(b, path, sizeof path) == DAW_BROWSER_PLACE &&
        !strcmp(path, DAW_BROWSER_LIBRARY)) {
      daw_screen_library_open(s);
    }
    daw_browser_into(b);
    return 1;
  case CTUI_KEY_ENTER: {
    int kind = daw_browser_selected(b, path, sizeof path);
    if (kind == DAW_BROWSER_PLACE && !strcmp(path, DAW_BROWSER_LIBRARY)) {
      daw_screen_library_open(s);
    }
    const DAW_LIB_CANDIDATE *cand = daw_browser_candidate(b);
    if (cand && cand->kind == DAW_LIB_RUN) {
      daw_screen_library_run(s, cand);
      return 1;
    }
    const int shift = (k->mods & (CTUI_MOD_SHIFT | CTUI_MOD_CTRL)) != 0;
    if (shift && (kind == DAW_BROWSER_DIR || kind == DAW_BROWSER_PLACE)) {
      daw_screen_load_path(s, path, 1);
    } else if (daw_browser_enter(b, path, sizeof path) == 0 &&
               !(shift && into_track(s, path))) {
      /* shift+Enter on a MIDI file: opened as a project of its own */
      daw_screen_load_path(s, path, shift && daw_smf_is(path));
    }
    return 1;
  }
  case CTUI_KEY_ESC:
    s->br_focus = 0;
    return 1;
  case CTUI_KEY_CHAR:
    if (k->ch == 0x7f || k->ch == 8) {
      daw_browser_up(b);
      return 1;
    }
    if (k->ch == ' ') {
      preview(s);
      return 1;
    }
    if (!strncmp(b->path, DAW_BROWSER_LIBRARY, strlen(DAW_BROWSER_LIBRARY)) &&
        k->ch == 'r') {
      daw_screen_library_scan(s);
      return 1;
    }
    if (daw_browser_candidate(b) && k->ch == 's') {
      daw_screen_library_ask(s);
      return 1;
    }
    return 0;
  default:
    return 0;
  }
}

/* the browser's places from the config ("browser": {"places": [{"name",
 * "path"}]}, ~ for home): ctui-daw's, else the desktop shell's */
void daw_screen_browser_places(DAW_BROWSER *b) {
  const char *home = daw_os_home();
  const CTUI_JSON *pl =
      ctui_json_get(daw_screen_config_shared("browser"), "places");
  for (int k = 0; pl && pl->type == CTUI_JSON_ARRAY && k < pl->count; k++) {
    const char *name = ctui_json_str(ctui_json_get(&pl->items[k], "name"), "");
    const char *at = ctui_json_str(ctui_json_get(&pl->items[k], "path"), "");
    char full[1024];
    if (at[0] == '~' && home) {
      snprintf(full, sizeof full, "%s%s", home, at + 1);
    } else {
      snprintf(full, sizeof full, "%s", at);
    }
    daw_browser_add_place(b, name[0] ? name : daw_screen_base_name(full), full);
  }
}
