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

static char *dup(const char *text) {
  size_t len = strlen(text ? text : "") + 1;
  char *buf = malloc(len);

  if (buf) {
    memcpy(buf, text ? text : "", len);
  }

  return buf;
}

/* grows *arr (of elem-sized items, *cap of them) to hold one more */
static int grow(void *arr, size_t *cap, size_t count, size_t elem) {
  if (count < *cap) {
    return 1;
  }

  size_t new_cap = *cap ? *cap * 2 : 4;
  void *ptr = realloc(*(void **)arr, new_cap * elem);

  if (!ptr) {
    return 0;
  }

  *(void **)arr = ptr;
  *cap = new_cap;
  return 1;
}

/* 0 when its name couldn't be had (chain_fini still frees it) */
static int chain_init(DAW_CHAIN *chain, const char *name) {
  memset(chain, 0, sizeof(*chain));
  chain->name = dup(name);
  chain->mixer.volume = 1.0f;
  chain->key_lo = 0;
  chain->key_hi = 127;
  chain->vel_lo = 0.0f;
  chain->vel_hi = 1.0f;
  chain->sel_lo = 0.0f;
  chain->sel_hi = 127.0f;
  chain->play_note = -1;

  return chain->name != NULL;
}

static void device_free(DAW_DEVICE *device);

static void chain_fini(DAW_CHAIN *chain) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    device_free(chain->devices[i]);
  }

  free(chain->devices);
  free(chain->name);
}

void daw_device_free(DAW_DEVICE *device) { device_free(device); }

void daw_chain_free(DAW_CHAIN *chain) {
  chain_fini(chain);
  free(chain);
}

static void device_free(DAW_DEVICE *device) {
  for (size_t i = 0; i < device->n_chains; i++) {
    chain_fini(device->chains[i]);
    free(device->chains[i]);
  }

  free(device->chains);
  for (size_t i = 0; i < device->n_returns; i++) {
    chain_fini(device->returns[i]);
    free(device->returns[i]);
  }

  free(device->returns);
  free(device->maps);
  free(device->routes);
  free(device->shown);
  free(device->params);
  free(device->port);
  free(device->audio_in.source);
  free(device);
}

int daw_device_set_port(DAW_DEVICE *device, const char *port) {
  char *copy = port && port[0] ? dup(port) : NULL;
  if (port && port[0] && !copy) {
    return 0;
  }

  free(device->port);
  device->port = copy;
  return 1;
}

int daw_device_set_audio(DAW_DEVICE *device, const char *source,
                         uint32_t channel, uint32_t channels) {
  char *copy = source && source[0] ? dup(source) : NULL;
  if (source && source[0] && !copy) {
    return 0;
  }

  free(device->audio_in.source);
  device->audio_in = (DAW_INPUT){copy, copy && channel < 64 ? channel : 0,
                                 channels == 1 ? 1 : 2};
  return 1;
}

int daw_device_shown(const DAW_DEVICE *device, uint32_t i) {
  for (size_t k = 0; k < device->n_shown; k++) {
    if (device->shown[k] == i) {
      return (int)k;
    }
  }

  return -1;
}

int daw_device_show(DAW_DEVICE *device, uint32_t i, int on) {
  const int at = daw_device_shown(device, i);
  device->configured = 1;

  if (on && at < 0) {
    uint32_t *state =
        realloc(device->shown, (device->n_shown + 1) * sizeof(*state));
    if (!state) {
      return 0;
    }

    device->shown = state;
    device->shown[device->n_shown++] = i;
  }

  else if (!on && at >= 0) {
    memmove(&device->shown[at], &device->shown[at + 1],
            (device->n_shown - (size_t)at - 1) * sizeof(*device->shown));
    device->n_shown--;
  }

  return 1;
}

DAW_PROJECT *daw_project_new(uint32_t rate) {
  DAW_PROJECT *project = calloc(1, sizeof(*project));
  if (!project) {
    return NULL;
  }

  project->rate = rate;
  if (!daw_tempo_map_init(&project->tempo, daw_tempo_bpm(120000, rate))) {
    free(project);
    return NULL;
  }

  if (!chain_init(&project->master, "Master")) {
    daw_tempo_map_fini(&project->tempo);
    free(project);
    return NULL;
  }

  project->grid_arrange = project->grid_roll = (DAW_GRIDSET){0, 2, 0, 1};
  return project;
}

void daw_track_free(DAW_TRACK *track) {
  chain_fini(&track->chain);
  for (size_t c = 0; c < track->n_clips; c++) {
    daw_clip_free(track->clips[c]);
  }

  free(track->clips);
  for (size_t k = 0; k < track->n_takes; k++) {
    daw_track_free(track->takes[k]);
  }

  free(track->takes);
  for (size_t k = 0; k < track->n_envs; k++) {
    free(track->envs[k]->points);
    free(track->envs[k]);
  }

  free(track->envs);
  free(track->name);
  free(track->input.source);
  free(track->midi_in);
  free(track);
}

void daw_clip_free(DAW_CLIP *clip) {
  if (!clip) {
    return;
  }

  free(clip->notes);
  free(clip->ctls);
  free(clip->ex);
  free(clip->sysex);
  free(clip->sx_data);
  free(clip->markers);
  free(clip);
}

