#include "plan_internal.h"

/* the MIDI effects (d11), in order: each one's notes in, what it gives
 * handed on at its offsets to what hears it -- before any audio, so the
 * instruments have them this process */
static void midi_stage(DAW_PLAN *pl, uint32_t frames,
                       const DAW_TRANSPORT *transport) {
  pl->n_mout = 0;
  for (size_t k = 0; k < pl->n_nodes; k++) {
    const size_t track = pl->nodes[k].track;
    INST *in = &pl->inst[pl->nodes[k].inst];
    DAW_NOTES out = {pl->node_out, 0, NOTE_QUEUE};
    /* a MIDI Out's (m4a) block, its room what's left of the process's */
    DAW_MIDI_OUT mo = {pl->mout_node, 0,
                       (uint32_t)(DAW_PLAN_MIDI_OUT - pl->n_mout), 0};
    const int sends = in->type->sends_midi;
    const DAW_PROCESS pr = {.frames = frames,
                            .notes = in->notes,
                            .n_notes = in->n_notes,
                            .params = in->params,
                            .n_params = in->n_params,
                            .transport = transport,
                            .notes_out = &out,
                            .ctls = sends ? in->ctls : NULL,
                            .n_ctls = sends ? in->n_ctls : 0,
                            .midi_out = sends ? &mo : NULL};
#ifdef DAW_PROFILE
    const uint64_t t0 = daw_prof_now();
    in->type->process(in->st, &pr);
    const uint64_t took = daw_prof_now() - t0;
    in->prof.ns += took;
    in->prof.calls++;
    pl->prof_inner += took;
#else
    in->type->process(in->st, &pr);
#endif
    in->n_notes = in->n_params = in->n_ctls = 0;
    pl->mout_dropped += mo.dropped;
    for (uint32_t j = 0; sends && pl->nodes[k].out_slot && j < mo.n; j++) {
      pl->mout[pl->n_mout++] =
          (DAW_PLAN_MIDI){pl->nodes[k].out_slot - 1, in->id, mo.at[j], 0};
    }
    for (uint32_t j = 0; j < out.n; j++) {
      daw_plan_deliver(pl, track, (uint32_t)k + 1, out.at[j].offset,
                       &out.at[j].ev);
    }
  }
}

/* the faders gliding: this process's gains frame by frame */
/* lane a's value at frame, given at offset of this process (d5c): a
 * device's parameter queued there, a fader's move kept for glide() in
 * offset order (the first time jumping: the song starts where its lanes
 * are) */
static void automate_at(DAW_PLAN *pl, AUTO *a, int64_t frame, uint32_t offset) {
  const double n = daw_env_at_frames(a->frame, a->value, a->curve, a->shape,
                                     a->n, frame - a->shift);
  const float v = daw_param_from_norm(a->info, n);
  if (n < 0.0 || (a->given && v == a->last)) {
    return;
  }
  const int first = !a->given;
  a->last = v;
  a->given = 1;
  if (!a->mixer) {
    daw_plan_param_at(pl, a->device, a->param, v, offset);
    return;
  }
  if (pl->n_gev == pl->cap_gev) {
    return;
  }
  size_t k = pl->n_gev++;
  while (k > 0 && pl->gev[k - 1].offset > offset) {
    pl->gev[k] = pl->gev[k - 1];
    k--;
  }
  pl->gev[k] = (GAIN_EV){a->gain - 1, a->param, offset, v, first};
  pl->gains[a->gain - 1].moved = 1;
}

/* the automation lanes over this process: each read at every control
 * period of its own timeline (DAW_FX_STEP from the song's start, its
 * shift back: a late track's lane on its frames as drawn), so a render's
 * bits don't hang on where its blocks cut -- and at the start too after
 * a jump (a seek, a loop, the first process) */
static void automate(DAW_PLAN *pl, int64_t frame, uint32_t frames) {
  pl->n_gev = 0;
  if (!pl->n_autos) {
    return;
  }
  const int jump = frame != pl->auto_next;
  pl->auto_next = frame + frames;
  for (size_t i = 0; i < pl->n_autos; i++) {
    AUTO *a = &pl->autos[i];
    int64_t t = frame;
    if (jump) {
      automate_at(pl, a, frame, 0);
      t++;
    }
    /* the lane's first period at or after t (frames may be negative: a
     * pre-roll) */
    const int64_t r = (t - a->shift) % DAW_FX_STEP;
    t += r == 0 ? 0 : (r > 0 ? DAW_FX_STEP - r : -r);
    for (; t < frame + frames; t += DAW_FX_STEP) {
      automate_at(pl, a, t, (uint32_t)(t - frame));
    }
  }
}

/* a modulators' tick (d13) at offset: each rack ticking there a period
 * on, then every modulated parameter's value given where it moved --
 * the racks' first (a macro fanning out at offset onto what it maps,
 * modulated or not), then the instances' */
