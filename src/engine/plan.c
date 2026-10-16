#include "plan.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gain.h"

typedef enum {
  OP_CLEAR,  /* dst = 0 */
  OP_COPY,   /* dst = src */
  OP_DEVICE, /* process dst */
  OP_MIX,    /* dst += src * (gl, gr) */
  OP_SCALE,  /* dst *= (gl, gr) */
  OP_METER,  /* meters[inst] takes src * (gl, gr) */
} OP_KIND;

typedef struct {
  OP_KIND kind;
  uint32_t dst, src;
  uint32_t inst; /* OP_DEVICE's instance, OP_METER's meter */
  float gl, gr;
} OP;

/* an instance's events for its next process(): VST3's IEventList and
 * IParameterChanges, filled on the realtime thread */
#define NOTE_QUEUE 128
#define PARAM_QUEUE_MIN 64

typedef struct {
  const DAW_DEVICE_TYPE *type;
  void *st;
  DAW_NOTE_AT *notes;   /* NOTE_QUEUE */
  DAW_PARAM_AT *params; /* param_cap */
  uint32_t n_notes, n_params, param_cap;
  uint32_t id;      /* the device's */
  const void *data; /* the device's (a sample, a keymap) */
  float *shadow;    /* what the instance was given last (the UI's copy) */
  uint32_t from;    /* borrowed: its index in prev */
  int borrowed;     /* while building: still prev's */
  int given;        /* a later plan took it: not ours to free */
  /* its buses: each input's buffer (BUF_MAIN: the op's dst, in place),
   * filled in as it processes */
  uint32_t in_buf[DAW_MAX_BUSES];
  uint32_t n_in, n_out;
  DAW_BUS in[DAW_MAX_BUSES], out[DAW_MAX_BUSES];
} INST;

/* an input bus's buffer that is the op's own (io), and "no buffer" */
#define BUF_MAIN (UINT32_MAX - 1)
#define BUF_NONE UINT32_MAX

/* a kept instance's parameter that changed, for daw_plan_start */
typedef struct {
  uint32_t inst, param;
  float v;
} PENDING;

/* an instrument a track's notes reach, through the zones on the way:
 * the note it gets (a drum pad's play note, -1 the one played), and the
 * choke group it's in (its rack's id, the group, its pad: a note on in
 * one pad of a group chokes the group's other pads) */
typedef struct {
  uint32_t track;
  uint32_t inst;
  uint8_t key_lo, key_hi;
  float vel_lo, vel_hi;
  int play;
  uint32_t rack, choke, pad;
} TARGET;

struct DAW_PLAN {
  OP *ops;
  size_t n_ops, cap_ops;
  INST *inst;
  size_t n_inst, cap_inst;
  TARGET *targets; /* by track */
  size_t n_targets, cap_targets;
  float *bufs; /* n_bufs of DAW_MAX_BLOCK stereo frames */
  uint32_t n_bufs;
  uint32_t master;  /* the buffer the master ends in */
  uint32_t discard; /* unrouted outputs' (BUF_NONE: none needed) */
  PENDING *pending;
  size_t n_pending, cap_pending;
  float *meters; /* n_meters * DAW_METER_VALUES */
  size_t n_meters;
  size_t n_kept;
  uint32_t *by_id; /* the instances' indices, by device id */
  DAW_NOTE_AT *note_q;
  DAW_PARAM_AT *param_q;
  uint32_t dropped; /* events a full queue refused */
};

/* a route: the chain of track `owner` (-1 the master) reads track `src` */
typedef struct {
  int owner, src;
} USE;

/* the builder's state: the project, the buffers in use (a stack: a
 * nested chain takes the next one and gives it back), the first error */
typedef struct {
  const DAW_PROJECT *p;
  DAW_PLAN *pl;
  uint32_t depth;
  int failed;
  char *err;
  size_t errlen;
  int solo_any;
  DAW_PLAN *prev;
  const struct DAW_HOST *host;
  uint32_t pads; /* chains numbered for the choke groups */
  /* sidechains, by track index: the taps devices read (1 << DAW_TAP_*),
   * the buffers holding them (BUF_NONE: none), whether the track's been
   * built ahead (0 no, 1 under way, 2 done); the routes as (the track
   * whose chain reads, the track read); the zero buffer unrouted inputs
   * read */
  uint8_t *tapped, *state;
  uint32_t *post_fx, *post_mix;
  USE *uses;
  size_t n_uses, cap_uses;
  uint32_t zero;
} BUILD;