void daw_project_free(DAW_PROJECT *project) {
  if (!project) {
    return;
  }

  for (size_t i = 0; i < project->n_tracks; i++) {
    daw_track_free(project->tracks[i]);
  }

  free(project->tracks);
  chain_fini(&project->master);
  daw_tempo_map_fini(&project->tempo);

  for (size_t i = 0; i < project->n_samples; i++) {
    daw_peaks_free(project->samples[i]->peaks);
    free(project->samples[i]->frames);
    free(project->samples[i]->path);
    free(project->samples[i]);
  }

  free(project->samples);
  daw_tonal_clear(project);

  for (size_t i = 0; i < project->n_keymaps; i++) {
    free(project->keymaps[i]->regions);
    free(project->keymaps[i]->path);
    free(project->keymaps[i]->name);
    free(project->keymaps[i]);
  }

  free(project->keymaps);
  free(project->learn);

  for (size_t i = 0; i < project->n_plugins; i++) {
    DAW_PLUGIN *plugin = project->plugins[i];
    free(plugin->format);
    free(plugin->name);
    free(plugin->vendor);
    free(plugin->id);
    free(plugin->state);
    free(plugin->shown);
    free(plugin);
  }

  free(project->plugins);
  for (size_t i = 0; i < project->n_bridges; i++) {
    free(project->bridges[i]->state);
    free(project->bridges[i]);
  }

  free(project->bridges);
  for (size_t i = 0; i < project->n_markers; i++) {
    free(project->markers[i].name);
  }

  free(project->markers);
  for (size_t i = 0; i < project->n_clock_ports; i++) {
    free(project->clock_ports[i]);
  }

  free(project->clock_ports);
  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    free(project->info[i]);
  }

  free(project);
}

const char *daw_info_key(DAW_INFO field) {
  static const char *const KEYS[DAW_INFO_FIELDS] = {
      "title", "artist",  "album",     "genre", "year",
      "track", "comment", "copyright", "url"};
  return (unsigned)field < DAW_INFO_FIELDS ? KEYS[field] : NULL;
}

int daw_project_set_info(DAW_PROJECT *project, DAW_INFO field,
                         const char *text) {
  if ((unsigned)field >= DAW_INFO_FIELDS) {
    return 1;
  }

  while (text &&
         (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r')) {
    text++;
  }

  size_t len = text ? strlen(text) : 0;
  while (len && (text[len - 1] == ' ' || text[len - 1] == '\t' ||
                 text[len - 1] == '\n' || text[len - 1] == '\r')) {
    len--;
  }

  char *cur = NULL;
  if (len) {
    cur = malloc(len + 1);
    if (!cur) {
      return 0;
    }

    memcpy(cur, text, len);
    cur[len] = '\0';
  }

  free(project->info[field]);
  project->info[field] = cur;
  return 1;
}

static size_t clock_find(const DAW_PROJECT *project, const char *port) {
  size_t i = 0;
  while (i < project->n_clock_ports && strcmp(project->clock_ports[i], port)) {
    i++;
  }

  return i;
}

int daw_project_clock(const DAW_PROJECT *project, const char *port) {
  return port && clock_find(project, port) < project->n_clock_ports;
}

int daw_project_set_clock(DAW_PROJECT *project, const char *port, int on) {
  if (!port || !port[0]) {
    return 1;
  }

  const size_t i = clock_find(project, port);
  if (!on && i < project->n_clock_ports) {
    free(project->clock_ports[i]);
    memmove(project->clock_ports + i, project->clock_ports + i + 1,
            (project->n_clock_ports - i - 1) * sizeof *project->clock_ports);
    project->n_clock_ports--;
  }

  else if (on && i == project->n_clock_ports) {
    char *copy = dup(port);
    char **args =
        copy ? realloc(project->clock_ports, (project->n_clock_ports + 1) *
                                                 sizeof *project->clock_ports)
             : NULL;

    if (!args) {
      free(copy);
      return 0;
    }

    project->clock_ports = args;
    project->clock_ports[project->n_clock_ports++] = copy;
  }

  return 1;
}

static int put_at(void *arr, size_t *count, size_t at, void *x);
static void parents_moved(DAW_PROJECT *project, size_t at, int by);

size_t daw_project_first_return(const DAW_PROJECT *project) {
  size_t i = 0;
  while (i < project->n_tracks &&
         project->tracks[i]->kind != DAW_TRACK_RETURN) {
    i++;
  }

  return i;
}

int daw_project_returns(const DAW_PROJECT *project) {
  return (int)(project->n_tracks - daw_project_first_return(project));
}

int daw_return_order(const DAW_PROJECT *project, int i) {
  if (i < 0 || i >= (int)project->n_tracks ||
      project->tracks[i]->kind != DAW_TRACK_RETURN) {
    return -1;
  }

  return i - (int)daw_project_first_return(project);
}

int daw_return_track(const DAW_PROJECT *project, int idx) {
  const size_t i = daw_project_first_return(project) + (size_t)idx;
  return idx >= 0 && i < project->n_tracks ? (int)i : -1;
}

int daw_track_up(const DAW_PROJECT *project, int i) {
  const DAW_TRACK *track = project->tracks[i];
  if (track->kind != DAW_TRACK_RETURN || !track->into) {
    return track->parent;
  }

  for (size_t g = 0; g < project->n_tracks; g++) {
    if (project->tracks[g]->id == track->into) {
      return project->tracks[g]->kind == DAW_TRACK_GROUP ? (int)g : -1;
    }
  }

  return -1;
}

int daw_send_reaches(const DAW_PROJECT *project, int i, int idx) {
  const int ret = daw_return_track(project, idx);
  if (ret < 0 || idx <= daw_return_order(project, i)) {
    return 0;
  }

  const int g = daw_track_up(project, ret);
  if (g < 0) {
    return 1;
  }

  /* a return from where its output lands (a group, or itself) */
  int track_index = project->tracks[i]->kind == DAW_TRACK_RETURN
                        ? daw_track_up(project, i)
                        : i;
  if (track_index == g && project->tracks[i]->kind != DAW_TRACK_RETURN) {
    return 0; /* the group into its own return: a loop */
  }

  for (; track_index >= 0; track_index = project->tracks[track_index]->parent) {
    if (track_index == g) {
      return 1;
    }
  }

  return 0;
}

DAW_TRACK *daw_track_add(DAW_PROJECT *project, const char *name,
                         DAW_TRACK_KIND kind, int parent) {
  const int returns = kind == DAW_TRACK_RETURN;
  const size_t at =
      returns ? project->n_tracks : daw_project_first_return(project);

  if (parent >= (int)at ||
      (parent >= 0 && project->tracks[parent]->kind != DAW_TRACK_GROUP) ||
      (returns && (parent >= 0 || daw_project_returns(project) >= DAW_SENDS))) {
    return NULL;
  }

  DAW_TRACK *track = calloc(1, sizeof(*track));
  if (!track) {
    return NULL;
  }

  track->id = atomic_fetch_add(&next_id, 1);
  track->name = dup(name);
  track->kind = kind;
  track->parent = parent < 0 ? -1 : parent;
  track->input.channels = 2;
  track->slot[0] = track->slot[1] = -1;
  const int named = chain_init(&track->chain, name) && track->name;

  if (named) {
    parents_moved(project, at, 1);
  }

  if (!named || !put_at(&project->tracks, &project->n_tracks, at, track)) {
    if (named) {
      parents_moved(project, at + 1, -1);
    }

    chain_fini(&track->chain);
    free(track->name);
    free(track);

    return NULL;
  }

  return track;
}

int daw_track_index(const DAW_PROJECT *project, const DAW_TRACK *track) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    if (project->tracks[i] == track) {
      return (int)i;
    }
  }

  return -1;
}

