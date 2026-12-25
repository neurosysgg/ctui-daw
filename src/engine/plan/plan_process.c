#include "plan_internal.h"

/* the MIDI effects (d11), in order: each one's notes in, what it gives
 * handed on at its offsets to what hears it -- before any audio, so the
 * instruments have them this process */
static void midi_stage(DAW_PLAN *plan, uint32_t frames,
                       const DAW_TRANSPORT *transport) {
  plan->n_mout = 0;
  for (size_t k = 0; k < plan->n_nodes; k++) {
    const size_t track = plan->nodes[k].track;
    INST *in = &plan->inst[plan->nodes[k].inst];
    DAW_NOTES out = {plan->node_out, 0, NOTE_QUEUE};
    /* a MIDI Out's (m4a) block, its room what's left of the process's */
    DAW_MIDI_OUT other_out = {plan->mout_node, 0,
                              (uint32_t)(DAW_PLAN_MIDI_OUT - plan->n_mout), 0};
    const int sends = in->type->sends_midi;
    const DAW_PROCESS proc = {.frames = frames,
                              .notes = in->notes,
                              .n_notes = in->n_notes,
                              .params = in->params,
                              .n_params = in->n_params,
                              .transport = transport,
                              .notes_out = &out,
                              .ctls = sends ? in->ctls : NULL,
                              .n_ctls = sends ? in->n_ctls : 0,
                              .midi_out = sends ? &other_out : NULL};
#ifdef DAW_PROFILE
    const uint64_t t0 = daw_prof_now();
    in->type->process(in->st, &proc);
    const uint64_t took = daw_prof_now() - t0;

    in->prof.ns += took;
    in->prof.calls++;
    plan->prof_inner += took;
#else
    in->type->process(in->st, &proc);
#endif
    in->n_notes = in->n_params = in->n_ctls = 0;

    for (uint32_t j = 0; sends && plan->nodes[k].out_slot && j < other_out.n;
         j++) {
      plan->mout[plan->n_mout++] = (DAW_PLAN_MIDI){plan->nodes[k].out_slot - 1,
                                                   in->id, other_out.at[j], 0};
    }

    for (uint32_t j = 0; j < out.n; j++) {
      daw_plan_deliver(plan, track, (uint32_t)k + 1, out.at[j].offset,
                       &out.at[j].ev);
    }
  }
}

/* the faders gliding: this process's gains frame by frame */
/* lane a's value at frame, given at offset of this process (d5c): a
 * device's parameter queued there, a fader's move kept for glide() in
 * offset order (the first time jumping: the song starts where its lanes
 * are) */
static void automate_at(DAW_PLAN *plan, AUTO *lane, int64_t frame,
                        uint32_t offset) {
  const double n = daw_env_at_frames(lane->frame, lane->value, lane->curve,
                                     lane->shape, lane->n, frame - lane->shift);
  const float value = daw_param_from_norm(lane->info, n);

  if (n < 0.0 || (lane->given && value == lane->last)) {
    return;
  }

  const int first = !lane->given;
  lane->last = value;
  lane->given = 1;

  if (!lane->mixer) {
    daw_plan_param_at(plan, lane->device, lane->param, value, offset);
    return;
  }

  if (plan->n_gev == plan->cap_gev) {
    return;
  }

  size_t n_gev = plan->n_gev++;
  while (n_gev > 0 && plan->gev[n_gev - 1].offset > offset) {
    plan->gev[n_gev] = plan->gev[n_gev - 1];
    n_gev--;
  }

  plan->gev[n_gev] =
      (GAIN_EV){lane->gain - 1, lane->param, offset, value, first};
  plan->gains[lane->gain - 1].moved = 1;
}

/* the automation lanes over this process: each read at every control
 * period of its own timeline (DAW_FX_STEP from the song's start, its
 * shift back: a late track's lane on its frames as drawn), so a render's
 * bits don't hang on where its blocks cut -- and at the start too after
 * a jump (a seek, a loop, the first process) */
static void automate(DAW_PLAN *plan, int64_t frame, uint32_t frames) {
  plan->n_gev = 0;
  if (!plan->n_autos) {
    return;
  }

  const int jump = frame != plan->auto_next;
  plan->auto_next = frame + frames;

  for (size_t i = 0; i < plan->n_autos; i++) {
    AUTO *lane = &plan->autos[i];
    int64_t tick = frame;

    if (jump) {
      automate_at(plan, lane, frame, 0);
      tick++;
    }

    /* the lane's first period at or after `tick` (frames may be negative: a
     * pre-roll) */
    const int64_t rest = (tick - lane->shift) % DAW_FX_STEP;
    tick += rest == 0 ? 0 : (rest > 0 ? DAW_FX_STEP - rest : -rest);

    for (; tick < frame + frames; tick += DAW_FX_STEP) {
      automate_at(plan, lane, tick, (uint32_t)(tick - frame));
    }
  }
}

/* a modulators' tick (d13) at offset: each rack ticking there a period
 * on, then every modulated parameter's value given where it moved --
 * the racks' first (a macro fanning out at offset onto what it maps,
 * modulated or not), then the instances' */
