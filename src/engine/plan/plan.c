#include "plan_internal.h"

void daw_plan_hand_back(DAW_PLAN *plan, DAW_PLAN *prev, DAW_PLAN *other) {
  if (!plan) {
    return;
  }
#define BACK(x)                                                                \
  do {                                                                         \
    for (size_t i = 0; i < plan->n_##x; i++) {                                 \
      if (plan->x[i].kept) {                                                   \
        (plan->x[i].other ? other : prev)->x[plan->x[i].from].given = 0;       \
        plan->x[i].kept = 0;                                                   \
        plan->x[i].borrowed = 1;                                               \
      }                                                                        \
    }                                                                          \
  } while (0)
  BACK(inst);
  BACK(audio);
  BACK(delays);
  BACK(racks);
#undef BACK
  if (plan->clock_kept) {
    prev->clock_given = 0;
    plan->clock_kept = 0;
    plan->clock_borrowed = 1;
  }
}

void daw_plan_free(DAW_PLAN *plan) {
  if (!plan) {
    return;
  }

  for (size_t i = 0; i < plan->n_inst; i++) {
    if (!plan->inst[i].borrowed && !plan->inst[i].given) {
      if (plan->inst[i].type->fini) {
        plan->inst[i].type->fini(plan->inst[i].st);
      }

      free(plan->inst[i].st);
    }

    free(plan->inst[i].shadow);
    free(plan->inst[i].live);
    free(plan->inst[i].modt);
    free(plan->inst[i].mo.at);
  }

  for (size_t i = 0; i < plan->n_audio; i++) {
    if (!plan->audio[i].borrowed && !plan->audio[i].given) {
      daw_clip_player_free(plan->audio[i].st);
    }

    free(plan->audio[i].regions);
  }

  free(plan->audio);
  for (size_t i = 0; i < plan->n_delays; i++) {
    if (!plan->delays[i].borrowed && !plan->delays[i].given) {
      free(plan->delays[i].st);
    }
  }

  free(plan->delays);
  free(plan->stem_buf);

  for (size_t i = 0; i < plan->n_racks; i++) {
    if (!plan->racks[i].borrowed && !plan->racks[i].given) {
      free(plan->racks[i].mods);
    }

    free(plan->racks[i].modt);
    free(plan->racks[i].heard);
  }

  free(plan->ears);
  if (!plan->clock_borrowed && !plan->clock_given) {
    free(plan->clock);
  }

  free(plan->modts);
  free(plan->modr);
  free((void *)plan->shown);
  free(plan->racks);
  free(plan->maps);
  free(plan->learn);
  free(plan->work);
  free(plan->inst);
  free(plan->by_id);
  free(plan->note_q);
  free(plan->ctl_q);
  free(plan->param_q);
  free(plan->ops);
  free(plan->dep_at);
  free(plan->deps);
  free(plan->mix_src);
  daw_plan_tasks_free(plan);
  daw_plan_scratch_free(plan);
#ifdef DAW_PROFILE
  free(plan->prof_op);
#endif
  free(plan->gains);
  free(plan->heard);
  free(plan->chains);

  for (size_t i = 0; i < plan->n_autos; i++) {
    free(plan->autos[i].frame);
    free(plan->autos[i].value);
    free(plan->autos[i].curve);
    free(plan->autos[i].shape);
  }

  free(plan->autos);
  free(plan->gev);
  free(plan->ramps);
  free(plan->ramp2);
  free(plan->targets);
  free(plan->nodes);
  free(plan->links);
  free(plan->node_out);
  free(plan->mout);
  free(plan->mout_node);
  free(plan->panic);
  free(plan->bufs);
  free(plan->pending);
  free(plan->meters);
  free(plan->in_meters);
  free(plan->slot_of);
  free(plan->slot_track);
  free(plan->slot_buf);
  free(plan->slot_lat);
  free(plan->slot_id);
  free(plan->take);
  free(plan);
}

/* the same at the block's start */
void daw_plan_queue_param(DAW_PLAN *plan, INST *in, uint32_t index,
                          float value) {
  daw_plan_set_at(plan, in, index, value, 0);
}

/* a resized delay's ring from the one before it (d9c): what went into
 * that one last, as many frames as both hold, comes out of this one in
 * its order, after silence for the rest (calloc's) */
