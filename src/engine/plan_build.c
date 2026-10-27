#include "plan_internal.h"

int daw_plan_grow(void *arr, size_t *cap, size_t n, size_t elem) {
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

void daw_plan_fail(BUILD *b, const char *why) {
  if (!b->failed && b->errlen) {
    snprintf(b->err, b->errlen, "%s", why);
  }
  b->failed = 1;
}

void daw_plan_emit(BUILD *b, OP op) {
  DAW_PLAN *pl = b->pl;
  if (!daw_plan_grow(&pl->ops, &pl->cap_ops, pl->n_ops, sizeof(OP))) {
    daw_plan_fail(b, "out of memory");
    return;
  }
  pl->ops[pl->n_ops++] = op;
}

static uint32_t buf_take(BUILD *b) { return b->pl->n_bufs++; }

static void pan_gains(float volume, float pan, float *gl, float *gr) {
  udsp_pan_gains(pan, UDSP_PAN_BALANCE, gl, gr);
  *gl *= volume;
  *gr *= volume;
}

/* g's gains: its fader's or its send's, times whether it's heard */
static void gain_target(const GAIN *g, float *gl, float *gr) {
  if (g->which) {
    *gl = *gr = g->level;
  } else {
    pan_gains(g->volume, g->pan, gl, gr);
  }
  if (g->follows) {
    *gl *= g->on;
    *gr *= g->on;
  }
}

/* g gliding to its gains (jump: there at once) */
void daw_plan_gain_set(GAIN *g, int jump) {
  float gl, gr;
  gain_target(g, &gl, &gr);
  if (jump) {
    udsp_smooth_init(&g->l, gl, g->l.frames);
    udsp_smooth_init(&g->r, gr, g->r.frames);
  } else {
    udsp_smooth_to(&g->l, gl);
    udsp_smooth_to(&g->r, gr);
  }
}

/* g heard or not, gliding there */
static void gain_on(GAIN *g, int on) {
  const float v = on ? 1.0f : 0.0f;
  if (g->follows && g->on != v) {
    g->on = v;
    daw_plan_gain_set(g, 0);
  }
}

GAIN *daw_plan_gain_find(const DAW_PLAN *pl, uint32_t track_id, uint32_t rack,
                         uint32_t chain, uint32_t which) {
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    if (g->track_id == track_id && g->rack == rack && g->chain == chain &&
        g->which == which) {
      return g;
    }
  }
  return NULL;
}

/* the live gain keyed as `like` (its track, its follows): 1 + its index
 * (OP.gain), made the first time from m, heard or not */
static uint32_t gain_make(BUILD *b, GAIN like, const DAW_MIXER *m, int heard) {
  DAW_PLAN *pl = b->pl;
  GAIN *g =
      daw_plan_gain_find(pl, like.track_id, like.rack, like.chain, like.which);
  if (g) {
    return 1 + (uint32_t)(g - pl->gains);
  }
  if (!daw_plan_grow(&pl->gains, &pl->cap_gains, pl->n_gains, sizeof(GAIN))) {
    daw_plan_fail(b, "out of memory");
    return 0;
  }
  const uint32_t glide = b->p->rate * GLIDE_MS / 1000;
  g = &pl->gains[pl->n_gains];
  *g = like;
  g->volume = m->volume;
  g->pan = m->pan;
  g->level = like.which ? m->send[like.which - 1] : 0.0f;
  g->on = heard ? 1.0f : 0.0f;
  udsp_smooth_init(&g->l, 0.0f, glide);
  udsp_smooth_init(&g->r, 0.0f, glide);
  daw_plan_gain_set(g, 1);
  return 1 + (uint32_t)pl->n_gains++;
}

int daw_plan_track_by_id(const DAW_PROJECT *p, uint32_t id);

/* track_id's live gains (0: the master's) -- its fader's (which 0, from
 * m's volume and pan), or its send k's (which 1 + k; pre: taken before
 * the fader, so heard or not on its own) */
uint32_t daw_plan_gain_of(BUILD *b, uint32_t track_id, uint32_t which,
                          const DAW_MIXER *m, int pre) {
  const int t = daw_plan_track_by_id(b->p, track_id);
  return gain_make(b,
                   (GAIN){.track_id = track_id,
                          .which = which,
                          .track = t,
                          .follows = t >= 0 && (!which || pre)},
                   m, t < 0 || b->pl->heard[t].on);
}

/* rack's chain k's (daw_rack_inner's) fader or send, as gain_of */
static uint32_t chain_gain(BUILD *b, const DAW_DEVICE *rack, size_t k,
                           uint32_t which, int pre, int heard) {
  return gain_make(b,
                   (GAIN){.rack = rack->id,
                          .chain = (uint32_t)k,
                          .which = which,
                          .track = -1,
                          .follows = !which || pre},
                   &daw_rack_inner(rack, k)->mixer, heard);
}

/* --- what's heard (d9a) ----------------------------------------------------
 * Ableton's rules: a muted track never; a soloed one, what's inside it
 * and the groups it's in; a return unless soloed while others are (a
 * solo leaves the returns playing); everything while nothing's soloed.
 * Children come after their group, so one pass up and one down. */