static void mod_tick(DAW_PLAN *plan, uint32_t offset,
                     const DAW_TRANSPORT *transport) {
  for (size_t i = 0; i < plan->n_racks; i++) {
    RACK *rack = &plan->racks[i];
    if (!rack->mods || rack->tick != offset) {
      continue;
    }

    rack->tick += DAW_MOD_CR;
    /* the notes it heard by now, in the order heard (d13b) */
    uint32_t left = 0;

    for (uint32_t j = 0; j < rack->n_heard; j++) {
      if (rack->heard[j].offset <= offset) {
        daw_mods_note(rack->mods, rack->now, rack->heard[j].ev.on);
      }

      else {
        rack->heard[left++] = rack->heard[j];
      }
    }

    rack->n_heard = left;
    daw_mods_tick(rack->mods, rack->now, transport->bpm, transport->rate);
  }

  for (size_t k = 0; k < plan->n_modts; k++) {
    MODT *modulated = &plan->modts[k];
    double n = daw_param_to_norm(modulated->info, modulated->base);

    for (uint32_t j = modulated->r0; j < modulated->r0 + modulated->n_r; j++) {
      const MODR *route = &plan->modr[j];
      n += (double)route->depth *
           plan->racks[route->rack].mods->m[route->mod].value;
    }

    n = n < 0.0 ? 0.0 : n > 1.0 ? 1.0 : n;
    const float value = daw_param_clamp(
        modulated->info, daw_param_from_norm(modulated->info, n));

    if (!modulated->dirty && value == modulated->sent) {
      continue;
    }

    modulated->sent = value;
    modulated->dirty = 0;

    if (modulated->to_rack) {
      daw_plan_rack_move(plan, modulated->target, modulated->param, value,
                         offset, 1);
    }

    else {
      daw_plan_put_at(plan, &plan->inst[modulated->target], modulated->param,
                      value, offset);
    }
  }
}

/* what the screen reads of them, once a process: each modulated
 * parameter's value, each rack's modulators' */
static void publish(DAW_PLAN *plan) {
  for (size_t k = 0; k < plan->n_modts; k++) {
    atomic_store_explicit(&plan->shown[k], bits_of(plan->modts[k].sent),
                          memory_order_relaxed);
  }

  _Atomic uint32_t *r0 = plan->shown + plan->n_modts;
  for (size_t i = 0; i < plan->n_racks; i++) {
    const DAW_MODS *mods = plan->racks[i].mods;
    for (int k = 0; mods && k < DAW_RACK_MODS; k++) {
      _Atomic uint32_t *at = r0 + 2 * (DAW_RACK_MODS * i + (size_t)k);
      atomic_store_explicit(at, bits_of(mods->m[k].value),
                            memory_order_relaxed);
      atomic_store_explicit(
          at + 1, bits_of((float)((double)mods->m[k].phase / 4294967296.0)),
          memory_order_relaxed);
    }
  }
}

/* the first tick at or after a process starting at song `frame`: on
 * the song's grid (multiples of DAW_MOD_CR) */
static uint32_t grid_at(int64_t frame) {
  const int64_t count = frame % DAW_MOD_CR;
  const uint32_t at = (uint32_t)(count < 0 ? count + DAW_MOD_CR : count);
  return at ? DAW_MOD_CR - at : 0;
}

/* the modulators' ticks in this process's frames (d13): while the
 * transport plays, each rack's on the song's own grid as its input
 * hears it -- its frames that rack's shift back (the beat too, at this
 * tempo; a rack that's never ticked first where that reaches the song's
 * start) -- so a track sounds the same whatever the rest of the project
 * delays the plan by (a render's input runs its latency ahead), its
 * modulation lined up with its audio however late that comes, wherever
 * a render starts; stopped, on the clock kept from plan to plan */
static void modulate(DAW_PLAN *plan, uint32_t frames,
                     const DAW_TRANSPORT *transport) {
  if (!plan->clock) {
    return;
  }

  const int playing = transport && transport->playing;
  uint32_t pos = playing ? grid_at(transport->frame) : plan->clock->until;

  for (size_t i = 0; i < plan->n_racks; i++) {
    RACK *rack = &plan->racks[i];
    if (!rack->mods) {
      continue;
    }

    rack->tick = pos;
    if (playing && rack->shift) {
      DAW_TRANSPORT other_transport = *transport;
      other_transport.frame -= rack->shift;
      other_transport.beat -= (double)rack->shift * other_transport.bpm /
                              (60.0 * other_transport.rate);
      rack->tick = grid_at(other_transport.frame);

      if (!rack->mods->ticked && other_transport.frame + rack->tick < 0) {
        /* its first: where its input reaches the song's start (a render's
         * from frame 0 -- a free one starts with its audio) */
        rack->tick = (uint32_t)-other_transport.frame;
      }

      daw_mods_block(rack->mods, rack->now, &other_transport, frames,
                     rack->tick);
    }

    else {
      daw_mods_block(rack->mods, rack->now, transport, frames, rack->tick);
    }
  }

  for (;;) {
    uint32_t at = UINT32_MAX;
    for (size_t i = 0; i < plan->n_racks; i++) {
      const RACK *rack = &plan->racks[i];
      at = rack->mods && rack->tick < at ? rack->tick : at;
    }

    if (at >= frames) {
      break;
    }

    mod_tick(plan, at, transport);
  }

  if (pos < frames) {
    pos += (frames - pos + DAW_MOD_CR - 1) / DAW_MOD_CR * DAW_MOD_CR;
  }

  plan->clock->until = pos - frames;
  /* the notes past the last tick: the next process's first */
  for (size_t i = 0; i < plan->n_racks; i++) {
    RACK *rack = &plan->racks[i];
    for (uint32_t j = 0; rack->heard && j < rack->n_heard; j++) {
      rack->heard[j].offset =
          rack->heard[j].offset > frames ? rack->heard[j].offset - frames : 0;
    }
  }

  publish(plan);
}