typedef struct {
  uint8_t key_lo, key_hi;
  float vel_lo, vel_hi;
  int play;                  /* the note played on inside, -1 as taken */
  uint32_t rack, choke, pad; /* TARGET's */
} ZONE;

static int grow(void *arr, size_t *cap, size_t n, size_t elem) {
  if (n < *cap) {
    return 1;
  }
  size_t c = *cap ? *cap * 2 : 16;
  void *p = realloc(*(void **)arr, c * elem);
  if (!p) {
    return 0;
  }
  *(void **)arr = p;
  *cap = c;
  return 1;
}

static void fail(BUILD *b, const char *why) {
  if (!b->failed && b->errlen) {
    snprintf(b->err, b->errlen, "%s", why);
  }
  b->failed = 1;
}

static void emit(BUILD *b, OP op) {
  DAW_PLAN *pl = b->pl;
  if (!grow(&pl->ops, &pl->cap_ops, pl->n_ops, sizeof(OP))) {
    fail(b, "out of memory");
    return;
  }
  pl->ops[pl->n_ops++] = op;
}

static uint32_t buf_take(BUILD *b) {
  uint32_t i = b->depth++;
  if (b->depth > b->pl->n_bufs) {
    b->pl->n_bufs = b->depth;
  }
  return i;
}

static void buf_give(BUILD *b) { b->depth--; }

static void mix_gains(const DAW_MIXER *m, float *gl, float *gr) {
  udsp_pan_gains(m->pan, UDSP_PAN_BALANCE, gl, gr);
  *gl *= m->volume;
  *gr *= m->volume;
}

static const DAW_PLAN *sort_plan; /* qsort's: the build is the UI's */

static int by_id(const void *a, const void *b) {
  uint32_t x = sort_plan->inst[*(const uint32_t *)a].id;
  uint32_t y = sort_plan->inst[*(const uint32_t *)b].id;
  return x < y ? -1 : x > y;
}

/* the instance of a device (its id) in a plan, or NULL: a binary search,
 * realtime-safe */
static INST *find(const DAW_PLAN *pl, uint32_t id) {
  if (!pl->by_id) {
    return NULL;
  }
  size_t lo = 0, hi = pl->n_inst;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (pl->inst[pl->by_id[mid]].id < id) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  if (lo == pl->n_inst || pl->inst[pl->by_id[lo]].id != id) {
    return NULL;
  }
  return &pl->inst[pl->by_id[lo]];
}

/* prev's instance of d, if it can carry on as d's: the same type and
 * sample, not taken by another plan */
static INST *prev_inst(BUILD *b, const DAW_DEVICE *d) {
  INST *in = b->prev ? find(b->prev, d->id) : NULL;
  if (!in || in->type != d->type || in->data != d->data || in->given) {
    return NULL;
  }
  return in;
}

static int pending(BUILD *b, uint32_t inst, uint32_t param, float v) {
  DAW_PLAN *pl = b->pl;
  if (!grow(&pl->pending, &pl->cap_pending, pl->n_pending, sizeof(PENDING))) {
    return 0;
  }
  pl->pending[pl->n_pending++] = (PENDING){inst, param, v};
  return 1;
}

static int track_by_id(const DAW_PROJECT *p, uint32_t id) {
  for (size_t i = 0; id && i < p->n_tracks; i++) {
    if (p->tracks[i]->id == id) {
      return (int)i;
    }
  }
  return -1;
}

/* the buffers an instance's buses read and write: the main ones in
 * place, a routed aux input its source's tap, the rest the zero buffer
 * (inputs) or the discard one (outputs) */
static void buses(BUILD *b, INST *in, const DAW_DEVICE *d) {
  uint32_t ni, no;
  const DAW_BUS_INFO *bi = daw_device_inputs(d->type, &ni);
  const DAW_BUS_INFO *bo = daw_device_outputs(d->type, &no);
  if (ni > DAW_MAX_BUSES || no > DAW_MAX_BUSES) {
    fail(b, "a device declares too many buses");
    return;
  }
  in->n_in = ni;
  in->n_out = no;
  for (uint32_t i = 0; i < ni; i++) {
    if (bi[i].channels != 2) {
      fail(b, "a device's bus isn't stereo");
      return;
    }
    uint32_t buf = b->zero;
    if (bi[i].type == DAW_BUS_MAIN) {
      buf = BUF_MAIN;
    } else {
      const DAW_ROUTE *r = &d->input[i];
      int t = track_by_id(b->p, r->track);
      if (t >= 0) {
        buf = r->tap == DAW_TAP_POST_MIXER ? b->post_mix[t] : b->post_fx[t];
      }
    }
    in->in_buf[i] = buf;
    in->in[i] = (DAW_BUS){NULL, 2, buf != b->zero, 0};
  }
  for (uint32_t i = 0; i < no; i++) {
    if (bo[i].channels != 2) {
      fail(b, "a device's bus isn't stereo");
      return;
    }
    in->out[i] = (DAW_BUS){NULL, 2, i == 0, 0};
  }
}

