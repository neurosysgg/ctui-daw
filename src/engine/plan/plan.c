#include "plan_internal.h"

void daw_plan_hand_back(DAW_PLAN *pl, DAW_PLAN *prev, DAW_PLAN *other) {
  if (!pl) {
    return;
  }
#define BACK(x)                                                                \
  do {                                                                         \
    for (size_t i = 0; i < pl->n_##x; i++) {                                   \
      if (pl->x[i].kept) {                                                     \
        (pl->x[i].other ? other : prev)->x[pl->x[i].from].given = 0;           \
        pl->x[i].kept = 0;                                                     \
        pl->x[i].borrowed = 1;                                                 \
      }                                                                        \
    }                                                                          \
  } while (0)
  BACK(inst);
  BACK(audio);
  BACK(delays);
  BACK(racks);
#undef BACK
  if (pl->clock_kept) {
    prev->clock_given = 0;
    pl->clock_kept = 0;
    pl->clock_borrowed = 1;
  }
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
    free(pl->inst[i].modt);
    free(pl->inst[i].mo.at);
  }
  for (size_t i = 0; i < pl->n_audio; i++) {
    if (!pl->audio[i].borrowed && !pl->audio[i].given) {
      daw_clip_player_free(pl->audio[i].st);
    }
    free(pl->audio[i].regions);
  }
  free(pl->audio);
  for (size_t i = 0; i < pl->n_delays; i++) {
    if (!pl->delays[i].borrowed && !pl->delays[i].given) {
      free(pl->delays[i].st);
    }
  }
  free(pl->delays);
  free(pl->stem_buf);
  for (size_t i = 0; i < pl->n_racks; i++) {
    if (!pl->racks[i].borrowed && !pl->racks[i].given) {
      free(pl->racks[i].mods);
    }
    free(pl->racks[i].modt);
    free(pl->racks[i].heard);
  }
  free(pl->ears);
  if (!pl->clock_borrowed && !pl->clock_given) {
    free(pl->clock);
  }
  free(pl->modts);
  free(pl->modr);
  free((void *)pl->shown);
  free(pl->racks);
  free(pl->maps);
  free(pl->learn);
  free(pl->work);
  free(pl->inst);
  free(pl->by_id);
  free(pl->note_q);
  free(pl->ctl_q);
  free(pl->param_q);
  free(pl->ops);
  free(pl->dep_at);
  free(pl->deps);
  free(pl->mix_src);
  daw_plan_tasks_free(pl);
  daw_plan_scratch_free(pl);
#ifdef DAW_PROFILE
  free(pl->prof_op);
#endif
  free(pl->gains);
  free(pl->heard);
  free(pl->chains);
  for (size_t i = 0; i < pl->n_autos; i++) {
    free(pl->autos[i].frame);
    free(pl->autos[i].value);
    free(pl->autos[i].curve);
    free(pl->autos[i].shape);
  }
  free(pl->autos);
  free(pl->gev);
  free(pl->ramps);
  free(pl->ramp2);
  free(pl->targets);
  free(pl->nodes);
  free(pl->links);
  free(pl->node_out);
  free(pl->mout);
  free(pl->mout_node);
  free(pl->panic);
  free(pl->bufs);
  free(pl->pending);
  free(pl->meters);
  free(pl->in_meters);
  free(pl->slot_of);
  free(pl->slot_track);
  free(pl->slot_buf);
  free(pl->slot_lat);
  free(pl->slot_id);
  free(pl->take);
  free(pl);
}

/* the same at the block's start */
void daw_plan_queue_param(DAW_PLAN *pl, INST *in, uint32_t index, float v) {
  daw_plan_set_at(pl, in, index, v, 0);
}

/* a resized delay's ring from the one before it (d9c): what went into
 * that one last, as many frames as both hold, comes out of this one in
 * its order, after silence for the rest (calloc's) */
static void delay_seed(DELAY *d) {
  const DELAY_ST *o = d->seed;
  const uint32_t m = d->n < d->seed_n ? d->n : d->seed_n;
  for (uint32_t k = 1; k <= m; k++) {
    const uint32_t from = (o->pos + d->seed_n - k) % d->seed_n;
    float *to = d->st->ring + (size_t)(d->n - k) * 2;
    to[0] = o->ring[(size_t)from * 2];
    to[1] = o->ring[(size_t)from * 2 + 1];
  }
  d->st->pos = 0;
  d->seed = NULL;
}