static void heard_work(DAW_PLAN *pl) {
  HEARD *h = pl->heard;
  int solo_any = 0;
  for (size_t i = 0; i < pl->n_heard; i++) {
    h[i].below = h[i].solo;
    solo_any |= h[i].solo;
  }
  for (size_t i = pl->n_heard; i-- > 0;) {
    if (h[i].parent >= 0) {
      h[h[i].parent].below |= h[i].below;
    }
  }
  for (size_t i = 0; i < pl->n_heard; i++) {
    const int p = h[i].parent;
    h[i].above = p >= 0 && (h[p].solo || h[p].above);
    h[i].on = !h[i].mute && ((h[i].ret && !h[i].solo) || !solo_any ||
                             h[i].below || h[i].above);
  }
}

/* a rack's chains: unmuted, soloed if any is, answering the selector; its
 * returns unmuted */
static void chains_work(DAW_PLAN *pl, uint32_t rack, float sel) {
  int solo = 0;
  for (size_t i = 0; i < pl->n_chains; i++) {
    const CHAIN_HEARD *c = &pl->chains[i];
    solo |= c->rack == rack && !c->ret && c->solo;
  }
  for (size_t i = 0; i < pl->n_chains; i++) {
    CHAIN_HEARD *c = &pl->chains[i];
    if (c->rack == rack) {
      c->on = !c->mute && (c->ret || ((!solo || c->solo) && sel >= c->sel_lo &&
                                      sel <= c->sel_hi));
    }
  }
}

CHAIN_HEARD *daw_plan_chain_find(const DAW_PLAN *pl, uint32_t rack,
                                 uint32_t index) {
  for (size_t i = 0; i < pl->n_chains; i++) {
    if (pl->chains[i].rack == rack && pl->chains[i].index == index) {
      return &pl->chains[i];
    }
  }
  return NULL;
}

/* realtime: the heard worked out again, the gains following */
void daw_plan_tracks_heard(DAW_PLAN *pl) {
  heard_work(pl);
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    if (!g->rack && g->track >= 0) {
      gain_on(g, pl->heard[g->track].on);
    }
  }
}

void daw_plan_chains_heard(DAW_PLAN *pl, uint32_t rack, float sel) {
  chains_work(pl, rack, sel);
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    const CHAIN_HEARD *c =
        g->rack == rack ? daw_plan_chain_find(pl, rack, g->chain) : NULL;
    if (c) {
      gain_on(g, c->on);
    }
  }
}

static const DAW_PLAN *sort_plan; /* qsort's: the build is the UI's */

static int by_id(const void *a, const void *b) {
  uint32_t x = sort_plan->inst[*(const uint32_t *)a].id;
  uint32_t y = sort_plan->inst[*(const uint32_t *)b].id;
  return x < y ? -1 : x > y;
}

/* the instance of a device (its id) in a plan, or NULL: a binary search,
 * realtime-safe */