static uint32_t instantiate(BUILD *b, const DAW_DEVICE *d) {
  DAW_PLAN *pl = b->pl;
  const DAW_DEVICE_TYPE *t = d->type;
  const uint32_t idx = (uint32_t)pl->n_inst;
  INST *old = prev_inst(b, d);
  const DAW_SETUP setup = {b->p->rate, DAW_MAX_BLOCK, b->host};
  float *params = malloc((t->n_params ? t->n_params : 1) * sizeof(float));
  void *st = old ? old->st : calloc(1, t->size(&setup));
  if (!params || !st ||
      !grow(&pl->inst, &pl->cap_inst, pl->n_inst, sizeof(INST))) {
    free(params);
    if (!old) {
      free(st);
    }
    fail(b, "out of memory");
    return 0;
  }
  memcpy(params, d->params, t->n_params * sizeof(float));
  pl->inst[idx] = (INST){
      .type = t, .st = st, .id = d->id, .data = d->data, .shadow = params};
  pl->n_inst++;
  buses(b, &pl->inst[idx], d);
  if (old) {
    pl->inst[idx].borrowed = 1;
    pl->inst[idx].from = (uint32_t)(old - b->prev->inst);
    old->given = 1; /* for this build's other lookups; undone on failure */
    pl->n_kept++;
    for (uint32_t i = 0; i < t->n_params; i++) {
      if (old->shadow[i] != params[i] && !pending(b, idx, i, params[i])) {
        fail(b, "out of memory");
      }
    }
    return idx;
  }
  t->init(st, &setup, d->data);
  for (uint32_t i = 0; i < t->n_params; i++) {
    t->set_param(st, i, params[i]);
  }
  return idx;
}

/* a rack's chains that play: unmuted, soloed if any is, and answering
 * the selector */
static int chain_plays(const DAW_DEVICE *rack, size_t i) {
  const DAW_CHAIN *c = rack->chains[i];
  int solo = 0;
  for (size_t k = 0; k < rack->n_chains; k++) {
    solo |= rack->chains[k]->mixer.solo;
  }
  const float sel = rack->params[DAW_RACK_SELECTOR];
  return !c->mixer.mute && (!solo || c->mixer.solo) && sel >= c->sel_lo &&
         sel <= c->sel_hi;
}

/* what reaches chain c of rack inside zone z: inside a pad that plays
 * another note, c's keys are matched against that note */
static ZONE zone_meet(BUILD *b, const DAW_DEVICE *rack, ZONE z,
                      const DAW_CHAIN *c) {
  if (z.play >= 0) {
    if (z.play < c->key_lo || z.play > c->key_hi) {
      z.key_lo = 1;
      z.key_hi = 0; /* nothing gets in */
    }
  } else {
    z.key_lo = c->key_lo > z.key_lo ? c->key_lo : z.key_lo;
    z.key_hi = c->key_hi < z.key_hi ? c->key_hi : z.key_hi;
  }
  z.vel_lo = c->vel_lo > z.vel_lo ? c->vel_lo : z.vel_lo;
  z.vel_hi = c->vel_hi < z.vel_hi ? c->vel_hi : z.vel_hi;
  if (c->play_note >= 0 && c->play_note <= 127) {
    z.play = c->play_note;
  }
  if (c->choke) {
    z.rack = rack->id;
    z.choke = c->choke;
    z.pad = ++b->pads;
  }
  return z;
}

static void build_chain(BUILD *b, const DAW_CHAIN *c, uint32_t buf,
                        uint32_t track, ZONE z);