/* a lane's move of `gain` (GAIN_EV) */
static void gain_move(GAIN *gain, const GAIN_EV *gain_event) {
  if (gain_event->param >= DAW_MIXER_SEND) {
    gain->level = daw_mixer_db_gain(gain_event->v);
  }

  else if (gain_event->param == DAW_MIXER_VOLUME) {
    gain->volume = daw_mixer_db_gain(gain_event->v);
  }

  else {
    gain->pan = gain_event->v;
  }

  daw_plan_gain_set(gain, gain_event->first);
}

static void glide_span(GAIN *gain, uint32_t from, uint32_t to) {
  udsp_smooth_render(&gain->l, gain->ramp + from, to - from);
  udsp_smooth_render(&gain->r, gain->ramp + DAW_MAX_BLOCK + from, to - from);
}

static void glide(DAW_PLAN *plan, uint32_t frames) {
  for (size_t i = 0; i < plan->n_gains; i++) {
    GAIN *gain = &plan->gains[i];
    if (!gain->moved) {
      gain->moving =
          !udsp_smooth_settled(&gain->l) || !udsp_smooth_settled(&gain->r);
      if (gain->moving) {
        glide_span(gain, 0, frames);
      }

      continue;
    }

    /* moved by a lane: the ramp in spans, each move where it falls */
    gain->moved = 0;
    gain->moving = 1;
    uint32_t at = 0;

    for (size_t event_idx = 0; event_idx < plan->n_gev; event_idx++) {
      const GAIN_EV *gain_event = &plan->gev[event_idx];
      if (gain_event->gain == i) {
        glide_span(gain, at, gain_event->offset);
        at = gain_event->offset;
        gain_move(gain, gain_event);
      }
    }

    glide_span(gain, at, frames);
  }
}

/* `gain`'s gains frame by frame: its ramp gliding, else its value */
static float gain_at(const GAIN *gain, int right, uint32_t idx) {
  return gain->moving ? gain->ramp[right * DAW_MAX_BLOCK + idx]
                      : (right ? gain->r.value : gain->l.value);
}

/* the gains an op takes frame by frame while one of its own glides (two:
 * their products, in ramp2), else NULL */
static const float *op_ramp(const SCRATCH *scratch, const GAIN *gain,
                            const GAIN *g2, uint32_t frames) {
  if (!(gain && gain->moving) && !(g2 && g2->moving)) {
    return NULL;
  }

  if (!g2) {
    return gain->ramp;
  }

  for (int ch = 0; ch < 2; ch++) {
    for (uint32_t k = 0; k < frames; k++) {
      scratch->ramp2[ch * DAW_MAX_BLOCK + k] =
          gain_at(gain, ch, k) * gain_at(g2, ch, k);
    }
  }

  return scratch->ramp2;
}

/* dst (+)= src through gains frame by frame (ramp: left, then right at
 * DAW_MAX_BLOCK; src == dst: in place) */
static void ramp_gains(float *dst, const float *src, uint32_t frames,
                       const float *ramp, int add) {
  const float *l = ramp;
  const float *r = ramp + DAW_MAX_BLOCK;

  for (uint32_t k = 0; k < frames; k++) {
    const float a = src[2 * k] * l[k];
    const float b = src[2 * k + 1] * r[k];

    dst[2 * k] = add ? dst[2 * k] + a : a;
    dst[2 * k + 1] = add ? dst[2 * k + 1] + b : b;
  }
}

/* buf's frames through `delay` in place: each comes out delay->n frames later
 * */
static void delay_run(DELAY *delay, float *buf, uint32_t frames) {
  DELAY_ST *delay_state = delay->st;
  const uint32_t count = delay->n;
  uint32_t pos = delay_state->pos;
  /* a run up to the ring's end at a time, swapped whole (a block's at
   * most: frames <= DAW_MAX_BLOCK) */
  float tmp[2 * DAW_MAX_BLOCK];

  while (frames) {
    const uint32_t run = count - pos < frames ? count - pos : frames;
    float *r = delay_state->ring + (size_t)pos * 2;
    const size_t len = 2 * (size_t)run;

    memcpy(tmp, buf, len * sizeof(float));
    memcpy(buf, r, len * sizeof(float));
    memcpy(r, tmp, len * sizeof(float));
    buf += len;
    frames -= run;
    pos = pos + run == count ? 0 : pos + run;
  }

  delay_state->pos = pos;
}

/* the loudest of an instance's inputs this block */
static float inputs_peak(const INST *in, const float *io, uint32_t frames) {
  float peak = udsp_analyze_peak(io, (size_t)frames * 2);
  for (uint32_t k = 0; k < in->n_in; k++) {
    if (in->in[k].data != io) {
      const float top = udsp_analyze_peak(in->in[k].data, (size_t)frames * 2);
      peak = top > peak ? top : peak;
    }
  }

  return peak;
}

/* asleep (daw_plan_sleep), whether it stays so this block: its inputs
 * still under the threshold and nothing queued for it -- something
 * queued wakes it for the block, its inputs still counted quiet */
static int stays_asleep(const DAW_PLAN *plan, INST *in, float peak) {
  if (peak >= plan->sleep) {
    in->asleep = 0;
    in->quiet = 0;
    return 0;
  }

  if (in->n_notes || in->n_params || in->n_ctls) {
    in->asleep = 0;
    return 0;
  }

  return 1;
}

/* awake, after its process: asleep once its inputs have been quiet for
 * its tail (and its latency: what it holds back), and its output too */