INST *daw_plan_find(const DAW_PLAN *pl, uint32_t id) {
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

/* what an instance of d is given of its data: nothing while it's a
 * placeholder the loader still reads (u1c: a sampler's keymap, a
 * convolver's response) -- filled in place, then a new instance */
static const void *data_of(const DAW_DEVICE *d) {
  if (d->data && d->type == &daw_sampler_type &&
      ((const DAW_KEYMAP *)d->data)->loading) {
    return NULL;
  }
  if (d->data && d->type == &daw_convolver_type &&
      ((const DAW_SAMPLE *)d->data)->loading) {
    return NULL;
  }
  return d->data;
}

/* prev's instance of d, if it can carry on as d's: the same type and
 * sample, not taken by another plan */
static INST *prev_inst(BUILD *b, const DAW_DEVICE *d) {
  INST *in = b->prev ? daw_plan_find(b->prev, d->id) : NULL;
  if (!in || in->type != d->type || in->data != data_of(d) || in->given) {
    return NULL;
  }
  for (uint32_t i = 0; i < d->type->n_params; i++) {
    if ((d->type->params[i].flags & DAW_PARAM_REBUILD) &&
        in->shadow[i] != d->params[i]) {
      return NULL;
    }
  }
  return in;
}

static int pending(BUILD *b, uint32_t inst, uint32_t param, float v) {
  DAW_PLAN *pl = b->pl;
  if (!daw_plan_grow(&pl->pending, &pl->cap_pending, pl->n_pending,
                     sizeof(PENDING))) {
    return 0;
  }
  pl->pending[pl->n_pending++] = (PENDING){inst, param, v};
  return 1;
}

int daw_plan_track_by_id(const DAW_PROJECT *p, uint32_t id) {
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
    daw_plan_fail(b, "a device declares too many buses");
    return;
  }
  in->n_in = ni;
  in->n_out = no;
  for (uint32_t i = 0; i < ni; i++) {
    if (bi[i].channels != 2) {
      daw_plan_fail(b, "a device's bus isn't stereo");
      return;
    }
    uint32_t buf = b->zero;
    if (bi[i].type == DAW_BUS_MAIN) {
      buf = BUF_MAIN;
    } else {
      const DAW_ROUTE *r = &d->input[i];
      int t = daw_plan_track_by_id(b->p, r->track);
      if (t >= 0) {
        buf = r->tap == DAW_TAP_POST_MIXER ? b->post_mix[t] : b->post_fx[t];
      }
    }
    in->in_buf[i] = buf;
    in->in[i] = (DAW_BUS){NULL, 2, buf != b->zero, 0};
  }
  for (uint32_t i = 0; i < no; i++) {
    if (bo[i].channels != 2) {
      daw_plan_fail(b, "a device's bus isn't stereo");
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
  const void *data = data_of(d);
  const DAW_SETUP setup = {b->p->rate, DAW_MAX_BLOCK, b->host,
                           t,          data,          d->params};
  float *params = malloc((t->n_params ? t->n_params : 1) * sizeof(float));
  float *live = malloc((t->n_params ? t->n_params : 1) * sizeof(float));
  void *st = old ? old->st : calloc(1, t->size(&setup));
  if (!params || !live || !st ||
      !daw_plan_grow(&pl->inst, &pl->cap_inst, pl->n_inst, sizeof(INST))) {
    free(params);
    free(live);
    if (!old) {
      free(st);
    }
    daw_plan_fail(b, "out of memory");
    return 0;
  }
  memcpy(params, d->params, t->n_params * sizeof(float));
  memcpy(live, d->params, t->n_params * sizeof(float));
  pl->inst[idx] = (INST){.type = t,
                         .st = st,
                         .id = d->id,
                         .data = data,
                         .shadow = params,
                         .live = live};
  pl->n_inst++;
  buses(b, &pl->inst[idx], d);
  if (old) {
    pl->inst[idx].borrowed = 1;
    pl->inst[idx].from = (uint32_t)(old - b->prev->inst);
    old->given = 1; /* for this build's other lookups; undone on failure */
    pl->n_kept++;
    pl->inst[idx].latency =
        atomic_load_explicit(&old->now, memory_order_relaxed);
    atomic_store_explicit(&pl->inst[idx].now, pl->inst[idx].latency,
                          memory_order_relaxed);
    for (uint32_t i = 0; i < t->n_params; i++) {
      if ((old->reached || old->shadow[i] != params[i]) &&
          !pending(b, idx, i, params[i])) {
        daw_plan_fail(b, "out of memory");
      }
    }
    return idx;
  }
  t->init(st, &setup, data);
  for (uint32_t i = 0; i < t->n_params; i++) {
    t->set_param(st, i, params[i]);
  }
  if (t->prepare) {
    t->prepare(st);
  }
  pl->inst[idx].latency = t->latency ? t->latency(st) : 0;
  atomic_store_explicit(&pl->inst[idx].now, pl->inst[idx].latency,
                        memory_order_relaxed);
  return idx;
}

/* a rack's chains and returns into the plan's heard, worked out: the
 * index of its first */
static size_t chains_add(BUILD *b, const DAW_DEVICE *d) {
  DAW_PLAN *pl = b->pl;
  const size_t first = pl->n_chains;
  for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
    if (!daw_plan_grow(&pl->chains, &pl->cap_chains, pl->n_chains,
                       sizeof(CHAIN_HEARD))) {
      daw_plan_fail(b, "out of memory");
      return first;
    }
    const DAW_CHAIN *c = daw_rack_inner(d, k);
    pl->chains[pl->n_chains++] =
        (CHAIN_HEARD){.rack = d->id,
                      .index = (uint32_t)k,
                      .sel_lo = c->sel_lo,
                      .sel_hi = c->sel_hi,
                      .ret = k >= d->n_chains,
                      .mute = (uint8_t)!!c->mixer.mute,
                      .solo = (uint8_t)!!c->mixer.solo};
  }
  chains_work(pl, d->id, d->params[DAW_RACK_SELECTOR]);
  return first;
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

static ZONE build_chain(BUILD *b, const DAW_CHAIN *c, uint32_t buf,
                        uint32_t track, ZONE z);

/* an effect rack's band split (d10d): an instance of daw.bands (id), told
 * the rack's split points and how many bands */
static uint32_t bands_of(BUILD *b, const DAW_DEVICE *rack, size_t parts,
                         uint32_t id) {
  float v[DAW_BANDS_N + 3];
  for (uint32_t k = 0; k < DAW_BANDS_N; k++) {
    v[k] = rack->params[DAW_RACK_SPLIT(k)];
  }
  v[DAW_BANDS_N] = (float)parts;
  v[DAW_BANDS_N + 1] = rack->split == DAW_RACK_BANDS_12 ? 1.0f : 0.0f;
  v[DAW_BANDS_N + 2] = rack->split == DAW_RACK_BANDS_LINEAR ? 1.0f : 0.0f;
  const DAW_DEVICE d = {.id = id, .type = &daw_bands_type, .params = v};
  return instantiate(b, &d);
}

/* the band split rack d's dry goes through (dry_bands): the first one in
 * its first chain, NULL none -- or off, its input not split there */
static const DAW_DEVICE *dry_split(const DAW_DEVICE *d) {
  if (!d->dry_bands || !d->n_chains) {
    return NULL;
  }
  const DAW_CHAIN *c = d->chains[0];
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *s = c->devices[i];
    if (s->type->role == DAW_ROLE_RACK && daw_rack_banded(s->split) &&
        daw_rack_parts(s) > 1) {
      return s->bypass ? NULL : s;
    }
  }
  return NULL;
}

/* rack d's dry: in (a copy of what came in), or with dry_bands that
 * through a crossover of its own the same as dry_split's, its bands
 * summed back */
static uint32_t dry_of(BUILD *b, const DAW_DEVICE *d, uint32_t in) {
  const DAW_DEVICE *s = dry_split(d);
  if (!s) {
    return in;
  }
  const size_t parts = daw_rack_parts(s);
  const uint32_t x = bands_of(b, s, parts, DRY_ID(s->id));
  const uint32_t dry = buf_take(b), part = buf_take(b);
  daw_plan_emit(b, (OP){.kind = OP_CLEAR, .dst = dry});
  for (size_t k = 0; k < parts && !b->failed; k++) {
    daw_plan_emit(b, (OP){.kind = OP_SPLIT,
                          .dst = part,
                          .src = in,
                          .inst = x,
                          .split = (uint8_t)s->split,
                          .part = (uint8_t)k});
    daw_plan_emit(b, (OP){.kind = OP_MIX,
                          .dst = dry,
                          .src = part,
                          .gl = 1.0f,
                          .gr = 1.0f,
                          .key = key(K_DEVICE, DRY_ID(s->id), (uint32_t)k, 0)});
  }
  return dry;
}

/* an effect rack's dry / wet and gain (v4b): daw.rackmix over what its
 * chains summed into buf, in (a copy of what came in) its dry input --
 * aligned with the wet by the latency pass, as a sidechain is */
static void mix_of(BUILD *b, const DAW_DEVICE *rack, uint32_t buf,
                   uint32_t in) {
  float v[RACKMIX_PARAMS];
  for (uint32_t k = 0; k < RACKMIX_PARAMS; k++) {
    v[k] = rack->type->n_params >= DAW_RACK_ALL_FX
               ? rack->params[DAW_RACK_MIX + k]
               : daw_rackmix_type.params[k].def;
  }
  const DAW_DEVICE d = {
      .id = MIX_ID(rack->id), .type = &daw_rackmix_type, .params = v};
  const uint32_t inst = instantiate(b, &d);
  if (b->failed) {
    return;
  }
  INST *m = &b->pl->inst[inst];
  m->in_buf[1] = in;
  m->in[1].active = 1;
  daw_plan_emit(b, (OP){.kind = OP_DEVICE,
                        .dst = buf,
                        .inst = inst,
                        .key = key(K_DEVICE, d.id, 0, 0)});
}

/* chain i's part of an effect rack's split into cb, from in (a copy of
 * what came in) */
static void split_in(BUILD *b, const DAW_DEVICE *d, size_t i, size_t parts,
                     uint32_t bands, uint32_t cb, uint32_t in) {
  const int mode = parts > 1 ? d->split : DAW_RACK_WHOLE;
  if (mode == DAW_RACK_WHOLE) {
    daw_plan_emit(b, (OP){.kind = OP_COPY, .dst = cb, .src = in});
  } else if (i >= parts) {
    daw_plan_emit(b, (OP){.kind = OP_CLEAR, .dst = cb}); /* no part of it */
  } else {
    daw_plan_emit(b, (OP){.kind = OP_SPLIT,
                          .dst = cb,
                          .src = in,
                          .inst = bands,
                          .split = (uint8_t)mode,
                          .part = (uint8_t)i});
  }
}

/* what chain i of a mid / side or left / right split gives back, as its
 * part: the side's right turned over, a side's own channel alone */
static void split_out(BUILD *b, const DAW_DEVICE *d, size_t i, size_t parts,
                      uint32_t cb) {
  if (parts < 2 || i >= parts) {
    return;
  }
  if (d->split == DAW_RACK_MID_SIDE && i == 1) {
    daw_plan_emit(b,
                  (OP){.kind = OP_SCALE, .dst = cb, .gl = 1.0f, .gr = -1.0f});
  } else if (d->split == DAW_RACK_LEFT_RIGHT) {
    daw_plan_emit(b, (OP){.kind = OP_SCALE,
                          .dst = cb,
                          .gl = i == 0 ? 1.0f : 0.0f,
                          .gr = i == 0 ? 0.0f : 1.0f});
  }
}

/* whether a rack's modulators hear notes: an envelope, a retrigger */
static int hears(const DAW_DEVICE *d) {
  for (int k = 0; k < DAW_RACK_MODS && d->type->n_params >= DAW_RACK_ALL; k++) {
    const int kind = (int)d->params[DAW_RACK_MOD(k, DAW_MOD_KIND)];
    if (kind == DAW_MOD_ENV ||
        ((kind == DAW_MOD_LFO || kind == DAW_MOD_RANDOM) &&
         d->params[DAW_RACK_MOD(k, DAW_MOD_RETRIG)] >= 0.5f)) {
      return 1;
    }
  }
  return 0;
}

/* rack d's ear (d13b): the notes reaching it on track (z: whose, through
 * which zones) -- an effect rack's from another track when it names one
 * (a MIDI sidechain) */
static void ear(BUILD *b, const DAW_DEVICE *d, uint32_t track, ZONE z) {
  DAW_PLAN *pl = b->pl;
  if (!hears(d)) {
    return;
  }
  EAR e = {.track = track,
           .from = z.from,
           .key_lo = z.key_lo,
           .key_hi = z.key_hi,
           .vel_lo = z.vel_lo,
           .vel_hi = z.vel_hi,
           .rack_id = d->id,
           .rack = -1};
  const int side = !strcmp(d->type->id, DAW_EFFECT_RACK) && d->notes_from
                       ? daw_plan_track_by_id(b->p, d->notes_from)
                       : -1;
  if (side >= 0) {
    e = (EAR){.track = (uint32_t)side,
              .key_hi = 127,
              .vel_hi = 1.0f,
              .rack_id = d->id,
              .rack = -1};
  }
  if (!daw_plan_grow(&pl->ears, &pl->cap_ears, pl->n_ears, sizeof(EAR))) {
    daw_plan_fail(b, "out of memory");
    return;
  }
  pl->ears[pl->n_ears++] = e;
}

static void build_rack(BUILD *b, const DAW_DEVICE *d, uint32_t buf,
                       uint32_t track, ZONE z) {
  const int instrument = strcmp(d->type->id, DAW_INSTRUMENT_RACK) == 0 ||
                         strcmp(d->type->id, DAW_DRUM_RACK) == 0;
  ear(b, d, track, z);
  /* an effect rack's chains each take a copy of what came in */
  uint32_t in = 0, bands = 0;
  const size_t parts = instrument ? 0 : daw_rack_parts(d);
  if (!instrument) {
    in = buf_take(b);
    daw_plan_emit(b, (OP){.kind = OP_COPY, .dst = in, .src = buf});
    if (daw_rack_banded(d->split) && parts > 1) {
      bands = bands_of(b, d, parts, BANDS_ID(d->id));
    }
  }
  daw_plan_emit(b, (OP){.kind = OP_CLEAR, .dst = buf});
  /* its returns' inputs (a drum rack's, d5b), its chains' sends summed */
  uint32_t rin[DAW_SENDS];
  const size_t n_ret = d->n_returns < DAW_SENDS ? d->n_returns : DAW_SENDS;
  for (size_t k = 0; k < n_ret; k++) {
    rin[k] = buf_take(b);
    daw_plan_emit(b, (OP){.kind = OP_CLEAR, .dst = rin[k]});
  }
  /* every chain heard or not (d9a): what isn't is at gain 0, its tail
   * ringing on behind it */
  const size_t heard = chains_add(b, d);
  for (size_t i = 0; i < d->n_chains && !b->failed; i++) {
    const DAW_CHAIN *c = d->chains[i];
    const int on = b->pl->chains[heard + i].on;
    uint32_t cb = buf_take(b);
    if (instrument) {
      daw_plan_emit(b, (OP){.kind = OP_CLEAR, .dst = cb});
    } else {
      split_in(b, d, i, parts, bands, cb, in);
    }
    build_chain(b, c, cb, track, zone_meet(b, d, z, c));
    if (!instrument) {
      split_out(b, d, i, parts, cb);
    }
    const uint32_t fader = chain_gain(b, d, i, 0, 0, on);
    for (size_t k = 0; k < n_ret; k++) {
      const int pre = d->returns[k]->pre;
      daw_plan_emit(
          b, (OP){.kind = OP_MIX,
                  .dst = rin[k],
                  .src = cb,
                  .gain = chain_gain(b, d, i, 1 + (uint32_t)k, pre, on),
                  .gain2 = pre ? 0 : fader,
                  .key = key(K_CHAIN_SEND, d->id, (uint32_t)i, (uint32_t)k)});
    }
    daw_plan_emit(b, (OP){.kind = OP_MIX,
                          .dst = buf,
                          .src = cb,
                          .gain = fader,
                          .key = key(K_CHAIN, d->id, (uint32_t)i, 0)});
  }
  /* the returns after every chain, into the rack's output */
  for (size_t k = 0; k < n_ret && !b->failed; k++) {
    const DAW_CHAIN *r = d->returns[k];
    build_chain(b, r, rin[k], track, z);
    const size_t at = d->n_chains + k;
    daw_plan_emit(b, (OP){.kind = OP_MIX,
                          .dst = buf,
                          .src = rin[k],
                          .gain = chain_gain(b, d, at, 0, 0,
                                             b->pl->chains[heard + at].on),
                          .key = key(K_CHAIN, d->id, (uint32_t)at, 0)});
  }
  if (!instrument && !b->failed) {
    mix_of(b, d, buf, dry_of(b, d, in));
  }
}

static TARGET target_of(BUILD *b, uint32_t track, uint32_t inst, ZONE z) {
  return (TARGET){.track = track,
                  .inst = inst,
                  .key_lo = z.key_lo,
                  .key_hi = z.key_hi,
                  .vel_lo = z.vel_lo,
                  .vel_hi = z.vel_hi,
                  .play = z.play,
                  .rack = z.rack,
                  .choke = z.choke,
                  .pad = z.pad,
                  .from = z.from,
                  .track_id =
                      track < b->p->n_tracks ? b->p->tracks[track]->id : 0};
}

/* what follows a MIDI effect node: every note it gives, the zones still to
 * come only */
static ZONE after_node(const DAW_PLAN *pl, ZONE z) {
  return (ZONE){.key_hi = 127,
                .vel_hi = 1.0f,
                .play = -1,
                .rack = z.rack,
                .choke = z.choke,
                .pad = z.pad,
                .from = (uint32_t)pl->n_nodes};
}

static int put_target(BUILD *b, TARGET **arr, size_t *n, size_t *cap,
                      TARGET t) {
  if (!daw_plan_grow(arr, cap, *n, sizeof(TARGET))) {
    daw_plan_fail(b, "out of memory");
    return 0;
  }
  (*arr)[(*n)++] = t;
  return 1;
}

/* a MIDI Effect Rack (d11b): each chain's MIDI effects after its zones,
 * what every chain gives -- an empty one what it takes -- into a merge
 * that what follows the rack hears; a chain not heard (muted, another
 * soloed, the selector) lets no note on out, its offs still */
static ZONE build_midi_rack(BUILD *b, const DAW_DEVICE *d, uint32_t buf,
                            uint32_t track, ZONE z) {
  DAW_PLAN *pl = b->pl;
  ear(b, d, track, z);
  float none = 0.0f;
  const DAW_DEVICE m = {
      .id = MERGE_ID(d->id), .type = &daw_notes_type, .params = &none};
  const uint32_t merge = instantiate(b, &m);
  const size_t heard = chains_add(b, d);
  for (size_t i = 0; i < d->n_chains && !b->failed; i++) {
    const DAW_CHAIN *c = d->chains[i];
    TARGET t = target_of(b, track, merge,
                         build_chain(b, c, buf, track, zone_meet(b, d, z, c)));
    t.gate = (uint32_t)(heard + i) + 1;
    put_target(b, &pl->links, &pl->n_links, &pl->cap_links, t);
  }
  TARGET t = target_of(b, track, merge, z);
  t.from = UINT32_MAX; /* only its links reach it */
  put_target(b, &pl->nodes, &pl->n_nodes, &pl->cap_nodes, t);
  return after_node(pl, z);
}

static ZONE build_chain(BUILD *b, const DAW_CHAIN *c, uint32_t buf,
                        uint32_t track, ZONE z) {
  for (size_t i = 0; i < c->n_devices && !b->failed; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->bypass) {
      continue;
    }
    if (!strcmp(d->type->id, DAW_MIDI_RACK)) {
      z = build_midi_rack(b, d, buf, track, z);
      continue;
    }
    if (d->type->role == DAW_ROLE_RACK) {
      build_rack(b, d, buf, track, z);
      continue;
    }
    uint32_t inst = instantiate(b, d);
    if (b->failed) {
      return z;
    }
    DAW_PLAN *pl = b->pl;
    const TARGET t = target_of(b, track, inst, z);
    if (d->type->role == DAW_ROLE_MIDI) {
      /* a MIDI effect (d11): no op, the stage runs it; what's after it
       * in the chain hears it, through the zones still to come only */
      if (!put_target(b, &pl->nodes, &pl->n_nodes, &pl->cap_nodes, t)) {
        return z;
      }
      z = after_node(pl, z);
      continue;
    }
    if (d->type->role == DAW_ROLE_INSTRUMENT &&
        !put_target(b, &pl->targets, &pl->n_targets, &pl->cap_targets, t)) {
      return z;
    }
    daw_plan_emit(b, (OP){.kind = OP_DEVICE,
                          .dst = buf,
                          .inst = inst,
                          .key = key(K_DEVICE, d->id, 0, 0)});
  }
  return z;
}

