#include "plan.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "automation.h"
#include "clips.h"
#include "control.h"
#include "gain.h"
#include "smooth.h"
#include "stream.h"

typedef enum {
  OP_CLEAR,  /* dst = 0 */
  OP_COPY,   /* dst = src */
  OP_DEVICE, /* process dst */
  OP_MIX,    /* dst += src * (gl, gr) */
  OP_SCALE,  /* dst *= (gl, gr) */
  OP_METER,  /* meters[inst] takes src * (gl, gr) */
  OP_AUDIO,  /* dst = audio[inst]'s clips (clips.h) */
  OP_STEM,   /* stems[inst] += src * (gl, gr), when a stem's wanted (d5d) */
} OP_KIND;

/* OP_MIX's, OP_SCALE's and OP_METER's gains: (gl, gr), or a fader's
 * live ones (GAIN, by index) -- times a second's (a post-fader send: the
 * send's and the fader's) */
typedef struct {
  OP_KIND kind;
  uint32_t dst, src;
  uint32_t inst; /* OP_DEVICE's instance, OP_METER's meter */
  float gl, gr;
  uint32_t gain, gain2; /* 1 + a GAIN's index; 0: gl, gr / none */
} OP;

/* a track's or the master's fader and pan, live (d5a): the gains its
 * ops take, gliding GLIDE_MS to a value set while it plays; while they
 * glide, a process's gains frame by frame (ramp: left, then right) */
#define GLIDE_MS 20
typedef struct {
  uint32_t track_id; /* 0 the master */
  uint32_t which;    /* 0 its fader and pan, 1 + k its send k (d5b) */
  float volume, pan; /* a fader's, the gains made of them (d5c's lanes
                      * move one alone) */
  UDSP_SMOOTH l, r;
  float *ramp; /* DAW_MAX_BLOCK * 2 */
  int moving;  /* this process's: ramp holds its gains */
} GAIN;

/* an automation lane (d5c), compiled: its points in frames, what it
 * moves -- a device's parameter (by id: an instance's or a rack's, as
 * daw_plan_param), or a track's fader, pan or send (its GAIN) -- and the
 * plain value last given (it's given again only when it changes) */
typedef struct {
  int mixer;
  uint32_t device, param;
  uint32_t gain; /* the mixer's: 1 + its GAIN */
  const DAW_PARAM_INFO *info;
  int64_t *frame;
  float *value, *curve;
  size_t n;
  float last;
  int given;
} AUTO;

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
  float *live;      /* what it was last told (the realtime side's copy) */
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

/* an audio track's clips: its regions (this plan's) and its player (the
 * realtime state, kept from plan to plan as an instance is); its input
 * (the slots its channels come in on, -1 none), monitored and armed as
 * the track says, metered as input meter `track` (its index) */
typedef struct {
  uint32_t track_id, track;
  int slot[2];
  DAW_MONITOR monitor;
  int arm;
  DAW_AUDIO_REGION *regions;
  size_t n;
  DAW_CLIP_PLAYER *st;
  uint32_t from; /* borrowed: its index in prev */
  int borrowed, given;
} AUDIO;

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

/* Macros and learned controllers (control.h), compiled. Racks aren't
 * instances: each has its values here, the realtime side's (a note's
 * toggle flips from them), and its mappings, a range of maps[]. A
 * target is an instance or a rack (a macro on an inner rack's macro, or
 * on its own rack's selector), by index. */
typedef struct {
  uint32_t id;
  const DAW_DEVICE_TYPE *type;
  float live[DAW_RACK_MACRO(DAW_MACROS)];
  uint32_t map0, n_maps;
} RACK;

typedef struct {
  uint32_t target, param, macro;
  int to_rack;
  float min, max;
  const DAW_PARAM_INFO *info;
} MAP;

typedef struct {
  DAW_LEARN l; /* its own msb: the realtime side's */
  uint32_t target;
  int to_rack;
  const DAW_PARAM_INFO *info;
} LEARN;

/* a macro's fan-out to do: a rack's parameter set */
typedef struct {
  uint32_t rack, index;
  float v;
} WORK;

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
  RACK *racks;      /* by id */
  size_t n_racks;
  MAP *maps;
  size_t n_maps;
  LEARN *learn;
  size_t n_learn;
  WORK *work; /* n_maps + 1: every macro's fan-out at once fits */
  AUDIO *audio;
  size_t n_audio, cap_audio;
  GAIN *gains;
  size_t n_gains, cap_gains;
  /* the stems the next process writes (d5d): a buffer per track (its
   * index), NULL none */
  float *const *stems;
  size_t n_stems;
  AUTO *autos; /* the automation lanes (d5c) */
  size_t n_autos, cap_autos;
  float *ramps;
  float *ramp2; /* two gliding gains' products: DAW_MAX_BLOCK * 2 */
  /* the inputs' frames for the next process (daw_plan_inputs), and each
   * track's input peaks (left, right) since the last reset */
  const float *in[DAW_PLAN_INPUTS];
  float *in_meters;
  size_t n_in_meters;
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
  /* the return tracks' inputs (d5b): a buffer each the whole process,
   * the sends summed into it; their tracks' first index */
  uint32_t ret_in[DAW_SENDS];
  int n_ret, first_ret;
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