static void maybe_sleep(const DAW_PLAN *plan, INST *in, float peak,
                        const float *io, uint32_t frames, uint32_t rate) {
  if (peak >= plan->sleep) {
    in->quiet = 0;
    return;
  }

  in->quiet = in->quiet > UINT32_MAX - frames ? UINT32_MAX : in->quiet + frames;
  /* no tail said: a second, for what may ring without saying */
  const uint64_t wait =
      (uint64_t)(in->type->tail ? in->type->tail(in->st) : rate) + in->latency;

  if (in->quiet >= wait &&
      udsp_analyze_peak(io, (size_t)frames * 2) < plan->sleep) {
    in->asleep = 1;
  }
}

/* a takes_audio instrument's input (m4c) into io, interleaved stereo (a
 * mono one on both sides), silence with none (an offline render) */
static void hardware_in(const DAW_PLAN *plan, const INST *in, float *io,
                        uint32_t frames) {
  const float *l = in->hw[0] ? plan->in[in->hw[0] - 1] : NULL;
  const float *r = in->hw[1] ? plan->in[in->hw[1] - 1] : l;

  for (uint32_t k = 0; k < frames; k++) {
    io[2 * k] = l ? l[k] : 0.0f;
    io[2 * k + 1] = r ? r[k] : 0.0f;
  }
}

/* an instance's process up to its type's own: its buses, asleep or not;
 * 0 when it stays asleep (nothing to run) */
static int run_begin(DAW_PLAN *plan, const SCRATCH *scratch, INST *in,
                     float *io, uint32_t frames, const DAW_TRANSPORT *transport,
                     int may_sleep, PARK *parked) {
  const size_t stride = (size_t)DAW_MAX_BLOCK * 2;
  for (uint32_t k = 0; k < in->n_in; k++) {
    const uint32_t in_buf = in->in_buf[k];
    in->in[k].data = in_buf == BUF_MAIN ? io : plan->bufs + in_buf * stride;
  }

  parked->sleeps = may_sleep && plan->sleep > 0.0f &&
                   in->type->role == DAW_ROLE_EFFECT && !in->type->monitor;
  parked->peak = parked->sleeps ? inputs_peak(in, io, frames) : 0.0f;

  if (parked->sleeps && in->asleep && stays_asleep(plan, in, parked->peak)) {
    if (in->type->idle) {
      in->type->idle(in->st, frames);
    }

    memset(io, 0, (size_t)frames * 2 * sizeof(float));
    return 0;
  }

  for (uint32_t k = 0; k < in->n_out; k++) {
    in->out[k].data = k == 0 ? io : scratch->discard;
  }

  if (in->type->takes_audio) {
    hardware_in(plan, in, io, frames);
  }

  parked->pr = (DAW_PROCESS){.io = io,
                             .frames = frames,
                             .notes = in->notes,
                             .n_notes = in->n_notes,
                             .params = in->params,
                             .n_params = in->n_params,
                             .transport = transport,
                             .inputs = in->in,
                             .n_inputs = in->n_in,
                             .outputs = in->out,
                             .n_outputs = in->n_out,
                             .ctls = in->ctls,
                             .n_ctls = in->n_ctls,
                             .midi_out = in->mo.at ? &in->mo : NULL};
  return 1;
}

/* and after it */
static void run_end(DAW_PLAN *plan, INST *in, const PARK *parked) {
  if (parked->sleeps) {
    maybe_sleep(plan, in, parked->peak, parked->pr.io, parked->pr.frames,
                parked->pr.transport->rate);
  }

  in->n_notes = in->n_params = in->n_ctls = 0;
  /* its latency moved (a lookahead switched, a plugin's restart): the UI
   * builds the plan again (d9c) */
  if (in->type->latency) {
    const uint32_t latency = in->type->latency(in->st);
    if (latency != atomic_load_explicit(&in->now, memory_order_relaxed)) {
      atomic_store_explicit(&in->now, latency, memory_order_relaxed);
      atomic_store_explicit(&plan->moved, 1, memory_order_relaxed);
    }
  }
}

/* the instruments' MIDI to hardware (m4c), after the ops (they ran on
 * any thread, each into its own): after the MIDI effects', in the
 * instances' order, out at once */
static void gather_hardware(DAW_PLAN *plan) {
  for (size_t i = 0; i < plan->n_inst; i++) {
    INST *in = &plan->inst[i];
    for (uint32_t j = 0; in->mo.at && j < in->mo.n; j++) {
      if (!in->out_slot) {
        break;
      }

      if (plan->n_mout == DAW_PLAN_MIDI_OUT) {
        continue;
      }

      plan->mout[plan->n_mout++] =
          (DAW_PLAN_MIDI){in->out_slot - 1, in->id, in->mo.at[j], 1};
    }

    in->mo.n = in->mo.dropped = 0;
  }
}

/* an instance's process over io, its buses' buffers put in; one that
 * may sleep (daw_plan_sleep: an effect on its chain's path, not a band
 * split's, whose bands are its state) skipped while asleep */
static void run(DAW_PLAN *plan, const SCRATCH *scratch, INST *in, float *io,
                uint32_t frames, const DAW_TRANSPORT *transport,
                int may_sleep) {
  PARK parked;
  if (!run_begin(plan, scratch, in, io, frames, transport, may_sleep,
                 &parked)) {
    return;
  }
#ifdef DAW_PROFILE
  const uint64_t t0 = daw_prof_now();
  in->type->process(in->st, &parked.pr);
  plan->prof_inner = daw_prof_now() - t0;
  in->prof.ns += plan->prof_inner;
  in->prof.calls++;
#else
  in->type->process(in->st, &parked.pr);
#endif
  run_end(plan, in, &parked);
}

