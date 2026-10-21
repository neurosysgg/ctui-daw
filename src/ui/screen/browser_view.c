#define _POSIX_C_SOURCE 200809L

/* The browser (ctrl+B): its column drawn, its keys, and what it loads
 * -- samples, SFZs, folders, presets -- onto tracks and pads. */

#include "screen_internal.h"

/* the browser's rows of entries (row 3 to the one over the help row) */
int daw_screen_browser_rows(int rows) { return rows - 4 > 1 ? rows - 4 : 1; }

/* the browser: where it is, its entries, the cursor (the selection's
 * colour while it has the keys) */
void daw_screen_browser_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows) {
  DAW_BROWSER *b = &s->br;
  const char *where = b->path[0] ? b->path : "Places";
  /* home as ~ */
  const char *home = getenv("HOME");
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
  daw_screen_put_cut(s, c, 2, 1, where, BROWSER_W - 2, &s->dim);
  int n = daw_screen_browser_rows(rows);
  daw_browser_move(b, 0, n);
  static const char *const MARK[] = {"⌂ ", "↑ ", "▸ ", "  ",
                                     "♪ ", "◆ ", "▣ ", "◇ "};
  for (int i = 0; i < n && b->scroll + i < (int)b->n; i++) {
    const DAW_BROWSER_ENTRY *e = &b->e[b->scroll + i];
    int cur = b->scroll + i == b->cursor;
    const CTUI_CELL *st =
        cur && s->br_focus             ? &s->sel
        : cur                          ? &s->accent
        : e->kind == DAW_BROWSER_AUDIO ? &s->text
        : e->kind == DAW_BROWSER_SFZ || e->kind == DAW_BROWSER_PRESET ||
                e->kind == DAW_BROWSER_PROJECT || e->kind == DAW_BROWSER_PLUGIN
            ? &s->accent
            : &s->text;
    if (cur && s->br_focus) {
      daw_screen_fill(s, c, 3 + i, 0, BROWSER_W, " ", st);
    }
    char line[512];
    snprintf(line, sizeof line, "%s%s", MARK[e->kind], e->name);
    daw_screen_put_cut(s, c, 3 + i, 1, line, BROWSER_W - 2, st);
  }
  for (int r = 2; r < rows - 1; r++) {
    daw_screen_put(s, c, r, BROWSER_W, "│", &s->frame);
  }
  daw_screen_put(s, c, 1, BROWSER_W, "┬", &s->frame);
}

static const char *base_name(const char *path) {
  const char *b = strrchr(path, '/');
  return b ? b + 1 : path;
}

/* the track a load goes onto, selected once the song's in: the selected
 * one when it's an empty MIDI track (ctrl+T's: named after what's loaded
 * while it has its new name; *reused set), else a new one at the end --
 * inside a command, what's built on a new one goes with it */