static void delay_seed(DELAY *delay) {
  const DELAY_ST *delay_state = delay->seed;
  const uint32_t part = delay->n < delay->seed_n ? delay->n : delay->seed_n;

  for (uint32_t k = 1; k <= part; k++) {
    const uint32_t from =
        (delay_state->pos + delay->seed_n - k) % delay->seed_n;
    float *to = delay->st->ring + (size_t)(delay->n - k) * 2;

    to[0] = delay_state->ring[(size_t)from * 2];
    to[1] = delay_state->ring[(size_t)from * 2 + 1];
  }

  delay->st->pos = 0;
  delay->seed = NULL;
}

static void queue_note(DAW_PLAN *plan, uint32_t inst, uint32_t offset,
                       DAW_NOTE_EVENT event);

void daw_plan_start(DAW_PLAN *plan) {
  for (size_t i = 0; i < plan->n_pending; i++) {
    const PENDING *q = &plan->pending[i];
    daw_plan_queue_param(plan, &plan->inst[q->inst], q->param, q->v);
  }

  plan->n_pending = 0;
  for (size_t i = 0; i < plan->n_panic; i++) {
    queue_note(plan, plan->panic[i], 0,
               (DAW_NOTE_EVENT){DAW_NOTE_CHOKE, 0, 0.0f, 0});
  }

  plan->n_panic = 0;
  for (size_t i = 0; i < plan->n_delays; i++) {
    if (plan->delays[i].seed) {
      delay_seed(&plan->delays[i]);
    }
  }
}

void daw_transport_at(DAW_TRANSPORT *transport, const DAW_TEMPO_MAP *tempo_map,
                      uint32_t rate, int64_t frame, int playing) {
  const int64_t tick = daw_tempo_map_tick(tempo_map, frame);
  const DAW_TEMPO_SEG *seg = daw_tempo_map_at(tempo_map, tick);

  transport->rate = rate;
  transport->playing = (uint32_t)playing;
  transport->frame = frame;
  transport->beat = (double)tick / DAW_PPQN;
  /* frames per beat = PPQN * num / den */
  transport->bpm = seg->rate.num ? (double)rate * 60.0 * (double)seg->rate.den /
                                       ((double)seg->rate.num * DAW_PPQN)
                                 : 0.0;
  transport->beats_per_bar = seg->beats_per_bar;
  transport->beat_unit = seg->beat_unit ? seg->beat_unit : 4;
  const DAW_TEMPO_SEG *pt =
      daw_tempo_map_point(tempo_map, tick); /* bars' start */
  const int64_t bar = daw_tempo_seg_bar(pt);
  const int64_t rel = tick - pt->tick;

  transport->bar_beat =
      (double)(pt->tick + (rel < 0 ? 0 : rel / bar * bar)) / DAW_PPQN;
  transport->looping = 0;
  transport->loop_start = transport->loop_end = 0;
  transport->recording = 0;
  transport->tempo = tempo_map;
  transport->key_root = transport->key_scale = 0;
}

void daw_plan_meter(float *meter, const float *src, size_t count, float gain_l,
                    float gain_r) {
  float peak_l = meter[DAW_METER_PEAK_L];
  float peak_r = meter[DAW_METER_PEAK_R];
  float sl = 0.0f;
  float sr = 0.0f;
  /* eight lanes, left and right in turn: the peaks the same in any order
   * (a NaN never wins), the squares summed apart -- the RMS shown is
   * off by rounding only, nothing heard reads it */
  float peak[8];
  float sq[8];

  for (int j = 0; j < 8; j++) {
    peak[j] = j & 1 ? peak_r : peak_l;
    sq[j] = 0.0f;
  }

  const float gain[8] = {gain_l, gain_r, gain_l, gain_r,
                         gain_l, gain_r, gain_l, gain_r};
  size_t idx = 0;

  for (; idx + 8 <= count; idx += 8) {
    for (int j = 0; j < 8; j++) {
      const float x = src[idx + (size_t)j] * gain[j];
      const float a = fabsf(x);

      peak[j] = a > peak[j] ? a : peak[j];
      sq[j] += x * x;
    }
  }

  for (int j = 0; j < 8; j += 2) {
    peak_l = peak[j] > peak_l ? peak[j] : peak_l;
    peak_r = peak[j + 1] > peak_r ? peak[j + 1] : peak_r;
    sl += sq[j];
    sr += sq[j + 1];
  }

  for (; idx < count; idx += 2) {
    float l = src[idx] * gain_l;
    float r = src[idx + 1] * gain_r;

    peak_l = fabsf(l) > peak_l ? fabsf(l) : peak_l;
    peak_r = fabsf(r) > peak_r ? fabsf(r) : peak_r;
    sl += l * l;
    sr += r * r;
  }

  meter[DAW_METER_PEAK_L] = peak_l;
  meter[DAW_METER_PEAK_R] = peak_r;
  meter[DAW_METER_SQ_L] += sl;
  meter[DAW_METER_SQ_R] += sr;
}

