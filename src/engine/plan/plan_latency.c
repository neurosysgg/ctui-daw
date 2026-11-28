#include "plan_internal.h"

/* --- sidechains -----------------------------------------------------------
 * A track a device reads through an aux input is built ahead of
 * everything, into a buffer of its own that lives the whole process
 * (Post FX; Post Mixer is a scaled copy), and where it sits in its
 * group the buffer is just summed in. Ahead means in dependency order:
 * before a track tapped by its own chain or its children's, before a
 * group whose child it is; a loop fails the build. */

/* t is s or inside it (a return inside the group it goes into) */
static int inside(const DAW_PROJECT *p, int t, int s) {
  for (; t >= 0; t = daw_track_up(p, t)) {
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
      int src = daw_plan_track_by_id(b->p, d->input[k].track);
      if (src < 0 || b->p->tracks[src]->kind == DAW_TRACK_RETURN) {
        continue; /* a return can't key one: built after every send */
      }
      b->tapped[src] |= (uint8_t)(1u << d->input[k].tap);
      if (!daw_plan_grow(&b->uses, &b->cap_uses, b->n_uses, sizeof(USE))) {
        daw_plan_fail(b, "out of memory");
        return;
      }
      b->uses[b->n_uses++] = (USE){owner, src};
    }
  }
}

void daw_plan_prebuild(BUILD *b, int s) {
  const DAW_PROJECT *p = b->p;
  if (b->state[s] == 2 || b->failed) {
    return;
  }
  if (b->state[s] == 1) {
    daw_plan_fail(b, "a sidechain loop: a track keys a device it feeds");
    return;
  }
  b->state[s] = 1;
  for (size_t u = 0; u < b->n_uses; u++) {
    if (inside(p, b->uses[u].owner, s)) {
      daw_plan_prebuild(b, b->uses[u].src);
    }
  }
  for (size_t t = 0; t < p->n_tracks; t++) {
    if (b->tapped[t] && (int)t != s && inside(p, (int)t, s)) {
      daw_plan_prebuild(b, (int)t);
    }
  }
  if (b->failed) {
    return;
  }
  daw_plan_build_track(b, s, b->post_fx[s]);
  daw_plan_track_sends(b, s, b->post_fx[s]);
  b->state[s] = 2;
  const uint32_t q = b->post_mix[s];
  if (q != BUF_NONE) {
    /* silent while it isn't heard: its fader's gain is 0 then */
    const DAW_TRACK *t = p->tracks[s];
    daw_plan_emit(b, (OP){.kind = OP_COPY, .dst = q, .src = b->post_fx[s]});
    daw_plan_emit(
        b, (OP){.kind = OP_SCALE,
                .dst = q,
                .gain = daw_plan_gain_of(b, t->id, 0, &t->chain.mixer, 0)});
  }
}

/* the routes found, their buffers numbered from 0 (the zero buffer, the
 * discard one, then each tap's), the stack's start after them */