static void mod_tick(DAW_PLAN *pl, uint32_t offset,
                     const DAW_TRANSPORT *transport) {
  for (size_t i = 0; i < pl->n_racks; i++) {
    RACK *r = &pl->racks[i];
    if (!r->mods || r->tick != offset) {
      continue;
    }
    r->tick += DAW_MOD_CR;
    /* the notes it heard by now, in the order heard (d13b) */
    uint32_t left = 0;
    for (uint32_t j = 0; j < r->n_heard; j++) {
      if (r->heard[j].offset <= offset) {
        daw_mods_note(r->mods, r->now, r->heard[j].ev.on);
      } else {
        r->heard[left++] = r->heard[j];
      }
    }
    r->n_heard = left;
    daw_mods_tick(r->mods, r->now, transport->bpm, transport->rate);
  }
  for (size_t k = 0; k < pl->n_modts; k++) {
    MODT *t = &pl->modts[k];
    double n = daw_param_to_norm(t->info, t->base);
    for (uint32_t j = t->r0; j < t->r0 + t->n_r; j++) {
      const MODR *m = &pl->modr[j];
      n += (double)m->depth * pl->racks[m->rack].mods->m[m->mod].value;
    }
    n = n < 0.0 ? 0.0 : n > 1.0 ? 1.0 : n;
    const float v = daw_param_clamp(t->info, daw_param_from_norm(t->info, n));
    if (!t->dirty && v == t->sent) {
      continue;
    }
    t->sent = v;
    t->dirty = 0;
    if (t->to_rack) {
      daw_plan_rack_move(pl, t->target, t->param, v, offset, 1);
    } else {
      daw_plan_put_at(pl, &pl->inst[t->target], t->param, v, offset);
    }
  }
}

/* what the screen reads of them, once a process: each modulated
 * parameter's value, each rack's modulators' */
static void publish(DAW_PLAN *pl) {
  for (size_t k = 0; k < pl->n_modts; k++) {
    atomic_store_explicit(&pl->shown[k], bits_of(pl->modts[k].sent),
                          memory_order_relaxed);
  }
  _Atomic uint32_t *r0 = pl->shown + pl->n_modts;
  for (size_t i = 0; i < pl->n_racks; i++) {
    const DAW_MODS *m = pl->racks[i].mods;
    for (int k = 0; m && k < DAW_RACK_MODS; k++) {
      _Atomic uint32_t *at = r0 + 2 * (DAW_RACK_MODS * i + (size_t)k);
      atomic_store_explicit(at, bits_of(m->m[k].value), memory_order_relaxed);
      atomic_store_explicit(
          at + 1, bits_of((float)((double)m->m[k].phase / 4294967296.0)),
          memory_order_relaxed);
    }
  }
}

/* the first tick at or after a process starting at song frame f: on
 * the song's grid (multiples of DAW_MOD_CR) */