static const ZONE ALL = {0, 127, 0.0f, 1.0f, -1, 0, 0, 0, 0};

static void build_children(BUILD *b, int group, uint32_t buf);

/* an audio track's clips into buf, prev's player carrying on */
/* a frozen track's file (d9e) as its one region, from the song's first
 * frame, at its own speed */
static int frozen_region(const DAW_TRACK *t, DAW_AUDIO_REGION **out,
                         size_t *n) {
  *out = malloc(sizeof(DAW_AUDIO_REGION));
  *n = *out ? 1 : 0;
  if (*out) {
    **out = (DAW_AUDIO_REGION){.start = 0,
                               .end = t->frozen_frames,
                               .sample = t->frozen,
                               .step = DAW_CLIP_STEP_ONE,
                               .gain = 1.0f,
                               .clip_end = t->frozen_frames};
  }
  return *out != NULL;
}

static void build_audio(BUILD *b, int i, uint32_t buf) {
  DAW_PLAN *pl = b->pl;
  const DAW_TRACK *t = b->p->tracks[i];
  AUDIO a = {.track_id = t->id,
             .track = (uint32_t)i,
             .monitor = t->frozen ? DAW_MONITOR_OFF : t->monitor,
             .arm = t->arm && !t->frozen};
  for (int c = 0; c < 2; c++) {
    a.slot[c] = !t->frozen && t->input.source && t->slot[c] >= 0 &&
                        t->slot[c] < DAW_PLAN_INPUTS
                    ? t->slot[c]
                    : -1;
  }
  if (!(t->frozen
            ? frozen_region(t, &a.regions, &a.n)
            : daw_clips_regions(t, &b->p->tempo,
                                daw_tempo_map_frame(&b->p->tempo, b->p->length),
                                &a.regions, &a.n)) ||
      !daw_plan_grow(&pl->audio, &pl->cap_audio, pl->n_audio, sizeof(AUDIO))) {
    free(a.regions);
    daw_plan_fail(b, "out of memory");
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
      daw_plan_fail(b, "out of memory");
      return;
    }
  }
  pl->audio[pl->n_audio] = a;
  daw_plan_emit(
      b, (OP){.kind = OP_AUDIO, .dst = buf, .inst = (uint32_t)pl->n_audio});
  pl->n_audio++;
}

