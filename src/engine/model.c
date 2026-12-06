#include "model.h"

#include "automation.h"
#include "tonal.h"

#include <stdio.h>

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

/* the next track or device id: the model is the UI thread's alone */
/* atomic: a project's loaded on the loader's thread too (u1f) */
static _Atomic uint32_t next_id = 1;

static char *dup(const char *s) {
  size_t n = strlen(s ? s : "") + 1;
  char *d = malloc(n);
  if (d) {
    memcpy(d, s ? s : "", n);
  }
  return d;
}

/* grows *arr (of elem-sized items, *cap of them) to hold one more */
static int grow(void *arr, size_t *cap, size_t n, size_t elem) {
  if (n < *cap) {
    return 1;
  }
  size_t c = *cap ? *cap * 2 : 4;
  void *p = realloc(*(void **)arr, c * elem);
  if (!p) {
    return 0;
  }
  *(void **)arr = p;
  *cap = c;
  return 1;
}

/* 0 when its name couldn't be had (chain_fini still frees it) */
static int chain_init(DAW_CHAIN *c, const char *name) {
  memset(c, 0, sizeof(*c));
  c->name = dup(name);
  c->mixer.volume = 1.0f;
  c->key_lo = 0;
  c->key_hi = 127;
  c->vel_lo = 0.0f;
  c->vel_hi = 1.0f;
  c->sel_lo = 0.0f;
  c->sel_hi = 127.0f;
  c->play_note = -1;
  return c->name != NULL;
}

static void device_free(DAW_DEVICE *d);

static void chain_fini(DAW_CHAIN *c) {
  for (size_t i = 0; i < c->n_devices; i++) {
    device_free(c->devices[i]);
  }
  free(c->devices);
  free(c->name);
}

void daw_device_free(DAW_DEVICE *d) { device_free(d); }

void daw_chain_free(DAW_CHAIN *c) {
  chain_fini(c);
  free(c);
}

static void device_free(DAW_DEVICE *d) {
  for (size_t i = 0; i < d->n_chains; i++) {
    chain_fini(d->chains[i]);
    free(d->chains[i]);
  }
  free(d->chains);
  for (size_t i = 0; i < d->n_returns; i++) {
    chain_fini(d->returns[i]);
    free(d->returns[i]);
  }
  free(d->returns);
  free(d->maps);
  free(d->routes);
  free(d->shown);
  free(d->params);
  free(d->port);
  free(d->audio_in.source);
  free(d);
}

int daw_device_set_port(DAW_DEVICE *d, const char *port) {
  char *c = port && port[0] ? dup(port) : NULL;
  if (port && port[0] && !c) {
    return 0;
  }
  free(d->port);
  d->port = c;
  return 1;
}

int daw_device_set_audio(DAW_DEVICE *d, const char *source, uint32_t channel,
                         uint32_t channels) {
  char *c = source && source[0] ? dup(source) : NULL;
  if (source && source[0] && !c) {
    return 0;
  }
  free(d->audio_in.source);
  d->audio_in =
      (DAW_INPUT){c, c && channel < 64 ? channel : 0, channels == 1 ? 1 : 2};
  return 1;
}

int daw_device_shown(const DAW_DEVICE *d, uint32_t i) {
  for (size_t k = 0; k < d->n_shown; k++) {
    if (d->shown[k] == i) {
      return (int)k;
    }
  }
  return -1;
}

int daw_device_show(DAW_DEVICE *d, uint32_t i, int on) {
  const int at = daw_device_shown(d, i);
  d->configured = 1;
  if (on && at < 0) {
    uint32_t *s = realloc(d->shown, (d->n_shown + 1) * sizeof(*s));
    if (!s) {
      return 0;
    }
    d->shown = s;
    d->shown[d->n_shown++] = i;
  } else if (!on && at >= 0) {
    memmove(&d->shown[at], &d->shown[at + 1],
            (d->n_shown - (size_t)at - 1) * sizeof(*d->shown));
    d->n_shown--;
  }
  return 1;
}

DAW_PROJECT *daw_project_new(uint32_t rate) {
  DAW_PROJECT *p = calloc(1, sizeof(*p));
  if (!p) {
    return NULL;
  }
  p->rate = rate;
  if (!daw_tempo_map_init(&p->tempo, daw_tempo_bpm(120000, rate))) {
    free(p);
    return NULL;
  }
  if (!chain_init(&p->master, "Master")) {
    daw_tempo_map_fini(&p->tempo);
    free(p);
    return NULL;
  }
  p->grid_arrange = p->grid_roll = (DAW_GRIDSET){0, 2, 0, 1};
  return p;
}

void daw_track_free(DAW_TRACK *t) {
  chain_fini(&t->chain);
  for (size_t c = 0; c < t->n_clips; c++) {
    daw_clip_free(t->clips[c]);
  }
  free(t->clips);
  for (size_t k = 0; k < t->n_takes; k++) {
    daw_track_free(t->takes[k]);
  }
  free(t->takes);
  for (size_t k = 0; k < t->n_envs; k++) {
    free(t->envs[k]->points);
    free(t->envs[k]);
  }
  free(t->envs);
  free(t->name);
  free(t->input.source);
  free(t->midi_in);
  free(t);
}

void daw_clip_free(DAW_CLIP *c) {
  if (!c) {
    return;
  }
  free(c->notes);
  free(c->ctls);
  free(c->ex);
  free(c->sysex);
  free(c->sx_data);
  free(c->markers);
  free(c);
}

