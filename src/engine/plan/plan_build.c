#include "plan_internal.h"

int daw_plan_grow(void *arr, size_t *cap, size_t count, size_t elem) {
  if (count < *cap) {
    return 1;
  }

  size_t new_cap = *cap ? *cap * 2 : 16;
  void *ptr = realloc(*(void **)arr, new_cap * elem);

  if (!ptr) {
    return 0;
  }

  *(void **)arr = ptr;
  *cap = new_cap;
  return 1;
}

void daw_plan_fail(BUILD *build, const char *why) {
  if (!build->failed && build->errlen) {
    snprintf(build->err, build->errlen, "%s", why);
  }

  build->failed = 1;
}

void daw_plan_emit(BUILD *build, OP op) {
  DAW_PLAN *plan = build->pl;
  if (!daw_plan_grow(&plan->ops, &plan->cap_ops, plan->n_ops, sizeof(OP))) {
    daw_plan_fail(build, "out of memory");
    return;
  }

  plan->ops[plan->n_ops++] = op;
}

static uint32_t buf_take(BUILD *build) { return build->pl->n_bufs++; }

static const DAW_PLAN *sort_plan; /* qsort's: the build is the UI's */

static int by_id(const void *a, const void *b) {
  uint32_t x = sort_plan->inst[*(const uint32_t *)a].id;
  uint32_t y = sort_plan->inst[*(const uint32_t *)b].id;
  return x < y ? -1 : x > y;
}

/* the instance of a device (its id) in a plan, or NULL: a binary search,
 * realtime-safe */
INST *daw_plan_find(const DAW_PLAN *plan, uint32_t id) {
  if (!plan->by_id) {
    return NULL;
  }

  size_t lo = 0;
  size_t hi = plan->n_inst;

  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (plan->inst[plan->by_id[mid]].id < id) {
      lo = mid + 1;
    }

    else {
      hi = mid;
    }
  }

  if (lo == plan->n_inst || plan->inst[plan->by_id[lo]].id != id) {
    return NULL;
  }

  return &plan->inst[plan->by_id[lo]];
}

/* what an instance of `device` is given of its data: nothing while it's a
 * placeholder the loader still reads (u1c: a sampler's keymap, a
 * convolver's response) -- filled in place, then a new instance */
static const void *data_of(const DAW_DEVICE *device) {
  if (device->data && device->type == &daw_sampler_type &&
      ((const DAW_KEYMAP *)device->data)->loading) {
    return NULL;
  }

  if (device->data && daw_type_takes_sample(device->type) &&
      ((const DAW_SAMPLE *)device->data)->loading) {
    return NULL;
  }

  return device->data;
}

/* prev's instance of `device`, if it can carry on as `device`'s: the same
 * type and sample, not taken by another plan */
static INST *prev_inst(BUILD *build, const DAW_DEVICE *device, int *other) {
  INST *in = build->prev ? daw_plan_find(build->prev, device->id) : NULL;
  *other = 0;

  if ((!in || in->given) && build->other) {
    in = daw_plan_find(build->other, device->id); /* the track moved sides */
    *other = 1;
  }

  if (!in || in->type != device->type || in->data != data_of(device) ||
      in->given) {
    return NULL;
  }

  for (uint32_t i = 0; i < device->type->n_params; i++) {
    if ((device->type->params[i].flags & DAW_PARAM_REBUILD) &&
        in->shadow[i] != device->params[i]) {
      return NULL;
    }
  }

  return in;
}

static int pending(BUILD *build, uint32_t inst, uint32_t param, float value) {
  DAW_PLAN *plan = build->pl;
  if (!daw_plan_grow(&plan->pending, &plan->cap_pending, plan->n_pending,
                     sizeof(PENDING))) {
    return 0;
  }

  plan->pending[plan->n_pending++] = (PENDING){inst, param, value};
  return 1;
}

int daw_plan_track_by_id(const DAW_PROJECT *project, uint32_t id) {
  for (size_t i = 0; id && i < project->n_tracks; i++) {
    if (project->tracks[i]->id == id) {
      return (int)i;
    }
  }

  return -1;
}

/* the buffers an instance's buses read and write: the main ones in
 * place, a routed aux input its source's tap, the rest the zero buffer
 * (inputs) or the discard one (outputs) */
static void buses(BUILD *build, INST *in, const DAW_DEVICE *device) {
  uint32_t in_count;
  uint32_t out_count;
  const DAW_BUS_INFO *bus_info = daw_device_inputs(device->type, &in_count);
  const DAW_BUS_INFO *other_bus_info =
      daw_device_outputs(device->type, &out_count);

  if (in_count > DAW_MAX_BUSES || out_count > DAW_MAX_BUSES) {
    daw_plan_fail(build, "a device declares too many buses");
    return;
  }

  in->n_in = in_count;
  in->n_out = out_count;

  for (uint32_t i = 0; i < in_count; i++) {
    if (bus_info[i].channels != 2) {
      daw_plan_fail(build, "a device's bus isn't stereo");
      return;
    }

    uint32_t buf = build->zero;
    if (bus_info[i].type == DAW_BUS_MAIN) {
      buf = BUF_MAIN;
    }

    else {
      const DAW_ROUTE *route = &device->input[i];
      int track_index = daw_plan_track_by_id(build->p, route->track);

      if (track_index >= 0) {
        buf = route->tap == DAW_TAP_POST_MIXER ? build->post_mix[track_index]
                                               : build->post_fx[track_index];
      }
    }

    in->in_buf[i] = buf;
    in->in[i] = (DAW_BUS){NULL, 2, buf != build->zero, 0};
  }

  for (uint32_t i = 0; i < out_count; i++) {
    if (other_bus_info[i].channels != 2) {
      daw_plan_fail(build, "a device's bus isn't stereo");
      return;
    }

    in->out[i] = (DAW_BUS){NULL, 2, i == 0, 0};
  }
}

/* an instrument sending to hardware (m4c): its messages' room, its
 * slot; the input slots one that takes_audio's reads, their latency */