/* track i's devices into buf: a group's children summed first, an audio
 * track's clips */
void daw_plan_build_track(BUILD *b, int i, uint32_t buf) {
  const DAW_TRACK *t = b->p->tracks[i];
  if (t->kind == DAW_TRACK_GROUP) {
    build_children(b, i, buf);
  } else if (t->kind == DAW_TRACK_RETURN) {
    daw_plan_emit(
        b,
        (OP){.kind = OP_COPY, .dst = buf, .src = b->ret_in[i - b->first_ret]});
  } else if (t->kind == DAW_TRACK_AUDIO || t->frozen) {
    build_audio(b, i, buf);
  } else {
    daw_plan_emit(b, (OP){.kind = OP_CLEAR, .dst = buf});
  }
  if (!t->frozen) { /* frozen (d9e): its devices out, its file in */
    build_chain(b, &t->chain, buf, (uint32_t)i, ALL);
  }
}

/* track i's sends from tb (its devices' output) into the returns: before
 * its fader into a return that's pre, else through it too; a return's
 * only into those after it. Every one, off or not (d9a): one at 0 is
 * skipped while it stays there, and turned on it glides in. */
void daw_plan_track_sends(BUILD *b, int i, uint32_t tb) {
  const DAW_TRACK *t = b->p->tracks[i];
  const int own = t->kind == DAW_TRACK_RETURN ? i - b->first_ret : -1;
  for (int k = own + 1; k < b->n_ret; k++) {
    const int pre = b->p->tracks[b->first_ret + k]->chain.pre;
    daw_plan_emit(
        b, (OP){.kind = OP_MIX,
                .dst = b->ret_in[k],
                .src = tb,
                .gain = daw_plan_gain_of(b, t->id, 1 + (uint32_t)k,
                                         &t->chain.mixer, pre),
                .gain2 =
                    pre ? 0 : daw_plan_gain_of(b, t->id, 0, &t->chain.mixer, 0),
                .key = key(K_SEND, t->id, (uint32_t)k, 0)});
  }
}