void daw_project_free(DAW_PROJECT *p) {
  if (!p) {
    return;
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    daw_track_free(p->tracks[i]);
  }
  free(p->tracks);
  chain_fini(&p->master);
  daw_tempo_map_fini(&p->tempo);
  for (size_t i = 0; i < p->n_samples; i++) {
    daw_peaks_free(p->samples[i]->peaks);
    free(p->samples[i]->frames);
    free(p->samples[i]->path);
    free(p->samples[i]);
  }
  free(p->samples);
  daw_tonal_clear(p);
  for (size_t i = 0; i < p->n_keymaps; i++) {
    free(p->keymaps[i]->regions);
    free(p->keymaps[i]->path);
    free(p->keymaps[i]->name);
    free(p->keymaps[i]);
  }
  free(p->keymaps);
  free(p->learn);
  for (size_t i = 0; i < p->n_plugins; i++) {
    DAW_PLUGIN *pl = p->plugins[i];
    free(pl->format);
    free(pl->name);
    free(pl->vendor);
    free(pl->id);
    free(pl->state);
    free(pl->shown);
    free(pl);
  }
  free(p->plugins);
  for (size_t i = 0; i < p->n_bridges; i++) {
    free(p->bridges[i]->state);
    free(p->bridges[i]);
  }
  free(p->bridges);
  for (size_t i = 0; i < p->n_markers; i++) {
    free(p->markers[i].name);
  }
  free(p->markers);
  for (size_t i = 0; i < p->n_clock_ports; i++) {
    free(p->clock_ports[i]);
  }
  free(p->clock_ports);
  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    free(p->info[i]);
  }
  free(p);
}

const char *daw_info_key(DAW_INFO field) {
  static const char *const KEYS[DAW_INFO_FIELDS] = {
      "title", "artist",  "album",     "genre", "year",
      "track", "comment", "copyright", "url"};
  return (unsigned)field < DAW_INFO_FIELDS ? KEYS[field] : NULL;
}

int daw_project_set_info(DAW_PROJECT *p, DAW_INFO field, const char *s) {
  if ((unsigned)field >= DAW_INFO_FIELDS) {
    return 1;
  }
  while (s && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')) {
    s++;
  }
  size_t n = s ? strlen(s) : 0;
  while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n' ||
               s[n - 1] == '\r')) {
    n--;
  }
  char *c = NULL;
  if (n) {
    c = malloc(n + 1);
    if (!c) {
      return 0;
    }
    memcpy(c, s, n);
    c[n] = '\0';
  }
  free(p->info[field]);
  p->info[field] = c;
  return 1;
}

static size_t clock_find(const DAW_PROJECT *p, const char *port) {
  size_t i = 0;
  while (i < p->n_clock_ports && strcmp(p->clock_ports[i], port)) {
    i++;
  }
  return i;
}

int daw_project_clock(const DAW_PROJECT *p, const char *port) {
  return port && clock_find(p, port) < p->n_clock_ports;
}

int daw_project_set_clock(DAW_PROJECT *p, const char *port, int on) {
  if (!port || !port[0]) {
    return 1;
  }
  const size_t i = clock_find(p, port);
  if (!on && i < p->n_clock_ports) {
    free(p->clock_ports[i]);
    memmove(p->clock_ports + i, p->clock_ports + i + 1,
            (p->n_clock_ports - i - 1) * sizeof *p->clock_ports);
    p->n_clock_ports--;
  } else if (on && i == p->n_clock_ports) {
    char *c = dup(port);
    char **a = c ? realloc(p->clock_ports,
                           (p->n_clock_ports + 1) * sizeof *p->clock_ports)
                 : NULL;
    if (!a) {
      free(c);
      return 0;
    }
    p->clock_ports = a;
    p->clock_ports[p->n_clock_ports++] = c;
  }
  return 1;
}

static int put_at(void *arr, size_t *n, size_t at, void *x);
static void parents_moved(DAW_PROJECT *p, size_t at, int by);

size_t daw_project_first_return(const DAW_PROJECT *p) {
  size_t i = 0;
  while (i < p->n_tracks && p->tracks[i]->kind != DAW_TRACK_RETURN) {
    i++;
  }
  return i;
}

int daw_project_returns(const DAW_PROJECT *p) {
  return (int)(p->n_tracks - daw_project_first_return(p));
}

int daw_return_order(const DAW_PROJECT *p, int i) {
  if (i < 0 || i >= (int)p->n_tracks ||
      p->tracks[i]->kind != DAW_TRACK_RETURN) {
    return -1;
  }
  return i - (int)daw_project_first_return(p);
}

int daw_return_track(const DAW_PROJECT *p, int k) {
  const size_t i = daw_project_first_return(p) + (size_t)k;
  return k >= 0 && i < p->n_tracks ? (int)i : -1;
}

int daw_track_up(const DAW_PROJECT *p, int i) {
  const DAW_TRACK *t = p->tracks[i];
  if (t->kind != DAW_TRACK_RETURN || !t->into) {
    return t->parent;
  }
  for (size_t g = 0; g < p->n_tracks; g++) {
    if (p->tracks[g]->id == t->into) {
      return p->tracks[g]->kind == DAW_TRACK_GROUP ? (int)g : -1;
    }
  }
  return -1;
}

int daw_send_reaches(const DAW_PROJECT *p, int i, int k) {
  const int r = daw_return_track(p, k);
  if (r < 0 || k <= daw_return_order(p, i)) {
    return 0;
  }
  const int g = daw_track_up(p, r);
  if (g < 0) {
    return 1;
  }
  /* a return from where its output lands (a group, or itself) */
  int t = p->tracks[i]->kind == DAW_TRACK_RETURN ? daw_track_up(p, i) : i;
  if (t == g && p->tracks[i]->kind != DAW_TRACK_RETURN) {
    return 0; /* the group into its own return: a loop */
  }
  for (; t >= 0; t = p->tracks[t]->parent) {
    if (t == g) {
      return 1;
    }
  }
  return 0;
}

DAW_TRACK *daw_track_add(DAW_PROJECT *p, const char *name, DAW_TRACK_KIND kind,
                         int parent) {
  const int ret = kind == DAW_TRACK_RETURN;
  const size_t at = ret ? p->n_tracks : daw_project_first_return(p);
  if (parent >= (int)at ||
      (parent >= 0 && p->tracks[parent]->kind != DAW_TRACK_GROUP) ||
      (ret && (parent >= 0 || daw_project_returns(p) >= DAW_SENDS))) {
    return NULL;
  }
  DAW_TRACK *t = calloc(1, sizeof(*t));
  if (!t) {
    return NULL;
  }
  t->id = atomic_fetch_add(&next_id, 1);
  t->name = dup(name);
  t->kind = kind;
  t->parent = parent < 0 ? -1 : parent;
  t->input.channels = 2;
  t->slot[0] = t->slot[1] = -1;
  const int named = chain_init(&t->chain, name) && t->name;
  if (named) {
    parents_moved(p, at, 1);
  }
  if (!named || !put_at(&p->tracks, &p->n_tracks, at, t)) {
    if (named) {
      parents_moved(p, at + 1, -1);
    }
    chain_fini(&t->chain);
    free(t->name);
    free(t);
    return NULL;
  }
  return t;
}