static void hardware(BUILD *build, INST *in, const DAW_DEVICE *device) {
  const DAW_DEVICE_TYPE *type = device->type;
  if (type->sends_midi && type->role != DAW_ROLE_MIDI) {
    in->mo = (DAW_MIDI_OUT){malloc(INST_MOUT * sizeof(DAW_MIDI_OUT_AT)), 0,
                            INST_MOUT, 0};
    in->out_slot = device->out_slot;

    if (!in->mo.at) {
      daw_plan_fail(build, "out of memory");
    }
  }

  if (type->takes_audio) {
    for (int c = 0; c < 2; c++) {
      in->hw[c] =
          device->audio_in.source && device->in_slot[c] <= DAW_PLAN_INPUTS
              ? device->in_slot[c]
              : 0;
    }

    in->extra = device->audio_in.source ? device->in_latency : 0;
  }
}

static uint32_t instantiate(BUILD *build, const DAW_DEVICE *device) {
  DAW_PLAN *plan = build->pl;
  const DAW_DEVICE_TYPE *type = device->type;
  const uint32_t idx = (uint32_t)plan->n_inst;
  int other;
  INST *old = prev_inst(build, device, &other);
  const void *data = data_of(device);
  const DAW_SETUP setup = {build->p->rate, DAW_MAX_BLOCK, build->host,
                           type,           data,          device->params};
  float *params = malloc((type->n_params ? type->n_params : 1) * sizeof(float));
  float *live = malloc((type->n_params ? type->n_params : 1) * sizeof(float));
  const size_t st_size = old ? old->st_size : type->size(&setup);
  void *state = old ? old->st : calloc(1, st_size);

  if (!params || !live || !state ||
      !daw_plan_grow(&plan->inst, &plan->cap_inst, plan->n_inst,
                     sizeof(INST))) {
    free(params);
    free(live);

    if (!old) {
      free(state);
    }

    daw_plan_fail(build, "out of memory");
    return 0;
  }

  memcpy(params, device->params, type->n_params * sizeof(float));
  memcpy(live, device->params, type->n_params * sizeof(float));
  plan->inst[idx] = (INST){.type = type,
                           .st = state,
                           .st_size = st_size,
                           .id = device->id,
                           .data = data,
                           .shadow = params,
                           .live = live};
  plan->n_inst++;
  buses(build, &plan->inst[idx], device);
  hardware(build, &plan->inst[idx], device);

  if (old) {
    plan->inst[idx].borrowed = 1;
    plan->inst[idx].other = other;
    plan->inst[idx].from =
        (uint32_t)(old - (other ? build->other : build->prev)->inst);
    old->given = 1; /* for this build's other lookups; undone on failure */
    plan->n_kept++;
    plan->inst[idx].latency =
        atomic_load_explicit(&old->now, memory_order_relaxed);
    atomic_store_explicit(&plan->inst[idx].now, plan->inst[idx].latency,
                          memory_order_relaxed);

    for (uint32_t i = 0; i < type->n_params; i++) {
      if ((old->reached || old->shadow[i] != params[i]) &&
          !pending(build, idx, i, params[i])) {
        daw_plan_fail(build, "out of memory");
      }
    }

    return idx;
  }

  type->init(state, &setup, data);
  for (uint32_t i = 0; i < type->n_params; i++) {
    type->set_param(state, i, params[i]);
  }

  if (type->prepare) {
    type->prepare(state);
  }

  plan->inst[idx].latency = type->latency ? type->latency(state) : 0;
  atomic_store_explicit(&plan->inst[idx].now, plan->inst[idx].latency,
                        memory_order_relaxed);
  return idx;
}

/* a rack's chains and returns into the plan's heard, worked out: the
 * index of its first */
static size_t chains_add(BUILD *build, const DAW_DEVICE *device) {
  DAW_PLAN *plan = build->pl;
  const size_t first = plan->n_chains;

  for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
    if (!daw_plan_grow(&plan->chains, &plan->cap_chains, plan->n_chains,
                       sizeof(CHAIN_HEARD))) {
      daw_plan_fail(build, "out of memory");
      return first;
    }

    const DAW_CHAIN *chain = daw_rack_inner(device, k);
    plan->chains[plan->n_chains++] =
        (CHAIN_HEARD){.rack = device->id,
                      .index = (uint32_t)k,
                      .sel_lo = chain->sel_lo,
                      .sel_hi = chain->sel_hi,
                      .ret = k >= device->n_chains,
                      .mute = (uint8_t)!!chain->mixer.mute,
                      .solo = (uint8_t)!!chain->mixer.solo};
  }

  daw_plan_chains_work(plan, device->id, device->params[DAW_RACK_SELECTOR]);
  return first;
}

/* what reaches `chain` of rack inside `zone`: inside a pad that plays
 * another note, `chain`'s keys are matched against that note */
static ZONE zone_meet(BUILD *build, const DAW_DEVICE *rack, ZONE zone,
                      const DAW_CHAIN *chain) {
  if (zone.play >= 0) {
    if (zone.play < chain->key_lo || zone.play > chain->key_hi) {
      zone.key_lo = 1;
      zone.key_hi = 0; /* nothing gets in */
    }
  }

  else {
    zone.key_lo = chain->key_lo > zone.key_lo ? chain->key_lo : zone.key_lo;
    zone.key_hi = chain->key_hi < zone.key_hi ? chain->key_hi : zone.key_hi;
  }

  zone.vel_lo = chain->vel_lo > zone.vel_lo ? chain->vel_lo : zone.vel_lo;
  zone.vel_hi = chain->vel_hi < zone.vel_hi ? chain->vel_hi : zone.vel_hi;

  if (chain->play_note >= 0 && chain->play_note <= 127) {
    zone.play = chain->play_note;
  }

  if (chain->choke) {
    zone.rack = rack->id;
    zone.choke = chain->choke;
    zone.pad = ++build->pads;
  }

  return zone;
}

static ZONE build_chain(BUILD *build, const DAW_CHAIN *chain, uint32_t buf,
                        uint32_t track, ZONE zone);

/* an effect rack's band split (d10d): an instance of daw.bands (id), told
 * the rack's split points and how many bands */