/* the tracks inside group (-1: the master) summed into buf */
static void build_children(BUILD *b, int group, uint32_t buf) {
  const DAW_PROJECT *p = b->p;
  daw_plan_emit(b, (OP){.kind = OP_CLEAR, .dst = buf});
  for (size_t i = 0; i < p->n_tracks && !b->failed; i++) {
    const DAW_TRACK *t = p->tracks[i];
    if (t->parent != group) {
      continue;
    }
    /* a sidechain's source was built ahead, into a buffer of its own */
    const int ahead = b->post_fx[i] != BUF_NONE;
    uint32_t tb = ahead ? b->post_fx[i] : buf_take(b);
    if (!ahead) {
      daw_plan_build_track(b, (int)i, tb);
      daw_plan_track_sends(b, (int)i, tb);
    }
    const uint32_t g = daw_plan_gain_of(b, t->id, 0, &t->chain.mixer, 0);
    daw_plan_emit(
        b,
        (OP){.kind = OP_METER, .src = tb, .inst = 1 + (uint32_t)i, .gain = g});
    daw_plan_emit(b, (OP){.kind = OP_STEM,
                          .src = tb,
                          .inst = (uint32_t)i,
                          .gain = g,
                          .key = key(K_STEM, t->id, 0, 0)});
    daw_plan_emit(b, (OP){.kind = OP_MIX,
                          .dst = buf,
                          .src = tb,
                          .gain = g,
                          .key = key(K_OUT, t->id, 0, 0)});
  }
}