static void queue_note(DAW_PLAN *pl, uint32_t inst, uint32_t offset,
                       DAW_NOTE_EVENT ev);

void daw_plan_start(DAW_PLAN *pl) {
  for (size_t i = 0; i < pl->n_pending; i++) {
    const PENDING *q = &pl->pending[i];
    daw_plan_queue_param(pl, &pl->inst[q->inst], q->param, q->v);
  }
  pl->n_pending = 0;
  for (size_t i = 0; i < pl->n_panic; i++) {
    queue_note(pl, pl->panic[i], 0,
               (DAW_NOTE_EVENT){DAW_NOTE_CHOKE, 0, 0.0f, 0});
  }
  pl->n_panic = 0;
  for (size_t i = 0; i < pl->n_delays; i++) {
    if (pl->delays[i].seed) {
      delay_seed(&pl->delays[i]);
    }
  }
}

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
  t->tempo = m;
  t->key_root = t->key_scale = 0;
}

void daw_plan_meter(float *m, const float *src, size_t n, float gl, float gr) {
  float pl = m[DAW_METER_PEAK_L], pr = m[DAW_METER_PEAK_R];
  float sl = 0.0f, sr = 0.0f;
  /* eight lanes, left and right in turn: the peaks the same in any order
   * (a NaN never wins), the squares summed apart -- the RMS shown is
   * off by rounding only, nothing heard reads it */
  float pk[8], sq[8];
  for (int j = 0; j < 8; j++) {
    pk[j] = j & 1 ? pr : pl;
    sq[j] = 0.0f;
  }
  const float gain[8] = {gl, gr, gl, gr, gl, gr, gl, gr};
  size_t k = 0;
  for (; k + 8 <= n; k += 8) {
    for (int j = 0; j < 8; j++) {
      const float x = src[k + (size_t)j] * gain[j];
      const float a = fabsf(x);
      pk[j] = a > pk[j] ? a : pk[j];
      sq[j] += x * x;
    }
  }
  for (int j = 0; j < 8; j += 2) {
    pl = pk[j] > pl ? pk[j] : pl;
    pr = pk[j + 1] > pr ? pk[j + 1] : pr;
    sl += sq[j];
    sr += sq[j + 1];
  }
  for (; k < n; k += 2) {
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
int daw_plan_audio_input(DAW_PLAN *pl, const AUDIO *a, float *dst,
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

/* ev at offset into an instance's queue, after those at or before it (a
 * MIDI effect's notes come in later in the block than the live ones) */
static void queue_note(DAW_PLAN *pl, uint32_t inst, uint32_t offset,
                       DAW_NOTE_EVENT ev) {
  INST *in = &pl->inst[inst];
  if (in->n_notes == NOTE_QUEUE) {
    pl->dropped++;
    return;
  }
  uint32_t k = in->n_notes++;
  while (k > 0 && in->notes[k - 1].offset > offset) {
    in->notes[k] = in->notes[k - 1];
    k--;
  }
  in->notes[k] = (DAW_NOTE_AT){offset, ev};
}

/* a note on in t's pad: the other pads of its choke group stopped */
static void choke(DAW_PLAN *pl, const TARGET *t, uint32_t offset) {
  for (size_t i = 0; i < pl->n_targets; i++) {
    const TARGET *u = &pl->targets[i];
    if (u->track == t->track && u->rack == t->rack && u->choke == t->choke &&
        u->pad != t->pad) {
      queue_note(pl, u->inst, offset,
                 (DAW_NOTE_EVENT){DAW_NOTE_CHOKE, 0, 0.0f, 0});
    }
  }
}

/* ev at offset to what hears `from` on track (TARGET's: 0 the track's own
 * notes, k + 1 the MIDI effect nodes[k]'s) -- MIDI effects, then
 * instruments -- through their zones */
void daw_plan_deliver(DAW_PLAN *pl, size_t track, uint32_t from,
                      uint32_t offset, const DAW_NOTE_EVENT *ev) {
  for (int k = 0; k < 3; k++) {
    const int node = k < 2; /* the nodes, their links, the instruments */
    const TARGET *list = k == 0 ? pl->nodes : k == 1 ? pl->links : pl->targets;
    const size_t n = k == 0   ? pl->n_nodes
                     : k == 1 ? pl->n_links
                              : pl->n_targets;
    for (size_t i = 0; i < n; i++) {
      const TARGET *t = &list[i];
      if (t->track != track || t->from != from || ev->pitch < t->key_lo ||
          ev->pitch > t->key_hi) {
        continue;
      }
      if (ev->on && t->gate && !pl->chains[t->gate - 1].on) {
        continue; /* a MIDI rack's chain not heard: no note ons out */
      }
      /* an off goes wherever its key could have gone: the voice knows
       * whether it holds that note */
      if (ev->on && (ev->velocity < t->vel_lo || ev->velocity > t->vel_hi)) {
        continue;
      }
      if (!node && ev->on == 1 && t->choke) {
        choke(pl, t, offset);
      }
      DAW_NOTE_EVENT e = *ev;
      if (t->play >= 0) {
        e.pitch = (uint8_t)t->play;
      }
      queue_note(pl, t->inst, offset, e);
    }
  }
  for (size_t i = 0; ev->on != DAW_NOTE_CHOKE && i < pl->n_ears; i++) {
    const EAR *e = &pl->ears[i];
    if (e->rack < 0 || e->track != track || e->from != from ||
        ev->pitch < e->key_lo || ev->pitch > e->key_hi ||
        (ev->on && (ev->velocity < e->vel_lo || ev->velocity > e->vel_hi))) {
      continue;
    }
    RACK *r = &pl->racks[e->rack];
    if (r->n_heard == NOTE_QUEUE) {
      pl->dropped++;
      continue;
    }
    r->heard[r->n_heard++] = (DAW_NOTE_AT){offset + (uint32_t)r->shift, *ev};
  }
}

void daw_plan_note(DAW_PLAN *pl, size_t track, const DAW_NOTE_EVENT *ev) {
  daw_plan_deliver(pl, track, 0, 0, ev);
}

void daw_plan_note_at(DAW_PLAN *pl, size_t track, uint32_t offset,
                      const DAW_NOTE_EVENT *ev) {
  daw_plan_deliver(pl, track, 0, offset, ev);
}

void daw_plan_cue(DAW_PLAN *pl, const DAW_TRANSPORT *transport) {
  for (size_t i = 0; i < pl->n_audio; i++) {
    const AUDIO *a = &pl->audio[i];
    daw_clips_cue(a->st, a->regions, a->n, transport);
  }
}

int daw_plan_mixer(DAW_PLAN *pl, uint32_t track_id, float volume, float pan) {
  GAIN *g = daw_plan_gain_find(pl, track_id, 0, 0, 0);
  if (!g) {
    return 0;
  }
  g->volume = volume;
  g->pan = pan;
  daw_plan_gain_set(g, 0);
  return 1;
}

int daw_plan_track(DAW_PLAN *pl, uint32_t track_id, int mute, int solo) {
  for (size_t i = 0; i < pl->n_heard; i++) {
    if (pl->heard[i].id == track_id) {
      pl->heard[i].mute = (uint8_t)!!mute;
      pl->heard[i].solo = (uint8_t)!!solo;
      daw_plan_tracks_heard(pl);
      return 1;
    }
  }
  return 0;
}

int daw_plan_chain(DAW_PLAN *pl, uint32_t rack_id, uint32_t index,
                   const DAW_PLAN_CHAIN *c) {
  CHAIN_HEARD *h = daw_plan_chain_find(pl, rack_id, index);
  if (!h) {
    return 0;
  }
  h->mute = (uint8_t)!!c->mute;
  h->solo = (uint8_t)!!c->solo;
  GAIN *g = daw_plan_gain_find(pl, 0, rack_id, index, 0);
  if (g) {
    g->volume = c->volume;
    g->pan = c->pan;
    daw_plan_gain_set(g, 0);
  }
  const RACK *r = daw_plan_find_rack(pl, rack_id);
  daw_plan_chains_heard(pl, rack_id, r ? r->live[DAW_RACK_SELECTOR] : 0.0f);
  return 1;
}

int daw_plan_chain_send(DAW_PLAN *pl, uint32_t rack_id, uint32_t index,
                        uint32_t k, float gain) {
  GAIN *g = daw_plan_gain_find(pl, 0, rack_id, index, 1 + k);
  if (!g) {
    return 0;
  }
  g->level = gain;
  daw_plan_gain_set(g, 0);
  return 1;
}

void daw_plan_stems(DAW_PLAN *pl, float *const *stems, size_t n) {
  pl->stems = stems;
  pl->n_stems = stems ? n : 0;
}

void daw_plan_stems_raw(DAW_PLAN *pl, int raw) { pl->stems_raw = raw; }

int daw_plan_send(DAW_PLAN *pl, uint32_t track_id, uint32_t k, float gain) {
  GAIN *g = daw_plan_gain_find(pl, track_id, 0, 0, 1 + k);
  if (!g) {
    return 0;
  }
  g->level = gain;
  daw_plan_gain_set(g, 0);
  return 1;
}

int64_t daw_plan_latency(const DAW_PLAN *pl) { return pl->latency; }

int daw_plan_latency_moved(DAW_PLAN *pl) {
  return pl && (atomic_load_explicit(&pl->moved, memory_order_relaxed) ||
                daw_plan_latency_moved(pl->with));
}

uint32_t daw_plan_device_latency(DAW_PLAN *pl, uint32_t device_id) {
  INST *in = pl ? daw_plan_find(pl, device_id) : NULL;
  if (!in && pl && pl->with) {
    return daw_plan_device_latency(pl->with, device_id);
  }
  return in ? atomic_load_explicit(&in->now, memory_order_relaxed) + in->extra
            : 0;
}

int64_t daw_plan_track_latency(const DAW_PLAN *pl, uint32_t track_id) {
  for (size_t i = 0; pl && i < pl->n_heard; i++) {
    if (pl->heard[i].id == track_id) {
      return pl->heard[i].own;
    }
  }
  return 0;
}

size_t daw_plan_delays(const DAW_PLAN *pl) { return pl->n_delays; }

void daw_plan_sleep(DAW_PLAN *pl, float db) {
  pl->sleep = db < 0.0f ? daw_fx_db(db) : 0.0f;
}

const char *daw_plan_op(const DAW_PLAN *pl, size_t i, uint32_t *device_id) {
  static const char *const names[] = {
      [OP_CLEAR] = "clear", [OP_COPY] = "copy",   [OP_DEVICE] = "device",
      [OP_MIX] = "mix",     [OP_SCALE] = "scale", [OP_METER] = "meter",
      [OP_AUDIO] = "audio", [OP_STEM] = "stem",   [OP_DELAY] = "delay",
      [OP_SPLIT] = "split", [OP_TAKE] = "take"};
  const OP *op = &pl->ops[i];
  *device_id = op->kind == OP_DEVICE ||
                       (op->kind == OP_SPLIT && daw_rack_banded(op->split))
                   ? pl->inst[op->inst].id
                   : 0;
  return names[op->kind];
}

int daw_plan_profile_hook(DAW_PLAN *pl, DAW_PLAN_PROF_HOOK hook, void *user) {
#ifdef DAW_PROFILE
  pl->hook = hook;
  pl->hook_user = user;
  return 1;
#else
  (void)pl;
  (void)hook;
  (void)user;
  return 0;
#endif
}

size_t daw_plan_ops(const DAW_PLAN *pl) { return pl->n_ops; }
size_t daw_plan_buffers(const DAW_PLAN *pl) { return pl->n_bufs; }
/* the UI side's lookups by instance: a live plan's, then its ahead
 * plan's (DAW_PLAN.with) */
size_t daw_plan_instances(const DAW_PLAN *pl) {
  return pl->n_inst + (pl->with ? pl->with->n_inst : 0);
}
size_t daw_plan_kept(const DAW_PLAN *pl) { return pl->n_kept; }

void *daw_plan_instance(const DAW_PLAN *pl, size_t i, uint32_t *device_id,
                        const DAW_DEVICE_TYPE **type, const void **data) {
  if (i >= pl->n_inst) {
    return daw_plan_instance(pl->with, i - pl->n_inst, device_id, type, data);
  }
  *device_id = pl->inst[i].id;
  *type = pl->inst[i].type;
  *data = pl->inst[i].data;
  return pl->inst[i].st;
}

size_t daw_plan_instance_size(const DAW_PLAN *pl, size_t i) {
  return i >= pl->n_inst ? daw_plan_instance_size(pl->with, i - pl->n_inst)
                         : pl->inst[i].st_size;
}

const void *daw_plan_state(const DAW_PLAN *pl, uint32_t device_id) {
  for (size_t i = 0; i < pl->n_inst; i++) {
    if (pl->inst[i].id == device_id) {
      return pl->inst[i].st;
    }
  }
  return pl->with ? daw_plan_state(pl->with, device_id) : NULL;
}