static DAW_TRACK *add_track(SCREEN *s, const char *name, int *reused) {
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

static void took(SCREEN *s, DAW_TRACK *t) {
  daw_screen_reinstall(s);
  daw_screen_select_track(s, daw_track_index(s->p, t));
}

/* a preset from the browser: onto the focused device when it's the same
 * type (in its place), else an effect after it, an instrument on a track
 * of its own */
static void load_preset(SCREEN *s, const char *path) {
  char err[512], type[64];
  char *text = daw_preset_read(path, err, sizeof err);
  const DAW_DEVICE_TYPE *t = NULL;
  if (text && daw_preset_type(text, type, sizeof type)) {
    t = daw_device_type(type);
    snprintf(err, sizeof err, "%s: no such device here", type);
  } else if (text) {
    snprintf(err, sizeof err, "%s: not a preset", base_name(path));
  }
  if (!t) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
    free(text);
    return;
  }
  char name[256];
  snprintf(name, sizeof name, "%s", base_name(path));
  char *dot = strrchr(name, '.');
  if (dot && dot != name) {
    *dot = '\0';
  }
  DAW_DEVICE *f = daw_screen_focused(s), *d = NULL;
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
    DAW_TRACK *nt = add_track(s, name, &reused);
    d = nt ? daw_preset_build(s->p, &nt->chain, 0, text, DAW_SAMPLE_HEAD, err,
                              sizeof err)
           : NULL;
    d = d && loaded(s, nt, reused) ? d : NULL;
    if (d) {
      daw_screen_done(s);
      free(text);
      s->focus_dev = d->id;
      took(s, nt);
      snprintf(s->msg, sizeof s->msg, "%s: %s", name, t->name);
      return;
    }
  } else {
    snprintf(err, sizeof err, "No track to put it on.");
  }
  free(text);
  if (!d) {
    daw_edit_cancel(s->h); /* a track made for it goes again */
    snprintf(s->msg, sizeof s->msg, "%s", err);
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

/* a sample onto a pad of the selected track's drum rack: the empty one
 * picked, else the one shown; 0 if there's no rack */
static int load_pad(SCREEN *s, const char *path) {
  DAW_DEVICE *rack = drum_rack(s);
  if (!rack) {
    return 0;
  }
  char err[256];
  DAW_KEYMAP *k =
      daw_folder_single(s->p, path, DAW_SAMPLE_HEAD, 1, err, sizeof err);
  if (!k) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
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
    snprintf(s->msg, sizeof s->msg, "pick a pad first (click one)");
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
  snprintf(s->msg, sizeof s->msg, "%s on its pad", k->name);
  return 1;
}

/* an audio file onto the selected audio track: a clip of all of it from
 * the grid line at the cursor (Ableton's drop), the file converted to
 * the project's rate first when it's at another (into the cache:
 * import/audio_clip.h); 0 when the selected track isn't an audio one */
static int load_clip(SCREEN *s, const char *path) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || t->kind != DAW_TRACK_AUDIO) {
    return 0;
  }
  char cache[4096], err[512];
  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    snprintf(s->msg, sizeof s->msg, "No cache folder ($HOME isn't set).");
    return 1;
  }
  DAW_SAMPLE *smp =
      daw_clip_sample(s->p, path, cache, DAW_SAMPLE_HEAD, err, sizeof err);
  if (!smp) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
    return 1;
  }
  char name[256];
  snprintf(name, sizeof name, "%s", base_name(path));
  char *dot = strrchr(name, '.');
  if (dot && dot != name) {
    *dot = '\0';
  }
  int64_t at =
      daw_arr_snap(s->p, daw_arr_grid(s->p, &s->view), s->cursor, -1);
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
  snprintf(s->msg, sizeof s->msg, "%s: %.1f s%s", name,
           (double)smp->total / s->p->rate,
           strcmp(smp->path, path) ? ", converted to the project's rate" : "");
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
  DAW_DEVICE *f = daw_screen_focused(s), *d = NULL;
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
    nt = add_track(s, name, &reused);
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
    took(s, nt);
  } else {
    daw_screen_reinstall(s);
  }
  const DAW_PLAN *pl = daw_engine_plan(s->e);
  const void *st = pl ? daw_plan_state(pl, d->id) : NULL;
  if (st && daw_bridge_of((void *)st)) {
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
            c->name, c->vendor && c->vendor[0] ? c->vendor : b->vendor, c->cid,
            c->instrument};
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
  DAW_DEVICE *f = daw_screen_focused(s);
  const int onto = f && f->type == &daw_convolver_type;
  char dir[4096];
  const size_t dl = daw_impulses_dir(dir, sizeof dir) ? strlen(dir) : 0;
  const int under = dl && !strncmp(path, dir, dl) && path[dl] == '/';
  DAW_TRACK *tr = daw_screen_track(s);
  if (!onto && !(under && (f || tr))) {
    return 0;
  }
  char err[512];
  DAW_SAMPLE *smp = daw_sample_load_ir(s->p, path, err, sizeof err);
  if (!smp) {
    snprintf(s->msg, sizeof s->msg, "%s", err);
    return 1;
  }
  char label[320];
  snprintf(label, sizeof label, "Load %s", base_name(path));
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
      snprintf(s->msg, sizeof s->msg, "out of memory");
      return 1;
    }
  }
  daw_screen_done(s);
  s->focus_dev = d->id;
  daw_screen_reinstall(s);
  static const char *const LAYOUT[] = {"", "mono", "stereo", "stereo",
                                       "true stereo"};
  const uint32_t ch = smp->channels;
  snprintf(s->msg, sizeof s->msg, "%s: %.2f s, %s", base_name(path),
           smp->rate ? (double)smp->frame_count / smp->rate : 0.0,
           ch <= 4   ? LAYOUT[ch]
           : ch <= 8 ? "its first two channels"
                     : "too many channels");
  return 1;
}