const float *daw_plan_meters(const DAW_PLAN *plan, size_t *count) {
  *count = plan->n_meters;
  return plan->meters;
}

const float *daw_plan_input_meters(const DAW_PLAN *plan, size_t *count) {
  *count = plan->n_in_meters;
  return plan->in_meters;
}

void daw_plan_inputs(DAW_PLAN *plan, const float *const *in) {
  for (int k = 0; k < DAW_PLAN_INPUTS; k++) {
    plan->in[k] = in ? in[k] : NULL;
  }
}

/* an audio track's input into dst (interleaved stereo: a mono input on
 * both sides), its peaks onto its meter; whether it's heard */
int daw_plan_audio_input(DAW_PLAN *plan, const AUDIO *audio, float *dst,
                         uint32_t frames, const DAW_TRANSPORT *transport) {
  if (audio->slot[0] < 0) {
    return 0;
  }

  const float *l = plan->in[audio->slot[0]];
  const float *r = audio->slot[1] >= 0 ? plan->in[audio->slot[1]] : l;
  float *meter = plan->in_meters + (size_t)audio->track * 2;
  float peak[2] = {meter[0], meter[1]};

  for (uint32_t k = 0; k < frames; k++) {
    float x = l ? fabsf(l[k]) : 0.0f;
    float y = r ? fabsf(r[k]) : 0.0f;

    peak[0] = x > peak[0] ? x : peak[0];
    peak[1] = y > peak[1] ? y : peak[1];
  }

  meter[0] = peak[0];
  meter[1] = peak[1];
  const int hear = audio->monitor == DAW_MONITOR_IN ||
                   (audio->monitor == DAW_MONITOR_AUTO && audio->arm &&
                    (!transport->playing || transport->recording));

  if (hear) {
    for (uint32_t k = 0; k < frames; k++) {
      dst[2 * k] = l ? l[k] : 0.0f;
      dst[2 * k + 1] = r ? r[k] : 0.0f;
    }
  }

  return hear;
}

void daw_plan_meters_reset(DAW_PLAN *plan) {
  memset(plan->meters, 0, plan->n_meters * DAW_METER_VALUES * sizeof(float));
  memset(plan->in_meters, 0, plan->n_in_meters * 2 * sizeof(float));
}

/* `event` at offset into an instance's queue, after those at or before it (a
 * MIDI effect's notes come in later in the block than the live ones) */
static void queue_note(DAW_PLAN *plan, uint32_t inst, uint32_t offset,
                       DAW_NOTE_EVENT event) {
  INST *in = &plan->inst[inst];
  if (in->n_notes == NOTE_QUEUE) {
    plan->dropped++;
    return;
  }

  uint32_t n_notes = in->n_notes++;
  while (n_notes > 0 && in->notes[n_notes - 1].offset > offset) {
    in->notes[n_notes] = in->notes[n_notes - 1];
    n_notes--;
  }

  in->notes[n_notes] = (DAW_NOTE_AT){offset, event};
}

/* a note on in `target`'s pad: the other pads of its choke group stopped */
static void choke(DAW_PLAN *plan, const TARGET *target, uint32_t offset) {
  for (size_t i = 0; i < plan->n_targets; i++) {
    const TARGET *the_target = &plan->targets[i];
    if (the_target->track == target->track &&
        the_target->rack == target->rack &&
        the_target->choke == target->choke && the_target->pad != target->pad) {
      queue_note(plan, the_target->inst, offset,
                 (DAW_NOTE_EVENT){DAW_NOTE_CHOKE, 0, 0.0f, 0});
    }
  }
}

/* `event` at offset to what hears `from` on track (TARGET's: 0 the track's own
 * notes, k + 1 the MIDI effect nodes[k]'s) -- MIDI effects, then
 * instruments -- through their zones */