static void build_rack(BUILD *b, const DAW_DEVICE *d, uint32_t buf,
                       uint32_t track, ZONE z) {
  const int instrument = strcmp(d->type->id, DAW_INSTRUMENT_RACK) == 0 ||
                         strcmp(d->type->id, DAW_DRUM_RACK) == 0;
  /* an effect rack's chains each take a copy of what came in */
  uint32_t in = 0;
  if (!instrument) {
    in = buf_take(b);
    emit(b, (OP){.kind = OP_COPY, .dst = in, .src = buf});
  }
  emit(b, (OP){.kind = OP_CLEAR, .dst = buf});
  for (size_t i = 0; i < d->n_chains; i++) {
    if (!chain_plays(d, i)) {
      continue;
    }
    const DAW_CHAIN *c = d->chains[i];
    uint32_t cb = buf_take(b);
    if (instrument) {
      emit(b, (OP){.kind = OP_CLEAR, .dst = cb});
    } else {
      emit(b, (OP){.kind = OP_COPY, .dst = cb, .src = in});
    }
    build_chain(b, c, cb, track, zone_meet(b, d, z, c));
    float gl, gr;
    mix_gains(&c->mixer, &gl, &gr);
    emit(b, (OP){.kind = OP_MIX, .dst = buf, .src = cb, .gl = gl, .gr = gr});
    buf_give(b);
  }
  if (!instrument) {
    buf_give(b);
  }
}

static void build_chain(BUILD *b, const DAW_CHAIN *c, uint32_t buf,
                        uint32_t track, ZONE z) {
  for (size_t i = 0; i < c->n_devices && !b->failed; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->bypass) {
      continue;
    }
    if (d->type->role == DAW_ROLE_RACK) {
      build_rack(b, d, buf, track, z);
      continue;
    }
    uint32_t inst = instantiate(b, d);
    if (b->failed) {
      return;
    }
    if (d->type->role == DAW_ROLE_INSTRUMENT) {
      DAW_PLAN *pl = b->pl;
      if (!grow(&pl->targets, &pl->cap_targets, pl->n_targets,
                sizeof(TARGET))) {
        fail(b, "out of memory");
        return;
      }
      pl->targets[pl->n_targets++] =
          (TARGET){track,    inst,   z.key_lo, z.key_hi, z.vel_lo,
                   z.vel_hi, z.play, z.rack,   z.choke,  z.pad};
    }
    emit(b, (OP){.kind = OP_DEVICE, .dst = buf, .inst = inst});
  }
}

/* t or anything inside it (a group's children, theirs, ...) is soloed */
static int solo_below(const DAW_PROJECT *p, int t) {
  if (p->tracks[t]->chain.mixer.solo) {
    return 1;
  }
  for (size_t i = (size_t)t + 1; i < p->n_tracks; i++) {
    if (p->tracks[i]->parent == t && solo_below(p, (int)i)) {
      return 1;
    }
  }
  return 0;
}

static int track_plays(const BUILD *b, int t) {
  const DAW_PROJECT *p = b->p;
  if (p->tracks[t]->chain.mixer.mute) {
    return 0;
  }
  if (!b->solo_any || solo_below(p, t)) {
    return 1;
  }
  /* a soloed group plays its children */
  for (int g = p->tracks[t]->parent; g >= 0; g = p->tracks[g]->parent) {
    if (p->tracks[g]->chain.mixer.solo) {
      return 1;
    }
  }
  return 0;
}

static const ZONE ALL = {0, 127, 0.0f, 1.0f, -1, 0, 0, 0};

static void build_children(BUILD *b, int group, uint32_t buf);

/* track i's devices into buf: a group's children summed first */
static void build_track(BUILD *b, int i, uint32_t buf) {
  const DAW_TRACK *t = b->p->tracks[i];
  if (t->kind == DAW_TRACK_GROUP) {
    build_children(b, i, buf);
  } else {
    emit(b, (OP){.kind = OP_CLEAR, .dst = buf});
  }
  build_chain(b, &t->chain, buf, (uint32_t)i, ALL);
}

/* the tracks inside group (-1: the master) summed into buf */
static void build_children(BUILD *b, int group, uint32_t buf) {
  const DAW_PROJECT *p = b->p;
  emit(b, (OP){.kind = OP_CLEAR, .dst = buf});
  for (size_t i = 0; i < p->n_tracks && !b->failed; i++) {
    const DAW_TRACK *t = p->tracks[i];
    if (t->parent != group || !track_plays(b, (int)i)) {
      continue;
    }
    /* a sidechain's source was built ahead, into a buffer of its own */
    const int ahead = b->post_fx[i] != BUF_NONE;
    uint32_t tb = ahead ? b->post_fx[i] : buf_take(b);
    if (!ahead) {
      build_track(b, (int)i, tb);
    }
    float gl, gr;
    mix_gains(&t->chain.mixer, &gl, &gr);
    emit(b, (OP){.kind = OP_METER,
                 .src = tb,
                 .inst = 1 + (uint32_t)i,
                 .gl = gl,
                 .gr = gr});
    emit(b, (OP){.kind = OP_MIX, .dst = buf, .src = tb, .gl = gl, .gr = gr});
    if (!ahead) {
      buf_give(b);
    }
  }
}

