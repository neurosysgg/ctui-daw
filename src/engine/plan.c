#include "plan.h"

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
} OP_KIND;

typedef struct {
  OP_KIND kind;
  uint32_t dst, src;
  uint32_t inst; /* OP_DEVICE */
  float gl, gr;
} OP;

typedef struct {
  const DAW_DEVICE_TYPE *type;
  void *st;
} INST;

/* an instrument a track's notes reach, through the zones on the way */
typedef struct {
  uint32_t track;
  uint32_t inst;
  uint8_t key_lo, key_hi;
  float vel_lo, vel_hi;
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
};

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
} BUILD;

typedef struct {
  uint8_t key_lo, key_hi;
  float vel_lo, vel_hi;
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

static uint32_t instantiate(BUILD *b, const DAW_DEVICE *d) {
  DAW_PLAN *pl = b->pl;
  const DAW_DEVICE_TYPE *t = d->type;
  void *st = calloc(1, t->size(b->p->rate));
  if (!st || !grow(&pl->inst, &pl->cap_inst, pl->n_inst, sizeof(INST))) {
    free(st);
    fail(b, "out of memory");
    return 0;
  }
  t->init(st, b->p->rate, d->sample);
  for (uint32_t i = 0; i < t->n_params; i++) {
    t->set_param(st, i, d->params[i]);
  }
  pl->inst[pl->n_inst] = (INST){t, st};
  return (uint32_t)pl->n_inst++;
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

static ZONE zone_meet(ZONE z, const DAW_CHAIN *c) {
  z.key_lo = c->key_lo > z.key_lo ? c->key_lo : z.key_lo;
  z.key_hi = c->key_hi < z.key_hi ? c->key_hi : z.key_hi;
  z.vel_lo = c->vel_lo > z.vel_lo ? c->vel_lo : z.vel_lo;
  z.vel_hi = c->vel_hi < z.vel_hi ? c->vel_hi : z.vel_hi;
  return z;
}

static void build_chain(BUILD *b, const DAW_CHAIN *c, uint32_t buf,
                        uint32_t track, ZONE z);

static void build_rack(BUILD *b, const DAW_DEVICE *d, uint32_t buf,
                       uint32_t track, ZONE z) {
  const int instrument = strcmp(d->type->id, DAW_INSTRUMENT_RACK) == 0;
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
    build_chain(b, c, cb, track, zone_meet(z, c));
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
          (TARGET){track, inst, z.key_lo, z.key_hi, z.vel_lo, z.vel_hi};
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

static const ZONE ALL = {0, 127, 0.0f, 1.0f};

/* the tracks inside group (-1: the master) summed into buf */
static void build_children(BUILD *b, int group, uint32_t buf) {
  const DAW_PROJECT *p = b->p;
  emit(b, (OP){.kind = OP_CLEAR, .dst = buf});
  for (size_t i = 0; i < p->n_tracks && !b->failed; i++) {
    const DAW_TRACK *t = p->tracks[i];
    if (t->parent != group || !track_plays(b, (int)i)) {
      continue;
    }
    uint32_t tb = buf_take(b);
    if (t->kind == DAW_TRACK_GROUP) {
      build_children(b, (int)i, tb);
    } else {
      emit(b, (OP){.kind = OP_CLEAR, .dst = tb});
    }
    build_chain(b, &t->chain, tb, (uint32_t)i, ALL);
    float gl, gr;
    mix_gains(&t->chain.mixer, &gl, &gr);
    emit(b, (OP){.kind = OP_MIX, .dst = buf, .src = tb, .gl = gl, .gr = gr});
    buf_give(b);
  }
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

DAW_PLAN *daw_plan_build(const DAW_PROJECT *p, char *err, size_t errlen) {
  DAW_PLAN *pl = calloc(1, sizeof(*pl));
  BUILD b = {p, pl, 0, 0, err, errlen, 0};
  if (!pl) {
    if (errlen) {
      snprintf(err, errlen, "out of memory");
    }
    return NULL;
  }
  if (check_tree(p, &b)) {
    for (size_t i = 0; i < p->n_tracks; i++) {
      b.solo_any |= p->tracks[i]->chain.mixer.solo;
    }
    uint32_t master = buf_take(&b);
    build_children(&b, -1, master);
    build_chain(&b, &p->master, master, UINT32_MAX, ALL);
    float gl, gr;
    mix_gains(&p->master.mixer, &gl, &gr);
    if (gl != 1.0f || gr != 1.0f) {
      emit(&b, (OP){.kind = OP_SCALE, .dst = master, .gl = gl, .gr = gr});
    }
  }
  if (!b.failed) {
    pl->bufs = calloc((size_t)pl->n_bufs * DAW_MAX_BLOCK * 2, sizeof(float));
    if (!pl->bufs) {
      fail(&b, "out of memory");
    }
  }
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
    free(pl->inst[i].st);
  }
  free(pl->inst);
  free(pl->ops);
  free(pl->targets);
  free(pl->bufs);
  free(pl);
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
    const INST *in = &pl->inst[t->inst];
    in->type->note(in->st, ev);
  }
}

void daw_plan_process(DAW_PLAN *pl, float *out, uint32_t frames) {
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
      const INST *in = &pl->inst[op->inst];
      in->type->process(in->st, dst, frames);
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
    }
  }
  memcpy(out, pl->bufs, n * sizeof(float));
}

size_t daw_plan_ops(const DAW_PLAN *pl) { return pl->n_ops; }
size_t daw_plan_buffers(const DAW_PLAN *pl) { return pl->n_bufs; }
size_t daw_plan_instances(const DAW_PLAN *pl) { return pl->n_inst; }