DAW_DEVICE *daw_chain_add(DAW_CHAIN *chain, const char *id) {
  const DAW_DEVICE_TYPE *type = daw_device_type(id);
  if (!type) {
    return NULL;
  }

  size_t cap = chain->n_devices;
  DAW_DEVICE *device = calloc(1, sizeof(*device));
  float *params = calloc(type->n_params ? type->n_params : 1, sizeof(float));

  if (!device || !params ||
      !grow(&chain->devices, &cap, chain->n_devices, sizeof(*chain->devices))) {
    free(device);
    free(params);
    return NULL;
  }

  device->id = atomic_fetch_add(&next_id, 1);
  device->type = type;
  device->params = params;

  for (uint32_t i = 0; i < type->n_params; i++) {
    params[i] = type->params[i].def;
  }

  daw_device_fold_default(device);
  chain->devices[chain->n_devices++] = device;
  return device;
}

void daw_device_fold_default(DAW_DEVICE *device) {
  device->folded_groups =
      device->type->folded ? device->type->folded(device->params) : 0;
}

DAW_DEVICE *daw_chain_insert(DAW_CHAIN *chain, size_t at, const char *id) {
  DAW_DEVICE *device = daw_chain_add(chain, id);
  if (!device) {
    return NULL;
  }

  const size_t last = chain->n_devices - 1;
  at = at > last ? last : at;
  memmove(&chain->devices[at + 1], &chain->devices[at],
          (last - at) * sizeof(*chain->devices));
  chain->devices[at] = device;

  return device;
}

void daw_chain_remove(DAW_CHAIN *chain, size_t at) {
  if (at >= chain->n_devices) {
    return;
  }

  device_free(chain->devices[at]);
  memmove(&chain->devices[at], &chain->devices[at + 1],
          (chain->n_devices - at - 1) * sizeof(*chain->devices));
  chain->n_devices--;
}

DAW_DEVICE *daw_chain_detach(DAW_CHAIN *chain, size_t at) {
  if (at >= chain->n_devices) {
    return NULL;
  }

  DAW_DEVICE *device = chain->devices[at];
  memmove(&chain->devices[at], &chain->devices[at + 1],
          (chain->n_devices - at - 1) * sizeof(*chain->devices));
  chain->n_devices--;

  return device;
}

/* x into the pointer array *arr (`count` of them, no room to spare) at at */
static int put_at(void *arr, size_t *count, size_t at, void *x) {
  size_t cap = *count;
  if (at > *count || !grow(arr, &cap, *count, sizeof(void *))) {
    return 0;
  }

  void **a = *(void ***)arr;
  memmove(&a[at + 1], &a[at], (*count - at) * sizeof(void *));
  a[at] = x;
  (*count)++;

  return 1;
}

static void *take_at(void *arr, size_t *len, size_t at) {
  void **a = *(void ***)arr;
  if (at >= *len) {
    return NULL;
  }

  void *x = a[at];
  memmove(&a[at], &a[at + 1], (*len - at - 1) * sizeof(void *));
  (*len)--;

  return x;
}

int daw_chain_attach(DAW_CHAIN *chain, size_t at, DAW_DEVICE *device) {
  return put_at(&chain->devices, &chain->n_devices, at, device);
}

DAW_CHAIN *daw_rack_detach_chain(DAW_DEVICE *rack, size_t at) {
  return take_at(&rack->chains, &rack->n_chains, at);
}

int daw_rack_attach_chain(DAW_DEVICE *rack, size_t at, DAW_CHAIN *chain) {
  return put_at(&rack->chains, &rack->n_chains, at, chain);
}

DAW_CHAIN *daw_rack_add_return(DAW_DEVICE *rack, const char *name) {
  DAW_CHAIN *chain = malloc(sizeof(*chain));
  if (!chain || rack->n_returns >= DAW_SENDS) {
    free(chain);
    return NULL;
  }

  if (!chain_init(chain, name)) {
    chain_fini(chain);
    free(chain);
    return NULL;
  }

  if (!put_at(&rack->returns, &rack->n_returns, rack->n_returns, chain)) {
    chain_fini(chain);
    free(chain);
    return NULL;
  }

  return chain;
}

DAW_CHAIN *daw_rack_detach_return(DAW_DEVICE *rack, size_t at) {
  return take_at(&rack->returns, &rack->n_returns, at);
}

int daw_rack_attach_return(DAW_DEVICE *rack, size_t at, DAW_CHAIN *chain) {
  return rack->n_returns < DAW_SENDS &&
         put_at(&rack->returns, &rack->n_returns, at, chain);
}

/* the group tracks' parents after a track at `at` came (+1) or went (-1) */
static void parents_moved(DAW_PROJECT *project, size_t at, int by) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    if (project->tracks[i]->parent >= (int)at) {
      project->tracks[i]->parent += by;
    }
  }
}