static uint32_t bands_of(BUILD *build, const DAW_DEVICE *rack, size_t parts,
                         uint32_t id) {
  float values[DAW_BANDS_N + 3];
  for (uint32_t k = 0; k < DAW_BANDS_N; k++) {
    values[k] = rack->params[DAW_RACK_SPLIT(k)];
  }

  values[DAW_BANDS_N] = (float)parts;
  values[DAW_BANDS_N + 1] = rack->split == DAW_RACK_BANDS_12 ? 1.0f : 0.0f;
  values[DAW_BANDS_N + 2] = rack->split == DAW_RACK_BANDS_LINEAR ? 1.0f : 0.0f;
  const DAW_DEVICE device = {
      .id = id, .type = &daw_bands_type, .params = values};

  return instantiate(build, &device);
}

/* the band split rack `device`'s dry goes through (dry_bands): the first one in
 * its first chain, NULL none -- or off, its input not split there */
static const DAW_DEVICE *dry_split(const DAW_DEVICE *device) {
  if (!device->dry_bands || !device->n_chains) {
    return NULL;
  }

  const DAW_CHAIN *chain = device->chains[0];
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *dev = chain->devices[i];
    if (dev->type->role == DAW_ROLE_RACK && daw_rack_banded(dev->split) &&
        daw_rack_parts(dev) > 1) {
      return dev->bypass ? NULL : dev;
    }
  }

  return NULL;
}

/* rack `device`'s dry: in (a copy of what came in), or with dry_bands that
 * through a crossover of its own the same as dry_split's, its bands
 * summed back */
static uint32_t dry_of(BUILD *build, const DAW_DEVICE *device, uint32_t in) {
  const DAW_DEVICE *dev = dry_split(device);
  if (!dev) {
    return in;
  }

  const size_t parts = daw_rack_parts(dev);
  const uint32_t x = bands_of(build, dev, parts, DRY_ID(dev->id));
  const uint32_t dry = buf_take(build);
  const uint32_t part = buf_take(build);

  daw_plan_emit(build, (OP){.kind = OP_CLEAR, .dst = dry});
  for (size_t k = 0; k < parts && !build->failed; k++) {
    daw_plan_emit(build, (OP){.kind = OP_SPLIT,
                              .dst = part,
                              .src = in,
                              .inst = x,
                              .split = (uint8_t)dev->split,
                              .part = (uint8_t)k});
    daw_plan_emit(build,
                  (OP){.kind = OP_MIX,
                       .dst = dry,
                       .src = part,
                       .gl = 1.0f,
                       .gr = 1.0f,
                       .key = key(K_DEVICE, DRY_ID(dev->id), (uint32_t)k, 0)});
  }

  return dry;
}

/* an effect rack's dry / wet and gain (v4b): daw.rackmix over what its
 * chains summed into buf, in (a copy of what came in) its dry input --
 * aligned with the wet by the latency pass, as a sidechain is */
static void mix_of(BUILD *build, const DAW_DEVICE *rack, uint32_t buf,
                   uint32_t in) {
  float values[RACKMIX_PARAMS];
  for (uint32_t k = 0; k < RACKMIX_PARAMS; k++) {
    values[k] = rack->type->n_params >= DAW_RACK_ALL_FX
                    ? rack->params[DAW_RACK_MIX + k]
                    : daw_rackmix_type.params[k].def;
  }

  const DAW_DEVICE device = {
      .id = MIX_ID(rack->id), .type = &daw_rackmix_type, .params = values};
  const uint32_t inst = instantiate(build, &device);

  if (build->failed) {
    return;
  }

  INST *other_inst = &build->pl->inst[inst];
  other_inst->in_buf[1] = in;
  other_inst->in[1].active = 1;
  daw_plan_emit(build, (OP){.kind = OP_DEVICE,
                            .dst = buf,
                            .inst = inst,
                            .key = key(K_DEVICE, device.id, 0, 0)});
}

/* chain i's part of an effect rack's split into cb, from in (a copy of
 * what came in) */
static void split_in(BUILD *build, const DAW_DEVICE *device, size_t i,
                     size_t parts, uint32_t bands, uint32_t cb, uint32_t in) {
  const int mode = parts > 1 ? device->split : DAW_RACK_WHOLE;
  if (mode == DAW_RACK_WHOLE) {
    daw_plan_emit(build, (OP){.kind = OP_COPY, .dst = cb, .src = in});
  }

  else if (i >= parts) {
    daw_plan_emit(build, (OP){.kind = OP_CLEAR, .dst = cb}); /* no part of it */
  }

  else {
    daw_plan_emit(build, (OP){.kind = OP_SPLIT,
                              .dst = cb,
                              .src = in,
                              .inst = bands,
                              .split = (uint8_t)mode,
                              .part = (uint8_t)i});
  }
}

/* what chain i of a mid / side or left / right split gives back, as its
 * part: the side's right turned over, a side's own channel alone */
static void split_out(BUILD *build, const DAW_DEVICE *device, size_t i,
                      size_t parts, uint32_t cb) {
  if (parts < 2 || i >= parts) {
    return;
  }

  if (device->split == DAW_RACK_MID_SIDE && i == 1) {
    daw_plan_emit(build,
                  (OP){.kind = OP_SCALE, .dst = cb, .gl = 1.0f, .gr = -1.0f});
  }

  else if (device->split == DAW_RACK_LEFT_RIGHT) {
    daw_plan_emit(build, (OP){.kind = OP_SCALE,
                              .dst = cb,
                              .gl = i == 0 ? 1.0f : 0.0f,
                              .gr = i == 0 ? 0.0f : 1.0f});
  }
}

/* whether a rack's modulators hear notes: an envelope, a retrigger */
static int hears(const DAW_DEVICE *device) {
  for (int k = 0; k < DAW_RACK_MODS && device->type->n_params >= DAW_RACK_ALL;
       k++) {
    const int kind = (int)device->params[DAW_RACK_MOD(k, DAW_MOD_KIND)];
    if (kind == DAW_MOD_ENV ||
        ((kind == DAW_MOD_LFO || kind == DAW_MOD_RANDOM) &&
         device->params[DAW_RACK_MOD(k, DAW_MOD_RETRIG)] >= 0.5f)) {
      return 1;
    }
  }

  return 0;
}