/* an effect rack's chain's part of its input (d10d): a band (the split
 * run once, at the first), the mid or the side in both channels, the
 * left or the right in both */
static void split(DAW_PLAN *plan, const SCRATCH *scratch, const OP *op,
                  float *dst, const float *src, uint32_t frames,
                  const DAW_TRANSPORT *transport) {
  const size_t samples = (size_t)frames * 2;
  switch (op->split) {
  case DAW_RACK_BANDS:
  case DAW_RACK_BANDS_12:
  case DAW_RACK_BANDS_LINEAR: {
    INST *in = &plan->inst[op->inst];
    if (op->part == 0) {
      /* daw.bands reads io, leaving it */
      run(plan, scratch, in, (float *)src, frames, transport, 0);
    }

    memcpy(dst, daw_bands_out(in->st, op->part), samples * sizeof(float));
    break;
  }

  case DAW_RACK_MID_SIDE:
    for (size_t k = 0; k < samples; k += 2) {
      const float l = src[k];
      const float r = src[k + 1];

      dst[k] = dst[k + 1] = 0.5f * (op->part ? l - r : l + r);
    }

    break;
  default: /* DAW_RACK_LEFT_RIGHT */
    for (size_t k = 0; k < samples; k += 2) {
      dst[k] = dst[k + 1] = src[k + op->part];
    }

    break;
  }
}

#ifdef DAW_PROFILE
static const DAW_PROF_PHASE PROF_OF[] = {
    [OP_CLEAR] = DAW_PROF_CLEAR, [OP_COPY] = DAW_PROF_COPY,
    [OP_MIX] = DAW_PROF_MIX,     [OP_SCALE] = DAW_PROF_SCALE,
    [OP_METER] = DAW_PROF_METER, [OP_AUDIO] = DAW_PROF_AUDIO,
    [OP_STEM] = DAW_PROF_STEM,   [OP_DELAY] = DAW_PROF_DELAY,
    [OP_SPLIT] = DAW_PROF_SPLIT, [OP_TAKE] = DAW_PROF_COPY};
#endif

int daw_plan_profile(const DAW_PLAN *plan, DAW_PROF_COUNT *phases) {
#ifdef DAW_PROFILE
  memcpy(phases, plan->prof, sizeof plan->prof);
  return 1;
#else
  (void)plan;
  memset(phases, 0, DAW_PROF_PHASES * sizeof(*phases));

  return 0;
#endif
}

int daw_plan_profile_inst(const DAW_PLAN *plan, size_t i,
                          DAW_PROF_COUNT *counts) {
#ifdef DAW_PROFILE
  if (i >= plan->n_inst) {
    return daw_plan_profile_inst(plan->with, i - plan->n_inst, counts);
  }

  *counts = plan->inst[i].prof;
  return 1;
#else
  (void)plan;
  (void)i;
  counts->ns = counts->calls = 0;

  return 0;
#endif
}