/* --- sidechains -----------------------------------------------------------
 * A track a device reads through an aux input is built ahead of
 * everything, into a buffer of its own that lives the whole process
 * (Post FX; Post Mixer is a scaled copy), and where it sits in its
 * group the buffer is just summed in. Ahead means in dependency order:
 * before a track tapped by its own chain or its children's, before a
 * group whose child it is; a loop fails the build. */

/* t is s or inside it */
static int inside(const DAW_PROJECT *p, int t, int s) {
  for (; t >= 0; t = p->tracks[t]->parent) {
    if (t == s) {
      return 1;
    }
  }
  return 0;
}

static void collect(BUILD *b, const DAW_CHAIN *c, int owner) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    for (size_t k = 0; k < d->n_chains; k++) {
      collect(b, d->chains[k], owner);
    }
    if (d->bypass) {
      continue;
    }
    uint32_t n;
    const DAW_BUS_INFO *bi = daw_device_inputs(d->type, &n);
    for (uint32_t k = 0; k < n && k < DAW_MAX_BUSES; k++) {
      if (bi[k].type != DAW_BUS_AUX) {
        continue;
      }
      b->zero = 0; /* wanted: numbered below */
      int src = track_by_id(b->p, d->input[k].track);
      if (src < 0) {
        continue;
      }
      b->tapped[src] |= (uint8_t)(1u << d->input[k].tap);
      if (!grow(&b->uses, &b->cap_uses, b->n_uses, sizeof(USE))) {
        fail(b, "out of memory");
        return;
      }
      b->uses[b->n_uses++] = (USE){owner, src};
    }
  }
}

static void prebuild(BUILD *b, int s) {
  const DAW_PROJECT *p = b->p;
  if (b->state[s] == 2 || b->failed) {
    return;
  }
  if (b->state[s] == 1) {
    fail(b, "a sidechain loop: a track keys a device it feeds");
    return;
  }
  b->state[s] = 1;
  for (size_t u = 0; u < b->n_uses; u++) {
    if (inside(p, b->uses[u].owner, s)) {
      prebuild(b, b->uses[u].src);
    }
  }
  for (size_t t = 0; t < p->n_tracks; t++) {
    if (b->tapped[t] && (int)t != s && inside(p, (int)t, s)) {
      prebuild(b, (int)t);
    }
  }
  if (b->failed) {
    return;
  }
  build_track(b, s, b->post_fx[s]);
  b->state[s] = 2;
  const uint32_t q = b->post_mix[s];
  if (q != BUF_NONE) {
    float gl, gr;
    mix_gains(&p->tracks[s]->chain.mixer, &gl, &gr);
    if (!track_plays(b, s)) {
      emit(b, (OP){.kind = OP_CLEAR, .dst = q});
    } else {
      emit(b, (OP){.kind = OP_COPY, .dst = q, .src = b->post_fx[s]});
      emit(b, (OP){.kind = OP_SCALE, .dst = q, .gl = gl, .gr = gr});
    }
  }
}

/* the routes found, their buffers numbered from 0 (the zero buffer, the
 * discard one, then each tap's), the stack's start after them */
static int sidechains(BUILD *b) {
  const DAW_PROJECT *p = b->p;
  const size_t n = p->n_tracks ? p->n_tracks : 1;
  b->tapped = calloc(n, 1);
  b->state = calloc(n, 1);
  b->post_fx = malloc(n * sizeof(uint32_t));
  b->post_mix = malloc(n * sizeof(uint32_t));
  if (!b->tapped || !b->state || !b->post_fx || !b->post_mix) {
    fail(b, "out of memory");
    return 0;
  }
  b->zero = BUF_NONE;
  for (size_t i = 0; i < p->n_tracks; i++) {
    collect(b, &p->tracks[i]->chain, (int)i);
  }
  collect(b, &p->master, -1);
  uint32_t next = 0;
  if (b->zero != BUF_NONE) {
    b->zero = next++;
  }
  /* an output past the main one is written somewhere and dropped */
  b->pl->discard = BUF_NONE;
  for (size_t i = 0; daw_device_type_at(i); i++) {
    uint32_t no;
    daw_device_outputs(daw_device_type_at(i), &no);
    if (no > 1 && b->pl->discard == BUF_NONE) {
      b->pl->discard = next++;
    }
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    b->post_fx[i] = b->tapped[i] ? next++ : BUF_NONE;
    b->post_mix[i] =
        b->tapped[i] & (1u << DAW_TAP_POST_MIXER) ? next++ : BUF_NONE;
  }
  b->depth = b->pl->n_bufs = next;
  return !b->failed;
}