static uint32_t grid_at(int64_t f) {
  const int64_t m = f % DAW_MOD_CR;
  const uint32_t at = (uint32_t)(m < 0 ? m + DAW_MOD_CR : m);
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
static void modulate(DAW_PLAN *pl, uint32_t frames,
                     const DAW_TRANSPORT *transport) {
  if (!pl->clock) {
    return;
  }
  const int playing = transport && transport->playing;
  uint32_t pos = playing ? grid_at(transport->frame) : pl->clock->until;
  for (size_t i = 0; i < pl->n_racks; i++) {
    RACK *r = &pl->racks[i];
    if (!r->mods) {
      continue;
    }
    r->tick = pos;
    if (playing && r->shift) {
      DAW_TRANSPORT tr = *transport;
      tr.frame -= r->shift;
      tr.beat -= (double)r->shift * tr.bpm / (60.0 * tr.rate);
      r->tick = grid_at(tr.frame);
      if (!r->mods->ticked && tr.frame + r->tick < 0) {
        /* its first: where its input reaches the song's start (a render's
         * from frame 0 -- a free one starts with its audio) */
        r->tick = (uint32_t)-tr.frame;
      }
      daw_mods_block(r->mods, r->now, &tr, frames, r->tick);
    } else {
      daw_mods_block(r->mods, r->now, transport, frames, r->tick);
    }
  }
  for (;;) {
    uint32_t at = UINT32_MAX;
    for (size_t i = 0; i < pl->n_racks; i++) {
      const RACK *r = &pl->racks[i];
      at = r->mods && r->tick < at ? r->tick : at;
    }
    if (at >= frames) {
      break;
    }
    mod_tick(pl, at, transport);
  }
  if (pos < frames) {
    pos += (frames - pos + DAW_MOD_CR - 1) / DAW_MOD_CR * DAW_MOD_CR;
  }
  pl->clock->until = pos - frames;
  /* the notes past the last tick: the next process's first */
  for (size_t i = 0; i < pl->n_racks; i++) {
    RACK *r = &pl->racks[i];
    for (uint32_t j = 0; r->heard && j < r->n_heard; j++) {
      r->heard[j].offset =
          r->heard[j].offset > frames ? r->heard[j].offset - frames : 0;
    }
  }
  publish(pl);
}

/* a lane's move of g (GAIN_EV) */
static void gain_move(GAIN *g, const GAIN_EV *e) {
  if (e->param >= DAW_MIXER_SEND) {
    g->level = daw_mixer_db_gain(e->v);
  } else if (e->param == DAW_MIXER_VOLUME) {
    g->volume = daw_mixer_db_gain(e->v);
  } else {
    g->pan = e->v;
  }
  daw_plan_gain_set(g, e->first);
}

static void glide_span(GAIN *g, uint32_t from, uint32_t to) {
  udsp_smooth_render(&g->l, g->ramp + from, to - from);
  udsp_smooth_render(&g->r, g->ramp + DAW_MAX_BLOCK + from, to - from);
}

static void glide(DAW_PLAN *pl, uint32_t frames) {
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    if (!g->moved) {
      g->moving = !udsp_smooth_settled(&g->l) || !udsp_smooth_settled(&g->r);
      if (g->moving) {
        glide_span(g, 0, frames);
      }
      continue;
    }
    /* moved by a lane: the ramp in spans, each move where it falls */
    g->moved = 0;
    g->moving = 1;
    uint32_t at = 0;
    for (size_t e = 0; e < pl->n_gev; e++) {
      const GAIN_EV *ev = &pl->gev[e];
      if (ev->gain == i) {
        glide_span(g, at, ev->offset);
        at = ev->offset;
        gain_move(g, ev);
      }
    }
    glide_span(g, at, frames);
  }
}

/* g's gains frame by frame: its ramp gliding, else its value */
static float gain_at(const GAIN *g, int right, uint32_t k) {
  return g->moving ? g->ramp[right * DAW_MAX_BLOCK + k]
                   : (right ? g->r.value : g->l.value);
}

/* the gains an op takes frame by frame while one of its own glides (two:
 * their products, in ramp2), else NULL */