DAW_TRACK *daw_track_detach(DAW_PROJECT *project, size_t at) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    if (project->tracks[i]->parent == (int)at) {
      return NULL; /* a group with tracks in it */
    }
  }

  DAW_TRACK *track = take_at(&project->tracks, &project->n_tracks, at);
  if (track) {
    parents_moved(project, at + 1, -1);
  }

  return track;
}

int daw_track_attach(DAW_PROJECT *project, size_t at, DAW_TRACK *track) {
  const size_t first = daw_project_first_return(project);
  if (at > project->n_tracks || track->parent >= (int)at) {
    return 0; /* a group comes before its tracks */
  }

  if (track->kind == DAW_TRACK_RETURN ? at < first || track->parent >= 0
                                      : at > first) {
    return 0; /* the returns after every other track */
  }

  parents_moved(project, at, 1);
  if (!put_at(&project->tracks, &project->n_tracks, at, track)) {
    parents_moved(project, at + 1, -1);
    return 0;
  }

  return 1;
}

DAW_TRACK *daw_take_add(DAW_TRACK *track, const char *name) {
  DAW_TRACK *other_track = calloc(1, sizeof(*other_track));
  if (!other_track ||
      !put_at(&track->takes, &track->n_takes, track->n_takes, other_track)) {
    free(other_track);
    return NULL;
  }

  other_track->id = atomic_fetch_add(&next_id, 1);
  other_track->name = dup(name);
  other_track->kind = track->kind;
  other_track->parent = -1;
  other_track->input.channels = 2;
  other_track->slot[0] = other_track->slot[1] = -1;

  if (!chain_init(&other_track->chain, name) || !other_track->name) {
    take_at(&track->takes, &track->n_takes, track->n_takes - 1);
    chain_fini(&other_track->chain);
    free(other_track->name);
    free(other_track);

    return NULL;
  }

  return other_track;
}

DAW_TRACK *daw_take_detach(DAW_TRACK *track, size_t at) {
  return take_at(&track->takes, &track->n_takes, at);
}

int daw_take_attach(DAW_TRACK *track, size_t at, DAW_TRACK *lane) {
  return put_at(&track->takes, &track->n_takes, at, lane);
}

DAW_CLIP *daw_clip_detach(DAW_TRACK *track, size_t at) {
  return take_at(&track->clips, &track->n_clips, at);
}

int daw_clip_attach(DAW_TRACK *track, size_t at, DAW_CLIP *clip) {
  return put_at(&track->clips, &track->n_clips, at, clip);
}

DAW_DEVICE *daw_chain_group(DAW_CHAIN *chain, size_t at) {
  if (at >= chain->n_devices) {
    return NULL;
  }

  DAW_DEVICE *device = chain->devices[at];
  const DAW_ROLE role = device->type->role;
  const int inst =
      role == DAW_ROLE_INSTRUMENT ||
      (role == DAW_ROLE_RACK && strcmp(device->type->id, DAW_EFFECT_RACK));
  /* the rack made at the chain's end, then moved into `device`'s place */
  DAW_DEVICE *rack =
      daw_chain_add(chain, daw_type_midi(device->type) ? DAW_MIDI_RACK
                           : inst                      ? DAW_INSTRUMENT_RACK
                                                       : DAW_EFFECT_RACK);

  if (!rack) {
    return NULL;
  }

  chain->n_devices--;
  DAW_CHAIN *in = daw_rack_add_chain(rack, device->type->name);
  size_t cap = 0;

  if (!in || !grow(&in->devices, &cap, 0, sizeof(*in->devices))) {
    device_free(rack);
    return NULL;
  }

  in->devices[in->n_devices++] = device;
  chain->devices[at] = rack;
  return rack;
}

static DAW_DEVICE *by_id_in(DAW_CHAIN *chain, uint32_t id) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    DAW_DEVICE *device = chain->devices[i];
    if (device->id == id) {
      return device;
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      DAW_DEVICE *in = by_id_in(daw_rack_inner(device, k), id);
      if (in) {
        return in;
      }
    }
  }

  return NULL;
}

DAW_DEVICE *daw_project_device(DAW_PROJECT *project, uint32_t id) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    DAW_DEVICE *device = by_id_in(&project->tracks[i]->chain, id);
    if (device) {
      return device;
    }
  }

  return by_id_in(&project->master, id);
}

static DAW_DEVICE *mixer_in(DAW_CHAIN *chain, const DAW_MIXER *mixer,
                            size_t *index) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    DAW_DEVICE *device = chain->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      DAW_CHAIN *in = daw_rack_inner(device, k);
      if (&in->mixer == mixer) {
        *index = k;
        return device;
      }

      DAW_DEVICE *rack = mixer_in(in, mixer, index);
      if (rack) {
        return rack;
      }
    }
  }

  return NULL;
}

DAW_DEVICE *daw_project_chain_rack(DAW_PROJECT *project, const DAW_MIXER *mixer,
                                   size_t *index) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    DAW_DEVICE *device = mixer_in(&project->tracks[i]->chain, mixer, index);
    if (device) {
      return device;
    }
  }

  return mixer_in(&project->master, mixer, index);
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
  const size_t n_chains = rack->n_chains;
  if (strcmp(rack->type->id, DAW_EFFECT_RACK) != 0) {
    return n_chains; /* nothing coming in to split */
  }

  switch (rack->split) {
  case DAW_RACK_BANDS:
  case DAW_RACK_BANDS_12:
  case DAW_RACK_BANDS_LINEAR:
    return n_chains < DAW_RACK_BANDS_MAX ? n_chains : DAW_RACK_BANDS_MAX;
  case DAW_RACK_MID_SIDE:
  case DAW_RACK_LEFT_RIGHT:
    return n_chains < 2 ? n_chains : 2;
  default:
    return n_chains;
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
  DAW_DEVICE *device = id == rack->id && own ? rack : NULL;

  for (size_t k = 0; k < daw_rack_inner_n(rack) && !device; k++) {
    device = by_id_in(daw_rack_inner(rack, k), id);
  }

  return device && (by_id ? daw_device_missing(device)
                          : param < device->type->n_params)
             ? device
             : NULL;
}