int daw_track_index(const DAW_PROJECT *p, const DAW_TRACK *t) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    if (p->tracks[i] == t) {
      return (int)i;
    }
  }
  return -1;
}

DAW_DEVICE *daw_chain_add(DAW_CHAIN *c, const char *id) {
  const DAW_DEVICE_TYPE *type = daw_device_type(id);
  if (!type) {
    return NULL;
  }
  size_t cap = c->n_devices;
  DAW_DEVICE *d = calloc(1, sizeof(*d));
  float *params = calloc(type->n_params ? type->n_params : 1, sizeof(float));
  if (!d || !params ||
      !grow(&c->devices, &cap, c->n_devices, sizeof(*c->devices))) {
    free(d);
    free(params);
    return NULL;
  }
  d->id = atomic_fetch_add(&next_id, 1);
  d->type = type;
  d->params = params;
  for (uint32_t i = 0; i < type->n_params; i++) {
    params[i] = type->params[i].def;
  }
  daw_device_fold_default(d);
  c->devices[c->n_devices++] = d;
  return d;
}

void daw_device_fold_default(DAW_DEVICE *d) {
  d->folded_groups = d->type->folded ? d->type->folded(d->params) : 0;
}

DAW_DEVICE *daw_chain_insert(DAW_CHAIN *c, size_t at, const char *id) {
  DAW_DEVICE *d = daw_chain_add(c, id);
  if (!d) {
    return NULL;
  }
  const size_t last = c->n_devices - 1;
  at = at > last ? last : at;
  memmove(&c->devices[at + 1], &c->devices[at],
          (last - at) * sizeof(*c->devices));
  c->devices[at] = d;
  return d;
}

void daw_chain_remove(DAW_CHAIN *c, size_t at) {
  if (at >= c->n_devices) {
    return;
  }
  device_free(c->devices[at]);
  memmove(&c->devices[at], &c->devices[at + 1],
          (c->n_devices - at - 1) * sizeof(*c->devices));
  c->n_devices--;
}

DAW_DEVICE *daw_chain_detach(DAW_CHAIN *c, size_t at) {
  if (at >= c->n_devices) {
    return NULL;
  }
  DAW_DEVICE *d = c->devices[at];
  memmove(&c->devices[at], &c->devices[at + 1],
          (c->n_devices - at - 1) * sizeof(*c->devices));
  c->n_devices--;
  return d;
}

/* x into the pointer array *arr (n of them, no room to spare) at at */
static int put_at(void *arr, size_t *n, size_t at, void *x) {
  size_t cap = *n;
  if (at > *n || !grow(arr, &cap, *n, sizeof(void *))) {
    return 0;
  }
  void **a = *(void ***)arr;
  memmove(&a[at + 1], &a[at], (*n - at) * sizeof(void *));
  a[at] = x;
  (*n)++;
  return 1;
}

static void *take_at(void *arr, size_t *n, size_t at) {
  void **a = *(void ***)arr;
  if (at >= *n) {
    return NULL;
  }
  void *x = a[at];
  memmove(&a[at], &a[at + 1], (*n - at - 1) * sizeof(void *));
  (*n)--;
  return x;
}

int daw_chain_attach(DAW_CHAIN *c, size_t at, DAW_DEVICE *d) {
  return put_at(&c->devices, &c->n_devices, at, d);
}

DAW_CHAIN *daw_rack_detach_chain(DAW_DEVICE *rack, size_t at) {
  return take_at(&rack->chains, &rack->n_chains, at);
}

int daw_rack_attach_chain(DAW_DEVICE *rack, size_t at, DAW_CHAIN *c) {
  return put_at(&rack->chains, &rack->n_chains, at, c);
}

DAW_CHAIN *daw_rack_add_return(DAW_DEVICE *rack, const char *name) {
  DAW_CHAIN *c = malloc(sizeof(*c));
  if (!c || rack->n_returns >= DAW_SENDS) {
    free(c);
    return NULL;
  }
  if (!chain_init(c, name)) {
    chain_fini(c);
    free(c);
    return NULL;
  }
  if (!put_at(&rack->returns, &rack->n_returns, rack->n_returns, c)) {
    chain_fini(c);
    free(c);
    return NULL;
  }
  return c;
}

DAW_CHAIN *daw_rack_detach_return(DAW_DEVICE *rack, size_t at) {
  return take_at(&rack->returns, &rack->n_returns, at);
}

int daw_rack_attach_return(DAW_DEVICE *rack, size_t at, DAW_CHAIN *c) {
  return rack->n_returns < DAW_SENDS &&
         put_at(&rack->returns, &rack->n_returns, at, c);
}

/* the group tracks' parents after a track at `at` came (+1) or went (-1) */
static void parents_moved(DAW_PROJECT *p, size_t at, int by) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    if (p->tracks[i]->parent >= (int)at) {
      p->tracks[i]->parent += by;
    }
  }
}

DAW_TRACK *daw_track_detach(DAW_PROJECT *p, size_t at) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    if (p->tracks[i]->parent == (int)at) {
      return NULL; /* a group with tracks in it */
    }
  }
  DAW_TRACK *t = take_at(&p->tracks, &p->n_tracks, at);
  if (t) {
    parents_moved(p, at + 1, -1);
  }
  return t;
}

int daw_track_attach(DAW_PROJECT *p, size_t at, DAW_TRACK *t) {
  const size_t first = daw_project_first_return(p);
  if (at > p->n_tracks || t->parent >= (int)at) {
    return 0; /* a group comes before its tracks */
  }
  if (t->kind == DAW_TRACK_RETURN ? at < first || t->parent >= 0 : at > first) {
    return 0; /* the returns after every other track */
  }
  parents_moved(p, at, 1);
  if (!put_at(&p->tracks, &p->n_tracks, at, t)) {
    parents_moved(p, at + 1, -1);
    return 0;
  }
  return 1;
}