/* the tracks' mute and solo copied for the realtime side, worked out */
static int heard(BUILD *b) {
  const DAW_PROJECT *p = b->p;
  DAW_PLAN *pl = b->pl;
  pl->heard = calloc(p->n_tracks ? p->n_tracks : 1, sizeof(HEARD));
  if (!pl->heard) {
    daw_plan_fail(b, "out of memory");
    return 0;
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    const DAW_TRACK *t = p->tracks[i];
    pl->heard[i] = (HEARD){.id = t->id,
                           .parent = t->parent,
                           .ret = t->kind == DAW_TRACK_RETURN,
                           .mute = (uint8_t)!!t->chain.mixer.mute,
                           .solo = (uint8_t)!!t->chain.mixer.solo};
  }
  pl->n_heard = p->n_tracks;
  heard_work(pl);
  return 1;
}

static int check_tree(const DAW_PROJECT *p, BUILD *b) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    int parent = p->tracks[i]->parent;
    if (parent >= (int)i ||
        (parent >= 0 && p->tracks[parent]->kind != DAW_TRACK_GROUP)) {
      daw_plan_fail(b, "a track's parent isn't a group track before it");
      return 0;
    }
  }
  return 1;
}

/* prev's MIDI effects not in pl: the instruments on their tracks into
 * pl's panic (d11) */
static int panic(DAW_PLAN *pl, const DAW_PLAN *prev) {
  for (size_t j = 0; prev && j < prev->n_nodes; j++) {
    const uint32_t id = prev->inst[prev->nodes[j].inst].id;
    int kept = 0;
    for (size_t k = 0; k < pl->n_nodes && !kept; k++) {
      kept = pl->inst[pl->nodes[k].inst].id == id;
    }
    for (size_t i = 0; !kept && i < pl->n_targets; i++) {
      if (pl->targets[i].track_id != prev->nodes[j].track_id) {
        continue;
      }
      size_t at = 0;
      while (at < pl->n_panic && pl->panic[at] != pl->targets[i].inst) {
        at++;
      }
      if (at == pl->n_panic) {
        uint32_t *g = realloc(pl->panic, (pl->n_panic + 1) * sizeof(*g));
        if (!g) {
          return 0;
        }
        pl->panic = g;
        pl->panic[pl->n_panic++] = pl->targets[i].inst;
      }
    }
  }
  return 1;
}

/* the instances by id (find), and their event queues */
/* the instances' parameter queues, param_cap each, in one block (again
 * once modulation's ticks are counted in: controls) */
int daw_plan_queues(DAW_PLAN *pl) {
  size_t params = 0;
  for (size_t i = 0; i < pl->n_inst; i++) {
    params += pl->inst[i].param_cap;
  }
  free(pl->param_q);
  pl->param_q = malloc((params ? params : 1) * sizeof(DAW_PARAM_AT));
  if (!pl->param_q) {
    return 0;
  }
  DAW_PARAM_AT *pq = pl->param_q;
  for (size_t i = 0; i < pl->n_inst; i++) {
    pl->inst[i].params = pq;
    pq += pl->inst[i].param_cap;
  }
  return 1;
}