static int check_tree(const DAW_PROJECT *p, BUILD *b) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    int parent = p->tracks[i]->parent;
    if (parent >= (int)i ||
        (parent >= 0 && p->tracks[parent]->kind != DAW_TRACK_GROUP)) {
      fail(b, "a track's parent isn't a group track before it");
      return 0;
    }
  }
  return 1;
}

/* the instances by id (find), and their event queues */
static int finish(DAW_PLAN *pl) {
  size_t n = pl->n_inst ? pl->n_inst : 1, params = 0;
  for (size_t i = 0; i < pl->n_inst; i++) {
    uint32_t np = pl->inst[i].type->n_params;
    pl->inst[i].param_cap = np > PARAM_QUEUE_MIN ? np : PARAM_QUEUE_MIN;
    params += pl->inst[i].param_cap;
  }
  pl->by_id = malloc(n * sizeof(uint32_t));
  pl->note_q = malloc(n * NOTE_QUEUE * sizeof(DAW_NOTE_AT));
  pl->param_q = malloc((params ? params : 1) * sizeof(DAW_PARAM_AT));
  if (!pl->by_id || !pl->note_q || !pl->param_q) {
    return 0;
  }
  DAW_PARAM_AT *pq = pl->param_q;
  for (size_t i = 0; i < pl->n_inst; i++) {
    pl->by_id[i] = (uint32_t)i;
    pl->inst[i].notes = pl->note_q + i * NOTE_QUEUE;
    pl->inst[i].params = pq;
    pq += pl->inst[i].param_cap;
  }
  sort_plan = pl;
  qsort(pl->by_id, pl->n_inst, sizeof(uint32_t), by_id);
  return 1;
}

DAW_PLAN *daw_plan_build(const DAW_PROJECT *p, DAW_PLAN *prev, char *err,
                         size_t errlen) {
  return daw_plan_build_host(p, prev, NULL, err, errlen);
}

DAW_PLAN *daw_plan_build_host(const DAW_PROJECT *p, DAW_PLAN *prev,
                              const struct DAW_HOST *host, char *err,
                              size_t errlen) {
  DAW_PLAN *pl = calloc(1, sizeof(*pl));
  BUILD b = {.p = p,
             .pl = pl,
             .err = err,
             .errlen = errlen,
             .prev = prev,
             .host = host};
  if (!pl) {
    if (errlen) {
      snprintf(err, errlen, "out of memory");
    }
    return NULL;
  }
  if (check_tree(p, &b) && sidechains(&b)) {
    for (size_t i = 0; i < p->n_tracks; i++) {
      b.solo_any |= p->tracks[i]->chain.mixer.solo;
    }
    for (size_t i = 0; i < p->n_tracks; i++) {
      if (b.tapped[i]) {
        prebuild(&b, (int)i);
      }
    }
    uint32_t master = buf_take(&b);
    pl->master = master;
    build_children(&b, -1, master);
    build_chain(&b, &p->master, master, UINT32_MAX, ALL);
    float gl, gr;
    mix_gains(&p->master.mixer, &gl, &gr);
    if (gl != 1.0f || gr != 1.0f) {
      emit(&b, (OP){.kind = OP_SCALE, .dst = master, .gl = gl, .gr = gr});
    }
    emit(&b, (OP){.kind = OP_METER, .src = master, .gl = 1.0f, .gr = 1.0f});
  }
  if (!b.failed) {
    pl->n_meters = p->n_tracks + 1;
    pl->bufs = calloc((size_t)pl->n_bufs * DAW_MAX_BLOCK * 2, sizeof(float));
    pl->meters = calloc(pl->n_meters * DAW_METER_VALUES, sizeof(float));
    if (!pl->bufs || !pl->meters || !finish(pl)) {
      fail(&b, "out of memory");
    }
  }
  /* the kept instances become this plan's, or go back to prev */
  for (size_t i = 0; i < pl->n_inst; i++) {
    if (pl->inst[i].borrowed) {
      prev->inst[pl->inst[i].from].given = !b.failed;
      pl->inst[i].borrowed = b.failed;
    }
  }
  free(b.tapped);
  free(b.state);
  free(b.post_fx);
  free(b.post_mix);
  free(b.uses);
  if (b.failed) {
    daw_plan_free(pl);
    return NULL;
  }
  return pl;
}