DAW_TRACK *daw_take_add(DAW_TRACK *t, const char *name) {
  DAW_TRACK *l = calloc(1, sizeof(*l));
  if (!l || !put_at(&t->takes, &t->n_takes, t->n_takes, l)) {
    free(l);
    return NULL;
  }
  l->id = atomic_fetch_add(&next_id, 1);
  l->name = dup(name);
  l->kind = t->kind;
  l->parent = -1;
  l->input.channels = 2;
  l->slot[0] = l->slot[1] = -1;
  if (!chain_init(&l->chain, name) || !l->name) {
    take_at(&t->takes, &t->n_takes, t->n_takes - 1);
    chain_fini(&l->chain);
    free(l->name);
    free(l);
    return NULL;
  }
  return l;
}

DAW_TRACK *daw_take_detach(DAW_TRACK *t, size_t at) {
  return take_at(&t->takes, &t->n_takes, at);
}

int daw_take_attach(DAW_TRACK *t, size_t at, DAW_TRACK *lane) {
  return put_at(&t->takes, &t->n_takes, at, lane);
}

DAW_CLIP *daw_clip_detach(DAW_TRACK *t, size_t at) {
  return take_at(&t->clips, &t->n_clips, at);
}

int daw_clip_attach(DAW_TRACK *t, size_t at, DAW_CLIP *c) {
  return put_at(&t->clips, &t->n_clips, at, c);
}

DAW_DEVICE *daw_chain_group(DAW_CHAIN *c, size_t at) {
  if (at >= c->n_devices) {
    return NULL;
  }
  DAW_DEVICE *d = c->devices[at];
  const DAW_ROLE role = d->type->role;
  const int inst =
      role == DAW_ROLE_INSTRUMENT ||
      (role == DAW_ROLE_RACK && strcmp(d->type->id, DAW_EFFECT_RACK));
  /* the rack made at the chain's end, then moved into d's place */
  DAW_DEVICE *rack = daw_chain_add(c, daw_type_midi(d->type) ? DAW_MIDI_RACK
                                      : inst ? DAW_INSTRUMENT_RACK
                                             : DAW_EFFECT_RACK);
  if (!rack) {
    return NULL;
  }
  c->n_devices--;
  DAW_CHAIN *in = daw_rack_add_chain(rack, d->type->name);
  size_t cap = 0;
  if (!in || !grow(&in->devices, &cap, 0, sizeof(*in->devices))) {
    device_free(rack);
    return NULL;
  }
  in->devices[in->n_devices++] = d;
  c->devices[at] = rack;
  return rack;
}

static DAW_DEVICE *by_id_in(DAW_CHAIN *c, uint32_t id) {
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *d = c->devices[i];
    if (d->id == id) {
      return d;
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      DAW_DEVICE *in = by_id_in(daw_rack_inner(d, k), id);
      if (in) {
        return in;
      }
    }
  }
  return NULL;
}

DAW_DEVICE *daw_project_device(DAW_PROJECT *p, uint32_t id) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    DAW_DEVICE *d = by_id_in(&p->tracks[i]->chain, id);
    if (d) {
      return d;
    }
  }
  return by_id_in(&p->master, id);
}

static DAW_DEVICE *mixer_in(DAW_CHAIN *c, const DAW_MIXER *m, size_t *index) {
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *d = c->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      DAW_CHAIN *in = daw_rack_inner(d, k);
      if (&in->mixer == m) {
        *index = k;
        return d;
      }
      DAW_DEVICE *r = mixer_in(in, m, index);
      if (r) {
        return r;
      }
    }
  }
  return NULL;
}

DAW_DEVICE *daw_project_chain_rack(DAW_PROJECT *p, const DAW_MIXER *m,
                                   size_t *index) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    DAW_DEVICE *d = mixer_in(&p->tracks[i]->chain, m, index);
    if (d) {
      return d;
    }
  }
  return mixer_in(&p->master, m, index);
}

int daw_rack_holds(const DAW_DEVICE *rack, uint32_t id) {
  for (size_t k = 0; k < daw_rack_inner_n(rack); k++) {
    if (by_id_in(daw_rack_inner(rack, k), id)) {
      return 1;
    }
  }
  return 0;
}

size_t daw_rack_parts(const DAW_DEVICE *rack) {
  const size_t n = rack->n_chains;
  if (strcmp(rack->type->id, DAW_EFFECT_RACK) != 0) {
    return n; /* nothing coming in to split */
  }
  switch (rack->split) {
  case DAW_RACK_BANDS:
  case DAW_RACK_BANDS_12:
  case DAW_RACK_BANDS_LINEAR:
    return n < DAW_RACK_BANDS_MAX ? n : DAW_RACK_BANDS_MAX;
  case DAW_RACK_MID_SIDE:
  case DAW_RACK_LEFT_RIGHT:
    return n < 2 ? n : 2;
  default:
    return n;
  }
}

/* what a rack's mapping or (route) modulator's route onto (id, param)
 * reaches: a device inside it, or the rack itself for one of its own
 * parameters; NULL gone. by_id: param is a placeholder's plugin's id,
 * kept while the placeholder is there */
static const DAW_DEVICE *rack_target(DAW_DEVICE *rack, uint32_t id,
                                     uint32_t param, int route, int by_id) {
  const int own =
      !by_id && (route ? daw_rack_own_mod(param) : daw_rack_own(param));
  DAW_DEVICE *t = id == rack->id && own ? rack : NULL;
  for (size_t k = 0; k < daw_rack_inner_n(rack) && !t; k++) {
    t = by_id_in(daw_rack_inner(rack, k), id);
  }
  return t && (by_id ? daw_device_missing(t) : param < t->type->n_params)
             ? t
             : NULL;
}

/* a rack's mappings and routes onto devices no longer inside it dropped,
 * in every rack of chain c */