/* rack `device`'s ear (d13b): the notes reaching it on track (`zone`: whose,
 * through which zones) -- an effect rack's from another track when it names
 * one (a MIDI sidechain) */
static void ear(BUILD *build, const DAW_DEVICE *device, uint32_t track,
                ZONE zone) {
  DAW_PLAN *plan = build->pl;
  if (!hears(device)) {
    return;
  }

  EAR ear = {.track = track,
             .from = zone.from,
             .key_lo = zone.key_lo,
             .key_hi = zone.key_hi,
             .vel_lo = zone.vel_lo,
             .vel_hi = zone.vel_hi,
             .rack_id = device->id,
             .rack = -1};
  const int side =
      !strcmp(device->type->id, DAW_EFFECT_RACK) && device->notes_from
          ? daw_plan_track_by_id(build->p, device->notes_from)
          : -1;

  if (side >= 0) {
    ear = (EAR){.track = (uint32_t)side,
                .key_hi = 127,
                .vel_hi = 1.0f,
                .rack_id = device->id,
                .rack = -1};
  }

  if (!daw_plan_grow(&plan->ears, &plan->cap_ears, plan->n_ears, sizeof(EAR))) {
    daw_plan_fail(build, "out of memory");
    return;
  }

  plan->ears[plan->n_ears++] = ear;
}

static void build_rack(BUILD *build, const DAW_DEVICE *device, uint32_t buf,
                       uint32_t track, ZONE zone) {
  const int instrument = strcmp(device->type->id, DAW_INSTRUMENT_RACK) == 0 ||
                         strcmp(device->type->id, DAW_DRUM_RACK) == 0;
  ear(build, device, track, zone);
  /* an effect rack's chains each take a copy of what came in */
  uint32_t in = 0;
  uint32_t bands = 0;
  const size_t parts = instrument ? 0 : daw_rack_parts(device);

  if (!instrument) {
    in = buf_take(build);
    daw_plan_emit(build, (OP){.kind = OP_COPY, .dst = in, .src = buf});

    if (daw_rack_banded(device->split) && parts > 1) {
      bands = bands_of(build, device, parts, BANDS_ID(device->id));
    }
  }

  daw_plan_emit(build, (OP){.kind = OP_CLEAR, .dst = buf});
  /* its returns' inputs (a drum rack's, d5b), its chains' sends summed */
  uint32_t rin[DAW_SENDS];
  const size_t n_ret =
      device->n_returns < DAW_SENDS ? device->n_returns : DAW_SENDS;

  for (size_t k = 0; k < n_ret; k++) {
    rin[k] = buf_take(build);
    daw_plan_emit(build, (OP){.kind = OP_CLEAR, .dst = rin[k]});
  }

  /* every chain heard or not (d9a): what isn't is at gain 0, its tail
   * ringing on behind it */
  const size_t heard = chains_add(build, device);
  for (size_t i = 0; i < device->n_chains && !build->failed; i++) {
    const DAW_CHAIN *chain = device->chains[i];
    const int on = build->pl->chains[heard + i].on;
    uint32_t cb = buf_take(build);

    if (instrument) {
      daw_plan_emit(build, (OP){.kind = OP_CLEAR, .dst = cb});
    }

    else {
      split_in(build, device, i, parts, bands, cb, in);
    }

    build_chain(build, chain, cb, track, zone_meet(build, device, zone, chain));
    if (!instrument) {
      split_out(build, device, i, parts, cb);
    }

    const uint32_t fader = daw_plan_chain_gain(build, device, i, 0, 0, on);
    for (size_t k = 0; k < n_ret; k++) {
      const int pre = device->returns[k]->pre;
      daw_plan_emit(build, (OP){.kind = OP_MIX,
                                .dst = rin[k],
                                .src = cb,
                                .gain = daw_plan_chain_gain(
                                    build, device, i, 1 + (uint32_t)k, pre, on),
                                .gain2 = pre ? 0 : fader,
                                .key = key(K_CHAIN_SEND, device->id,
                                           (uint32_t)i, (uint32_t)k)});
    }

    daw_plan_emit(build, (OP){.kind = OP_MIX,
                              .dst = buf,
                              .src = cb,
                              .gain = fader,
                              .key = key(K_CHAIN, device->id, (uint32_t)i, 0)});
  }

  /* the returns after every chain, into the rack's output */
  for (size_t k = 0; k < n_ret && !build->failed; k++) {
    const DAW_CHAIN *chain = device->returns[k];
    build_chain(build, chain, rin[k], track, zone);
    const size_t at = device->n_chains + k;

    daw_plan_emit(
        build,
        (OP){.kind = OP_MIX,
             .dst = buf,
             .src = rin[k],
             .gain = daw_plan_chain_gain(build, device, at, 0, 0,
                                         build->pl->chains[heard + at].on),
             .key = key(K_CHAIN, device->id, (uint32_t)at, 0)});
  }

  if (!instrument && !build->failed) {
    mix_of(build, device, buf, dry_of(build, device, in));
  }
}

static TARGET target_of(BUILD *build, uint32_t track, uint32_t inst,
                        ZONE zone) {
  return (TARGET){
      .track = track,
      .inst = inst,
      .key_lo = zone.key_lo,
      .key_hi = zone.key_hi,
      .vel_lo = zone.vel_lo,
      .vel_hi = zone.vel_hi,
      .play = zone.play,
      .rack = zone.rack,
      .choke = zone.choke,
      .pad = zone.pad,
      .from = zone.from,
      .track_id = track < build->p->n_tracks ? build->p->tracks[track]->id : 0};
}

/* what follows a MIDI effect node: every note it gives, the zones still to
 * come only */
static ZONE after_node(const DAW_PLAN *plan, ZONE zone) {
  return (ZONE){.key_hi = 127,
                .vel_hi = 1.0f,
                .play = -1,
                .rack = zone.rack,
                .choke = zone.choke,
                .pad = zone.pad,
                .from = (uint32_t)plan->n_nodes};
}

static int put_target(BUILD *build, TARGET **arr, size_t *count, size_t *cap,
                      TARGET target) {
  if (!daw_plan_grow(arr, cap, *count, sizeof(TARGET))) {
    daw_plan_fail(build, "out of memory");
    return 0;
  }

  (*arr)[(*count)++] = target;
  return 1;
}