void daw_plan_deliver(DAW_PLAN *plan, size_t track, uint32_t from,
                      uint32_t offset, const DAW_NOTE_EVENT *event) {
  for (int k = 0; k < 3; k++) {
    const int node = k < 2; /* the nodes, their links, the instruments */
    const TARGET *list = k == 0   ? plan->nodes
                         : k == 1 ? plan->links
                                  : plan->targets;
    const size_t n_nodes = k == 0   ? plan->n_nodes
                           : k == 1 ? plan->n_links
                                    : plan->n_targets;

    for (size_t i = 0; i < n_nodes; i++) {
      const TARGET *target = &list[i];
      if (target->track != track || target->from != from ||
          event->pitch < target->key_lo || event->pitch > target->key_hi) {
        continue;
      }

      if (event->on && target->gate && !plan->chains[target->gate - 1].on) {
        continue; /* a MIDI rack's chain not heard: no note ons out */
      }

      /* an off goes wherever its key could have gone: the voice knows
       * whether it holds that note */
      if (event->on && (event->velocity < target->vel_lo ||
                        event->velocity > target->vel_hi)) {
        continue;
      }

      if (!node && event->on == 1 && target->choke) {
        choke(plan, target, offset);
      }

      DAW_NOTE_EVENT incoming = *event;
      if (target->play >= 0) {
        incoming.pitch = (uint8_t)target->play;
      }

      queue_note(plan, target->inst, offset, incoming);
    }
  }

  for (size_t i = 0; event->on != DAW_NOTE_CHOKE && i < plan->n_ears; i++) {
    const EAR *ear = &plan->ears[i];
    if (ear->rack < 0 || ear->track != track || ear->from != from ||
        event->pitch < ear->key_lo || event->pitch > ear->key_hi ||
        (event->on &&
         (event->velocity < ear->vel_lo || event->velocity > ear->vel_hi))) {
      continue;
    }

    RACK *rack = &plan->racks[ear->rack];
    if (rack->n_heard == NOTE_QUEUE) {
      plan->dropped++;
      continue;
    }

    rack->heard[rack->n_heard++] =
        (DAW_NOTE_AT){offset + (uint32_t)rack->shift, *event};
  }
}

void daw_plan_note(DAW_PLAN *plan, size_t track, const DAW_NOTE_EVENT *event) {
  daw_plan_deliver(plan, track, 0, 0, event);
}

void daw_plan_note_at(DAW_PLAN *plan, size_t track, uint32_t offset,
                      const DAW_NOTE_EVENT *event) {
  daw_plan_deliver(plan, track, 0, offset, event);
}

void daw_plan_cue(DAW_PLAN *plan, const DAW_TRANSPORT *transport) {
  for (size_t i = 0; i < plan->n_audio; i++) {
    const AUDIO *audio = &plan->audio[i];
    daw_clips_cue(audio->st, audio->regions, audio->n, transport);
  }
}

int daw_plan_mixer(DAW_PLAN *plan, uint32_t track_id, float volume, float pan) {
  GAIN *gain = daw_plan_gain_find(plan, track_id, 0, 0, 0);
  if (!gain) {
    return 0;
  }

  gain->volume = volume;
  gain->pan = pan;
  daw_plan_gain_set(gain, 0);

  return 1;
}

int daw_plan_track(DAW_PLAN *plan, uint32_t track_id, int mute, int solo) {
  for (size_t i = 0; i < plan->n_heard; i++) {
    if (plan->heard[i].id == track_id) {
      plan->heard[i].mute = (uint8_t)!!mute;
      plan->heard[i].solo = (uint8_t)!!solo;
      daw_plan_tracks_heard(plan);

      return 1;
    }
  }

  return 0;
}

int daw_plan_chain(DAW_PLAN *plan, uint32_t rack_id, uint32_t index,
                   const DAW_PLAN_CHAIN *chain) {
  CHAIN_HEARD *h = daw_plan_chain_find(plan, rack_id, index);
  if (!h) {
    return 0;
  }

  h->mute = (uint8_t)!!chain->mute;
  h->solo = (uint8_t)!!chain->solo;
  GAIN *gain = daw_plan_gain_find(plan, 0, rack_id, index, 0);

  if (gain) {
    gain->volume = chain->volume;
    gain->pan = chain->pan;
    daw_plan_gain_set(gain, 0);
  }

  const RACK *rack = daw_plan_find_rack(plan, rack_id);
  daw_plan_chains_heard(plan, rack_id,
                        rack ? rack->live[DAW_RACK_SELECTOR] : 0.0f);
  return 1;
}

int daw_plan_chain_send(DAW_PLAN *plan, uint32_t rack_id, uint32_t index,
                        uint32_t idx, float gain) {
  GAIN *other_gain = daw_plan_gain_find(plan, 0, rack_id, index, 1 + idx);
  if (!other_gain) {
    return 0;
  }

  other_gain->level = gain;
  daw_plan_gain_set(other_gain, 0);
  return 1;
}