void daw_plan_free(DAW_PLAN *pl) {
  if (!pl) {
    return;
  }
  for (size_t i = 0; i < pl->n_inst; i++) {
    if (!pl->inst[i].borrowed && !pl->inst[i].given) {
      if (pl->inst[i].type->fini) {
        pl->inst[i].type->fini(pl->inst[i].st);
      }
      free(pl->inst[i].st);
    }
    free(pl->inst[i].shadow);
  }
  free(pl->inst);
  free(pl->by_id);
  free(pl->note_q);
  free(pl->param_q);
  free(pl->ops);
  free(pl->targets);
  free(pl->bufs);
  free(pl->pending);
  free(pl->meters);
  free(pl);
}

/* a change for the instance's next block, at its start; a later change
 * to the same parameter replaces the one queued */
static void queue_param(DAW_PLAN *pl, INST *in, uint32_t index, float v) {
  for (uint32_t i = 0; i < in->n_params; i++) {
    if (in->params[i].index == index) {
      in->params[i].value = v;
      return;
    }
  }
  if (in->n_params == in->param_cap) {
    pl->dropped++;
    return;
  }
  in->params[in->n_params++] = (DAW_PARAM_AT){0, index, v};
}

void daw_plan_start(DAW_PLAN *pl) {
  for (size_t i = 0; i < pl->n_pending; i++) {
    const PENDING *q = &pl->pending[i];
    queue_param(pl, &pl->inst[q->inst], q->param, q->v);
  }
  pl->n_pending = 0;
}

int daw_plan_param(DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                   float value) {
  INST *in = find(pl, device_id);
  if (!in || index >= in->type->n_params) {
    return 0;
  }
  queue_param(pl, in, index, daw_param_clamp(&in->type->params[index], value));
  return 1;
}

void daw_plan_controller(DAW_PLAN *pl, size_t track, uint32_t controller,
                         float value) {
  for (size_t i = 0; i < pl->n_targets; i++) {
    const TARGET *t = &pl->targets[i];
    INST *in = &pl->inst[t->inst];
    int k = t->track == track && in->type->midi_param
                ? in->type->midi_param(controller)
                : -1;
    /* an instrument behind several zones of one track: the same change */
    if (k >= 0 && (uint32_t)k < in->type->n_params) {
      queue_param(pl, in, (uint32_t)k,
                  daw_param_clamp(&in->type->params[k], value));
    }
  }
}

void daw_plan_shadow(DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                     float value) {
  INST *in = find(pl, device_id);
  if (in && index < in->type->n_params) {
    in->shadow[index] = daw_param_clamp(&in->type->params[index], value);
  }
}

uint32_t daw_plan_dropped(const DAW_PLAN *pl) { return pl->dropped; }

void daw_transport_at(DAW_TRANSPORT *t, const DAW_TEMPO_MAP *m, uint32_t rate,
                      int64_t frame, int playing) {
  const int64_t tick = daw_tempo_map_tick(m, frame);
  const DAW_TEMPO_SEG *s = daw_tempo_map_at(m, tick);
  t->rate = rate;
  t->playing = (uint32_t)playing;
  t->frame = frame;
  t->beat = (double)tick / DAW_PPQN;
  /* frames per beat = PPQN * num / den */
  t->bpm = s->rate.num ? (double)rate * 60.0 * (double)s->rate.den /
                             ((double)s->rate.num * DAW_PPQN)
                       : 0.0;
  t->beats_per_bar = s->beats_per_bar;
}

static void meter(float *m, const float *src, size_t n, float gl, float gr) {
  float pl = m[DAW_METER_PEAK_L], pr = m[DAW_METER_PEAK_R];
  float sl = 0.0f, sr = 0.0f;
  for (size_t k = 0; k < n; k += 2) {
    float l = src[k] * gl, r = src[k + 1] * gr;
    pl = fabsf(l) > pl ? fabsf(l) : pl;
    pr = fabsf(r) > pr ? fabsf(r) : pr;
    sl += l * l;
    sr += r * r;
  }
  m[DAW_METER_PEAK_L] = pl;
  m[DAW_METER_PEAK_R] = pr;
  m[DAW_METER_SQ_L] += sl;
  m[DAW_METER_SQ_R] += sr;
}

const float *daw_plan_meters(const DAW_PLAN *pl, size_t *n) {
  *n = pl->n_meters;
  return pl->meters;
}

void daw_plan_meters_reset(DAW_PLAN *pl) {
  memset(pl->meters, 0, pl->n_meters * DAW_METER_VALUES * sizeof(float));
}