/* op i, on the thread whose `scratch` is */
static void op_run(DAW_PLAN *plan, const SCRATCH *scratch, size_t i,
                   uint32_t frames, const DAW_TRANSPORT *transport) {
  const size_t stride = (size_t)DAW_MAX_BLOCK * 2;
  const size_t samples = (size_t)frames * 2;
  const OP *op = &plan->ops[i];
#ifdef DAW_PROFILE
  const uint64_t op_t0 = daw_prof_now();
  plan->prof_inner = 0;
#endif
  float *dst = plan->bufs + op->dst * stride;
  const float *src = plan->bufs + op->src * stride;
  const GAIN *gain = op->gain ? &plan->gains[op->gain - 1] : NULL;
  const GAIN *g2 = op->gain2 ? &plan->gains[op->gain2 - 1] : NULL;
  /* a fader's gains as they are now (gliding: where this process ends;
   * the send's too) */
  float gain_l = gain ? gain->l.value : op->gl;
  float gain_r = gain ? gain->r.value : op->gr;

  if (g2) {
    gain_l *= g2->l.value;
    gain_r *= g2->r.value;
  }

  const float *ramp =
      op->kind == OP_MIX || op->kind == OP_SCALE || op->kind == OP_STEM
          ? op_ramp(scratch, gain, g2, frames)
          : NULL;
  switch (op->kind) {
  case OP_CLEAR:
    memset(dst, 0, samples * sizeof(float));
    break;
  case OP_COPY:
    memcpy(dst, src, samples * sizeof(float));
    break;
  case OP_TAKE: { /* an ahead track's output, from its slot */
    const float *from = plan->take[op->inst];
    if (from) {
      memcpy(dst, from, samples * sizeof(float));
    }

    else {
      memset(dst, 0, samples * sizeof(float));
    }

    break;
  }

  case OP_DEVICE:
    run(plan, scratch, &plan->inst[op->inst], dst, frames, transport, 1);
    break;
  case OP_SPLIT:
    split(plan, scratch, op, dst, src, frames, transport);
    break;
  case OP_MIX:
    if (!ramp && gain_l == 0.0f && gain_r == 0.0f) {
      /* a send off, a track not heard (d9a): nothing to add -- mix_silent
       * says the same before the ops (p2) */
      break;
    }

    if (ramp) {
      ramp_gains(dst, src, frames, ramp, 1);
    }

    else if (gain_l == gain_r) {
      udsp_mix_add(dst, src, samples, gain_l);
    }

    else {
      for (size_t k = 0; k < samples; k += 2) {
        dst[k] += src[k] * gain_l;
        dst[k + 1] += src[k + 1] * gain_r;
      }
    }

    break;
  case OP_SCALE:
    if (ramp) {
      ramp_gains(dst, dst, frames, ramp, 0);
    }

    else {
      udsp_gain_stereo(dst, frames, gain_l, gain_r);
    }

    break;
  case OP_METER:
    daw_plan_meter(plan->meters + (size_t)op->inst * DAW_METER_VALUES, src,
                   samples, gain_l, gain_r);
    break;
  case OP_STEM: {
    /* what the track gives its group or the master, into its stem --
     * delayed to the master's latency (d9b), its delay run whether a
     * stem's wanted or not */
    float *to = op->inst < plan->n_stems ? plan->stems[op->inst] : NULL;
    if (op->delay && !plan->stems_raw) {
      /* its fader's gain with the frames it's for, then the delay: a
       * move lands where it does on the master (a group past it late
       * had moved it early by that) */
      if (ramp) {
        ramp_gains(scratch->stem_buf, src, frames, ramp, 0);
      }

      else {
        for (size_t k = 0; k < samples; k += 2) {
          scratch->stem_buf[k] = src[k] * gain_l;
          scratch->stem_buf[k + 1] = src[k + 1] * gain_r;
        }
      }

      delay_run(&plan->delays[op->delay - 1], scratch->stem_buf, frames);
      if (to) {
        for (size_t k = 0; k < samples; k++) {
          to[k] += scratch->stem_buf[k];
        }
      }

      break;
    }

    if (op->delay) {
      memcpy(scratch->stem_buf, src, samples * sizeof(float));
      delay_run(&plan->delays[op->delay - 1], scratch->stem_buf, frames);
      src = scratch->stem_buf;
    }

    if (to && plan->stems_raw) {
      /* a freeze's: what its devices gave */
      for (size_t k = 0; k < samples; k++) {
        to[k] += src[k];
      }

      break;
    }

    if (!to || (!ramp && gain_l == 0.0f && gain_r == 0.0f)) {
      break;
    }

    if (ramp) {
      ramp_gains(to, src, frames, ramp, 1);
    }

    else {
      for (size_t k = 0; k < samples; k += 2) {
        to[k] += src[k] * gain_l;
        to[k + 1] += src[k + 1] * gain_r;
      }
    }

    break;
  }

  case OP_DELAY:
    delay_run(&plan->delays[op->inst], dst, frames);
    break;
  case OP_AUDIO: {
    /* the clips go on underneath a monitored input (their streaming
     * kept up, ready when it stops being heard) */
    const AUDIO *audio = &plan->audio[op->inst];
    daw_clips_process(audio->st, audio->regions, audio->n, dst, frames,
                      transport);
    daw_plan_audio_input(plan, audio, dst, frames, transport);
    break;
  }
  }
#ifdef DAW_PROFILE
  const uint64_t op_t1 = daw_prof_now();
  plan->prof_op[i] = op_t1 - op_t0;

  if (op->kind != OP_DEVICE) {
    DAW_PROF_COUNT *c = &plan->prof[PROF_OF[op->kind]];
    c->ns += op_t1 - op_t0 - plan->prof_inner;
    c->calls++;
  }
#endif
}

/* an OP_MIX adding nothing this process: its gains at 0, none gliding
 * (op_run's own test, made before the ops: what it's freed of waiting
 * for its source by) */
static int mix_silent(const DAW_PLAN *plan, const OP *op) {
  const GAIN *gain = op->gain ? &plan->gains[op->gain - 1] : NULL;
  const GAIN *g2 = op->gain2 ? &plan->gains[op->gain2 - 1] : NULL;

  if ((gain && gain->moving) || (g2 && g2->moving)) {
    return 0;
  }

  float gain_l = gain ? gain->l.value : op->gl;
  float gain_r = gain ? gain->r.value : op->gr;

  if (g2) {
    gain_l *= g2->l.value;
    gain_r *= g2->r.value;
  }

  return gain_l == 0.0f && gain_r == 0.0f;
}

/* --- the ops on a pool's threads (p2) ------------------------------------
 * Each task's waits counted down as the tasks it waits for end; the one
 * that ends a task goes on with the costliest it made ready (no queue,
 * its buffers warm) and queues the others, which any thread takes. The
 * queue: a ticket each (tail), taken in order (head), a slot holding the
 * process's gen with the task so a taker knows it's been written. */

/* the threads asleep on the bell woken (p4): Dekker's pair with
 * idle_sleep's, seq_cst */
static void ring(DAW_PLAN *plan) {
  if (plan->n_async) {
    atomic_fetch_add(&plan->bell, 1);
    if (atomic_load(&plan->idlers)) {
      daw_pool_ring(&plan->bell);
    }
  }
}

static void push(DAW_PLAN *plan, uint32_t task) {
  const uint32_t at =
      atomic_fetch_add_explicit(&plan->tail, 1, memory_order_relaxed);
  atomic_store_explicit(&plan->slots[at], (uint64_t)plan->gen << 32 | task,
                        memory_order_release);
  ring(plan);
}

/* nothing to take for a while: asleep until a push or the end */
static void idle_sleep(DAW_PLAN *plan) {
  const uint32_t b = atomic_load(&plan->bell);
  atomic_fetch_add(&plan->idlers, 1);

  if (atomic_load(&plan->head) == atomic_load(&plan->tail) &&
      atomic_load(&plan->done) != plan->n_tasks) {
    daw_pool_sleep(&plan->bell, b);
  }

  atomic_fetch_sub(&plan->idlers, 1);
}