static void pan_gains(float volume, float pan, float *gl, float *gr) {
  udsp_pan_gains(pan, UDSP_PAN_BALANCE, gl, gr);
  *gl *= volume;
  *gr *= volume;
}

static void mix_gains(const DAW_MIXER *m, float *gl, float *gr) {
  pan_gains(m->volume, m->pan, gl, gr);
}

/* track_id's live gains (0: the master's) -- its fader's (which 0, from
 * m's volume and pan), or its send k's (which 1 + k) -- : 1 + its index
 * (OP.gain), made the first time */
static uint32_t gain_of(BUILD *b, uint32_t track_id, uint32_t which,
                        const DAW_MIXER *m) {
  DAW_PLAN *pl = b->pl;
  for (size_t i = 0; i < pl->n_gains; i++) {
    if (pl->gains[i].track_id == track_id && pl->gains[i].which == which) {
      return 1 + (uint32_t)i;
    }
  }
  if (!grow(&pl->gains, &pl->cap_gains, pl->n_gains, sizeof(GAIN))) {
    fail(b, "out of memory");
    return 0;
  }
  float gl, gr;
  if (which) {
    gl = gr = m->send[which - 1];
  } else {
    mix_gains(m, &gl, &gr);
  }
  const uint32_t glide = b->p->rate * GLIDE_MS / 1000;
  GAIN *g = &pl->gains[pl->n_gains];
  *g = (GAIN){
      .track_id = track_id, .which = which, .volume = m->volume, .pan = m->pan};
  udsp_smooth_init(&g->l, gl, glide);
  udsp_smooth_init(&g->r, gr, glide);
  return 1 + (uint32_t)pl->n_gains++;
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
  const DAW_SETUP setup = {b->p->rate, DAW_MAX_BLOCK, b->host, t};
  float *params = malloc((t->n_params ? t->n_params : 1) * sizeof(float));
  float *live = malloc((t->n_params ? t->n_params : 1) * sizeof(float));
  void *st = old ? old->st : calloc(1, t->size(&setup));
  if (!params || !live || !st ||
      !grow(&pl->inst, &pl->cap_inst, pl->n_inst, sizeof(INST))) {
    free(params);
    free(live);
    if (!old) {
      free(st);
    }
    fail(b, "out of memory");
    return 0;
  }
  memcpy(params, d->params, t->n_params * sizeof(float));
  memcpy(live, d->params, t->n_params * sizeof(float));
  pl->inst[idx] = (INST){.type = t,
                         .st = st,
                         .id = d->id,
                         .data = d->data,
                         .shadow = params,
                         .live = live};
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
  /* its returns' inputs (a drum rack's, d5b), its chains' sends summed */
  uint32_t rin[DAW_SENDS];
  const size_t n_ret = d->n_returns < DAW_SENDS ? d->n_returns : DAW_SENDS;
  for (size_t k = 0; k < n_ret; k++) {
    rin[k] = buf_take(b);
    emit(b, (OP){.kind = OP_CLEAR, .dst = rin[k]});
  }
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
    for (size_t k = 0; k < n_ret; k++) {
      const float s = c->mixer.send[k];
      if (s > 0.0f) {
        const int pre = d->returns[k]->pre;
        emit(b, (OP){.kind = OP_MIX,
                     .dst = rin[k],
                     .src = cb,
                     .gl = pre ? s : gl * s,
                     .gr = pre ? s : gr * s});
      }
    }
    emit(b, (OP){.kind = OP_MIX, .dst = buf, .src = cb, .gl = gl, .gr = gr});
    buf_give(b);
  }
  /* the returns after every chain, into the rack's output */
  for (size_t k = 0; k < n_ret && !b->failed; k++) {
    const DAW_CHAIN *r = d->returns[k];
    if (r->mixer.mute) {
      continue;
    }
    build_chain(b, r, rin[k], track, z);
    float gl, gr;
    mix_gains(&r->mixer, &gl, &gr);
    emit(b,
         (OP){.kind = OP_MIX, .dst = buf, .src = rin[k], .gl = gl, .gr = gr});
  }
  for (size_t k = 0; k < n_ret; k++) {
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
  if (p->tracks[t]->kind == DAW_TRACK_RETURN &&
      !p->tracks[t]->chain.mixer.solo) {
    return 1; /* a solo leaves the returns playing (Ableton's) */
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

/* an audio track's clips into buf, prev's player carrying on */
static void build_audio(BUILD *b, int i, uint32_t buf) {
  DAW_PLAN *pl = b->pl;
  const DAW_TRACK *t = b->p->tracks[i];
  AUDIO a = {.track_id = t->id,
             .track = (uint32_t)i,
             .monitor = t->monitor,
             .arm = t->arm};
  for (int c = 0; c < 2; c++) {
    a.slot[c] =
        t->input.source && t->slot[c] >= 0 && t->slot[c] < DAW_PLAN_INPUTS
            ? t->slot[c]
            : -1;
  }
  if (!daw_clips_regions(t, &b->p->tempo,
                         daw_tempo_map_frame(&b->p->tempo, b->p->length),
                         &a.regions, &a.n) ||
      !grow(&pl->audio, &pl->cap_audio, pl->n_audio, sizeof(AUDIO))) {
    free(a.regions);
    fail(b, "out of memory");
    return;
  }
  for (size_t k = 0; b->prev && k < b->prev->n_audio && !a.st; k++) {
    AUDIO *o = &b->prev->audio[k];
    if (o->track_id == t->id && !o->given) {
      a.st = o->st;
      a.borrowed = 1;
      a.from = (uint32_t)k;
      o->given = 1; /* undone on failure */
    }
  }
  if (!a.st) {
    a.st = daw_clip_player_new(b->host ? b->host->streams : NULL);
    if (!a.st) {
      free(a.regions);
      fail(b, "out of memory");
      return;
    }
  }
  pl->audio[pl->n_audio] = a;
  emit(b, (OP){.kind = OP_AUDIO, .dst = buf, .inst = (uint32_t)pl->n_audio});
  pl->n_audio++;
}

/* track i's devices into buf: a group's children summed first, an audio
 * track's clips */
static void build_track(BUILD *b, int i, uint32_t buf) {
  const DAW_TRACK *t = b->p->tracks[i];
  if (t->kind == DAW_TRACK_GROUP) {
    build_children(b, i, buf);
  } else if (t->kind == DAW_TRACK_RETURN) {
    emit(b,
         (OP){.kind = OP_COPY, .dst = buf, .src = b->ret_in[i - b->first_ret]});
  } else if (t->kind == DAW_TRACK_AUDIO) {
    build_audio(b, i, buf);
  } else {
    emit(b, (OP){.kind = OP_CLEAR, .dst = buf});
  }
  build_chain(b, &t->chain, buf, (uint32_t)i, ALL);
}

/* track i's sends from tb (its devices' output) into the returns: before
 * its fader into a return that's pre, else through it too; a return's
 * only into those after it */
static void track_sends(BUILD *b, int i, uint32_t tb) {
  const DAW_TRACK *t = b->p->tracks[i];
  const int own = t->kind == DAW_TRACK_RETURN ? i - b->first_ret : -1;
  for (int k = own + 1; k < b->n_ret; k++) {
    /* off, and no lane moving it (d5c): nothing to send */
    const DAW_ENVELOPE *e =
        daw_env_find(t, DAW_AUTO_MIXER, 0, DAW_MIXER_SEND + (uint32_t)k);
    if (t->chain.mixer.send[k] <= 0.0f && !(e && e->n_points && !e->off)) {
      continue;
    }
    const int pre = b->p->tracks[b->first_ret + k]->chain.pre;
    emit(b, (OP){.kind = OP_MIX,
                 .dst = b->ret_in[k],
                 .src = tb,
                 .gain = gain_of(b, t->id, 1 + (uint32_t)k, &t->chain.mixer),
                 .gain2 = pre ? 0 : gain_of(b, t->id, 0, &t->chain.mixer)});
  }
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
      track_sends(b, (int)i, tb);
    }
    const uint32_t g = gain_of(b, t->id, 0, &t->chain.mixer);
    emit(b,
         (OP){.kind = OP_METER, .src = tb, .inst = 1 + (uint32_t)i, .gain = g});
    emit(b, (OP){.kind = OP_STEM, .src = tb, .inst = (uint32_t)i, .gain = g});
    emit(b, (OP){.kind = OP_MIX, .dst = buf, .src = tb, .gain = g});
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
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      collect(b, daw_rack_inner(d, k), owner);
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
      if (src < 0 || b->p->tracks[src]->kind == DAW_TRACK_RETURN) {
        continue; /* a return can't key one: built after every send */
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
  if (track_plays(b, s)) {
    track_sends(b, s, b->post_fx[s]);
  }
  b->state[s] = 2;
  const uint32_t q = b->post_mix[s];
  if (q != BUF_NONE) {
    if (!track_plays(b, s)) {
      emit(b, (OP){.kind = OP_CLEAR, .dst = q});
    } else {
      const DAW_TRACK *t = p->tracks[s];
      emit(b, (OP){.kind = OP_COPY, .dst = q, .src = b->post_fx[s]});
      emit(b, (OP){.kind = OP_SCALE,
                   .dst = q,
                   .gain = gain_of(b, t->id, 0, &t->chain.mixer)});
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
  for (int pass = 0; pass < 2; pass++) {
    const DAW_DEVICE_TYPE *t;
    for (size_t i = 0; (t = pass ? daw_device_runtime_at(i)
                                 : daw_device_type_at(i));
         i++) {
      uint32_t no;
      daw_device_outputs(t, &no);
      if (no > 1 && b->pl->discard == BUF_NONE) {
        b->pl->discard = next++;
      }
    }
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    b->post_fx[i] = b->tapped[i] ? next++ : BUF_NONE;
    b->post_mix[i] =
        b->tapped[i] & (1u << DAW_TAP_POST_MIXER) ? next++ : BUF_NONE;
  }
  b->first_ret = (int)daw_project_first_return(p);
  b->n_ret = daw_project_returns(p);
  for (int k = 0; k < b->n_ret; k++) {
    b->ret_in[k] = next++;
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

/* --- macros and learned controllers ------------------------------------ */

typedef struct {
  RACK r;
  const DAW_DEVICE *d;
} RACK_AT;

static int rack_cmp(const void *a, const void *b) {
  const uint32_t x = ((const RACK_AT *)a)->r.id, y = ((const RACK_AT *)b)->r.id;
  return x < y ? -1 : x > y;
}

/* every rack in chain c (heard or not: its macros still have values) */
static int racks_in(const DAW_CHAIN *c, RACK_AT **out, size_t *n, size_t *cap) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->type->role == DAW_ROLE_RACK) {
      if (!grow(out, cap, *n, sizeof(RACK_AT))) {
        return 0;
      }
      RACK_AT *ra = &(*out)[(*n)++];
      memset(ra, 0, sizeof(*ra));
      ra->r.id = d->id;
      ra->r.type = d->type;
      ra->d = d;
      const uint32_t np = d->type->n_params < DAW_RACK_MACRO(DAW_MACROS)
                              ? d->type->n_params
                              : DAW_RACK_MACRO(DAW_MACROS);
      memcpy(ra->r.live, d->params, np * sizeof(float));
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      if (!racks_in(daw_rack_inner(d, k), out, n, cap)) {
        return 0;
      }
    }
  }
  return 1;
}

static RACK *find_rack(const DAW_PLAN *pl, uint32_t id) {
  size_t lo = 0, hi = pl->n_racks;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (pl->racks[mid].id < id) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo < pl->n_racks && pl->racks[lo].id == id ? &pl->racks[lo] : NULL;
}

/* the device with id's parameter as a target: an instance or a rack;
 * 0 if it isn't in the plan (a muted chain's) or has no such parameter */
static int target(const DAW_PLAN *pl, uint32_t id, uint32_t param, uint32_t *at,
                  int *to_rack, const DAW_PARAM_INFO **info) {
  INST *in = find(pl, id);
  if (in && param < in->type->n_params) {
    *at = (uint32_t)(in - pl->inst);
    *to_rack = 0;
    *info = &in->type->params[param];
    return 1;
  }
  RACK *r = find_rack(pl, id);
  if (r && param < r->type->n_params && param < DAW_RACK_MACRO(DAW_MACROS)) {
    *at = (uint32_t)(r - pl->racks);
    *to_rack = 1;
    *info = &r->type->params[param];
    return 1;
  }
  return 0;
}

static int controls(const DAW_PROJECT *p, DAW_PLAN *pl) {
  RACK_AT *ra = NULL;
  size_t n = 0, cap = 0;
  int ok = 1;
  for (size_t i = 0; i < p->n_tracks && ok; i++) {
    ok = racks_in(&p->tracks[i]->chain, &ra, &n, &cap);
  }
  ok = ok && racks_in(&p->master, &ra, &n, &cap);
  size_t maps = 0;
  for (size_t i = 0; ok && i < n; i++) {
    maps += ra[i].d->n_maps;
  }
  if (ok && n) {
    qsort(ra, n, sizeof(*ra), rack_cmp);
    pl->racks = malloc(n * sizeof(RACK));
    pl->maps = malloc((maps ? maps : 1) * sizeof(MAP));
    ok = pl->racks && pl->maps;
  }
  for (size_t i = 0; ok && i < n; i++) {
    pl->racks[i] = ra[i].r;
  }
  pl->n_racks = ok ? n : 0;
  for (size_t i = 0; ok && i < n; i++) {
    RACK *r = &pl->racks[i];
    r->map0 = (uint32_t)pl->n_maps;
    for (size_t m = 0; m < ra[i].d->n_maps; m++) {
      const DAW_MACRO_MAP *mp = &ra[i].d->maps[m];
      MAP c = {.macro = mp->macro, .min = mp->min, .max = mp->max};
      if (mp->macro < DAW_MACROS &&
          target(pl, mp->device, mp->param, &c.target, &c.to_rack, &c.info)) {
        c.param = mp->param;
        pl->maps[pl->n_maps++] = c;
      }
    }
    r->n_maps = (uint32_t)pl->n_maps - r->map0;
  }
  free(ra);
  if (ok && p->n_learn) {
    pl->learn = malloc(p->n_learn * sizeof(LEARN));
    ok = pl->learn != NULL;
  }
  for (size_t i = 0; ok && i < p->n_learn; i++) {
    LEARN c = {.l = p->learn[i]};
    c.l.msb = 0;
    if (target(pl, c.l.device, c.l.param, &c.target, &c.to_rack, &c.info)) {
      pl->learn[pl->n_learn++] = c;
    }
  }
  if (ok) {
    pl->work = malloc((pl->n_maps + 1) * sizeof(WORK));
    ok = pl->work != NULL;
  }
  return ok;
}

/* the tracks' automation lanes with points, not overridden, compiled
 * (d5c): before the faders' ramps are made (a lane may make a GAIN) */
static void automation(BUILD *b) {
  const DAW_PROJECT *p = b->p;
  DAW_PLAN *pl = b->pl;
  for (size_t i = 0; i < p->n_tracks && !b->failed; i++) {
    const DAW_TRACK *t = p->tracks[i];
    for (size_t k = 0; k < t->n_envs && !b->failed; k++) {
      const DAW_ENVELOPE *e = t->envs[k];
      const DAW_PARAM_INFO *info = daw_env_info(p, t, e, NULL);
      if (!e->n_points || e->off || !info) {
        continue;
      }
      if (!grow(&pl->autos, &pl->cap_autos, pl->n_autos, sizeof(AUTO))) {
        fail(b, "out of memory");
        return;
      }
      AUTO *a = &pl->autos[pl->n_autos++];
      *a = (AUTO){.mixer = e->kind == DAW_AUTO_MIXER,
                  .device = e->device,
                  .param = e->param,
                  .info = info,
                  .n = e->n_points};
      if (a->mixer) {
        const uint32_t which =
            e->param < DAW_MIXER_SEND ? 0 : 1 + (e->param - DAW_MIXER_SEND);
        a->gain = gain_of(b, t->id, which, &t->chain.mixer);
      }
      a->frame = malloc(e->n_points * sizeof(*a->frame));
      a->value = malloc(e->n_points * sizeof(*a->value));
      a->curve = malloc(e->n_points * sizeof(*a->curve));
      if (!a->frame || !a->value || !a->curve) {
        fail(b, "out of memory");
        return;
      }
      for (size_t j = 0; j < e->n_points; j++) {
        a->frame[j] = daw_tempo_map_frame(&p->tempo, e->points[j].tick);
        a->value[j] = e->points[j].value;
        a->curve[j] = e->points[j].curve;
      }
    }
  }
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
    for (int k = 0; k < b.n_ret; k++) {
      emit(&b, (OP){.kind = OP_CLEAR, .dst = b.ret_in[k]});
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
    /* at 1 the same bits: the fader's live */
    emit(&b, (OP){.kind = OP_SCALE,
                  .dst = master,
                  .gain = gain_of(&b, 0, 0, &p->master.mixer)});
    emit(&b, (OP){.kind = OP_METER, .src = master, .gl = 1.0f, .gr = 1.0f});
  }
  automation(&b);
  if (!b.failed) {
    pl->n_meters = p->n_tracks + 1;
    pl->n_in_meters = p->n_tracks;
    pl->bufs = calloc((size_t)pl->n_bufs * DAW_MAX_BLOCK * 2, sizeof(float));
    pl->meters = calloc(pl->n_meters * DAW_METER_VALUES, sizeof(float));
    pl->in_meters = calloc(pl->n_in_meters * 2 + 1, sizeof(float));
    pl->ramps = malloc((pl->n_gains + 1) * DAW_MAX_BLOCK * 2 * sizeof(float));
    pl->ramp2 = malloc(DAW_MAX_BLOCK * 2 * sizeof(float));
    for (size_t i = 0; pl->ramps && i < pl->n_gains; i++) {
      pl->gains[i].ramp = pl->ramps + i * DAW_MAX_BLOCK * 2;
    }
    if (!pl->bufs || !pl->meters || !pl->in_meters || !pl->ramps ||
        !pl->ramp2 || !finish(pl) || !controls(p, pl)) {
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
  for (size_t i = 0; i < pl->n_audio; i++) {
    if (pl->audio[i].borrowed) {
      prev->audio[pl->audio[i].from].given = !b.failed;
      pl->audio[i].borrowed = b.failed;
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
    free(pl->inst[i].live);
  }
  for (size_t i = 0; i < pl->n_audio; i++) {
    if (!pl->audio[i].borrowed && !pl->audio[i].given) {
      daw_clip_player_free(pl->audio[i].st);
    }
    free(pl->audio[i].regions);
  }
  free(pl->audio);
  free(pl->racks);
  free(pl->maps);
  free(pl->learn);
  free(pl->work);
  free(pl->inst);
  free(pl->by_id);
  free(pl->note_q);
  free(pl->param_q);
  free(pl->ops);
  free(pl->gains);
  for (size_t i = 0; i < pl->n_autos; i++) {
    free(pl->autos[i].frame);
    free(pl->autos[i].value);
    free(pl->autos[i].curve);
  }
  free(pl->autos);
  free(pl->ramps);
  free(pl->ramp2);
  free(pl->targets);
  free(pl->bufs);
  free(pl->pending);
  free(pl->meters);
  free(pl->in_meters);
  free(pl);
}

/* a change for the instance's next block, at its start; a later change
 * to the same parameter replaces the one queued */
static void queue_param(DAW_PLAN *pl, INST *in, uint32_t index, float v) {
  in->live[index] = v;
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

/* a rack's parameter set, and what its macro moves: through the work
 * list, breadth by breadth, never recursing (a macro's targets are
 * deeper racks, so it ends; a list too short drops and counts) */
static void rack_move(DAW_PLAN *pl, uint32_t rack, uint32_t index, float v) {
  size_t n = 0;
  pl->work[n++] = (WORK){rack, index, v};
  while (n) {
    const WORK w = pl->work[--n];
    RACK *r = &pl->racks[w.rack];
    r->live[w.index] = w.v;
    if (w.index < DAW_RACK_MACRO(0)) {
      continue; /* the selector: applied when a plan is built */
    }
    const uint32_t macro = w.index - DAW_RACK_MACRO(0);
    for (uint32_t m = r->map0; m < r->map0 + r->n_maps; m++) {
      const MAP *mp = &pl->maps[m];
      if (mp->macro != macro) {
        continue;
      }
      const float to = daw_map_value(mp->info, mp->min, mp->max, w.v / 127.0);
      if (!mp->to_rack) {
        queue_param(pl, &pl->inst[mp->target], mp->param, to);
      } else if (n < pl->n_maps + 1) {
        pl->work[n++] = (WORK){mp->target, mp->param, to};
      } else {
        pl->dropped++;
      }
    }
  }
}

int daw_plan_param(DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                   float value) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;
  if (!target(pl, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }
  value = daw_param_clamp(info, value);
  if (to_rack) {
    rack_move(pl, at, index, value);
  } else {
    queue_param(pl, &pl->inst[at], index, value);
  }
  return 1;
}

int daw_plan_learn(DAW_PLAN *pl, const DAW_MIDI_EVENT *ev) {
  int took = 0;
  for (size_t i = 0; i < pl->n_learn; i++) {
    LEARN *c = &pl->learn[i];
    const float now = c->to_rack ? pl->racks[c->target].live[c->l.param]
                                 : pl->inst[c->target].live[c->l.param];
    float v;
    if (!daw_learn_take(&c->l, ev, c->info, now, &v)) {
      continue;
    }
    took = 1;
    if (v == now) {
      continue;
    }
    if (c->to_rack) {
      rack_move(pl, c->target, c->l.param, v);
    } else {
      queue_param(pl, &pl->inst[c->target], c->l.param, v);
    }
  }
  return took;
}

int daw_plan_value(const DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                   float *out) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;
  if (!target(pl, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }
  *out = to_rack ? pl->racks[at].live[index] : pl->inst[at].live[index];
  return 1;
}

void daw_plan_controller(DAW_PLAN *pl, size_t track, uint32_t controller,
                         float value) {
  for (size_t i = 0; i < pl->n_targets; i++) {
    const TARGET *t = &pl->targets[i];
    INST *in = &pl->inst[t->inst];
    int k = t->track == track && in->type->midi_param
                ? in->type->midi_param(in->type, controller)
                : -1;
    /* an instrument behind several zones of one track: the same change */
    if (k >= 0 && (uint32_t)k < in->type->n_params) {
      const DAW_PARAM_INFO *pi = &in->type->params[k];
      float v = value;
      /* a bend (-1..1) onto a parameter of 0..1 or so (a plugin's
       * normalized one): its middle at rest */
      if (controller == DAW_CTL_BEND && pi->min >= 0.0f) {
        v = pi->min + (value + 1.0f) * 0.5f * (pi->max - pi->min);
      }
      queue_param(pl, in, (uint32_t)k, daw_param_clamp(pi, v));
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
  t->beat_unit = s->beat_unit ? s->beat_unit : 4;
  const DAW_TEMPO_SEG *pt = daw_tempo_map_point(m, tick); /* bars' start */
  const int64_t bar = daw_tempo_seg_bar(pt);
  const int64_t rel = tick - pt->tick;
  t->bar_beat = (double)(pt->tick + (rel < 0 ? 0 : rel / bar * bar)) / DAW_PPQN;
  t->looping = 0;
  t->loop_start = t->loop_end = 0;
  t->recording = 0;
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

const float *daw_plan_input_meters(const DAW_PLAN *pl, size_t *n) {
  *n = pl->n_in_meters;
  return pl->in_meters;
}

void daw_plan_inputs(DAW_PLAN *pl, const float *const *in) {
  for (int k = 0; k < DAW_PLAN_INPUTS; k++) {
    pl->in[k] = in ? in[k] : NULL;
  }
}

/* an audio track's input into dst (interleaved stereo: a mono input on
 * both sides), its peaks onto its meter; whether it's heard */
static int audio_input(DAW_PLAN *pl, const AUDIO *a, float *dst,
                       uint32_t frames, const DAW_TRANSPORT *tr) {
  if (a->slot[0] < 0) {
    return 0;
  }
  const float *l = pl->in[a->slot[0]];
  const float *r = a->slot[1] >= 0 ? pl->in[a->slot[1]] : l;
  float *m = pl->in_meters + (size_t)a->track * 2;
  float pk[2] = {m[0], m[1]};
  for (uint32_t k = 0; k < frames; k++) {
    float x = l ? fabsf(l[k]) : 0.0f, y = r ? fabsf(r[k]) : 0.0f;
    pk[0] = x > pk[0] ? x : pk[0];
    pk[1] = y > pk[1] ? y : pk[1];
  }
  m[0] = pk[0];
  m[1] = pk[1];
  const int hear = a->monitor == DAW_MONITOR_IN ||
                   (a->monitor == DAW_MONITOR_AUTO && a->arm &&
                    (!tr->playing || tr->recording));
  if (hear) {
    for (uint32_t k = 0; k < frames; k++) {
      dst[2 * k] = l ? l[k] : 0.0f;
      dst[2 * k + 1] = r ? r[k] : 0.0f;
    }
  }
  return hear;
}

void daw_plan_meters_reset(DAW_PLAN *pl) {
  memset(pl->meters, 0, pl->n_meters * DAW_METER_VALUES * sizeof(float));
  memset(pl->in_meters, 0, pl->n_in_meters * 2 * sizeof(float));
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

void daw_plan_cue(DAW_PLAN *pl, const DAW_TRANSPORT *transport) {
  for (size_t i = 0; i < pl->n_audio; i++) {
    const AUDIO *a = &pl->audio[i];
    daw_clips_cue(a->st, a->regions, a->n, transport);
  }
}

/* the faders gliding: this process's gains frame by frame */
/* the automation lanes at frame: what changed given (d5c) -- a device's
 * parameter queued for this process, a fader's gains gliding there (the
 * first time jumping: the song starts where its lanes are) */
static void automate(DAW_PLAN *pl, int64_t frame) {
  for (size_t i = 0; i < pl->n_autos; i++) {
    AUTO *a = &pl->autos[i];
    const double n =
        daw_env_at_frames(a->frame, a->value, a->curve, a->n, frame);
    const float v = daw_param_from_norm(a->info, n);
    if (n < 0.0 || (a->given && v == a->last)) {
      continue;
    }
    const int first = !a->given;
    a->last = v;
    a->given = 1;
    if (!a->mixer) {
      daw_plan_param(pl, a->device, a->param, v);
      continue;
    }
    GAIN *g = &pl->gains[a->gain - 1];
    float gl, gr;
    if (a->param >= DAW_MIXER_SEND) {
      gl = gr = daw_mixer_db_gain(v);
    } else {
      if (a->param == DAW_MIXER_VOLUME) {
        g->volume = daw_mixer_db_gain(v);
      } else {
        g->pan = v;
      }
      pan_gains(g->volume, g->pan, &gl, &gr);
    }
    if (first) {
      udsp_smooth_init(&g->l, gl, g->l.frames);
      udsp_smooth_init(&g->r, gr, g->r.frames);
    } else {
      udsp_smooth_to(&g->l, gl);
      udsp_smooth_to(&g->r, gr);
    }
  }
}

static void glide(DAW_PLAN *pl, uint32_t frames) {
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    g->moving = !udsp_smooth_settled(&g->l) || !udsp_smooth_settled(&g->r);
    if (g->moving) {
      udsp_smooth_render(&g->l, g->ramp, frames);
      udsp_smooth_render(&g->r, g->ramp + DAW_MAX_BLOCK, frames);
    }
  }
}

/* g's gains frame by frame: its ramp gliding, else its value */
static float gain_at(const GAIN *g, int right, uint32_t k) {
  return g->moving ? g->ramp[right * DAW_MAX_BLOCK + k]
                   : (right ? g->r.value : g->l.value);
}

/* the gains an op takes frame by frame while one of its own glides (two:
 * their products, in ramp2), else NULL */
static const float *op_ramp(DAW_PLAN *pl, const GAIN *g, const GAIN *g2,
                            uint32_t frames) {
  if (!(g && g->moving) && !(g2 && g2->moving)) {
    return NULL;
  }
  if (!g2) {
    return g->ramp;
  }
  for (int ch = 0; ch < 2; ch++) {
    for (uint32_t k = 0; k < frames; k++) {
      pl->ramp2[ch * DAW_MAX_BLOCK + k] =
          gain_at(g, ch, k) * gain_at(g2, ch, k);
    }
  }
  return pl->ramp2;
}

/* dst (+)= src through gains frame by frame (ramp: left, then right at
 * DAW_MAX_BLOCK; src == dst: in place) */
static void ramp_gains(float *dst, const float *src, uint32_t frames,
                       const float *ramp, int add) {
  const float *l = ramp, *r = ramp + DAW_MAX_BLOCK;
  for (uint32_t k = 0; k < frames; k++) {
    const float a = src[2 * k] * l[k], b = src[2 * k + 1] * r[k];
    dst[2 * k] = add ? dst[2 * k] + a : a;
    dst[2 * k + 1] = add ? dst[2 * k + 1] + b : b;
  }
}

int daw_plan_mixer(DAW_PLAN *pl, uint32_t track_id, float volume, float pan) {
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    if (g->track_id == track_id && g->which == 0) {
      float gl, gr;
      g->volume = volume;
      g->pan = pan;
      pan_gains(volume, pan, &gl, &gr);
      udsp_smooth_to(&g->l, gl);
      udsp_smooth_to(&g->r, gr);
      return 1;
    }
  }
  return 0;
}

void daw_plan_stems(DAW_PLAN *pl, float *const *stems, size_t n) {
  pl->stems = stems;
  pl->n_stems = stems ? n : 0;
}

int daw_plan_send(DAW_PLAN *pl, uint32_t track_id, uint32_t k, float gain) {
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    if (g->track_id == track_id && g->which == 1 + k) {
      udsp_smooth_to(&g->l, gain);
      udsp_smooth_to(&g->r, gain);
      return 1;
    }
  }
  return 0;
}

void daw_plan_process(DAW_PLAN *pl, float *out, uint32_t frames,
                      const DAW_TRANSPORT *transport) {
  const size_t stride = (size_t)DAW_MAX_BLOCK * 2;
  const size_t n = (size_t)frames * 2;
  automate(pl, transport->frame);
  glide(pl, frames);
  for (size_t i = 0; i < pl->n_ops; i++) {
    const OP *op = &pl->ops[i];
    float *dst = pl->bufs + op->dst * stride;
    const float *src = pl->bufs + op->src * stride;
    const GAIN *g = op->gain ? &pl->gains[op->gain - 1] : NULL;
    const GAIN *g2 = op->gain2 ? &pl->gains[op->gain2 - 1] : NULL;
    /* a fader's gains as they are now (gliding: where this process ends;
     * the send's too) */
    float gl = g ? g->l.value : op->gl, gr = g ? g->r.value : op->gr;
    if (g2) {
      gl *= g2->l.value;
      gr *= g2->r.value;
    }
    const float *ramp =
        op->kind == OP_MIX || op->kind == OP_SCALE || op->kind == OP_STEM
            ? op_ramp(pl, g, g2, frames)
            : NULL;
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
      if (ramp) {
        ramp_gains(dst, src, frames, ramp, 1);
      } else if (gl == gr) {
        udsp_mix_add(dst, src, n, gl);
      } else {
        for (size_t k = 0; k < n; k += 2) {
          dst[k] += src[k] * gl;
          dst[k + 1] += src[k + 1] * gr;
        }
      }
      break;
    case OP_SCALE:
      if (ramp) {
        ramp_gains(dst, dst, frames, ramp, 0);
      } else {
        udsp_gain_stereo(dst, frames, gl, gr);
      }
      break;
    case OP_METER:
      meter(pl->meters + (size_t)op->inst * DAW_METER_VALUES, src, n, gl, gr);
      break;
    case OP_STEM: {
      /* what the track gives its group or the master, into its stem */
      float *to = op->inst < pl->n_stems ? pl->stems[op->inst] : NULL;
      if (!to) {
        break;
      }
      if (ramp) {
        ramp_gains(to, src, frames, ramp, 1);
      } else {
        for (size_t k = 0; k < n; k += 2) {
          to[k] += src[k] * gl;
          to[k + 1] += src[k + 1] * gr;
        }
      }
      break;
    }
    case OP_AUDIO: {
      /* the clips go on underneath a monitored input (their streaming
       * kept up, ready when it stops being heard) */
      const AUDIO *a = &pl->audio[op->inst];
      daw_clips_process(a->st, a->regions, a->n, dst, frames, transport);
      audio_input(pl, a, dst, frames, transport);
      break;
    }
    }
  }
  memcpy(out, pl->bufs + pl->master * stride, n * sizeof(float));
}

size_t daw_plan_ops(const DAW_PLAN *pl) { return pl->n_ops; }
size_t daw_plan_buffers(const DAW_PLAN *pl) { return pl->n_bufs; }
size_t daw_plan_instances(const DAW_PLAN *pl) { return pl->n_inst; }
size_t daw_plan_kept(const DAW_PLAN *pl) { return pl->n_kept; }

void *daw_plan_instance(const DAW_PLAN *pl, size_t i, uint32_t *device_id,
                        const DAW_DEVICE_TYPE **type, const void **data) {
  *device_id = pl->inst[i].id;
  *type = pl->inst[i].type;
  *data = pl->inst[i].data;
  return pl->inst[i].st;
}

const void *daw_plan_state(const DAW_PLAN *pl, uint32_t device_id) {
  for (size_t i = 0; i < pl->n_inst; i++) {
    if (pl->inst[i].id == device_id) {
      return pl->inst[i].st;
    }
  }
  return NULL;
}
