#include "model.h"

#include <stdlib.h>
#include <string.h>

/* the next track or device id: the model is the UI thread's alone */
static uint32_t next_id = 1;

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

static void chain_init(DAW_CHAIN *c, const char *name) {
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
}

static void device_free(DAW_DEVICE *d);

static void chain_fini(DAW_CHAIN *c) {
  for (size_t i = 0; i < c->n_devices; i++) {
    device_free(c->devices[i]);
  }
  free(c->devices);
  free(c->name);
}

static void device_free(DAW_DEVICE *d) {
  for (size_t i = 0; i < d->n_chains; i++) {
    chain_fini(d->chains[i]);
    free(d->chains[i]);
  }
  free(d->chains);
  free(d->params);
  free(d);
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
  chain_init(&p->master, "Master");
  return p;
}

void daw_project_free(DAW_PROJECT *p) {
  if (!p) {
    return;
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    DAW_TRACK *t = p->tracks[i];
    chain_fini(&t->chain);
    for (size_t c = 0; c < t->n_clips; c++) {
      free(t->clips[c]->notes);
      free(t->clips[c]);
    }
    free(t->clips);
    free(t->name);
    free(t);
  }
  free(p->tracks);
  chain_fini(&p->master);
  daw_tempo_map_fini(&p->tempo);
  for (size_t i = 0; i < p->n_samples; i++) {
    free(p->samples[i]->frames);
    free(p->samples[i]->path);
    free(p->samples[i]);
  }
  free(p->samples);
  for (size_t i = 0; i < p->n_keymaps; i++) {
    free(p->keymaps[i]->regions);
    free(p->keymaps[i]->name);
    free(p->keymaps[i]);
  }
  free(p->keymaps);
  free(p);
}

DAW_TRACK *daw_track_add(DAW_PROJECT *p, const char *name, DAW_TRACK_KIND kind,
                         int parent) {
  if (parent >= (int)p->n_tracks ||
      (parent >= 0 && p->tracks[parent]->kind != DAW_TRACK_GROUP)) {
    return NULL;
  }
  size_t cap = p->n_tracks;
  DAW_TRACK *t = calloc(1, sizeof(*t));
  if (!t || !grow(&p->tracks, &cap, p->n_tracks, sizeof(*p->tracks))) {
    free(t);
    return NULL;
  }
  t->id = next_id++;
  t->name = dup(name);
  t->kind = kind;
  t->parent = parent < 0 ? -1 : parent;
  chain_init(&t->chain, name);
  p->tracks[p->n_tracks++] = t;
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
  d->id = next_id++;
  d->type = type;
  d->params = params;
  for (uint32_t i = 0; i < type->n_params; i++) {
    params[i] = type->params[i].def;
  }
  c->devices[c->n_devices++] = d;
  return d;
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
  chain_init(c, name);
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

int daw_clip_note(DAW_CLIP *c, int64_t start, int64_t length, uint8_t pitch,
                  float velocity) {
  if (length <= 0 ||
      !grow(&c->notes, &c->cap_notes, c->n_notes, sizeof(*c->notes))) {
    return 0;
  }
  c->notes[c->n_notes++] = (DAW_NOTE){start, length, pitch, velocity};
  return 1;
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
  p->samples[p->n_samples++] = s;
  return s;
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