static void prune_chain(DAW_CHAIN *c) {
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *d = c->devices[i];
    size_t n = 0;
    for (size_t m = 0; m < d->n_maps; m++) {
      const DAW_MACRO_MAP *mp = &d->maps[m];
      const DAW_DEVICE *t = rack_target(d, mp->device, mp->param, 0, mp->by_id);
      if (t) {
        d->maps[n++] = *mp;
      }
    }
    d->n_maps = n;
    n = 0;
    for (size_t m = 0; m < d->n_routes; m++) {
      const DAW_MOD_ROUTE *r = &d->routes[m];
      if (r->mod < DAW_RACK_MODS &&
          rack_target(d, r->device, r->param, 1, r->by_id)) {
        d->routes[n++] = *r;
      }
    }
    d->n_routes = n;
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      prune_chain(daw_rack_inner(d, k));
    }
  }
}

void daw_project_prune(DAW_PROJECT *p) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    prune_chain(&p->tracks[i]->chain);
  }
  prune_chain(&p->master);
  size_t n = 0;
  for (size_t i = 0; i < p->n_learn; i++) {
    const DAW_DEVICE *t = daw_project_device(p, p->learn[i].device);
    if (t && (p->learn[i].by_id ? daw_device_missing(t)
                                : p->learn[i].param < t->type->n_params)) {
      p->learn[n++] = p->learn[i];
    }
  }
  p->n_learn = n;
}

static DAW_CHAIN *find_in(DAW_CHAIN *c, const DAW_DEVICE *d, size_t *at) {
  for (size_t i = 0; i < c->n_devices; i++) {
    if (c->devices[i] == d) {
      *at = i;
      return c;
    }
    for (size_t k = 0; k < daw_rack_inner_n(c->devices[i]); k++) {
      DAW_CHAIN *in = find_in(daw_rack_inner(c->devices[i], k), d, at);
      if (in) {
        return in;
      }
    }
  }
  return NULL;
}

DAW_CHAIN *daw_project_find(DAW_PROJECT *p, const DAW_DEVICE *d, size_t *at,
                            int *track) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    DAW_CHAIN *c = find_in(&p->tracks[i]->chain, d, at);
    if (c) {
      *track = (int)i;
      return c;
    }
  }
  *track = -1;
  return find_in(&p->master, d, at);
}

DAW_CHAIN *daw_rack_add_chain(DAW_DEVICE *d, const char *name) {
  if (d->type->role != DAW_ROLE_RACK) {
    return NULL;
  }
  size_t cap = d->n_chains;
  DAW_CHAIN *c = malloc(sizeof(*c));
  if (!c || !grow(&d->chains, &cap, d->n_chains, sizeof(*d->chains))) {
    free(c);
    return NULL;
  }
  if (!chain_init(c, name)) {
    chain_fini(c);
    free(c);
    return NULL;
  }
  d->chains[d->n_chains++] = c;
  return c;
}

DAW_CHAIN *daw_rack_add_pad(DAW_DEVICE *d, const char *name, uint8_t note) {
  DAW_CHAIN *c = daw_rack_add_chain(d, name);
  if (c) {
    c->key_lo = c->key_hi = note & 127;
    c->play_note = 60;
  }
  return c;
}

int daw_device_route(DAW_DEVICE *d, uint32_t bus, const DAW_TRACK *from,
                     DAW_TAP tap) {
  uint32_t n;
  const DAW_BUS_INFO *in = daw_device_inputs(d->type, &n);
  /* a placeholder keeps what its plugin was fed, for when it's played
   * (the plan reads only the buses a type has) */
  if (daw_device_missing(d) ? bus == 0 || bus >= DAW_MAX_BUSES
                            : bus >= n || in[bus].type != DAW_BUS_AUX) {
    return 0;
  }
  d->input[bus] = (DAW_ROUTE){from ? from->id : 0, tap};
  return 1;
}

int daw_device_set(DAW_DEVICE *d, const char *param, float v) {
  for (uint32_t i = 0; i < d->type->n_params; i++) {
    if (strcmp(d->type->params[i].name, param) == 0) {
      d->params[i] = daw_param_clamp(&d->type->params[i], v);
      return 1;
    }
  }
  return 0;
}

DAW_CLIP *daw_clip_add(DAW_TRACK *t, int64_t start, int64_t length) {
  size_t cap = t->n_clips;
  DAW_CLIP *c = calloc(1, sizeof(*c));
  if (!c || !grow(&t->clips, &cap, t->n_clips, sizeof(*t->clips))) {
    free(c);
    return NULL;
  }
  c->start = start;
  c->length = length;
  t->clips[t->n_clips++] = c;
  return c;
}

int daw_clip_marker_add(DAW_CLIP *c, int64_t tick, int64_t frame) {
  size_t at = 0;
  while (at < c->n_markers && c->markers[at].tick < tick) {
    at++;
  }
  if (c->n_markers >= DAW_CLIP_MARKERS_MAX ||
      (at < c->n_markers &&
       (c->markers[at].tick == tick || c->markers[at].frame <= frame)) ||
      (at > 0 && c->markers[at - 1].frame >= frame) ||
      !grow(&c->markers, &c->cap_markers, c->n_markers, sizeof(*c->markers))) {
    return -1;
  }
  memmove(c->markers + at + 1, c->markers + at,
          (c->n_markers - at) * sizeof(*c->markers));
  c->markers[at] = (DAW_WARP_MARKER){tick, frame};
  c->n_markers++;
  return (int)at;
}

void daw_clip_marker_remove(DAW_CLIP *c, size_t i) {
  if (i < c->n_markers) {
    memmove(c->markers + i, c->markers + i + 1,
            (c->n_markers - i - 1) * sizeof(*c->markers));
    c->n_markers--;
  }
}

DAW_CLIP *daw_clip_add_audio(DAW_TRACK *t, int64_t start, int64_t length,
                             const DAW_SAMPLE *s, int64_t offset,
                             uint32_t rate) {
  DAW_CLIP *c = daw_clip_add(t, start, length);
  if (c) {
    c->sample = s;
    c->offset = offset;
    c->fade_in = c->fade_out = (int64_t)rate * DAW_CLIP_FADE_MS / 1000;
  }
  return c;
}