void daw_plan_stems(DAW_PLAN *plan, float *const *stems, size_t count) {
  plan->stems = stems;
  plan->n_stems = stems ? count : 0;
}

void daw_plan_stems_raw(DAW_PLAN *plan, int raw) { plan->stems_raw = raw; }

int daw_plan_send(DAW_PLAN *plan, uint32_t track_id, uint32_t idx, float gain) {
  GAIN *other_gain = daw_plan_gain_find(plan, track_id, 0, 0, 1 + idx);
  if (!other_gain) {
    return 0;
  }

  other_gain->level = gain;
  daw_plan_gain_set(other_gain, 0);
  return 1;
}

int64_t daw_plan_latency(const DAW_PLAN *plan) { return plan->latency; }

int daw_plan_latency_moved(DAW_PLAN *plan) {
  return plan && (atomic_load_explicit(&plan->moved, memory_order_relaxed) ||
                  daw_plan_latency_moved(plan->with));
}

uint32_t daw_plan_device_latency(DAW_PLAN *plan, uint32_t device_id) {
  INST *in = plan ? daw_plan_find(plan, device_id) : NULL;
  if (!in && plan && plan->with) {
    return daw_plan_device_latency(plan->with, device_id);
  }

  return in ? atomic_load_explicit(&in->now, memory_order_relaxed) + in->extra
            : 0;
}

int64_t daw_plan_track_latency(const DAW_PLAN *plan, uint32_t track_id) {
  for (size_t i = 0; plan && i < plan->n_heard; i++) {
    if (plan->heard[i].id == track_id) {
      return plan->heard[i].own;
    }
  }

  return 0;
}

size_t daw_plan_delays(const DAW_PLAN *plan) { return plan->n_delays; }

void daw_plan_sleep(DAW_PLAN *plan, float db) {
  plan->sleep = db < 0.0f ? daw_fx_db(db) : 0.0f;
}

const char *daw_plan_op(const DAW_PLAN *plan, size_t i, uint32_t *device_id) {
  static const char *const names[] = {
      [OP_CLEAR] = "clear", [OP_COPY] = "copy",   [OP_DEVICE] = "device",
      [OP_MIX] = "mix",     [OP_SCALE] = "scale", [OP_METER] = "meter",
      [OP_AUDIO] = "audio", [OP_STEM] = "stem",   [OP_DELAY] = "delay",
      [OP_SPLIT] = "split", [OP_TAKE] = "take"};
  const OP *op = &plan->ops[i];

  *device_id = op->kind == OP_DEVICE ||
                       (op->kind == OP_SPLIT && daw_rack_banded(op->split))
                   ? plan->inst[op->inst].id
                   : 0;
  return names[op->kind];
}

int daw_plan_profile_hook(DAW_PLAN *plan, DAW_PLAN_PROF_HOOK hook, void *user) {
#ifdef DAW_PROFILE
  plan->hook = hook;
  plan->hook_user = user;
  return 1;
#else
  (void)plan;
  (void)hook;
  (void)user;

  return 0;
#endif
}

size_t daw_plan_ops(const DAW_PLAN *plan) { return plan->n_ops; }
size_t daw_plan_buffers(const DAW_PLAN *plan) { return plan->n_bufs; }
/* the UI side's lookups by instance: a live plan's, then its ahead
 * plan's (DAW_PLAN.with) */
size_t daw_plan_instances(const DAW_PLAN *plan) {
  return plan->n_inst + (plan->with ? plan->with->n_inst : 0);
}
size_t daw_plan_kept(const DAW_PLAN *plan) { return plan->n_kept; }

void *daw_plan_instance(const DAW_PLAN *plan, size_t i, uint32_t *device_id,
                        const DAW_DEVICE_TYPE **type, const void **data) {
  if (i >= plan->n_inst) {
    return daw_plan_instance(plan->with, i - plan->n_inst, device_id, type,
                             data);
  }

  *device_id = plan->inst[i].id;
  *type = plan->inst[i].type;
  *data = plan->inst[i].data;

  return plan->inst[i].st;
}

size_t daw_plan_instance_size(const DAW_PLAN *plan, size_t i) {
  return i >= plan->n_inst
             ? daw_plan_instance_size(plan->with, i - plan->n_inst)
             : plan->inst[i].st_size;
}

const void *daw_plan_state(const DAW_PLAN *plan, uint32_t device_id) {
  for (size_t i = 0; i < plan->n_inst; i++) {
    if (plan->inst[i].id == device_id) {
      return plan->inst[i].st;
    }
  }

  return plan->with ? daw_plan_state(plan->with, device_id) : NULL;
}