/* a MIDI Effect Rack (d11b): each chain's MIDI effects after its zones,
 * what every chain gives -- an empty one what it takes -- into a merge
 * that what follows the rack hears; a chain not heard (muted, another
 * soloed, the selector) lets no note on out, its offs still */
static ZONE build_midi_rack(BUILD *build, const DAW_DEVICE *device,
                            uint32_t buf, uint32_t track, ZONE zone) {
  DAW_PLAN *plan = build->pl;
  ear(build, device, track, zone);
  float none = 0.0f;
  const DAW_DEVICE dev = {
      .id = MERGE_ID(device->id), .type = &daw_notes_type, .params = &none};
  const uint32_t merge = instantiate(build, &dev);
  const size_t heard = chains_add(build, device);

  for (size_t i = 0; i < device->n_chains && !build->failed; i++) {
    const DAW_CHAIN *chain = device->chains[i];
    TARGET target =
        target_of(build, track, merge,
                  build_chain(build, chain, buf, track,
                              zone_meet(build, device, zone, chain)));

    target.gate = (uint32_t)(heard + i) + 1;
    put_target(build, &plan->links, &plan->n_links, &plan->cap_links, target);
  }

  TARGET target = target_of(build, track, merge, zone);
  target.from = UINT32_MAX; /* only its links reach it */
  put_target(build, &plan->nodes, &plan->n_nodes, &plan->cap_nodes, target);

  return after_node(plan, zone);
}

static ZONE build_chain(BUILD *build, const DAW_CHAIN *chain, uint32_t buf,
                        uint32_t track, ZONE zone) {
  for (size_t i = 0; i < chain->n_devices && !build->failed; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    if (device->bypass) {
      continue;
    }

    if (!strcmp(device->type->id, DAW_MIDI_RACK)) {
      zone = build_midi_rack(build, device, buf, track, zone);
      continue;
    }

    if (device->type->role == DAW_ROLE_RACK) {
      build_rack(build, device, buf, track, zone);
      continue;
    }

    uint32_t inst = instantiate(build, device);
    if (build->failed) {
      return zone;
    }

    DAW_PLAN *plan = build->pl;
    TARGET target = target_of(build, track, inst, zone);

    target.out_slot = device->type->sends_midi ? device->out_slot : 0;
    if (device->type->role == DAW_ROLE_MIDI) {
      /* a MIDI effect (d11): no op, the stage runs it; what's after it
       * in the chain hears it, through the zones still to come only */
      if (!put_target(build, &plan->nodes, &plan->n_nodes, &plan->cap_nodes,
                      target)) {
        return zone;
      }

      zone = after_node(plan, zone);
      continue;
    }

    if (device->type->role == DAW_ROLE_INSTRUMENT &&
        !put_target(build, &plan->targets, &plan->n_targets, &plan->cap_targets,
                    target)) {
      return zone;
    }

    daw_plan_emit(build, (OP){.kind = OP_DEVICE,
                              .dst = buf,
                              .inst = inst,
                              .key = key(K_DEVICE, device->id, 0, 0)});
  }

  return zone;
}

static const ZONE ALL = {0, 127, 0.0f, 1.0f, -1, 0, 0, 0, 0};

static void build_children(BUILD *build, int group, uint32_t buf);

/* an audio track's clips into buf, prev's player carrying on */
/* a frozen track's file (d9e) as its one region, from the song's first
 * frame, at its own speed */
static int frozen_region(const DAW_TRACK *track, DAW_AUDIO_REGION **out,
                         size_t *count) {
  *out = malloc(sizeof(DAW_AUDIO_REGION));
  *count = *out ? 1 : 0;

  if (*out) {
    **out = (DAW_AUDIO_REGION){.start = 0,
                               .end = track->frozen_frames,
                               .sample = track->frozen,
                               .step = DAW_CLIP_STEP_ONE,
                               .gain = 1.0f,
                               .k_in = 1.0f,
                               .k_out = 1.0f,
                               .clip_end = track->frozen_frames};
  }

  return *out != NULL;
}

static void build_audio(BUILD *build, int i, uint32_t buf) {
  DAW_PLAN *plan = build->pl;
  const DAW_TRACK *track = build->p->tracks[i];
  AUDIO audio = {.track_id = track->id,
                 .track = (uint32_t)i,
                 .monitor = track->frozen ? DAW_MONITOR_OFF : track->monitor,
                 .arm = track->arm && !track->frozen};

  for (int c = 0; c < 2; c++) {
    audio.slot[c] = !track->frozen && track->input.source &&
                            track->slot[c] >= 0 &&
                            track->slot[c] < DAW_PLAN_INPUTS
                        ? track->slot[c]
                        : -1;
  }

  if (!(track->frozen ? frozen_region(track, &audio.regions, &audio.n)
                      : daw_clips_regions(track, &build->p->tempo,
                                          daw_tempo_map_frame(&build->p->tempo,
                                                              build->p->length),
                                          &audio.regions, &audio.n)) ||
      !daw_plan_grow(&plan->audio, &plan->cap_audio, plan->n_audio,
                     sizeof(AUDIO))) {
    free(audio.regions);
    daw_plan_fail(build, "out of memory");
    return;
  }

  for (int w = 0; w < 2 && !audio.st; w++) {
    /* prev, then the other */
    DAW_PLAN *from = w ? build->other : build->prev;
    for (size_t k = 0; from && k < from->n_audio && !audio.st; k++) {
      AUDIO *other_audio = &from->audio[k];
      if (other_audio->track_id == track->id && !other_audio->given) {
        audio.st = other_audio->st;
        audio.borrowed = 1;
        audio.other = w;
        audio.from = (uint32_t)k;
        other_audio->given = 1; /* undone on failure */
      }
    }
  }

  if (!audio.st) {
    audio.st = daw_clip_player_new(build->host ? build->host->streams : NULL);
    if (!audio.st) {
      free(audio.regions);
      daw_plan_fail(build, "out of memory");
      return;
    }
  }

  plan->audio[plan->n_audio] = audio;
  daw_plan_emit(
      build,
      (OP){.kind = OP_AUDIO, .dst = buf, .inst = (uint32_t)plan->n_audio});
  plan->n_audio++;
}