/* a rack's mappings and routes onto devices no longer inside it dropped,
 * in every rack of `chain` */
static void prune_chain(DAW_CHAIN *chain) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    DAW_DEVICE *device = chain->devices[i];
    size_t count = 0;

    for (size_t total = 0; total < device->n_maps; total++) {
      const DAW_MACRO_MAP *mapped = &device->maps[total];
      const DAW_DEVICE *dev =
          rack_target(device, mapped->device, mapped->param, 0, mapped->by_id);

      if (dev) {
        device->maps[count++] = *mapped;
      }
    }

    device->n_maps = count;
    count = 0;

    for (size_t total = 0; total < device->n_routes; total++) {
      const DAW_MOD_ROUTE *route = &device->routes[total];
      if (route->mod < DAW_RACK_MODS &&
          rack_target(device, route->device, route->param, 1, route->by_id)) {
        device->routes[count++] = *route;
      }
    }

    device->n_routes = count;
    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      prune_chain(daw_rack_inner(device, k));
    }
  }
}

void daw_project_prune(DAW_PROJECT *project) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    prune_chain(&project->tracks[i]->chain);
  }

  prune_chain(&project->master);
  size_t count = 0;

  for (size_t i = 0; i < project->n_learn; i++) {
    const DAW_DEVICE *device =
        daw_project_device(project, project->learn[i].device);
    if (device && (project->learn[i].by_id
                       ? daw_device_missing(device)
                       : project->learn[i].param < device->type->n_params)) {
      project->learn[count++] = project->learn[i];
    }
  }

  project->n_learn = count;
}

static DAW_CHAIN *find_in(DAW_CHAIN *chain, const DAW_DEVICE *device,
                          size_t *at) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    if (chain->devices[i] == device) {
      *at = i;
      return chain;
    }

    for (size_t k = 0; k < daw_rack_inner_n(chain->devices[i]); k++) {
      DAW_CHAIN *in = find_in(daw_rack_inner(chain->devices[i], k), device, at);
      if (in) {
        return in;
      }
    }
  }

  return NULL;
}

DAW_CHAIN *daw_project_find(DAW_PROJECT *project, const DAW_DEVICE *device,
                            size_t *at, int *track) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    DAW_CHAIN *chain = find_in(&project->tracks[i]->chain, device, at);
    if (chain) {
      *track = (int)i;
      return chain;
    }
  }

  *track = -1;
  return find_in(&project->master, device, at);
}

DAW_CHAIN *daw_rack_add_chain(DAW_DEVICE *device, const char *name) {
  if (device->type->role != DAW_ROLE_RACK) {
    return NULL;
  }

  size_t cap = device->n_chains;
  DAW_CHAIN *chain = malloc(sizeof(*chain));

  if (!chain ||
      !grow(&device->chains, &cap, device->n_chains, sizeof(*device->chains))) {
    free(chain);
    return NULL;
  }

  if (!chain_init(chain, name)) {
    chain_fini(chain);
    free(chain);
    return NULL;
  }

  device->chains[device->n_chains++] = chain;
  return chain;
}

DAW_CHAIN *daw_rack_add_pad(DAW_DEVICE *device, const char *name,
                            uint8_t note) {
  DAW_CHAIN *chain = daw_rack_add_chain(device, name);
  if (chain) {
    chain->key_lo = chain->key_hi = note & 127;
    chain->play_note = 60;
  }

  return chain;
}

int daw_device_route(DAW_DEVICE *device, uint32_t bus, const DAW_TRACK *from,
                     DAW_TAP tap) {
  uint32_t count;
  const DAW_BUS_INFO *bus_info = daw_device_inputs(device->type, &count);

  /* a placeholder keeps what its plugin was fed, for when it's played
   * (the plan reads only the buses a type has) */
  if (daw_device_missing(device)
          ? bus == 0 || bus >= DAW_MAX_BUSES
          : bus >= count || bus_info[bus].type != DAW_BUS_AUX) {
    return 0;
  }

  device->input[bus] = (DAW_ROUTE){from ? from->id : 0, tap};
  return 1;
}

int daw_device_set(DAW_DEVICE *device, const char *param, float value) {
  for (uint32_t i = 0; i < device->type->n_params; i++) {
    if (strcmp(device->type->params[i].name, param) == 0) {
      device->params[i] = daw_param_clamp(&device->type->params[i], value);
      return 1;
    }
  }

  return 0;
}

DAW_CLIP *daw_clip_add(DAW_TRACK *track, int64_t start, int64_t length) {
  size_t cap = track->n_clips;
  DAW_CLIP *clip = calloc(1, sizeof(*clip));

  if (!clip ||
      !grow(&track->clips, &cap, track->n_clips, sizeof(*track->clips))) {
    free(clip);
    return NULL;
  }

  clip->start = start;
  clip->length = length;
  track->clips[track->n_clips++] = clip;

  return clip;
}

int daw_clip_marker_add(DAW_CLIP *clip, int64_t tick, int64_t frame) {
  size_t at = 0;
  while (at < clip->n_markers && clip->markers[at].tick < tick) {
    at++;
  }

  if (clip->n_markers >= DAW_CLIP_MARKERS_MAX ||
      (at < clip->n_markers &&
       (clip->markers[at].tick == tick || clip->markers[at].frame <= frame)) ||
      (at > 0 && clip->markers[at - 1].frame >= frame) ||
      !grow(&clip->markers, &clip->cap_markers, clip->n_markers,
            sizeof(*clip->markers))) {
    return -1;
  }

  memmove(clip->markers + at + 1, clip->markers + at,
          (clip->n_markers - at) * sizeof(*clip->markers));
  clip->markers[at] = (DAW_WARP_MARKER){tick, frame};
  clip->n_markers++;

  return (int)at;
}

void daw_clip_marker_remove(DAW_CLIP *clip, size_t i) {
  if (i < clip->n_markers) {
    memmove(clip->markers + i, clip->markers + i + 1,
            (clip->n_markers - i - 1) * sizeof(*clip->markers));
    clip->n_markers--;
  }
}