static int finish(DAW_PLAN *pl) {
  size_t n = pl->n_inst ? pl->n_inst : 1;
  for (size_t i = 0; i < pl->n_inst; i++) {
    uint32_t np = pl->inst[i].type->n_params;
    pl->inst[i].param_cap = np > PARAM_QUEUE_MIN ? np : PARAM_QUEUE_MIN;
  }
  pl->by_id = malloc(n * sizeof(uint32_t));
  pl->note_q = malloc(n * NOTE_QUEUE * sizeof(DAW_NOTE_AT));
  pl->node_out = malloc(NOTE_QUEUE * sizeof(DAW_NOTE_AT));
  if (!pl->by_id || !pl->note_q || !daw_plan_queues(pl) || !pl->node_out) {
    return 0;
  }
  for (size_t i = 0; i < pl->n_inst; i++) {
    pl->by_id[i] = (uint32_t)i;
    pl->inst[i].notes = pl->note_q + i * NOTE_QUEUE;
  }
  sort_plan = pl;
  qsort(pl->by_id, pl->n_inst, sizeof(uint32_t), by_id);
  return 1;
}

DAW_PLAN *daw_plan_build(const DAW_PROJECT *p, DAW_PLAN *prev, char *err,
                         size_t errlen) {
  return daw_plan_build_host(p, prev, NULL, err, errlen);
}

static DAW_PLAN *build(const DAW_PROJECT *p, DAW_PLAN *prev,
                       const struct DAW_HOST *host, int live, char *err,
                       size_t errlen);

DAW_PLAN *daw_plan_build_host(const DAW_PROJECT *p, DAW_PLAN *prev,
                              const struct DAW_HOST *host, char *err,
                              size_t errlen) {
  return build(p, prev, host, 0, err, errlen);
}

DAW_PLAN *daw_plan_build_live(const DAW_PROJECT *p, DAW_PLAN *prev,
                              const struct DAW_HOST *host, char *err,
                              size_t errlen) {
  return build(p, prev, host, 1, err, errlen);
}

static DAW_PLAN *build(const DAW_PROJECT *p, DAW_PLAN *prev,
                       const struct DAW_HOST *host, int live, char *err,
                       size_t errlen) {
  DAW_PLAN *pl = calloc(1, sizeof(*pl));
  BUILD b = {.p = p,
             .pl = pl,
             .err = err,
             .errlen = errlen,
             .prev = prev,
             .host = host,
             .live = live};
  if (!pl) {
    if (errlen) {
      snprintf(err, errlen, "out of memory");
    }
    return NULL;
  }
  if (check_tree(p, &b) && heard(&b) && daw_plan_sidechains(&b)) {
    for (int k = 0; k < b.n_ret; k++) {
      daw_plan_emit(&b, (OP){.kind = OP_CLEAR, .dst = b.ret_in[k]});
    }
    for (size_t i = 0; i < p->n_tracks; i++) {
      if (b.tapped[i]) {
        daw_plan_prebuild(&b, (int)i);
      }
    }
    uint32_t master = buf_take(&b);
    pl->master = master;
    pl->key_root = p->key_root;
    pl->key_scale = p->key_scale;
    build_children(&b, -1, master);
    build_chain(&b, &p->master, master, UINT32_MAX, ALL);
    /* at 1 the same bits: the fader's live */
    daw_plan_emit(
        &b, (OP){.kind = OP_SCALE,
                 .dst = master,
                 .gain = daw_plan_gain_of(&b, 0, 0, &p->master.mixer, 0)});
    daw_plan_emit(
        &b, (OP){.kind = OP_METER, .src = master, .gl = 1.0f, .gr = 1.0f});
    daw_plan_compensate(&b);
  }
  daw_plan_automation(&b);
  if (!b.failed) {
    pl->n_meters = p->n_tracks + 1;
    pl->n_in_meters = p->n_tracks;
    pl->bufs = calloc((size_t)pl->n_bufs * DAW_MAX_BLOCK * 2, sizeof(float));
    pl->meters = calloc(pl->n_meters * DAW_METER_VALUES, sizeof(float));
    pl->in_meters = calloc(pl->n_in_meters * 2 + 1, sizeof(float));
    pl->ramps = malloc((pl->n_gains + 1) * DAW_MAX_BLOCK * 2 * sizeof(float));
    pl->ramp2 = malloc(DAW_MAX_BLOCK * 2 * sizeof(float));
    pl->stem_buf = malloc(DAW_MAX_BLOCK * 2 * sizeof(float));
    for (size_t i = 0; pl->ramps && i < pl->n_gains; i++) {
      pl->gains[i].ramp = pl->ramps + i * DAW_MAX_BLOCK * 2;
    }
    if (!pl->bufs || !pl->meters || !pl->in_meters || !pl->ramps ||
        !pl->ramp2 || !pl->stem_buf || !finish(pl) ||
        !daw_plan_controls(p, pl, prev) || !panic(pl, prev) ||
        !daw_plan_deps(pl)) {
      daw_plan_fail(&b, "out of memory");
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
  for (size_t i = 0; i < pl->n_delays; i++) {
    if (pl->delays[i].borrowed) {
      prev->delays[pl->delays[i].from].given = !b.failed;
      pl->delays[i].borrowed = b.failed;
    }
  }
  for (size_t i = 0; i < pl->n_racks; i++) {
    if (pl->racks[i].borrowed) {
      prev->racks[pl->racks[i].from].given = !b.failed;
      pl->racks[i].borrowed = b.failed;
    }
  }
  if (pl->clock_borrowed) {
    prev->clock_given = !b.failed;
    pl->clock_borrowed = b.failed;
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