int daw_plan_sidechains(BUILD *b) {
  const DAW_PROJECT *p = b->p;
  const size_t n = p->n_tracks ? p->n_tracks : 1;
  b->tapped = calloc(n, 1);
  b->state = calloc(n, 1);
  b->post_fx = malloc(n * sizeof(uint32_t));
  b->post_mix = malloc(n * sizeof(uint32_t));
  if (!b->tapped || !b->state || !b->post_fx || !b->post_mix) {
    daw_plan_fail(b, "out of memory");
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
    for (size_t i = 0;
         (t = pass ? daw_device_runtime_at(i) : daw_device_type_at(i)); i++) {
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
  b->pl->n_bufs = next;
  return !b->failed;
}

/* --- delay compensation (d9b) ----------------------------------------------
 * Each buffer's latency followed through the ops in order, as a process
 * runs them: a device adds its own to its main input's; where two meet
 * -- a sum, a device's sidechain beside its main input -- the earlier
 * is delayed in place to the later (Ableton's whole graph: tracks,
 * groups, sends and returns, sidechains, a rack's chains). What the
 * master ends on is the plan's latency; each stem is delayed to it on
 * its own, and each device remembers its input's (its lanes are read
 * that far back). Every process runs the same ops: the latencies are
 * the build's. */

/* a delay of n frames by key k: its index (b->failed: none), its state
 * prev's if prev had one by that key and length */
static uint32_t delay_make(BUILD *b, uint64_t k, uint32_t n) {
  DAW_PLAN *pl = b->pl;
  if (!daw_plan_grow(&pl->delays, &pl->cap_delays, pl->n_delays,
                     sizeof(DELAY))) {
    daw_plan_fail(b, "out of memory");
    return 0;
  }
  DELAY d = {.key = k, .n = n};
  /* prev's, then the other plan's (a track moved sides) */
  for (int w = 0; w < 2 && !d.st; w++) {
    DAW_PLAN *from = w ? b->other : b->prev;
    for (size_t i = 0; from && i < from->n_delays; i++) {
      DELAY *o = &from->delays[i];
      if (o->key != k || o->given) {
        continue;
      }
      if (o->n == n) {
        d.st = o->st;
        d.borrowed = 1;
        d.other = w;
        d.from = (uint32_t)i;
        d.seed = NULL;
        o->given = 1; /* undone on failure */
        break;
      }
      /* resized (d9c): a new ring, prev's frames copied in at the start
       * (prev is freed only after the realtime side let it go) */
      d.seed = o->st;
      d.seed_n = o->n;
    }
  }
  if (!d.st) {
    d.st = calloc(1, sizeof(DELAY_ST) + (size_t)n * 2 * sizeof(float));
    if (!d.st) {
      daw_plan_fail(b, "out of memory");
      return 0;
    }
  }
  pl->delays[pl->n_delays] = d;
  return (uint32_t)pl->n_delays++;
}

/* buffer buf late by `by` more frames: a delay in its way, now */
static void delay_put(BUILD *b, int64_t *lat, uint32_t buf, int64_t by,
                      uint64_t k) {
  const uint32_t n = by > DELAY_MAX ? DELAY_MAX : (uint32_t)by;
  const uint32_t d = delay_make(b, k, n);
  if (b->failed) {
    return;
  }
  daw_plan_emit(b, (OP){.kind = OP_DELAY, .dst = buf, .inst = d});
  lat[buf] += n;
}

/* Reduced Latency When Monitoring (d9c, Ableton's; the project's
 * option, live plans only): a monitored track -- an audio track on In,
 * or on Auto armed; a MIDI track on In, or armed and not Off (m3) --
 * isn't delayed where it meets the rest, and the rest isn't delayed for
 * it: heard early. */
static int monitored(const DAW_TRACK *t) {
  if (t->kind == DAW_TRACK_AUDIO) {
    return t->monitor == DAW_MONITOR_IN ||
           (t->monitor == DAW_MONITOR_AUTO && t->arm);
  }
  return t->kind == DAW_TRACK_MIDI &&
         (t->monitor == DAW_MONITOR_IN ||
          (t->monitor == DAW_MONITOR_AUTO && t->arm));
}

/* an op's source is a monitored track's way out or send */
static int exempt(const BUILD *b, uint64_t k) {
  if (!b->live || !b->p->reduced_latency ||
      (k >> 60 != K_OUT && k >> 60 != K_SEND)) {
    return 0;
  }
  const int t = daw_plan_track_by_id(b->p, key_id(k));
  return t >= 0 && monitored(b->p->tracks[t]);
}

/* buffers x and y meeting: the earlier delayed to the later (none held
 * yet: it goes with the other) */
static void meet(BUILD *b, int64_t *lat, uint32_t x, uint32_t y, uint64_t kx,
                 uint64_t ky) {
  if (lat[x] == LAT_NONE || lat[y] == LAT_NONE || lat[x] == lat[y]) {
    return;
  }
  if (lat[x] < lat[y]) {
    delay_put(b, lat, x, lat[y] - lat[x], kx);
  } else {
    delay_put(b, lat, y, lat[x] - lat[y], ky);
  }
}

void daw_plan_compensate(BUILD *b) {
  DAW_PLAN *pl = b->pl;
  int64_t *lat = malloc((pl->n_bufs ? pl->n_bufs : 1) * sizeof(int64_t));
  /* a sum of monitored tracks' alone so far (exempt: early) */
  uint8_t *early = calloc(pl->n_bufs ? pl->n_bufs : 1, 1);
  OP *ops = pl->ops;
  const size_t n = pl->n_ops;
  if (!lat || !early) {
    free(lat);
    free(early);
    daw_plan_fail(b, "out of memory");
    return;
  }
  for (uint32_t i = 0; i < pl->n_bufs; i++) {
    lat[i] = LAT_NONE;
  }
  pl->ops = NULL;
  pl->n_ops = pl->cap_ops = 0;
  for (size_t i = 0; i < n && !b->failed; i++) {
    OP o = ops[i];
    const uint64_t role = (uint64_t)ROLE_SRC << 56;
    switch (o.kind) {
    case OP_CLEAR:
      lat[o.dst] = LAT_NONE;
      early[o.dst] = 0;
      break;
    case OP_COPY:
      lat[o.dst] = lat[o.src];
      early[o.dst] = early[o.src];
      break;
    case OP_SPLIT:
      lat[o.dst] = lat[o.src];
      early[o.dst] = early[o.src];
      if (daw_rack_banded(o.split) && lat[o.src] != LAT_NONE) {
        /* the bands' instance runs inside the split: its latency (at
         * linear phase) every band's */
        INST *in = &pl->inst[o.inst];
        in->in_lat = lat[o.src];
        lat[o.dst] = lat[o.src] + in->latency + in->extra;
      }
      break;
    case OP_AUDIO:
      lat[o.dst] = 0;
      early[o.dst] = 0;
      break;
    case OP_TAKE: /* as late as the ahead plan made it */
      lat[o.dst] = b->from->slot_lat[o.inst];
      early[o.dst] = 0;
      break;
    case OP_DEVICE: {
      INST *in = &pl->inst[o.inst];
      for (uint32_t k = 0; k < in->n_in; k++) {
        const uint32_t aux = in->in_buf[k];
        if (aux == BUF_MAIN || aux == b->zero) {
          continue;
        }
        if (lat[o.dst] == LAT_NONE) {
          lat[o.dst] = lat[aux]; /* silent: as late as what keys it */
        }
        meet(b, lat, aux, o.dst, o.key | (uint64_t)(ROLE_AUX + k) << 56,
             o.key | (uint64_t)ROLE_DST << 56);
      }
      in->in_lat = lat[o.dst] == LAT_NONE ? 0 : lat[o.dst];
      lat[o.dst] = in->in_lat + in->latency + in->extra;
      break;
    }
    case OP_MIX: {
      const int ex = early[o.src] || exempt(b, o.key);
      const int64_t own = lat[o.src] == LAT_NONE ? 0 : lat[o.src];
      const uint64_t kind = o.key >> 60;
      if (lat[o.dst] == LAT_NONE || (early[o.dst] && !ex)) {
        /* the first in, or the first not early: the sum's latency */
        lat[o.dst] = lat[o.src];
        early[o.dst] = (uint8_t)ex;
      } else if (!ex && !early[o.dst] &&
                 (kind == K_SEND || kind == K_CHAIN_SEND) &&
                 lat[o.src] != LAT_NONE && lat[o.src] < lat[o.dst]) {
        /* a send earlier than its return's sum: a copy of it delayed,
         * not the track -- its own way on stays as early as it is (in
         * place, every track sending after a late one would be that
         * late: its fader, its group, the rest of the project) */
        const uint32_t c = pl->n_bufs;
        int64_t *l2 = realloc(lat, (size_t)(c + 1) * sizeof(int64_t));
        lat = l2 ? l2 : lat;
        uint8_t *e2 = l2 ? realloc(early, (size_t)c + 1) : NULL;
        early = e2 ? e2 : early;
        if (!e2) {
          daw_plan_fail(b, "out of memory");
          break;
        }
        pl->n_bufs = c + 1;
        lat[c] = lat[o.src];
        early[c] = 0;
        daw_plan_emit(b, (OP){.kind = OP_COPY, .dst = c, .src = o.src});
        delay_put(b, lat, c, lat[o.dst] - lat[c], o.key | role);
        o.src = c;
      } else if (!ex && !early[o.dst]) {
        meet(b, lat, o.src, o.dst, o.key | role,
             o.key | (uint64_t)ROLE_DST << 56);
      }
      if (o.key >> 60 == K_OUT) {
        const int t = daw_plan_track_by_id(b->p, key_id(o.key));
        if (t >= 0) {
          pl->heard[t].lat = lat[o.src] == LAT_NONE ? 0 : lat[o.src];
          pl->heard[t].own = own;
        }
      }
      break;
    }
    case OP_STEM:
      /* its delay set once the master's is known */
      o.delay = lat[o.src] == LAT_NONE ? 0 : (uint32_t)lat[o.src];
      break;
    default:
      break;
    }
    daw_plan_emit(b, o);
  }
  /* the master's latency: every stem delayed to it */
  const int64_t total = lat[pl->master] == LAT_NONE ? 0 : lat[pl->master];
  for (size_t k = 0; k < pl->n_slots; k++) {
    const int64_t l = lat[pl->slot_buf[k]];
    pl->slot_lat[k] = l == LAT_NONE ? 0 : l;
  }
  free(ops);
  free(lat);
  free(early);
  if (b->failed) {
    return;
  }
  pl->latency = total;
  for (size_t i = 0; i < pl->n_ops && !b->failed; i++) {
    OP *o = &pl->ops[i];
    if (o->kind != OP_STEM) {
      continue;
    }
    const int64_t by = total - (int64_t)o->delay;
    o->delay = 0;
    if (by > 0) {
      const uint32_t d =
          delay_make(b, o->key, by > DELAY_MAX ? DELAY_MAX : (uint32_t)by);
      o = &pl->ops[i];
      o->delay = b->failed ? 0 : 1 + d;
    }
  }
}