/* track i's devices into buf: a group's children summed first, an audio
 * track's clips */
void daw_plan_build_track(BUILD *build, int i, uint32_t buf) {
  const DAW_TRACK *track = build->p->tracks[i];
  if (track->kind == DAW_TRACK_GROUP) {
    build_children(build, i, buf);
  }

  else if (track->kind == DAW_TRACK_RETURN) {
    daw_plan_emit(build, (OP){.kind = OP_COPY,
                              .dst = buf,
                              .src = build->ret_in[i - build->first_ret]});
  }

  else if (track->kind == DAW_TRACK_AUDIO || track->frozen) {
    build_audio(build, i, buf);
  }

  else {
    daw_plan_emit(build, (OP){.kind = OP_CLEAR, .dst = buf});
  }

  if (!track->frozen) {
    /* frozen (d9e): its devices out, its file in */
    build_chain(build, &track->chain, buf, (uint32_t)i, ALL);
  }
}

/* track i's sends from tb (its devices' output) into the returns: before
 * its fader into a return that's pre, else through it too; only those
 * it reaches (daw_send_reaches: a return's into those after it, one
 * into a group from inside it). Every one, off or not (d9a): one at 0
 * is skipped while it stays there, and turned on it glides in. */
void daw_plan_track_sends(BUILD *build, int i, uint32_t tb) {
  const DAW_TRACK *track = build->p->tracks[i];
  for (int k = 0; k < build->n_ret; k++) {
    if (!daw_send_reaches(build->p, i, k)) {
      continue;
    }

    const int pre = build->p->tracks[build->first_ret + k]->chain.pre;
    daw_plan_emit(
        build, (OP){.kind = OP_MIX,
                    .dst = build->ret_in[k],
                    .src = tb,
                    .gain = daw_plan_gain_of(build, track->id, 1 + (uint32_t)k,
                                             &track->chain.mixer, pre),
                    .gain2 = pre ? 0
                                 : daw_plan_gain_of(build, track->id, 0,
                                                    &track->chain.mixer, 0),
                    .key = key(K_SEND, track->id, (uint32_t)k, 0)});
  }
}

/* the tracks inside group (-1: the master) summed into buf, then the
 * returns into it (the returns are the last tracks: every send into
 * them made by then) */
static void build_children(BUILD *build, int group, uint32_t buf) {
  const DAW_PROJECT *project = build->p;
  daw_plan_emit(build, (OP){.kind = OP_CLEAR, .dst = buf});

  for (size_t i = 0; i < project->n_tracks && !build->failed; i++) {
    const DAW_TRACK *track = project->tracks[i];
    if (daw_track_up(project, (int)i) != group) {
      continue;
    }

    /* a sidechain's source was built ahead, into a buffer of its own */
    const int ahead = build->post_fx[i] != BUF_NONE;
    uint32_t post_fx = ahead ? build->post_fx[i] : buf_take(build);

    if (build->mode == MODE_AROUND && build->from->slot_of &&
        build->from->slot_of[i] >= 0) {
      /* played ahead (plan_ahead.c): its output from its slot */
      post_fx = daw_plan_take_track(build, (int)i);
    }

    else if (!ahead) {
      daw_plan_build_track(build, (int)i, post_fx);
      if (build->mode == MODE_AHEAD) {
        daw_plan_slot_add(build, (int)i,
                          post_fx); /* its sends the live plan's */
      }

      else {
        daw_plan_track_sends(build, (int)i, post_fx);
      }
    }

    const uint32_t gain =
        daw_plan_gain_of(build, track->id, 0, &track->chain.mixer, 0);
    daw_plan_emit(build, (OP){.kind = OP_METER,
                              .src = post_fx,
                              .inst = 1 + (uint32_t)i,
                              .gain = gain});

    if (build->mode != MODE_AHEAD) {
      /* stems are offline's, never ahead */
      daw_plan_emit(build, (OP){.kind = OP_STEM,
                                .src = post_fx,
                                .inst = (uint32_t)i,
                                .gain = gain,
                                .key = key(K_STEM, track->id, 0, 0)});
    }

    daw_plan_emit(build, (OP){.kind = OP_MIX,
                              .dst = buf,
                              .src = post_fx,
                              .gain = gain,
                              .key = key(K_OUT, track->id, 0, 0)});
  }
}

/* the tracks' mute and solo copied for the realtime side, worked out */
static int heard(BUILD *build) {
  const DAW_PROJECT *project = build->p;
  DAW_PLAN *plan = build->pl;

  plan->heard =
      calloc(project->n_tracks ? project->n_tracks : 1, sizeof(HEARD));
  if (!plan->heard) {
    daw_plan_fail(build, "out of memory");
    return 0;
  }

  for (size_t i = 0; i < project->n_tracks; i++) {
    const DAW_TRACK *track = project->tracks[i];
    plan->heard[i] = (HEARD){.id = track->id,
                             .parent = daw_track_up(project, (int)i),
                             .ret = track->kind == DAW_TRACK_RETURN,
                             .mute = (uint8_t)!!track->chain.mixer.mute,
                             .solo = (uint8_t)!!track->chain.mixer.solo};
  }

  plan->n_heard = project->n_tracks;
  daw_plan_heard_work(plan);
  return 1;
}

static int check_tree(const DAW_PROJECT *project, BUILD *build) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    int parent = project->tracks[i]->parent;
    if (parent >= (int)i ||
        (parent >= 0 && project->tracks[parent]->kind != DAW_TRACK_GROUP)) {
      daw_plan_fail(build, "a track's parent isn't a group track before it");
      return 0;
    }
  }

  return 1;
}

/* prev's MIDI effects not in `plan`: the instruments on their tracks into
 * `plan`'s panic (d11) */