void daw_screen_load_path(SCREEN *s, const char *path, int folder) {
  char err[512];
  size_t len = strlen(path);
  if (daw_screen_frozen(s, daw_screen_track(s))) {
    return; /* its devices and clips locked (d9e) */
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
      snprintf(s->msg, sizeof s->msg, "%s", err);
      return;
    }
    daw_screen_edit(s, "Load a folder");
    int reused;
    DAW_TRACK *t = add_track(s, base_name(path), &reused);
    if (t && daw_folder_add_device(&t->chain, &f) && loaded(s, t, reused)) {
      daw_screen_done(s);
      took(s, t);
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
    load_preset(s, path);
    return;
  }
  if (daw_dawproject_is(path)) {
    daw_screen_import(s, path);
    return;
  }
  if (len > 4 && !strcasecmp(path + len - 4, ".sfz")) {
    size_t missing = 0;
    DAW_KEYMAP *k =
        daw_sfz_load(s->p, path, DAW_SAMPLE_HEAD, &missing, err, sizeof err);
    daw_screen_edit(s, "Load an SFZ");
    int reused = 0;
    DAW_TRACK *t = k ? add_track(s, k->name, &reused) : NULL;
    if (t && daw_sampler_add(&t->chain, k) && loaded(s, t, reused)) {
      daw_screen_done(s);
      took(s, t);
      snprintf(s->msg, sizeof s->msg, "%s: %zu regions%s", k->name,
               k->n_regions, missing ? ", some samples missing" : "");
    } else {
      daw_edit_cancel(s->h);
      if (!k) {
        snprintf(s->msg, sizeof s->msg, "%s", err);
      }
    }
    return;
  }
  if (load_impulse(s, path) || load_clip(s, path) || load_pad(s, path)) {
    return;
  }
  DAW_KEYMAP *k =
      daw_folder_single(s->p, path, DAW_SAMPLE_HEAD, 0, err, sizeof err);
  daw_screen_edit(s, "Load a sample");
  int reused = 0;
  DAW_TRACK *t = k ? add_track(s, k->name, &reused) : NULL;
  if (t && daw_sampler_add(&t->chain, k) && loaded(s, t, reused)) {
    daw_screen_done(s);
    took(s, t);
    char root[8];
    daw_keys_name(k->regions[0].root, root, sizeof root);
    snprintf(s->msg, sizeof s->msg, "%s: rooted on %s", k->name, root);
  } else {
    daw_edit_cancel(s->h);
    if (!k) {
      snprintf(s->msg, sizeof s->msg, "%s", err);
    }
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
    snprintf(s->msg, sizeof s->msg, "%s", pv ? err : "out of memory");
    return;
  }
  *pv = (DAW_PREVIEW){fr, (uint32_t)n, in.rate, in.channels};
  if (daw_engine_preview(s->e, pv)) {
    s->preview_until =
        daw_screen_now_ms() + (long long)n * 1000 / in.rate + 100;
    daw_screen_activity(s);
  }
}

/* the browser's keys while it has them; 0 for one it leaves to the rest
 * (the computer keyboard's notes play on) */
int daw_screen_browser_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k,
                           int rows) {
  DAW_BROWSER *b = &s->br;
  const int page = daw_screen_browser_rows(rows) - 1;
  char path[4096];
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
  case CTUI_KEY_RIGHT: {
    int kind = daw_browser_selected(b, path, sizeof path);
    if (kind == DAW_BROWSER_DIR || kind == DAW_BROWSER_PLACE) {
      daw_browser_enter(b, path, sizeof path);
    }
    return 1;
  }
  case CTUI_KEY_ENTER: {
    int kind = daw_browser_selected(b, path, sizeof path);
    if ((k->mods & (CTUI_MOD_SHIFT | CTUI_MOD_CTRL)) &&
        (kind == DAW_BROWSER_DIR || kind == DAW_BROWSER_PLACE)) {
      daw_screen_load_path(s, path, 1);
    } else if (daw_browser_enter(b, path, sizeof path) == 0) {
      daw_screen_load_path(s, path, 0);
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
    return 0;
  default:
    return 0;
  }
}

/* the browser's places from the config ("browser": {"places": [{"name",
 * "path"}]}, ~ for home): ctui-daw's, else ctui-wm's */
void daw_screen_browser_places(DAW_BROWSER *b) {
  const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
  char path[1024];
  const char *const apps[] = {"ctui-daw", "ctui-wm"};
  for (int i = 0; i < 2; i++) {
    if (xdg && xdg[0]) {
      snprintf(path, sizeof path, "%s/%s/config.json", xdg, apps[i]);
    } else if (home) {
      snprintf(path, sizeof path, "%s/.config/%s/config.json", home, apps[i]);
    } else {
      continue;
    }
    CTUI_JSON *v = daw_screen_read_json(path);
    const CTUI_JSON *pl = ctui_json_get(ctui_json_get(v, "browser"), "places");
    for (int k = 0; pl && pl->type == CTUI_JSON_ARRAY && k < pl->count; k++) {
      const char *name =
          ctui_json_str(ctui_json_get(&pl->items[k], "name"), "");
      const char *at = ctui_json_str(ctui_json_get(&pl->items[k], "path"), "");
      char full[1024];
      if (at[0] == '~' && home) {
        snprintf(full, sizeof full, "%s%s", home, at + 1);
      } else {
        snprintf(full, sizeof full, "%s", at);
      }
      daw_browser_add_place(b, name[0] ? name : base_name(full), full);
    }
    ctui_json_free(v);
    if (pl) {
      return;
    }
  }
}