static int64_t pop(DAW_PLAN *plan) {
  uint32_t head = atomic_load_explicit(&plan->head, memory_order_relaxed);
  while (head < atomic_load_explicit(&plan->tail, memory_order_relaxed)) {
    if (atomic_compare_exchange_weak_explicit(&plan->head, &head, head + 1,
                                              memory_order_relaxed,
                                              memory_order_relaxed)) {
      uint64_t value;
      while (((value = atomic_load_explicit(&plan->slots[head],
                                            memory_order_acquire)) >>
              32) != plan->gen) {
        daw_pool_pause(); /* its ticket's taken, the task not written yet */
      }

      return (int64_t)(uint32_t)value;
    }
  }

  return -1;
}

/* task `task`'s ops from task_ops[from]: -2 when one's parked (a device that
 * runs elsewhere handed its block off, p4: its thread takes other work
 * until the answer), else the costliest task it made ready (-1 none) --
 * the rest queued */
static int64_t task_on(DAW_PLAN *plan, unsigned thread, uint32_t task,
                       uint32_t from) {
  const SCRATCH *scratch = &plan->scratch[thread];
  for (uint32_t k = from; k < plan->task_at[task + 1]; k++) {
    const uint32_t i = plan->task_ops[k];
    const OP *op = &plan->ops[i];
    INST *in =
        op->kind == OP_DEVICE && plan->n_async ? &plan->inst[op->inst] : NULL;

    if (!in || !in->type->start) {
      op_run(plan, scratch, i, plan->run_frames, plan->run_tr);
      continue;
    }

    PARK *parked =
        &plan->parks[(size_t)thread * plan->n_async + plan->n_park[thread]];
    if (!run_begin(plan, scratch, in,
                   plan->bufs + op->dst * (size_t)DAW_MAX_BLOCK * 2,
                   plan->run_frames, plan->run_tr, 1, parked)) {
      continue;
    }

    if (in->type->start(in->st, &parked->pr)) {
      parked->task = task;
      parked->at = k;
      plan->n_park[thread]++;

      return -2;
    }

    run_end(plan, in, parked);
  }

  int64_t next = -1;
  for (uint32_t tout_at = plan->tout_at[task];
       tout_at < plan->tout_at[task + 1]; tout_at++) {
    const uint32_t tout = plan->touts[tout_at];
    if (plan->freed[tout_at] ||
        atomic_fetch_sub_explicit(&plan->left[tout], 1, memory_order_acq_rel) !=
            1) {
      continue;
    }

    if (next < 0) {
      next = tout;
    }

    else if (plan->tprio[tout] > plan->tprio[next]) {
      push(plan, (uint32_t)next);
      next = tout;
    }

    else {
      push(plan, tout);
    }
  }

  if (atomic_fetch_add_explicit(&plan->done, 1, memory_order_release) + 1 ==
      plan->n_tasks) {
    ring(plan); /* the threads asleep go home */
  }

  return next;
}

/* a parked task of this thread's on: the first whose answer is there,
 * or (waited non-NULL) the oldest, waited for -- the wait's time added
 * to *waited; -3 when none was ready */
static int64_t unpark(DAW_PLAN *plan, unsigned thread, uint64_t *waited) {
  const int wait = waited != NULL;
  PARK *parks = &plan->parks[(size_t)thread * plan->n_async];
  const uint32_t n_park = plan->n_park[thread];
  uint32_t idx = 0;

  if (!wait) {
    while (idx < n_park) {
      const INST *in =
          &plan->inst[plan->ops[plan->task_ops[parks[idx].at]].inst];
      if (in->type->ready(in->st)) {
        break;
      }

      idx++;
    }

    if (idx == n_park) {
      return -3;
    }
  }

  const PARK parked = parks[idx];
  memmove(&parks[idx], &parks[idx + 1], (n_park - idx - 1) * sizeof(PARK));
  plan->n_park[thread] = n_park - 1;
  INST *in = &plan->inst[plan->ops[plan->task_ops[parked.at]].inst];
  const uint64_t start = wait ? daw_pool_now() : 0;

  in->type->finish(in->st, &parked.pr);
  if (wait) {
    *waited += daw_pool_now() - start;
  }

  run_end(plan, in, &parked);
  return task_on(plan, thread, parked.task, parked.at + 1);
}

/* a thread with nothing to take in a plan with plugins: spun this long
 * (ns), then asleep on the bell (p4) */
#define IDLE_SPIN_NS 5000