static void queue_note(DAW_PLAN *pl, uint32_t inst, DAW_NOTE_EVENT ev) {
  INST *in = &pl->inst[inst];
  if (in->n_notes == NOTE_QUEUE) {
    pl->dropped++;
    return;
  }
  in->notes[in->n_notes++] = (DAW_NOTE_AT){0, ev};
}

/* a note on in t's pad: the other pads of its choke group stopped */
static void choke(DAW_PLAN *pl, const TARGET *t) {
  for (size_t i = 0; i < pl->n_targets; i++) {
    const TARGET *u = &pl->targets[i];
    if (u->track == t->track && u->rack == t->rack && u->choke == t->choke &&
        u->pad != t->pad) {
      queue_note(pl, u->inst, (DAW_NOTE_EVENT){DAW_NOTE_CHOKE, 0, 0.0f});
    }
  }
}

void daw_plan_note(DAW_PLAN *pl, size_t track, const DAW_NOTE_EVENT *ev) {
  for (size_t i = 0; i < pl->n_targets; i++) {
    const TARGET *t = &pl->targets[i];
    if (t->track != track || ev->pitch < t->key_lo || ev->pitch > t->key_hi) {
      continue;
    }
    /* an off goes wherever its key could have gone: the voice knows
     * whether it holds that note */
    if (ev->on && (ev->velocity < t->vel_lo || ev->velocity > t->vel_hi)) {
      continue;
    }
    if (ev->on == 1 && t->choke) {
      choke(pl, t);
    }
    DAW_NOTE_EVENT e = *ev;
    if (t->play >= 0) {
      e.pitch = (uint8_t)t->play;
    }
    queue_note(pl, t->inst, e);
  }
}

void daw_plan_process(DAW_PLAN *pl, float *out, uint32_t frames,
                      const DAW_TRANSPORT *transport) {
  const size_t stride = (size_t)DAW_MAX_BLOCK * 2;
  const size_t n = (size_t)frames * 2;
  for (size_t i = 0; i < pl->n_ops; i++) {
    const OP *op = &pl->ops[i];
    float *dst = pl->bufs + op->dst * stride;
    const float *src = pl->bufs + op->src * stride;
    switch (op->kind) {
    case OP_CLEAR:
      memset(dst, 0, n * sizeof(float));
      break;
    case OP_COPY:
      memcpy(dst, src, n * sizeof(float));
      break;
    case OP_DEVICE: {
      INST *in = &pl->inst[op->inst];
      for (uint32_t k = 0; k < in->n_in; k++) {
        const uint32_t b = in->in_buf[k];
        in->in[k].data = b == BUF_MAIN ? dst : pl->bufs + b * stride;
      }
      for (uint32_t k = 0; k < in->n_out; k++) {
        in->out[k].data = k == 0 ? dst : pl->bufs + pl->discard * stride;
      }
      const DAW_PROCESS pr = {dst,        frames,       in->notes, in->n_notes,
                              in->params, in->n_params, transport, in->in,
                              in->n_in,   in->out,      in->n_out};
      in->type->process(in->st, &pr);
      in->n_notes = in->n_params = 0;
      break;
    }
    case OP_MIX:
      if (op->gl == op->gr) {
        udsp_mix_add(dst, src, n, op->gl);
      } else {
        for (size_t k = 0; k < n; k += 2) {
          dst[k] += src[k] * op->gl;
          dst[k + 1] += src[k + 1] * op->gr;
        }
      }
      break;
    case OP_SCALE:
      udsp_gain_stereo(dst, frames, op->gl, op->gr);
      break;
    case OP_METER:
      meter(pl->meters + (size_t)op->inst * DAW_METER_VALUES, src, n, op->gl,
            op->gr);
      break;
    }
  }
  memcpy(out, pl->bufs + pl->master * stride, n * sizeof(float));
}

size_t daw_plan_ops(const DAW_PLAN *pl) { return pl->n_ops; }
size_t daw_plan_buffers(const DAW_PLAN *pl) { return pl->n_bufs; }
size_t daw_plan_instances(const DAW_PLAN *pl) { return pl->n_inst; }
size_t daw_plan_kept(const DAW_PLAN *pl) { return pl->n_kept; }

const void *daw_plan_state(const DAW_PLAN *pl, uint32_t device_id) {
  for (size_t i = 0; i < pl->n_inst; i++) {
    if (pl->inst[i].id == device_id) {
      return pl->inst[i].st;
    }
  }
  return NULL;
}