static int panic(DAW_PLAN *plan, const DAW_PLAN *prev) {
  for (size_t j = 0; prev && j < prev->n_nodes; j++) {
    const uint32_t id = prev->inst[prev->nodes[j].inst].id;
    int kept = 0;

    for (size_t k = 0; k < plan->n_nodes && !kept; k++) {
      kept = plan->inst[plan->nodes[k].inst].id == id;
    }

    for (size_t i = 0; !kept && i < plan->n_targets; i++) {
      if (plan->targets[i].track_id != prev->nodes[j].track_id) {
        continue;
      }

      size_t at = 0;
      while (at < plan->n_panic && plan->panic[at] != plan->targets[i].inst) {
        at++;
      }

      if (at == plan->n_panic) {
        uint32_t *g = realloc(plan->panic, (plan->n_panic + 1) * sizeof(*g));
        if (!g) {
          return 0;
        }

        plan->panic = g;
        plan->panic[plan->n_panic++] = plan->targets[i].inst;
      }
    }
  }

  return 1;
}

/* the instances by id (find), and their event queues */
/* the instances' parameter queues, param_cap each, in one block (again
 * once modulation's ticks are counted in: controls) */
int daw_plan_queues(DAW_PLAN *plan) {
  size_t params = 0;
  for (size_t i = 0; i < plan->n_inst; i++) {
    params += plan->inst[i].param_cap;
  }

  free(plan->param_q);
  plan->param_q = malloc((params ? params : 1) * sizeof(DAW_PARAM_AT));

  if (!plan->param_q) {
    return 0;
  }

  DAW_PARAM_AT *param_q = plan->param_q;
  for (size_t i = 0; i < plan->n_inst; i++) {
    plan->inst[i].params = param_q;
    param_q += plan->inst[i].param_cap;
  }

  return 1;
}

static int finish(DAW_PLAN *plan) {
  size_t n_inst = plan->n_inst ? plan->n_inst : 1;
  for (size_t i = 0; i < plan->n_inst; i++) {
    uint32_t n_params = plan->inst[i].type->n_params;
    plan->inst[i].param_cap =
        n_params > PARAM_QUEUE_MIN ? n_params : PARAM_QUEUE_MIN;
  }

  plan->by_id = malloc(n_inst * sizeof(uint32_t));
  plan->note_q = malloc(n_inst * NOTE_QUEUE * sizeof(DAW_NOTE_AT));
  plan->node_out = malloc(NOTE_QUEUE * sizeof(DAW_NOTE_AT));
  plan->ctl_q = malloc(n_inst * CTL_QUEUE * sizeof(DAW_CTL_AT));
  plan->mout = malloc(DAW_PLAN_MIDI_OUT * sizeof(DAW_PLAN_MIDI));
  plan->mout_node = malloc(DAW_PLAN_MIDI_OUT * sizeof(DAW_MIDI_OUT_AT));

  if (!plan->by_id || !plan->note_q || !daw_plan_queues(plan) ||
      !plan->node_out || !plan->ctl_q || !plan->mout || !plan->mout_node) {
    return 0;
  }

  for (size_t i = 0; i < plan->n_inst; i++) {
    plan->by_id[i] = (uint32_t)i;
    plan->inst[i].notes = plan->note_q + i * NOTE_QUEUE;
    plan->inst[i].ctls = plan->ctl_q + i * CTL_QUEUE;
  }

  sort_plan = plan;
  qsort(plan->by_id, plan->n_inst, sizeof(uint32_t), by_id);
  return 1;
}

DAW_PLAN *daw_plan_build(const DAW_PROJECT *project, DAW_PLAN *prev, char *err,
                         size_t errlen) {
  return daw_plan_build_host(project, prev, NULL, err, errlen);
}

static DAW_PLAN *build(BUILD build);

DAW_PLAN *daw_plan_build_host(const DAW_PROJECT *project, DAW_PLAN *prev,
                              const struct DAW_HOST *host, char *err,
                              size_t errlen) {
  return build((BUILD){
      .p = project, .prev = prev, .host = host, .err = err, .errlen = errlen});
}

DAW_PLAN *daw_plan_build_live(const DAW_PROJECT *project, DAW_PLAN *prev,
                              const struct DAW_HOST *host, char *err,
                              size_t errlen) {
  return daw_plan_build_live_from(project, prev, NULL, host, err, errlen);
}

DAW_PLAN *daw_plan_build_live_from(const DAW_PROJECT *project, DAW_PLAN *prev,
                                   DAW_PLAN *other, const struct DAW_HOST *host,
                                   char *err, size_t errlen) {
  return build((BUILD){.p = project,
                       .prev = prev,
                       .other = other,
                       .host = host,
                       .live = 1,
                       .err = err,
                       .errlen = errlen});
}

DAW_PLAN *daw_plan_build_ahead(const DAW_PROJECT *project, DAW_PLAN *prev,
                               DAW_PLAN *other, const struct DAW_HOST *host,
                               int live, const uint8_t *ahead, char *err,
                               size_t errlen) {
  return build((BUILD){.p = project,
                       .prev = prev,
                       .other = other,
                       .host = host,
                       .live = live,
                       .mode = MODE_AHEAD,
                       .ahead = ahead,
                       .err = err,
                       .errlen = errlen});
}

DAW_PLAN *daw_plan_build_around(const DAW_PROJECT *project, DAW_PLAN *prev,
                                DAW_PLAN *other, const struct DAW_HOST *host,
                                int live, const DAW_PLAN *ahead, char *err,
                                size_t errlen) {
  return build((BUILD){.p = project,
                       .prev = prev,
                       .other = other,
                       .host = host,
                       .live = live,
                       .mode = MODE_AROUND,
                       .from = ahead,
                       .err = err,
                       .errlen = errlen});
}

/* the ahead plan's top: every track ahead whose parent isn't, in order,
 * into a slot; its master silent */
static void build_ahead(BUILD *build) {
  const DAW_PROJECT *project = build->p;
  DAW_PLAN *plan = build->pl;

  plan->master = buf_take(build);
  daw_plan_emit(build, (OP){.kind = OP_CLEAR, .dst = plan->master});

  for (size_t i = 0; i < project->n_tracks && !build->failed; i++) {
    const int parent = project->tracks[i]->parent;
    if (build->ahead[i] && (parent < 0 || !build->ahead[parent])) {
      const uint32_t tb = buf_take(build);
      daw_plan_build_track(build, (int)i, tb);
      daw_plan_slot_add(build, (int)i, tb);
    }
  }

  daw_plan_compensate(build);
}