static const float *op_ramp(const SCRATCH *sc, const GAIN *g, const GAIN *g2,
                            uint32_t frames) {
  if (!(g && g->moving) && !(g2 && g2->moving)) {
    return NULL;
  }
  if (!g2) {
    return g->ramp;
  }
  for (int ch = 0; ch < 2; ch++) {
    for (uint32_t k = 0; k < frames; k++) {
      sc->ramp2[ch * DAW_MAX_BLOCK + k] =
          gain_at(g, ch, k) * gain_at(g2, ch, k);
    }
  }
  return sc->ramp2;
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

/* buf's frames through d in place: each comes out d->n frames later */
static void delay_run(DELAY *d, float *buf, uint32_t frames) {
  DELAY_ST *st = d->st;
  const uint32_t n = d->n;
  uint32_t pos = st->pos;
  /* a run up to the ring's end at a time, swapped whole (a block's at
   * most: frames <= DAW_MAX_BLOCK) */
  float tmp[2 * DAW_MAX_BLOCK];
  while (frames) {
    const uint32_t run = n - pos < frames ? n - pos : frames;
    float *r = st->ring + (size_t)pos * 2;
    const size_t len = 2 * (size_t)run;
    memcpy(tmp, buf, len * sizeof(float));
    memcpy(buf, r, len * sizeof(float));
    memcpy(r, tmp, len * sizeof(float));
    buf += len;
    frames -= run;
    pos = pos + run == n ? 0 : pos + run;
  }
  st->pos = pos;
}

/* the loudest of an instance's inputs this block */
static float inputs_peak(const INST *in, const float *io, uint32_t frames) {
  float peak = udsp_analyze_peak(io, (size_t)frames * 2);
  for (uint32_t k = 0; k < in->n_in; k++) {
    if (in->in[k].data != io) {
      const float p = udsp_analyze_peak(in->in[k].data, (size_t)frames * 2);
      peak = p > peak ? p : peak;
    }
  }
  return peak;
}

/* asleep (daw_plan_sleep), whether it stays so this block: its inputs
 * still under the threshold and nothing queued for it -- something
 * queued wakes it for the block, its inputs still counted quiet */
static int stays_asleep(const DAW_PLAN *pl, INST *in, float peak) {
  if (peak >= pl->sleep) {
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
static void maybe_sleep(const DAW_PLAN *pl, INST *in, float peak,
                        const float *io, uint32_t frames, uint32_t rate) {
  if (peak >= pl->sleep) {
    in->quiet = 0;
    return;
  }
  in->quiet = in->quiet > UINT32_MAX - frames ? UINT32_MAX : in->quiet + frames;
  /* no tail said: a second, for what may ring without saying */
  const uint64_t wait =
      (uint64_t)(in->type->tail ? in->type->tail(in->st) : rate) + in->latency;
  if (in->quiet >= wait &&
      udsp_analyze_peak(io, (size_t)frames * 2) < pl->sleep) {
    in->asleep = 1;
  }
}

/* a takes_audio instrument's input (m4c) into io, interleaved stereo (a
 * mono one on both sides), silence with none (an offline render) */
static void hardware_in(const DAW_PLAN *pl, const INST *in, float *io,
                        uint32_t frames) {
  const float *l = in->hw[0] ? pl->in[in->hw[0] - 1] : NULL;
  const float *r = in->hw[1] ? pl->in[in->hw[1] - 1] : l;
  for (uint32_t k = 0; k < frames; k++) {
    io[2 * k] = l ? l[k] : 0.0f;
    io[2 * k + 1] = r ? r[k] : 0.0f;
  }
}

/* an instance's process up to its type's own: its buses, asleep or not;
 * 0 when it stays asleep (nothing to run) */
static int run_begin(DAW_PLAN *pl, const SCRATCH *sc, INST *in, float *io,
                     uint32_t frames, const DAW_TRANSPORT *transport,
                     int may_sleep, PARK *pk) {
  const size_t stride = (size_t)DAW_MAX_BLOCK * 2;
  for (uint32_t k = 0; k < in->n_in; k++) {
    const uint32_t b = in->in_buf[k];
    in->in[k].data = b == BUF_MAIN ? io : pl->bufs + b * stride;
  }
  pk->sleeps = may_sleep && pl->sleep > 0.0f &&
               in->type->role == DAW_ROLE_EFFECT && !in->type->monitor;
  pk->peak = pk->sleeps ? inputs_peak(in, io, frames) : 0.0f;
  if (pk->sleeps && in->asleep && stays_asleep(pl, in, pk->peak)) {
    if (in->type->idle) {
      in->type->idle(in->st, frames);
    }
    memset(io, 0, (size_t)frames * 2 * sizeof(float));
    return 0;
  }
  for (uint32_t k = 0; k < in->n_out; k++) {
    in->out[k].data = k == 0 ? io : sc->discard;
  }
  if (in->type->takes_audio) {
    hardware_in(pl, in, io, frames);
  }
  pk->pr = (DAW_PROCESS){.io = io,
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
static void run_end(DAW_PLAN *pl, INST *in, const PARK *pk) {
  if (pk->sleeps) {
    maybe_sleep(pl, in, pk->peak, pk->pr.io, pk->pr.frames,
                pk->pr.transport->rate);
  }
  in->n_notes = in->n_params = in->n_ctls = 0;
  /* its latency moved (a lookahead switched, a plugin's restart): the UI
   * builds the plan again (d9c) */
  if (in->type->latency) {
    const uint32_t l = in->type->latency(in->st);
    if (l != atomic_load_explicit(&in->now, memory_order_relaxed)) {
      atomic_store_explicit(&in->now, l, memory_order_relaxed);
      atomic_store_explicit(&pl->moved, 1, memory_order_relaxed);
    }
  }
}

/* the instruments' MIDI to hardware (m4c), after the ops (they ran on
 * any thread, each into its own): after the MIDI effects', in the
 * instances' order, out at once */
static void gather_hardware(DAW_PLAN *pl) {
  for (size_t i = 0; i < pl->n_inst; i++) {
    INST *in = &pl->inst[i];
    for (uint32_t j = 0; in->mo.at && j < in->mo.n; j++) {
      if (!in->out_slot) {
        break;
      }
      if (pl->n_mout == DAW_PLAN_MIDI_OUT) {
        pl->mout_dropped++;
        continue;
      }
      pl->mout[pl->n_mout++] =
          (DAW_PLAN_MIDI){in->out_slot - 1, in->id, in->mo.at[j], 1};
    }
    pl->mout_dropped += in->mo.dropped;
    in->mo.n = in->mo.dropped = 0;
  }
}

/* an instance's process over io, its buses' buffers put in; one that
 * may sleep (daw_plan_sleep: an effect on its chain's path, not a band
 * split's, whose bands are its state) skipped while asleep */
static void run(DAW_PLAN *pl, const SCRATCH *sc, INST *in, float *io,
                uint32_t frames, const DAW_TRANSPORT *transport,
                int may_sleep) {
  PARK pk;
  if (!run_begin(pl, sc, in, io, frames, transport, may_sleep, &pk)) {
    return;
  }
#ifdef DAW_PROFILE
  const uint64_t t0 = daw_prof_now();
  in->type->process(in->st, &pk.pr);
  pl->prof_inner = daw_prof_now() - t0;
  in->prof.ns += pl->prof_inner;
  in->prof.calls++;
#else
  in->type->process(in->st, &pk.pr);
#endif
  run_end(pl, in, &pk);
}

/* an effect rack's chain's part of its input (d10d): a band (the split
 * run once, at the first), the mid or the side in both channels, the
 * left or the right in both */
static void split(DAW_PLAN *pl, const SCRATCH *sc, const OP *op, float *dst,
                  const float *src, uint32_t frames,
                  const DAW_TRANSPORT *transport) {
  const size_t n = (size_t)frames * 2;
  switch (op->split) {
  case DAW_RACK_BANDS:
  case DAW_RACK_BANDS_12:
  case DAW_RACK_BANDS_LINEAR: {
    INST *in = &pl->inst[op->inst];
    if (op->part == 0) { /* daw.bands reads io, leaving it */
      run(pl, sc, in, (float *)src, frames, transport, 0);
    }
    memcpy(dst, daw_bands_out(in->st, op->part), n * sizeof(float));
    break;
  }
  case DAW_RACK_MID_SIDE:
    for (size_t k = 0; k < n; k += 2) {
      const float l = src[k], r = src[k + 1];
      dst[k] = dst[k + 1] = 0.5f * (op->part ? l - r : l + r);
    }
    break;
  default: /* DAW_RACK_LEFT_RIGHT */
    for (size_t k = 0; k < n; k += 2) {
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

int daw_plan_profile(const DAW_PLAN *pl, DAW_PROF_COUNT *phases) {
#ifdef DAW_PROFILE
  memcpy(phases, pl->prof, sizeof pl->prof);
  return 1;
#else
  (void)pl;
  memset(phases, 0, DAW_PROF_PHASES * sizeof(*phases));
  return 0;
#endif
}

int daw_plan_profile_inst(const DAW_PLAN *pl, size_t i, DAW_PROF_COUNT *c) {
#ifdef DAW_PROFILE
  if (i >= pl->n_inst) {
    return daw_plan_profile_inst(pl->with, i - pl->n_inst, c);
  }
  *c = pl->inst[i].prof;
  return 1;
#else
  (void)pl;
  (void)i;
  c->ns = c->calls = 0;
  return 0;
#endif
}

/* op i, on the thread whose scratch sc is */
static void op_run(DAW_PLAN *pl, const SCRATCH *sc, size_t i, uint32_t frames,
                   const DAW_TRANSPORT *transport) {
  const size_t stride = (size_t)DAW_MAX_BLOCK * 2;
  const size_t n = (size_t)frames * 2;
  const OP *op = &pl->ops[i];
#ifdef DAW_PROFILE
  const uint64_t op_t0 = daw_prof_now();
  pl->prof_inner = 0;
#endif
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
          ? op_ramp(sc, g, g2, frames)
          : NULL;
  switch (op->kind) {
  case OP_CLEAR:
    memset(dst, 0, n * sizeof(float));
    break;
  case OP_COPY:
    memcpy(dst, src, n * sizeof(float));
    break;
  case OP_TAKE: { /* an ahead track's output, from its slot */
    const float *from = pl->take[op->inst];
    if (from) {
      memcpy(dst, from, n * sizeof(float));
    } else {
      memset(dst, 0, n * sizeof(float));
    }
    break;
  }
  case OP_DEVICE:
    run(pl, sc, &pl->inst[op->inst], dst, frames, transport, 1);
    break;
  case OP_SPLIT:
    split(pl, sc, op, dst, src, frames, transport);
    break;
  case OP_MIX:
    if (!ramp && gl == 0.0f && gr == 0.0f) {
      /* a send off, a track not heard (d9a): nothing to add -- mix_silent
       * says the same before the ops (p2) */
      break;
    }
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
    daw_plan_meter(pl->meters + (size_t)op->inst * DAW_METER_VALUES, src, n, gl,
                   gr);
    break;
  case OP_STEM: {
    /* what the track gives its group or the master, into its stem --
     * delayed to the master's latency (d9b), its delay run whether a
     * stem's wanted or not */
    float *to = op->inst < pl->n_stems ? pl->stems[op->inst] : NULL;
    if (op->delay && !pl->stems_raw) {
      /* its fader's gain with the frames it's for, then the delay: a
       * move lands where it does on the master (a group past it late
       * had moved it early by that) */
      if (ramp) {
        ramp_gains(sc->stem_buf, src, frames, ramp, 0);
      } else {
        for (size_t k = 0; k < n; k += 2) {
          sc->stem_buf[k] = src[k] * gl;
          sc->stem_buf[k + 1] = src[k + 1] * gr;
        }
      }
      delay_run(&pl->delays[op->delay - 1], sc->stem_buf, frames);
      if (to) {
        for (size_t k = 0; k < n; k++) {
          to[k] += sc->stem_buf[k];
        }
      }
      break;
    }
    if (op->delay) {
      memcpy(sc->stem_buf, src, n * sizeof(float));
      delay_run(&pl->delays[op->delay - 1], sc->stem_buf, frames);
      src = sc->stem_buf;
    }
    if (to && pl->stems_raw) { /* a freeze's: what its devices gave */
      for (size_t k = 0; k < n; k++) {
        to[k] += src[k];
      }
      break;
    }
    if (!to || (!ramp && gl == 0.0f && gr == 0.0f)) {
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
  case OP_DELAY:
    delay_run(&pl->delays[op->inst], dst, frames);
    break;
  case OP_AUDIO: {
    /* the clips go on underneath a monitored input (their streaming
     * kept up, ready when it stops being heard) */
    const AUDIO *a = &pl->audio[op->inst];
    daw_clips_process(a->st, a->regions, a->n, dst, frames, transport);
    daw_plan_audio_input(pl, a, dst, frames, transport);
    break;
  }
  }
#ifdef DAW_PROFILE
  const uint64_t op_t1 = daw_prof_now();
  pl->prof_op[i] = op_t1 - op_t0;
  if (op->kind != OP_DEVICE) {
    DAW_PROF_COUNT *c = &pl->prof[PROF_OF[op->kind]];
    c->ns += op_t1 - op_t0 - pl->prof_inner;
    c->calls++;
  }
#endif
}

/* an OP_MIX adding nothing this process: its gains at 0, none gliding
 * (op_run's own test, made before the ops: what it's freed of waiting
 * for its source by) */
static int mix_silent(const DAW_PLAN *pl, const OP *op) {
  const GAIN *g = op->gain ? &pl->gains[op->gain - 1] : NULL;
  const GAIN *g2 = op->gain2 ? &pl->gains[op->gain2 - 1] : NULL;
  if ((g && g->moving) || (g2 && g2->moving)) {
    return 0;
  }
  float gl = g ? g->l.value : op->gl, gr = g ? g->r.value : op->gr;
  if (g2) {
    gl *= g2->l.value;
    gr *= g2->r.value;
  }
  return gl == 0.0f && gr == 0.0f;
}

/* --- the ops on a pool's threads (p2) ------------------------------------
 * Each task's waits counted down as the tasks it waits for end; the one
 * that ends a task goes on with the costliest it made ready (no queue,
 * its buffers warm) and queues the others, which any thread takes. The
 * queue: a ticket each (tail), taken in order (head), a slot holding the
 * process's gen with the task so a taker knows it's been written. */

/* the threads asleep on the bell woken (p4): Dekker's pair with
 * idle_sleep's, seq_cst */
static void ring(DAW_PLAN *pl) {
  if (pl->n_async) {
    atomic_fetch_add(&pl->bell, 1);
    if (atomic_load(&pl->idlers)) {
      daw_pool_ring(&pl->bell);
    }
  }
}

static void push(DAW_PLAN *pl, uint32_t t) {
  const uint32_t at =
      atomic_fetch_add_explicit(&pl->tail, 1, memory_order_relaxed);
  atomic_store_explicit(&pl->slots[at], (uint64_t)pl->gen << 32 | t,
                        memory_order_release);
  ring(pl);
}

/* nothing to take for a while: asleep until a push or the end */
static void idle_sleep(DAW_PLAN *pl) {
  const uint32_t b = atomic_load(&pl->bell);
  atomic_fetch_add(&pl->idlers, 1);
  if (atomic_load(&pl->head) == atomic_load(&pl->tail) &&
      atomic_load(&pl->done) != pl->n_tasks) {
    daw_pool_sleep(&pl->bell, b);
  }
  atomic_fetch_sub(&pl->idlers, 1);
}

static int64_t pop(DAW_PLAN *pl) {
  uint32_t h = atomic_load_explicit(&pl->head, memory_order_relaxed);
  while (h < atomic_load_explicit(&pl->tail, memory_order_relaxed)) {
    if (atomic_compare_exchange_weak_explicit(
            &pl->head, &h, h + 1, memory_order_relaxed, memory_order_relaxed)) {
      uint64_t v;
      while (((v = atomic_load_explicit(&pl->slots[h], memory_order_acquire)) >>
              32) != pl->gen) {
        daw_pool_pause(); /* its ticket's taken, the task not written yet */
      }
      return (int64_t)(uint32_t)v;
    }
  }
  return -1;
}

/* task t's ops from task_ops[from]: -2 when one's parked (a device that
 * runs elsewhere handed its block off, p4: its thread takes other work
 * until the answer), else the costliest task it made ready (-1 none) --
 * the rest queued */
static int64_t task_on(DAW_PLAN *pl, unsigned thread, uint32_t t,
                       uint32_t from) {
  const SCRATCH *sc = &pl->scratch[thread];
  for (uint32_t k = from; k < pl->task_at[t + 1]; k++) {
    const uint32_t i = pl->task_ops[k];
    const OP *op = &pl->ops[i];
    INST *in =
        op->kind == OP_DEVICE && pl->n_async ? &pl->inst[op->inst] : NULL;
    if (!in || !in->type->start) {
      op_run(pl, sc, i, pl->run_frames, pl->run_tr);
      continue;
    }
    PARK *pk = &pl->parks[(size_t)thread * pl->n_async + pl->n_park[thread]];
    if (!run_begin(pl, sc, in, pl->bufs + op->dst * (size_t)DAW_MAX_BLOCK * 2,
                   pl->run_frames, pl->run_tr, 1, pk)) {
      continue;
    }
    if (in->type->start(in->st, &pk->pr)) {
      pk->task = t;
      pk->at = k;
      pl->n_park[thread]++;
      return -2;
    }
    run_end(pl, in, pk);
  }
  int64_t next = -1;
  for (uint32_t e = pl->tout_at[t]; e < pl->tout_at[t + 1]; e++) {
    const uint32_t o = pl->touts[e];
    if (pl->freed[e] ||
        atomic_fetch_sub_explicit(&pl->left[o], 1, memory_order_acq_rel) != 1) {
      continue;
    }
    if (next < 0) {
      next = o;
    } else if (pl->tprio[o] > pl->tprio[next]) {
      push(pl, (uint32_t)next);
      next = o;
    } else {
      push(pl, o);
    }
  }
  if (atomic_fetch_add_explicit(&pl->done, 1, memory_order_release) + 1 ==
      pl->n_tasks) {
    ring(pl); /* the threads asleep go home */
  }
  return next;
}

/* a parked task of this thread's on: the first whose answer is there,
 * or (waited non-NULL) the oldest, waited for -- the wait's time added
 * to *waited; -3 when none was ready */
static int64_t unpark(DAW_PLAN *pl, unsigned thread, uint64_t *waited) {
  const int wait = waited != NULL;
  PARK *parks = &pl->parks[(size_t)thread * pl->n_async];
  const uint32_t n = pl->n_park[thread];
  uint32_t k = 0;
  if (!wait) {
    while (k < n) {
      const INST *in = &pl->inst[pl->ops[pl->task_ops[parks[k].at]].inst];
      if (in->type->ready(in->st)) {
        break;
      }
      k++;
    }
    if (k == n) {
      return -3;
    }
  }
  const PARK pk = parks[k];
  memmove(&parks[k], &parks[k + 1], (n - k - 1) * sizeof(PARK));
  pl->n_park[thread] = n - 1;
  INST *in = &pl->inst[pl->ops[pl->task_ops[pk.at]].inst];
  const uint64_t t0 = wait ? daw_pool_now() : 0;
  in->type->finish(in->st, &pk.pr);
  if (wait) {
    *waited += daw_pool_now() - t0;
  }
  run_end(pl, in, &pk);
  return task_on(pl, thread, pk.task, pk.at + 1);
}

/* a thread with nothing to take in a plan with plugins: spun this long
 * (ns), then asleep on the bell (p4) */
#define IDLE_SPIN_NS 5000

static void tasks_run(void *arg, unsigned thread) {
  DAW_PLAN *pl = arg;
  int64_t next = -1;
  /* its work: the time here less the waits for a task (a clock read
   * where it starts and ends waiting, not per task) and for a parked
   * one's answer -- the plugin's time, which one thread overlaps as well
   * (the engine's one-thread estimate: daw_plan_cost) */
  const uint64_t in = daw_pool_now();
  uint64_t idle = 0, idle_from = 0;
  pl->n_park[thread] = 0;
  for (;;) {
    /* an answer come first (its task holds the path it's on), then the
     * queue; nothing there, the oldest parked waited for */
    int64_t t = next;
    next = -1;
    if (t < 0 && pl->n_park[thread]) {
      t = unpark(pl, thread, NULL);
      if (t != -3) {
        next = t;
        continue;
      }
      t = -1;
    }
    if (t < 0) {
      t = pop(pl);
    }
    if (t < 0 && pl->n_park[thread]) {
      if (idle_from) {
        idle += daw_pool_now() - idle_from;
        idle_from = 0;
      }
      next = unpark(pl, thread, &idle);
      continue;
    }
    if (t < 0) {
      if (!idle_from) {
        idle_from = daw_pool_now();
      }
      if (atomic_load_explicit(&pl->done, memory_order_acquire) ==
          pl->n_tasks) {
        pl->busy[thread] = idle_from - in - idle;
        return;
      }
      daw_pool_pause();
      if (pl->n_async && daw_pool_now() - idle_from > IDLE_SPIN_NS) {
        idle_sleep(pl);
      }
      continue;
    }
    if (idle_from) {
      idle += daw_pool_now() - idle_from;
      idle_from = 0;
    }
    next = task_on(pl, thread, (uint32_t)t, pl->task_at[t]);
  }
}

static void process_pool(DAW_PLAN *pl, uint32_t frames,
                         const DAW_TRANSPORT *transport) {
  pl->gen++;
  pl->run_frames = frames;
  pl->run_tr = transport;
  for (uint32_t t = 0; t < pl->n_tasks; t++) {
    atomic_store_explicit(&pl->left[t], pl->tdeps[t], memory_order_relaxed);
  }
  /* a silent mix doesn't wait for its source (nor is it told) */
  for (uint32_t t = 0; t < pl->n_tasks; t++) {
    for (uint32_t e = pl->tout_at[t]; e < pl->tout_at[t + 1]; e++) {
      pl->freed[e] =
          pl->drop_op[e] && mix_silent(pl, &pl->ops[pl->drop_op[e] - 1]);
      if (pl->freed[e]) {
        atomic_fetch_sub_explicit(&pl->left[pl->touts[e]], 1,
                                  memory_order_relaxed);
      }
    }
  }
  atomic_store_explicit(&pl->head, 0, memory_order_relaxed);
  atomic_store_explicit(&pl->tail, 0, memory_order_relaxed);
  atomic_store_explicit(&pl->done, 0, memory_order_relaxed);
  for (uint32_t t = 0; t < pl->n_tasks; t++) {
    if (!atomic_load_explicit(&pl->left[t], memory_order_relaxed)) {
      push(pl, t);
    }
  }
  const unsigned threads = daw_pool_using(pl->pool);
  for (unsigned k = 0; k < threads; k++) {
    pl->busy[k] = 0; /* a worker that came too late: none */
  }
  const uint64_t t0 = daw_pool_now();
  daw_pool_run(pl->pool, tasks_run, pl);
  pl->cost_wall += daw_pool_now() - t0;
  for (unsigned k = 0; k < threads; k++) {
    pl->cost_work += pl->busy[k];
  }
}

void daw_plan_process(DAW_PLAN *pl, float *out, uint32_t frames,
                      const DAW_TRANSPORT *given) {
  const size_t stride = (size_t)DAW_MAX_BLOCK * 2;
  const size_t n = (size_t)frames * 2;
  /* the song's key is the plan's (the project's) */
  DAW_TRANSPORT tr = *given;
  tr.key_root = pl->key_root;
  tr.key_scale = pl->key_scale;
  const DAW_TRANSPORT *transport = &tr;
#ifdef DAW_PROFILE
  const uint64_t t_start = daw_prof_now();
  uint64_t t0 = t_start;
  automate(pl, transport->frame, frames);
  daw_prof_add(&pl->prof[DAW_PROF_AUTOMATE], t0);
  t0 = daw_prof_now();
  pl->prof_inner = 0; /* the MIDI effects' own: their instances' */
  midi_stage(pl, frames, transport);
  daw_prof_add(&pl->prof[DAW_PROF_MIDI], t0 + pl->prof_inner);
  t0 = daw_prof_now();
  modulate(pl, frames, transport);
  daw_prof_add(&pl->prof[DAW_PROF_MODULATE], t0);
  t0 = daw_prof_now();
  glide(pl, frames);
  daw_prof_add(&pl->prof[DAW_PROF_GLIDE], t0);
  pl->prof_serial = daw_prof_now() - t_start;
#else
  automate(pl, transport->frame, frames);
  midi_stage(pl, frames, transport);
  /* after the MIDI effects: the notes they give reach the envelopes */
  modulate(pl, frames, transport);
  glide(pl, frames);
#endif
#ifdef DAW_PROFILE
  const int on_tasks = 0; /* profiled: the ops in order */
#else
  /* on threads, or plugins' round trips overlapped (p4) */
  const int on_tasks =
      (pl->pool && daw_pool_using(pl->pool) > 1) || pl->n_async;
#endif
  if (on_tasks) {
    process_pool(pl, frames, transport);
  } else {
    const SCRATCH sc = {pl->ramp2, pl->stem_buf,
                        pl->discard == BUF_NONE
                            ? NULL
                            : pl->bufs + (size_t)pl->discard * stride};
    for (size_t i = 0; i < pl->n_ops; i++) {
      op_run(pl, &sc, i, frames, transport);
    }
  }
  memcpy(out, pl->bufs + pl->master * stride, n * sizeof(float));
  gather_hardware(pl);
#ifdef DAW_PROFILE
  if (pl->hook) {
    pl->hook(pl->hook_user, pl->prof_op, pl->prof_serial);
  }
#endif
}