void daw_peaks_free(DAW_PEAKS *pk) {
  if (!pk) {
    return;
  }
  for (int k = 0; k < DAW_PEAK_LEVELS; k++) {
    free(pk->v[k]);
    free(pk->e[k]);
  }
  free(pk);
}

int daw_clip_note(DAW_CLIP *c, int64_t start, int64_t length, uint8_t pitch,
                  float velocity) {
  if (length <= 0 ||
      !grow(&c->notes, &c->cap_notes, c->n_notes, sizeof(*c->notes))) {
    return 0;
  }
  c->notes[c->n_notes++] = (DAW_NOTE){start, length, pitch, velocity, 0};
  return 1;
}

static const struct {
  uint8_t kind;
  const char *id;
} CTL_KINDS[] = {{DAW_EV_CC, "cc"},          {DAW_EV_CC14, "cc14"},
                 {DAW_EV_RPN, "rpn"},        {DAW_EV_NRPN, "nrpn"},
                 {DAW_EV_BEND, "bend"},      {DAW_EV_PRESSURE, "pressure"},
                 {DAW_EV_PROGRAM, "program"}};

const char *daw_clip_ctl_kind_id(uint8_t kind) {
  for (size_t i = 0; i < sizeof CTL_KINDS / sizeof *CTL_KINDS; i++) {
    if (CTL_KINDS[i].kind == kind) {
      return CTL_KINDS[i].id;
    }
  }
  return NULL;
}

int daw_clip_ctl_kind_of(const char *id) {
  for (size_t i = 0; id && i < sizeof CTL_KINDS / sizeof *CTL_KINDS; i++) {
    if (!strcmp(CTL_KINDS[i].id, id)) {
      return CTL_KINDS[i].kind;
    }
  }
  return -1;
}

int daw_clip_ctl_lane_ok(uint8_t kind, uint16_t number) {
  switch (kind) {
  case DAW_EV_CC:
    return number < 128;
  case DAW_EV_CC14:
    return number < 32;
  case DAW_EV_RPN:
  case DAW_EV_NRPN:
    return number < 16384;
  case DAW_EV_BEND:
  case DAW_EV_PRESSURE:
  case DAW_EV_PROGRAM:
    return number == 0;
  default:
    return 0;
  }
}

/* a point's lane against (kind, number): < 0 before it, 0 it, > 0 after */
static int lane_cmp(const DAW_CLIP_CTL *a, uint8_t kind, uint16_t number) {
  return a->kind != kind ? (int)a->kind - (int)kind
                         : (int)a->number - (int)number;
}