DAW_CLIP *daw_clip_add_audio(DAW_TRACK *track, int64_t start, int64_t length,
                             const DAW_SAMPLE *sample, int64_t offset,
                             uint32_t rate) {
  DAW_CLIP *clip = daw_clip_add(track, start, length);
  if (clip) {
    clip->sample = sample;
    clip->offset = offset;
    clip->fade_in = clip->fade_out = (int64_t)rate * DAW_CLIP_FADE_MS / 1000;
  }

  return clip;
}

void daw_peaks_free(DAW_PEAKS *peaks) {
  if (!peaks) {
    return;
  }

  for (int k = 0; k < DAW_PEAK_LEVELS; k++) {
    free(peaks->v[k]);
    free(peaks->e[k]);
  }

  free(peaks);
}

int daw_clip_note(DAW_CLIP *clip, int64_t start, int64_t length, uint8_t pitch,
                  float velocity) {
  if (length <= 0 || !grow(&clip->notes, &clip->cap_notes, clip->n_notes,
                           sizeof(*clip->notes))) {
    return 0;
  }

  clip->notes[clip->n_notes++] = (DAW_NOTE){start, length, pitch, velocity, 0};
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
static int lane_cmp(const DAW_CLIP_CTL *point, uint8_t kind, uint16_t number) {
  return point->kind != kind ? (int)point->kind - (int)kind
                             : (int)point->number - (int)number;
}

size_t daw_clip_ctl_lane(const DAW_CLIP *clip, uint8_t kind, uint16_t number,
                         size_t *first) {
  size_t lo = 0;
  size_t hi = clip->n_ctls;

  while (lo < hi) {
    const size_t mid = (lo + hi) / 2;
    if (lane_cmp(&clip->ctls[mid], kind, number) < 0) {
      lo = mid + 1;
    }

    else {
      hi = mid;
    }
  }

  *first = lo;
  size_t count = 0;

  while (lo + count < clip->n_ctls &&
         !lane_cmp(&clip->ctls[lo + count], kind, number)) {
    count++;
  }

  return count;
}

int daw_clip_ctl_add(DAW_CLIP *clip, uint8_t kind, uint16_t number,
                     int64_t tick, float value) {
  if (!daw_clip_ctl_lane_ok(kind, number)) {
    return -1;
  }

  value = value > 0.0f ? (value < 1.0f ? value : 1.0f) : 0.0f;
  size_t first;
  const size_t count = daw_clip_ctl_lane(clip, kind, number, &first);

  if (count && !clip->ctls) {
    return -1; /* never: a lane's points are in the array */
  }

  size_t j = 0; /* the lane's points at or before tick */
  while (j < count && clip->ctls[first + j].tick <= tick) {
    j++;
  }

  if (j >= 2 && clip->ctls[first + j - 1].tick == tick &&
      clip->ctls[first + j - 2].tick == tick) {
    clip->ctls[first + j - 1].value = value; /* a jump's second, replaced */
    return (int)(first + j - 1);
  }

  const size_t at = first + j;
  if (!grow(&clip->ctls, &clip->cap_ctls, clip->n_ctls, sizeof(*clip->ctls))) {
    return -1;
  }

  memmove(clip->ctls + at + 1, clip->ctls + at,
          (clip->n_ctls - at) * sizeof(*clip->ctls));
  clip->ctls[at] = (DAW_CLIP_CTL){kind, number, 0, value, 0.0f, tick};
  clip->n_ctls++;

  return (int)at;
}

void daw_clip_ctl_remove(DAW_CLIP *clip, size_t i) {
  if (i < clip->n_ctls) {
    memmove(clip->ctls + i, clip->ctls + i + 1,
            (clip->n_ctls - i - 1) * sizeof(*clip->ctls));
    clip->n_ctls--;
  }
}

double daw_clip_ctl_at(const DAW_CLIP_CTL *point, size_t count, int64_t tick) {
  if (!count) {
    return -1.0;
  }

  if (tick < point[0].tick) {
    return point[0].value;
  }

  /* the last at or before tick */
  size_t lo = 0;
  size_t hi = count;

  while (hi - lo > 1) {
    const size_t mid = (lo + hi) / 2;
    if (point[mid].tick <= tick) {
      lo = mid;
    }

    else {
      hi = mid;
    }
  }

  if (lo + 1 >= count || point[lo].kind == DAW_EV_PROGRAM) {
    return point[lo].value;
  }

  const double len = (double)(point[lo + 1].tick - point[lo].tick);
  const double s = daw_env_seg((double)(tick - point[lo].tick) / len,
                               point[lo].curve, point[lo].shape);
  return point[lo].value + (point[lo + 1].value - point[lo].value) * s;
}

/* a lane's value approaching tick from before it (a jump at tick: its
 * first side) */
static double ctl_left(const DAW_CLIP_CTL *point, size_t count, int64_t tick) {
  size_t at = 0;
  while (at < count && point[at].tick < tick) {
    at++;
  }

  if (at == 0) {
    return point[0].value;
  }

  const DAW_CLIP_CTL *x = &point[at - 1];
  if (at >= count || x->kind == DAW_EV_PROGRAM) {
    return x->value;
  }

  const DAW_CLIP_CTL *y = &point[at];
  const double s =
      daw_env_seg((double)(tick - x->tick) / (double)(y->tick - x->tick),
                  x->curve, x->shape);
  return x->value + (y->value - x->value) * s;
}

/* the point a cut at tick makes: the value there, the shape and curve of
 * the segment it's in */
static DAW_CLIP_CTL ctl_cut(const DAW_CLIP_CTL *point, size_t count,
                            int64_t tick, double value) {
  DAW_CLIP_CTL one_point = point[0];
  for (size_t i = 0; i < count && point[i].tick <= tick; i++) {
    one_point = point[i];
  }

  one_point.tick = tick;
  one_point.value = (float)value;
  return one_point;
}

static int ctl_put(DAW_CLIP *to, const DAW_CLIP_CTL *point) {
  const int at = daw_clip_ctl_add(to, point->kind, point->number, point->tick,
                                  point->value);
  if (at < 0) {
    return 0;
  }

  to->ctls[at].shape = point->shape;
  to->ctls[at].curve = point->curve;
  return 1;
}

int daw_clip_ctl_copy(DAW_CLIP *to, const DAW_CLIP *from, int64_t lo,
                      int64_t hi, int64_t shift) {
  for (size_t i = 0; i < from->n_ctls;) {
    const DAW_CLIP_CTL *point = from->ctls + i;
    size_t count = 1;

    while (i + count < from->n_ctls && point[count].kind == point[0].kind &&
           point[count].number == point[0].number) {
      count++;
    }

    i += count;
    const int before = point[0].tick < lo;
    const int after = point[count - 1].tick >= hi;
    DAW_CLIP_CTL one_point;

    if (lo != INT64_MIN && before) {
      one_point = ctl_cut(point, count, lo, daw_clip_ctl_at(point, count, lo));
      one_point.tick -= shift;

      if (!ctl_put(to, &one_point)) {
        return 0;
      }
    }

    for (size_t j = 0; j < count; j++) {
      if (point[j].tick >= lo && point[j].tick < hi) {
        one_point = point[j];
        one_point.tick -= shift;

        if (!ctl_put(to, &one_point)) {
          return 0;
        }
      }
    }

    if (hi != INT64_MAX && after && (before || point[0].tick < hi)) {
      one_point = ctl_cut(point, count, hi, ctl_left(point, count, hi));
      one_point.tick -= shift;
      one_point.shape = DAW_AUTO_CURVE;
      one_point.curve = 0.0f;

      if (!ctl_put(to, &one_point)) {
        return 0;
      }
    }
  }

  return 1;
}

int daw_clip_ctl_keep_before(DAW_CLIP *clip, int64_t tick) {
  DAW_CLIP keep = {0};
  if (!daw_clip_ctl_copy(&keep, clip, INT64_MIN, tick, 0)) {
    free(keep.ctls);
    return 0;
  }

  free(clip->ctls);
  clip->ctls = keep.ctls;
  clip->n_ctls = keep.n_ctls;
  clip->cap_ctls = keep.cap_ctls;

  return 1;
}

uint32_t daw_clip_ctl_steps(uint8_t kind) {
  return kind == DAW_EV_CC14 || kind == DAW_EV_RPN || kind == DAW_EV_NRPN ||
                 kind == DAW_EV_BEND
             ? 16383
             : 127;
}

uint32_t daw_clip_ctl_event(uint8_t kind, uint16_t number, double value,
                            DAW_CTL_EVENT *event) {
  const uint32_t steps = daw_clip_ctl_steps(kind);
  value = value > 0.0 ? (value < 1.0 ? value : 1.0) : 0.0;
  const uint32_t q = (uint32_t)floor(value * steps + 0.5);

  *event = (DAW_CTL_EVENT){.kind = kind, .number = number};
  if (kind == DAW_EV_PROGRAM) {
    event->number = (uint16_t)q;
    event->id = DAW_EV_NO_BANK;
  }

  else if (kind == DAW_EV_BEND) {
    /* 8192 at rest, either way to its end */
    event->value = q >= 8192 ? (float)(q - 8192) / 8191.0f
                             : (float)((double)q - 8192.0) / 8192.0f;
  }

  else {
    event->value = (float)q / (float)steps;
  }

  return q;
}

DAW_SAMPLE *daw_sample_add(DAW_PROJECT *project, const char *path,
                           float *frames, uint32_t frame_count, uint32_t rate,
                           uint32_t channels) {
  size_t cap = project->n_samples;
  DAW_SAMPLE *sample = calloc(1, sizeof(*sample));

  if (!sample || !grow(&project->samples, &cap, project->n_samples,
                       sizeof(*project->samples))) {
    free(sample);
    free(frames);
    return NULL;
  }

  sample->path = dup(path);
  sample->frames = frames;
  sample->frame_count = frame_count;
  sample->rate = rate;
  sample->channels = channels;

  for (uint64_t i = 0; frames && i < (uint64_t)frame_count * channels; i++) {
    const float x = fabsf(frames[i]);
    sample->peak = x > sample->peak ? x : sample->peak;
  }

  project->samples[project->n_samples++] = sample;
  return sample;
}

/* `project`'s own whole sample of `sample`'s path and kind, NULL none */
static DAW_SAMPLE *same_sample(const DAW_PROJECT *project,
                               const DAW_SAMPLE *sample) {
  for (size_t i = 0; i < project->n_samples; i++) {
    DAW_SAMPLE *other_sample = project->samples[i];
    if (other_sample->path && sample->path && !other_sample->loading &&
        other_sample->all_channels == sample->all_channels &&
        !strcmp(other_sample->path, sample->path)) {
      return other_sample;
    }
  }

  return NULL;
}

int daw_keymap_take(DAW_PROJECT *project, DAW_KEYMAP *into, DAW_PROJECT *from,
                    DAW_KEYMAP *keymap) {
  DAW_SAMPLE **grown =
      realloc(project->samples, (project->n_samples + from->n_samples + 1) *
                                    sizeof(*project->samples));
  if (!grown) {
    return 0;
  }

  project->samples = grown;
  size_t left = 0;

  for (size_t i = 0; i < from->n_samples; i++) {
    DAW_SAMPLE *sample = from->samples[i];
    int used = 0;

    for (size_t r = 0; r < keymap->n_regions && !used; r++) {
      used = keymap->regions[r].sample == sample;
    }

    DAW_SAMPLE *own = used ? same_sample(project, sample) : NULL;
    if (own) {
      for (size_t r = 0; r < keymap->n_regions; r++) {
        if (keymap->regions[r].sample == sample) {
          keymap->regions[r].sample = own;
        }
      }
    }

    if (used && !own) {
      project->samples[project->n_samples++] = sample; /* `project`'s now */
    }

    else {
      from->samples[left++] = sample; /* freed with from */
    }
  }

  from->n_samples = left;
  free(into->regions);
  into->regions = keymap->regions;
  into->n_regions = keymap->n_regions;
  into->cap_regions = keymap->cap_regions;
  keymap->regions = NULL;
  keymap->n_regions = keymap->cap_regions = 0;
  into->attack = keymap->attack;
  into->decay = keymap->decay;
  into->sustain = keymap->sustain;
  into->release = keymap->release;
  into->source = keymap->source;
  free(into->path);
  into->path = keymap->path;
  keymap->path = NULL;
  into->loading = 0;

  return 1;
}

DAW_PLUGIN *daw_plugin_add(DAW_PROJECT *project, const char *format,
                           const char *name, const char *vendor,
                           const char *id) {
  size_t cap = project->n_plugins;
  DAW_PLUGIN *plugin = calloc(1, sizeof(*plugin));

  if (!plugin) {
    return NULL;
  }

  plugin->format = dup(format);
  plugin->name = dup(name);
  plugin->vendor = dup(vendor);
  plugin->id = dup(id);

  if (!plugin->format || !plugin->name || !plugin->vendor || !plugin->id ||
      !grow(&project->plugins, &cap, project->n_plugins,
            sizeof(*project->plugins))) {
    free(plugin->format);
    free(plugin->name);
    free(plugin->vendor);
    free(plugin->id);
    free(plugin);

    return NULL;
  }

  project->plugins[project->n_plugins++] = plugin;
  return plugin;
}

DAW_BRIDGE_DATA *daw_bridge_data_add(DAW_PROJECT *project, const void *state,
                                     size_t len) {
  size_t cap = project->n_bridges;
  DAW_BRIDGE_DATA *data = calloc(1, sizeof(*data));

  if (!data || !grow(&project->bridges, &cap, project->n_bridges,
                     sizeof(*project->bridges))) {
    free(data);
    return NULL;
  }

  if (state && len) {
    data->state = malloc(len);
    if (!data->state) {
      free(data);
      return NULL;
    }

    memcpy(data->state, state, len);
    data->state_len = len;
  }

  else {
    data->fresh = 1;
  }

  project->bridges[project->n_bridges++] = data;
  return data;
}

int daw_marker_add(DAW_PROJECT *project, int64_t tick, const char *name) {
  char *copy = dup(name);
  if (!copy || !grow(&project->markers, &project->cap_markers,
                     project->n_markers, sizeof(*project->markers))) {
    free(copy);
    return 0;
  }

  size_t at = project->n_markers;
  while (at > 0 && project->markers[at - 1].tick > tick) {
    at--;
  }

  memmove(&project->markers[at + 1], &project->markers[at],
          (project->n_markers - at) * sizeof(*project->markers));
  project->markers[at] = (DAW_MARKER){tick, copy};
  project->n_markers++;

  return 1;
}

DAW_KEYMAP *daw_keymap_add(DAW_PROJECT *project, const char *name) {
  size_t cap = project->n_keymaps;
  DAW_KEYMAP *keymap = calloc(1, sizeof(*keymap));

  if (!keymap || !grow(&project->keymaps, &cap, project->n_keymaps,
                       sizeof(*project->keymaps))) {
    free(keymap);
    return NULL;
  }

  keymap->name = dup(name);
  keymap->attack = keymap->decay = keymap->sustain = keymap->release = -1.0f;
  project->keymaps[project->n_keymaps++] = keymap;

  return keymap;
}

int daw_keymap_source(DAW_KEYMAP *keymap, DAW_KEYMAP_SOURCE source,
                      const char *path) {
  char *copy = dup(path);
  if (!copy) {
    return 0;
  }

  free(keymap->path);
  keymap->path = copy;
  keymap->source = source;

  return 1;
}

DAW_REGION *daw_keymap_region(DAW_KEYMAP *keymap, const DAW_SAMPLE *sample) {
  if (keymap->n_regions >= DAW_KEYMAP_MAX ||
      !grow(&keymap->regions, &keymap->cap_regions, keymap->n_regions,
            sizeof(DAW_REGION))) {
    return NULL;
  }

  DAW_REGION *region = &keymap->regions[keymap->n_regions++];
  *region = (DAW_REGION){.sample = sample,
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
  return region;
}

int daw_type_missing(const DAW_DEVICE_TYPE *type) {
  return !strcmp(type->id, "daw.missing") ||
         !strcmp(type->id, "daw.missing_instrument");
}

int daw_device_missing(const DAW_DEVICE *device) {
  return device->data && daw_type_missing(device->type);
}

uint32_t daw_track_color(const DAW_PROJECT *project, size_t i) {
  for (size_t count = 0; i < project->n_tracks && count <= project->n_tracks;
       count++) {
    const DAW_TRACK *track = project->tracks[i];
    if (track->color & DAW_COLOR_SET) {
      return track->color;
    }

    if (track->parent < 0) {
      break;
    }

    i = (size_t)track->parent;
  }

  return 0;
}

uint32_t daw_color_parse(const char *text) {
  uint32_t value = 0;
  text += text && *text == '#';

  for (int i = 0; text && i < 6; i++) {
    const char letter = text[i];
    const int digit = letter >= '0' && letter <= '9'   ? letter - '0'
                      : letter >= 'a' && letter <= 'f' ? letter - 'a' + 10
                      : letter >= 'A' && letter <= 'F' ? letter - 'A' + 10
                                                       : -1;

    if (digit < 0) {
      return 0;
    }

    value = value << 4 | (uint32_t)digit;
  }

  return text && !text[6] ? value | DAW_COLOR_SET : 0;
}

const char *daw_device_title(const DAW_DEVICE *device, char *buf, size_t cap) {
  if (!daw_device_missing(device)) {
    return device->type->name;
  }

  const DAW_PLUGIN *plugin = device->data;
  snprintf(buf, cap, "%s (%s, missing)",
           plugin->name[0] ? plugin->name : "a plugin", plugin->format);
  return buf;
}