static DAW_PLAN *build(BUILD build) {
  const DAW_PROJECT *project = build.p;
  DAW_PLAN *prev = build.prev;
  char *err = build.err;
  const size_t errlen = build.errlen;
  DAW_PLAN *plan = calloc(1, sizeof(*plan));

  build.pl = plan;
  if (!plan) {
    if (errlen) {
      snprintf(err, errlen, "out of memory");
    }

    return NULL;
  }

  if (check_tree(project, &build) && heard(&build) &&
      daw_plan_sidechains(&build) && build.mode == MODE_AHEAD) {
    plan->key_root = project->key_root;
    plan->key_scale = project->key_scale;
    build_ahead(&build);
  }

  else if (!build.failed) {
    for (int k = 0; k < build.n_ret; k++) {
      daw_plan_emit(&build, (OP){.kind = OP_CLEAR, .dst = build.ret_in[k]});
    }

    for (size_t i = 0; i < project->n_tracks; i++) {
      if (build.tapped[i]) {
        daw_plan_prebuild(&build, (int)i);
      }
    }

    uint32_t master = buf_take(&build);
    plan->master = master;
    plan->key_root = project->key_root;
    plan->key_scale = project->key_scale;
    build_children(&build, -1, master);
    build_chain(&build, &project->master, master, UINT32_MAX, ALL);
    /* at 1 the same bits: the fader's live */
    daw_plan_emit(&build, (OP){.kind = OP_SCALE,
                               .dst = master,
                               .gain = daw_plan_gain_of(
                                   &build, 0, 0, &project->master.mixer, 0)});
    daw_plan_emit(
        &build, (OP){.kind = OP_METER, .src = master, .gl = 1.0f, .gr = 1.0f});
    daw_plan_compensate(&build);
  }

  if (build.mode == MODE_AROUND && !build.failed) {
    /* an ahead group's tracks: their faders' inputs as late as the ahead
     * plan found them (their lanes read that far back, as the whole
     * plan's) -- a top one's is this plan's, its slot's latency */
    const DAW_PLAN *from = build.from;
    for (size_t i = 0; from->slot_of && i < project->n_tracks; i++) {
      const int parent = project->tracks[i]->parent;
      if (from->slot_of[i] >= 0 && parent >= 0 && from->slot_of[parent] >= 0) {
        plan->heard[i].lat = from->heard[i].lat;
        plan->heard[i].own = from->heard[i].own;
      }
    }

    plan->with = (DAW_PLAN *)from; /* the UI side's lookups: both */
    plan->n_take = from->n_slots;
    plan->take = calloc(plan->n_take ? plan->n_take : 1, sizeof(*plan->take));

    if (!plan->take) {
      daw_plan_fail(&build, "out of memory");
    }
  }

  daw_plan_automation(&build);
  if (!build.failed) {
    plan->n_meters = project->n_tracks + 1;
    plan->n_in_meters = project->n_tracks;
    plan->bufs =
        calloc((size_t)plan->n_bufs * DAW_MAX_BLOCK * 2, sizeof(float));
    plan->meters = calloc(plan->n_meters * DAW_METER_VALUES, sizeof(float));
    plan->in_meters = calloc(plan->n_in_meters * 2 + 1, sizeof(float));
    plan->ramps =
        malloc((plan->n_gains + 1) * DAW_MAX_BLOCK * 2 * sizeof(float));
    plan->ramp2 = malloc(DAW_MAX_BLOCK * 2 * sizeof(float));
    plan->stem_buf = malloc(DAW_MAX_BLOCK * 2 * sizeof(float));

    for (size_t i = 0; plan->ramps && i < plan->n_gains; i++) {
      plan->gains[i].ramp = plan->ramps + i * DAW_MAX_BLOCK * 2;
    }

    if (!plan->bufs || !plan->meters || !plan->in_meters || !plan->ramps ||
        !plan->ramp2 || !plan->stem_buf || !finish(plan) ||
        !daw_plan_controls(project, plan, prev, build.other) ||
        !panic(plan, prev) || !daw_plan_deps(plan)) {
      daw_plan_fail(&build, "out of memory");
    }
  }

  /* the kept instances become this plan's, or go back to prev (or the
   * other plan they came from) */
  for (size_t i = 0; i < plan->n_inst; i++) {
    if (plan->inst[i].borrowed) {
      (plan->inst[i].other ? build.other : prev)
          ->inst[plan->inst[i].from]
          .given = !build.failed;
      plan->inst[i].borrowed = build.failed;
      plan->inst[i].kept = !build.failed;
    }
  }

  for (size_t i = 0; i < plan->n_audio; i++) {
    if (plan->audio[i].borrowed) {
      (plan->audio[i].other ? build.other : prev)
          ->audio[plan->audio[i].from]
          .given = !build.failed;
      plan->audio[i].borrowed = build.failed;
      plan->audio[i].kept = !build.failed;
    }
  }

  for (size_t i = 0; i < plan->n_delays; i++) {
    if (plan->delays[i].borrowed) {
      (plan->delays[i].other ? build.other : prev)
          ->delays[plan->delays[i].from]
          .given = !build.failed;
      plan->delays[i].borrowed = build.failed;
      plan->delays[i].kept = !build.failed;
    }
  }

  for (size_t i = 0; i < plan->n_racks; i++) {
    if (plan->racks[i].borrowed) {
      (plan->racks[i].other ? build.other : prev)
          ->racks[plan->racks[i].from]
          .given = !build.failed;
      plan->racks[i].borrowed = build.failed;
      plan->racks[i].kept = !build.failed;
    }
  }

  if (plan->clock_borrowed) {
    prev->clock_given = !build.failed;
    plan->clock_borrowed = build.failed;
    plan->clock_kept = !build.failed;
  }

  free(build.tapped);
  free(build.state);
  free(build.post_fx);
  free(build.post_mix);
  free(build.uses);

  if (build.failed) {
    daw_plan_free(plan);
    return NULL;
  }

  return plan;
}