static void tasks_run(void *arg, unsigned thread) {
  DAW_PLAN *plan = arg;
  int64_t next = -1;
  /* its work: the time here less the waits for a task (a clock read
   * where it starts and ends waiting, not per task) and for a parked
   * one's answer -- the plugin's time, which one thread overlaps as well
   * (the engine's one-thread estimate: daw_plan_cost) */
  const uint64_t in = daw_pool_now();
  uint64_t idle = 0;
  uint64_t idle_from = 0;

  plan->n_park[thread] = 0;
  for (;;) {
    /* an answer come first (its task holds the path it's on), then the
     * queue; nothing there, the oldest parked waited for */
    int64_t tick = next;
    next = -1;

    if (tick < 0 && plan->n_park[thread]) {
      tick = unpark(plan, thread, NULL);
      if (tick != -3) {
        next = tick;
        continue;
      }

      tick = -1;
    }

    if (tick < 0) {
      tick = pop(plan);
    }

    if (tick < 0 && plan->n_park[thread]) {
      if (idle_from) {
        idle += daw_pool_now() - idle_from;
        idle_from = 0;
      }

      next = unpark(plan, thread, &idle);
      continue;
    }

    if (tick < 0) {
      if (!idle_from) {
        idle_from = daw_pool_now();
      }

      if (atomic_load_explicit(&plan->done, memory_order_acquire) ==
          plan->n_tasks) {
        plan->busy[thread] = idle_from - in - idle;
        return;
      }

      daw_pool_pause();
      if (plan->n_async && daw_pool_now() - idle_from > IDLE_SPIN_NS) {
        idle_sleep(plan);
      }

      continue;
    }

    if (idle_from) {
      idle += daw_pool_now() - idle_from;
      idle_from = 0;
    }

    next = task_on(plan, thread, (uint32_t)tick, plan->task_at[tick]);
  }
}

static void process_pool(DAW_PLAN *plan, uint32_t frames,
                         const DAW_TRANSPORT *transport) {
  plan->gen++;
  plan->run_frames = frames;
  plan->run_tr = transport;

  for (uint32_t task = 0; task < plan->n_tasks; task++) {
    atomic_store_explicit(&plan->left[task], plan->tdeps[task],
                          memory_order_relaxed);
  }

  /* a silent mix doesn't wait for its source (nor is it told) */
  for (uint32_t task = 0; task < plan->n_tasks; task++) {
    for (uint32_t tout_at = plan->tout_at[task];
         tout_at < plan->tout_at[task + 1]; tout_at++) {
      plan->freed[tout_at] =
          plan->drop_op[tout_at] &&
          mix_silent(plan, &plan->ops[plan->drop_op[tout_at] - 1]);
      if (plan->freed[tout_at]) {
        atomic_fetch_sub_explicit(&plan->left[plan->touts[tout_at]], 1,
                                  memory_order_relaxed);
      }
    }
  }

  atomic_store_explicit(&plan->head, 0, memory_order_relaxed);
  atomic_store_explicit(&plan->tail, 0, memory_order_relaxed);
  atomic_store_explicit(&plan->done, 0, memory_order_relaxed);

  for (uint32_t task = 0; task < plan->n_tasks; task++) {
    if (!atomic_load_explicit(&plan->left[task], memory_order_relaxed)) {
      push(plan, task);
    }
  }

  const unsigned threads = daw_pool_using(plan->pool);
  for (unsigned k = 0; k < threads; k++) {
    plan->busy[k] = 0; /* a worker that came too late: none */
  }

  const uint64_t start = daw_pool_now();
  daw_pool_run(plan->pool, tasks_run, plan);
  plan->cost_wall += daw_pool_now() - start;

  for (unsigned k = 0; k < threads; k++) {
    plan->cost_work += plan->busy[k];
  }
}

void daw_plan_process(DAW_PLAN *plan, float *out, uint32_t frames,
                      const DAW_TRANSPORT *given) {
  const size_t stride = (size_t)DAW_MAX_BLOCK * 2;
  const size_t samples = (size_t)frames * 2;
  /* the song's key is the plan's (the project's) */
  DAW_TRANSPORT other_transport = *given;

  other_transport.key_root = plan->key_root;
  other_transport.key_scale = plan->key_scale;
  const DAW_TRANSPORT *transport = &other_transport;
#ifdef DAW_PROFILE
  const uint64_t t_start = daw_prof_now();
  uint64_t t0 = t_start;

  automate(plan, transport->frame, frames);
  daw_prof_add(&plan->prof[DAW_PROF_AUTOMATE], t0);
  t0 = daw_prof_now();
  plan->prof_inner = 0; /* the MIDI effects' own: their instances' */
  midi_stage(plan, frames, transport);
  daw_prof_add(&plan->prof[DAW_PROF_MIDI], t0 + plan->prof_inner);
  t0 = daw_prof_now();
  modulate(plan, frames, transport);
  daw_prof_add(&plan->prof[DAW_PROF_MODULATE], t0);
  t0 = daw_prof_now();
  glide(plan, frames);
  daw_prof_add(&plan->prof[DAW_PROF_GLIDE], t0);
  plan->prof_serial = daw_prof_now() - t_start;
#else
  automate(plan, transport->frame, frames);
  midi_stage(plan, frames, transport);
  /* after the MIDI effects: the notes they give reach the envelopes */
  modulate(plan, frames, transport);
  glide(plan, frames);
#endif
#ifdef DAW_PROFILE
  const int on_tasks = 0; /* profiled: the ops in order */
#else
  /* on threads, or plugins' round trips overlapped (p4) */
  const int on_tasks =
      (plan->pool && daw_pool_using(plan->pool) > 1) || plan->n_async;
#endif
  if (on_tasks) {
    process_pool(plan, frames, transport);
  }

  else {
    const SCRATCH scratch = {plan->ramp2, plan->stem_buf,
                             plan->discard == BUF_NONE
                                 ? NULL
                                 : plan->bufs + (size_t)plan->discard * stride};
    for (size_t i = 0; i < plan->n_ops; i++) {
      op_run(plan, &scratch, i, frames, transport);
    }
  }

  memcpy(out, plan->bufs + plan->master * stride, samples * sizeof(float));
  gather_hardware(plan);
#ifdef DAW_PROFILE
  if (plan->hook) {
    plan->hook(plan->hook_user, plan->prof_op, plan->prof_serial);
  }
#endif
}