size_t daw_clip_ctl_lane(const DAW_CLIP *c, uint8_t kind, uint16_t number,
                         size_t *first) {
  size_t lo = 0, hi = c->n_ctls;
  while (lo < hi) {
    const size_t mid = (lo + hi) / 2;
    if (lane_cmp(&c->ctls[mid], kind, number) < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  *first = lo;
  size_t n = 0;
  while (lo + n < c->n_ctls && !lane_cmp(&c->ctls[lo + n], kind, number)) {
    n++;
  }
  return n;
}

int daw_clip_ctl_add(DAW_CLIP *c, uint8_t kind, uint16_t number, int64_t tick,
                     float value) {
  if (!daw_clip_ctl_lane_ok(kind, number)) {
    return -1;
  }
  value = value > 0.0f ? (value < 1.0f ? value : 1.0f) : 0.0f;
  size_t first;
  const size_t n = daw_clip_ctl_lane(c, kind, number, &first);
  if (n && !c->ctls) {
    return -1; /* never: a lane's points are in the array */
  }
  size_t j = 0; /* the lane's points at or before tick */
  while (j < n && c->ctls[first + j].tick <= tick) {
    j++;
  }
  if (j >= 2 && c->ctls[first + j - 1].tick == tick &&
      c->ctls[first + j - 2].tick == tick) {
    c->ctls[first + j - 1].value = value; /* a jump's second, replaced */
    return (int)(first + j - 1);
  }
  const size_t at = first + j;
  if (!grow(&c->ctls, &c->cap_ctls, c->n_ctls, sizeof(*c->ctls))) {
    return -1;
  }
  memmove(c->ctls + at + 1, c->ctls + at, (c->n_ctls - at) * sizeof(*c->ctls));
  c->ctls[at] = (DAW_CLIP_CTL){kind, number, 0, value, 0.0f, tick};
  c->n_ctls++;
  return (int)at;
}

void daw_clip_ctl_remove(DAW_CLIP *c, size_t i) {
  if (i < c->n_ctls) {
    memmove(c->ctls + i, c->ctls + i + 1,
            (c->n_ctls - i - 1) * sizeof(*c->ctls));
    c->n_ctls--;
  }
}

double daw_clip_ctl_at(const DAW_CLIP_CTL *p, size_t n, int64_t tick) {
  if (!n) {
    return -1.0;
  }
  if (tick < p[0].tick) {
    return p[0].value;
  }
  size_t lo = 0, hi = n; /* the last at or before tick */
  while (hi - lo > 1) {
    const size_t mid = (lo + hi) / 2;
    if (p[mid].tick <= tick) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  if (lo + 1 >= n || p[lo].kind == DAW_EV_PROGRAM) {
    return p[lo].value;
  }
  const double len = (double)(p[lo + 1].tick - p[lo].tick);
  const double s =
      daw_env_seg((double)(tick - p[lo].tick) / len, p[lo].curve, p[lo].shape);
  return p[lo].value + (p[lo + 1].value - p[lo].value) * s;
}

/* a lane's value approaching tick from before it (a jump at tick: its
 * first side) */
static double ctl_left(const DAW_CLIP_CTL *p, size_t n, int64_t tick) {
  size_t a = 0;
  while (a < n && p[a].tick < tick) {
    a++;
  }
  if (a == 0) {
    return p[0].value;
  }
  const DAW_CLIP_CTL *x = &p[a - 1];
  if (a >= n || x->kind == DAW_EV_PROGRAM) {
    return x->value;
  }
  const DAW_CLIP_CTL *y = &p[a];
  const double s =
      daw_env_seg((double)(tick - x->tick) / (double)(y->tick - x->tick),
                  x->curve, x->shape);
  return x->value + (y->value - x->value) * s;
}

/* the point a cut at tick makes: the value there, the shape and curve of
 * the segment it's in */
static DAW_CLIP_CTL ctl_cut(const DAW_CLIP_CTL *p, size_t n, int64_t tick,
                            double value) {
  DAW_CLIP_CTL c = p[0];
  for (size_t i = 0; i < n && p[i].tick <= tick; i++) {
    c = p[i];
  }
  c.tick = tick;
  c.value = (float)value;
  return c;
}

static int ctl_put(DAW_CLIP *to, const DAW_CLIP_CTL *k) {
  const int at = daw_clip_ctl_add(to, k->kind, k->number, k->tick, k->value);
  if (at < 0) {
    return 0;
  }
  to->ctls[at].shape = k->shape;
  to->ctls[at].curve = k->curve;
  return 1;
}

int daw_clip_ctl_copy(DAW_CLIP *to, const DAW_CLIP *from, int64_t lo,
                      int64_t hi, int64_t shift) {
  for (size_t i = 0; i < from->n_ctls;) {
    const DAW_CLIP_CTL *p = from->ctls + i;
    size_t n = 1;
    while (i + n < from->n_ctls && p[n].kind == p[0].kind &&
           p[n].number == p[0].number) {
      n++;
    }
    i += n;
    const int before = p[0].tick < lo, after = p[n - 1].tick >= hi;
    DAW_CLIP_CTL k;
    if (lo != INT64_MIN && before) {
      k = ctl_cut(p, n, lo, daw_clip_ctl_at(p, n, lo));
      k.tick -= shift;
      if (!ctl_put(to, &k)) {
        return 0;
      }
    }
    for (size_t j = 0; j < n; j++) {
      if (p[j].tick >= lo && p[j].tick < hi) {
        k = p[j];
        k.tick -= shift;
        if (!ctl_put(to, &k)) {
          return 0;
        }
      }
    }
    if (hi != INT64_MAX && after && (before || p[0].tick < hi)) {
      k = ctl_cut(p, n, hi, ctl_left(p, n, hi));
      k.tick -= shift;
      k.shape = DAW_AUTO_CURVE;
      k.curve = 0.0f;
      if (!ctl_put(to, &k)) {
        return 0;
      }
    }
  }
  return 1;
}

int daw_clip_ctl_keep_before(DAW_CLIP *c, int64_t tick) {
  DAW_CLIP keep = {0};
  if (!daw_clip_ctl_copy(&keep, c, INT64_MIN, tick, 0)) {
    free(keep.ctls);
    return 0;
  }
  free(c->ctls);
  c->ctls = keep.ctls;
  c->n_ctls = keep.n_ctls;
  c->cap_ctls = keep.cap_ctls;
  return 1;
}

uint32_t daw_clip_ctl_steps(uint8_t kind) {
  return kind == DAW_EV_CC14 || kind == DAW_EV_RPN || kind == DAW_EV_NRPN ||
                 kind == DAW_EV_BEND
             ? 16383
             : 127;
}

uint32_t daw_clip_ctl_event(uint8_t kind, uint16_t number, double v,
                            DAW_CTL_EVENT *ev) {
  const uint32_t steps = daw_clip_ctl_steps(kind);
  v = v > 0.0 ? (v < 1.0 ? v : 1.0) : 0.0;
  const uint32_t q = (uint32_t)floor(v * steps + 0.5);
  *ev = (DAW_CTL_EVENT){.kind = kind, .number = number};
  if (kind == DAW_EV_PROGRAM) {
    ev->number = (uint16_t)q;
    ev->id = DAW_EV_NO_BANK;
  } else if (kind == DAW_EV_BEND) { /* 8192 at rest, either way to its end */
    ev->value = q >= 8192 ? (float)(q - 8192) / 8191.0f
                          : (float)((double)q - 8192.0) / 8192.0f;
  } else {
    ev->value = (float)q / (float)steps;
  }
  return q;
}

DAW_SAMPLE *daw_sample_add(DAW_PROJECT *p, const char *path, float *frames,
                           uint32_t frame_count, uint32_t rate,
                           uint32_t channels) {
  size_t cap = p->n_samples;
  DAW_SAMPLE *s = calloc(1, sizeof(*s));
  if (!s || !grow(&p->samples, &cap, p->n_samples, sizeof(*p->samples))) {
    free(s);
    free(frames);
    return NULL;
  }
  s->path = dup(path);
  s->frames = frames;
  s->frame_count = frame_count;
  s->rate = rate;
  s->channels = channels;
  for (uint64_t i = 0; frames && i < (uint64_t)frame_count * channels; i++) {
    const float x = fabsf(frames[i]);
    s->peak = x > s->peak ? x : s->peak;
  }
  p->samples[p->n_samples++] = s;
  return s;
}

/* p's own whole sample of s's path and kind, NULL none */
static DAW_SAMPLE *same_sample(const DAW_PROJECT *p, const DAW_SAMPLE *s) {
  for (size_t i = 0; i < p->n_samples; i++) {
    DAW_SAMPLE *o = p->samples[i];
    if (o->path && s->path && !o->loading &&
        o->all_channels == s->all_channels && !strcmp(o->path, s->path)) {
      return o;
    }
  }
  return NULL;
}

int daw_keymap_take(DAW_PROJECT *p, DAW_KEYMAP *into, DAW_PROJECT *from,
                    DAW_KEYMAP *k) {
  DAW_SAMPLE **grown = realloc(
      p->samples, (p->n_samples + from->n_samples + 1) * sizeof(*p->samples));
  if (!grown) {
    return 0;
  }
  p->samples = grown;
  size_t left = 0;
  for (size_t i = 0; i < from->n_samples; i++) {
    DAW_SAMPLE *s = from->samples[i];
    int used = 0;
    for (size_t r = 0; r < k->n_regions && !used; r++) {
      used = k->regions[r].sample == s;
    }
    DAW_SAMPLE *own = used ? same_sample(p, s) : NULL;
    if (own) {
      for (size_t r = 0; r < k->n_regions; r++) {
        if (k->regions[r].sample == s) {
          k->regions[r].sample = own;
        }
      }
    }
    if (used && !own) {
      p->samples[p->n_samples++] = s; /* p's now */
    } else {
      from->samples[left++] = s; /* freed with from */
    }
  }
  from->n_samples = left;
  free(into->regions);
  into->regions = k->regions;
  into->n_regions = k->n_regions;
  into->cap_regions = k->cap_regions;
  k->regions = NULL;
  k->n_regions = k->cap_regions = 0;
  into->attack = k->attack;
  into->decay = k->decay;
  into->sustain = k->sustain;
  into->release = k->release;
  into->source = k->source;
  free(into->path);
  into->path = k->path;
  k->path = NULL;
  into->loading = 0;
  return 1;
}

DAW_PLUGIN *daw_plugin_add(DAW_PROJECT *p, const char *format, const char *name,
                           const char *vendor, const char *id) {
  size_t cap = p->n_plugins;
  DAW_PLUGIN *pl = calloc(1, sizeof(*pl));
  if (!pl) {
    return NULL;
  }
  pl->format = dup(format);
  pl->name = dup(name);
  pl->vendor = dup(vendor);
  pl->id = dup(id);
  if (!pl->format || !pl->name || !pl->vendor || !pl->id ||
      !grow(&p->plugins, &cap, p->n_plugins, sizeof(*p->plugins))) {
    free(pl->format);
    free(pl->name);
    free(pl->vendor);
    free(pl->id);
    free(pl);
    return NULL;
  }
  p->plugins[p->n_plugins++] = pl;
  return pl;
}

DAW_BRIDGE_DATA *daw_bridge_data_add(DAW_PROJECT *p, const void *state,
                                     size_t len) {
  size_t cap = p->n_bridges;
  DAW_BRIDGE_DATA *d = calloc(1, sizeof(*d));
  if (!d || !grow(&p->bridges, &cap, p->n_bridges, sizeof(*p->bridges))) {
    free(d);
    return NULL;
  }
  if (state && len) {
    d->state = malloc(len);
    if (!d->state) {
      free(d);
      return NULL;
    }
    memcpy(d->state, state, len);
    d->state_len = len;
  } else {
    d->fresh = 1;
  }
  p->bridges[p->n_bridges++] = d;
  return d;
}

int daw_marker_add(DAW_PROJECT *p, int64_t tick, const char *name) {
  char *n = dup(name);
  if (!n ||
      !grow(&p->markers, &p->cap_markers, p->n_markers, sizeof(*p->markers))) {
    free(n);
    return 0;
  }
  size_t at = p->n_markers;
  while (at > 0 && p->markers[at - 1].tick > tick) {
    at--;
  }
  memmove(&p->markers[at + 1], &p->markers[at],
          (p->n_markers - at) * sizeof(*p->markers));
  p->markers[at] = (DAW_MARKER){tick, n};
  p->n_markers++;
  return 1;
}

DAW_KEYMAP *daw_keymap_add(DAW_PROJECT *p, const char *name) {
  size_t cap = p->n_keymaps;
  DAW_KEYMAP *k = calloc(1, sizeof(*k));
  if (!k || !grow(&p->keymaps, &cap, p->n_keymaps, sizeof(*p->keymaps))) {
    free(k);
    return NULL;
  }
  k->name = dup(name);
  k->attack = k->decay = k->sustain = k->release = -1.0f;
  p->keymaps[p->n_keymaps++] = k;
  return k;
}

int daw_keymap_source(DAW_KEYMAP *k, DAW_KEYMAP_SOURCE source,
                      const char *path) {
  char *d = dup(path);
  if (!d) {
    return 0;
  }
  free(k->path);
  k->path = d;
  k->source = source;
  return 1;
}

DAW_REGION *daw_keymap_region(DAW_KEYMAP *k, const DAW_SAMPLE *s) {
  if (k->n_regions >= DAW_KEYMAP_MAX ||
      !grow(&k->regions, &k->cap_regions, k->n_regions, sizeof(DAW_REGION))) {
    return NULL;
  }
  DAW_REGION *r = &k->regions[k->n_regions++];
  *r = (DAW_REGION){.sample = s,
                    .lokey = 0,
                    .hikey = 127,
                    .lovel = 1,
                    .hivel = 127,
                    .root = 60,
                    .keytrack = 100.0f,
                    .amp_veltrack = 1.0f,
                    .seq_length = 1,
                    .seq_position = 1,
                    .lorand = 0.0f,
                    .hirand = 1.0f};
  return r;
}

int daw_type_missing(const DAW_DEVICE_TYPE *t) {
  return !strcmp(t->id, "daw.missing") ||
         !strcmp(t->id, "daw.missing_instrument");
}

int daw_device_missing(const DAW_DEVICE *d) {
  return d->data && daw_type_missing(d->type);
}

uint32_t daw_track_color(const DAW_PROJECT *p, size_t i) {
  for (size_t n = 0; i < p->n_tracks && n <= p->n_tracks; n++) {
    const DAW_TRACK *t = p->tracks[i];
    if (t->color & DAW_COLOR_SET) {
      return t->color;
    }
    if (t->parent < 0) {
      break;
    }
    i = (size_t)t->parent;
  }
  return 0;
}

uint32_t daw_color_parse(const char *s) {
  uint32_t v = 0;
  s += s && *s == '#';
  for (int i = 0; s && i < 6; i++) {
    const char c = s[i];
    const int d = c >= '0' && c <= '9'   ? c - '0'
                  : c >= 'a' && c <= 'f' ? c - 'a' + 10
                  : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                         : -1;
    if (d < 0) {
      return 0;
    }
    v = v << 4 | (uint32_t)d;
  }
  return s && !s[6] ? v | DAW_COLOR_SET : 0;
}

const char *daw_device_title(const DAW_DEVICE *d, char *buf, size_t cap) {
  if (!daw_device_missing(d)) {
    return d->type->name;
  }
  const DAW_PLUGIN *pl = d->data;
  snprintf(buf, cap, "%s (%s, missing)", pl->name[0] ? pl->name : "a plugin",
           pl->format);
  return buf;
}
