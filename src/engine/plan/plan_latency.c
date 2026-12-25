#include "plan_internal.h"

/* --- sidechains -----------------------------------------------------------
 * A track a device reads through an aux input is built ahead of
 * everything, into a buffer of its own that lives the whole process
 * (Post FX; Post Mixer is a scaled copy), and where it sits in its
 * group the buffer is just summed in. Ahead means in dependency order:
 * before a track tapped by its own chain or its children's, before a
 * group whose child it is; a loop fails the build. */

/* `track_index` is s or inside it (a return inside the group it goes into) */
static int inside(const DAW_PROJECT *project, int track_index, int s) {
  for (; track_index >= 0; track_index = daw_track_up(project, track_index)) {
    if (track_index == s) {
      return 1;
    }
  }

  return 0;
}

static void collect(BUILD *build, const DAW_CHAIN *chain, int owner) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      collect(build, daw_rack_inner(device, k), owner);
    }

    if (device->bypass) {
      continue;
    }

    uint32_t count;
    const DAW_BUS_INFO *bus_info = daw_device_inputs(device->type, &count);

    for (uint32_t k = 0; k < count && k < DAW_MAX_BUSES; k++) {
      if (bus_info[k].type != DAW_BUS_AUX) {
        continue;
      }

      build->zero = 0; /* wanted: numbered below */
      int src = daw_plan_track_by_id(build->p, device->input[k].track);

      if (src < 0 || build->p->tracks[src]->kind == DAW_TRACK_RETURN) {
        continue; /* a return can't key one: built after every send */
      }

      build->tapped[src] |= (uint8_t)(1u << device->input[k].tap);
      if (!daw_plan_grow(&build->uses, &build->cap_uses, build->n_uses,
                         sizeof(USE))) {
        daw_plan_fail(build, "out of memory");
        return;
      }

      build->uses[build->n_uses++] = (USE){owner, src};
    }
  }
}

void daw_plan_prebuild(BUILD *build, int s) {
  const DAW_PROJECT *project = build->p;
  if (build->state[s] == 2 || build->failed) {
    return;
  }

  if (build->state[s] == 1) {
    daw_plan_fail(build, "a sidechain loop: a track keys a device it feeds");
    return;
  }

  build->state[s] = 1;
  for (size_t u = 0; u < build->n_uses; u++) {
    if (inside(project, build->uses[u].owner, s)) {
      daw_plan_prebuild(build, build->uses[u].src);
    }
  }

  for (size_t track_index = 0; track_index < project->n_tracks; track_index++) {
    if (build->tapped[track_index] && (int)track_index != s &&
        inside(project, (int)track_index, s)) {
      daw_plan_prebuild(build, (int)track_index);
    }
  }

  if (build->failed) {
    return;
  }

  daw_plan_build_track(build, s, build->post_fx[s]);
  daw_plan_track_sends(build, s, build->post_fx[s]);
  build->state[s] = 2;
  const uint32_t q = build->post_mix[s];

  if (q != BUF_NONE) {
    /* silent while it isn't heard: its fader's gain is 0 then */
    const DAW_TRACK *track = project->tracks[s];
    daw_plan_emit(build,
                  (OP){.kind = OP_COPY, .dst = q, .src = build->post_fx[s]});
    daw_plan_emit(build,
                  (OP){.kind = OP_SCALE,
                       .dst = q,
                       .gain = daw_plan_gain_of(build, track->id, 0,
                                                &track->chain.mixer, 0)});
  }
}

/* the routes found, their buffers numbered from 0 (the zero buffer, the
 * discard one, then each tap's), the stack's start after them */
int daw_plan_sidechains(BUILD *build) {
  const DAW_PROJECT *project = build->p;
  const size_t n_tracks = project->n_tracks ? project->n_tracks : 1;

  build->tapped = calloc(n_tracks, 1);
  build->state = calloc(n_tracks, 1);
  build->post_fx = malloc(n_tracks * sizeof(uint32_t));
  build->post_mix = malloc(n_tracks * sizeof(uint32_t));

  if (!build->tapped || !build->state || !build->post_fx || !build->post_mix) {
    daw_plan_fail(build, "out of memory");
    return 0;
  }

  build->zero = BUF_NONE;
  for (size_t i = 0; i < project->n_tracks; i++) {
    collect(build, &project->tracks[i]->chain, (int)i);
  }

  collect(build, &project->master, -1);
  uint32_t next = 0;

  if (build->zero != BUF_NONE) {
    build->zero = next++;
  }

  /* an output past the main one is written somewhere and dropped */
  build->pl->discard = BUF_NONE;
  for (int pass = 0; pass < 2; pass++) {
    const DAW_DEVICE_TYPE *type;
    for (size_t i = 0;
         (type = pass ? daw_device_runtime_at(i) : daw_device_type_at(i));
         i++) {
      uint32_t no;
      daw_device_outputs(type, &no);

      if (no > 1 && build->pl->discard == BUF_NONE) {
        build->pl->discard = next++;
      }
    }
  }

  for (size_t i = 0; i < project->n_tracks; i++) {
    build->post_fx[i] = build->tapped[i] ? next++ : BUF_NONE;
    build->post_mix[i] =
        build->tapped[i] & (1u << DAW_TAP_POST_MIXER) ? next++ : BUF_NONE;
  }

  build->first_ret = (int)daw_project_first_return(project);
  build->n_ret = daw_project_returns(project);

  for (int k = 0; k < build->n_ret; k++) {
    build->ret_in[k] = next++;
  }

  build->pl->n_bufs = next;
  return !build->failed;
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

/* a delay of `count` frames by key `idx`: its index (build->failed: none),
 * its state prev's if prev had one by that key and length */
static uint32_t delay_make(BUILD *build, uint64_t idx, uint32_t count) {
  DAW_PLAN *plan = build->pl;
  if (!daw_plan_grow(&plan->delays, &plan->cap_delays, plan->n_delays,
                     sizeof(DELAY))) {
    daw_plan_fail(build, "out of memory");
    return 0;
  }

  DELAY delay = {.key = idx, .n = count};
  /* prev's, then the other plan's (a track moved sides) */
  for (int w = 0; w < 2 && !delay.st; w++) {
    DAW_PLAN *from = w ? build->other : build->prev;
    for (size_t i = 0; from && i < from->n_delays; i++) {
      DELAY *other_delay = &from->delays[i];
      if (other_delay->key != idx || other_delay->given) {
        continue;
      }

      if (other_delay->n == count) {
        delay.st = other_delay->st;
        delay.borrowed = 1;
        delay.other = w;
        delay.from = (uint32_t)i;
        delay.seed = NULL;
        other_delay->given = 1; /* undone on failure */
        break;
      }

      /* resized (d9c): a new ring, prev's frames copied in at the start
       * (prev is freed only after the realtime side let it go) */
      delay.seed = other_delay->st;
      delay.seed_n = other_delay->n;
    }
  }

  if (!delay.st) {
    delay.st = calloc(1, sizeof(DELAY_ST) + (size_t)count * 2 * sizeof(float));
    if (!delay.st) {
      daw_plan_fail(build, "out of memory");
      return 0;
    }
  }

  plan->delays[plan->n_delays] = delay;
  return (uint32_t)plan->n_delays++;
}

/* buffer buf late by `by` more frames: a delay in its way, now */
static void delay_put(BUILD *build, int64_t *lat, uint32_t buf, int64_t by,
                      uint64_t idx) {
  const uint32_t part = by > DELAY_MAX ? DELAY_MAX : (uint32_t)by;
  const uint32_t d = delay_make(build, idx, part);

  if (build->failed) {
    return;
  }

  daw_plan_emit(build, (OP){.kind = OP_DELAY, .dst = buf, .inst = d});
  lat[buf] += part;
}

/* Reduced Latency When Monitoring (d9c, Ableton's; the project's
 * option, live plans only): a monitored track -- an audio track on In,
 * or on Auto armed; a MIDI track on In, or armed and not Off (m3) --
 * isn't delayed where it meets the rest, and the rest isn't delayed for
 * it: heard early. */
static int monitored(const DAW_TRACK *track) {
  if (track->kind == DAW_TRACK_AUDIO) {
    return track->monitor == DAW_MONITOR_IN ||
           (track->monitor == DAW_MONITOR_AUTO && track->arm);
  }

  return track->kind == DAW_TRACK_MIDI &&
         (track->monitor == DAW_MONITOR_IN ||
          (track->monitor == DAW_MONITOR_AUTO && track->arm));
}

/* an op's source is a monitored track's way out or send */
static int exempt(const BUILD *build, uint64_t idx) {
  if (!build->live || !build->p->reduced_latency ||
      (idx >> 60 != K_OUT && idx >> 60 != K_SEND)) {
    return 0;
  }

  const int track_index = daw_plan_track_by_id(build->p, key_id(idx));
  return track_index >= 0 && monitored(build->p->tracks[track_index]);
}

/* buffers x and y meeting: the earlier delayed to the later (none held
 * yet: it goes with the other) */
static void meet(BUILD *build, int64_t *lat, uint32_t x, uint32_t y,
                 uint64_t kx, uint64_t ky) {
  if (lat[x] == LAT_NONE || lat[y] == LAT_NONE || lat[x] == lat[y]) {
    return;
  }

  if (lat[x] < lat[y]) {
    delay_put(build, lat, x, lat[y] - lat[x], kx);
  }

  else {
    delay_put(build, lat, y, lat[x] - lat[y], ky);
  }
}

void daw_plan_compensate(BUILD *build) {
  DAW_PLAN *plan = build->pl;
  int64_t *lat = malloc((plan->n_bufs ? plan->n_bufs : 1) * sizeof(int64_t));
  /* a sum of monitored tracks' alone so far (exempt: early) */
  uint8_t *early = calloc(plan->n_bufs ? plan->n_bufs : 1, 1);
  OP *ops = plan->ops;
  const size_t n_ops = plan->n_ops;

  if (!lat || !early) {
    free(lat);
    free(early);
    daw_plan_fail(build, "out of memory");

    return;
  }

  for (uint32_t i = 0; i < plan->n_bufs; i++) {
    lat[i] = LAT_NONE;
  }

  plan->ops = NULL;
  plan->n_ops = plan->cap_ops = 0;

  for (size_t i = 0; i < n_ops && !build->failed; i++) {
    OP op = ops[i];
    const uint64_t role = (uint64_t)ROLE_SRC << 56;

    switch (op.kind) {
    case OP_CLEAR:
      lat[op.dst] = LAT_NONE;
      early[op.dst] = 0;
      break;
    case OP_COPY:
      lat[op.dst] = lat[op.src];
      early[op.dst] = early[op.src];
      break;
    case OP_SPLIT:
      lat[op.dst] = lat[op.src];
      early[op.dst] = early[op.src];

      if (daw_rack_banded(op.split) && lat[op.src] != LAT_NONE) {
        /* the bands' instance runs inside the split: its latency (at
         * linear phase) every band's */
        INST *in = &plan->inst[op.inst];
        in->in_lat = lat[op.src];
        lat[op.dst] = lat[op.src] + in->latency + in->extra;
      }

      break;
    case OP_AUDIO:
      lat[op.dst] = 0;
      early[op.dst] = 0;
      break;
    case OP_TAKE: /* as late as the ahead plan made it */
      lat[op.dst] = build->from->slot_lat[op.inst];
      early[op.dst] = 0;
      break;
    case OP_DEVICE: {
      INST *in = &plan->inst[op.inst];
      for (uint32_t k = 0; k < in->n_in; k++) {
        const uint32_t aux = in->in_buf[k];
        if (aux == BUF_MAIN || aux == build->zero) {
          continue;
        }

        if (lat[op.dst] == LAT_NONE) {
          lat[op.dst] = lat[aux]; /* silent: as late as what keys it */
        }

        meet(build, lat, aux, op.dst, op.key | (uint64_t)(ROLE_AUX + k) << 56,
             op.key | (uint64_t)ROLE_DST << 56);
      }

      in->in_lat = lat[op.dst] == LAT_NONE ? 0 : lat[op.dst];
      lat[op.dst] = in->in_lat + in->latency + in->extra;
      break;
    }

    case OP_MIX: {
      const int ex = early[op.src] || exempt(build, op.key);
      const int64_t own = lat[op.src] == LAT_NONE ? 0 : lat[op.src];
      const uint64_t kind = op.key >> 60;

      if (lat[op.dst] == LAT_NONE || (early[op.dst] && !ex)) {
        /* the first in, or the first not early: the sum's latency */
        lat[op.dst] = lat[op.src];
        early[op.dst] = (uint8_t)ex;
      }

      else if (!ex && !early[op.dst] &&
               (kind == K_SEND || kind == K_CHAIN_SEND) &&
               lat[op.src] != LAT_NONE && lat[op.src] < lat[op.dst]) {
        /* a send earlier than its return's sum: a copy of it delayed,
         * not the track -- its own way on stays as early as it is (in
         * place, every track sending after a late one would be that
         * late: its fader, its group, the rest of the project) */
        const uint32_t n_bufs = plan->n_bufs;
        int64_t *l2 = realloc(lat, (size_t)(n_bufs + 1) * sizeof(int64_t));
        lat = l2 ? l2 : lat;
        uint8_t *e2 = l2 ? realloc(early, (size_t)n_bufs + 1) : NULL;

        early = e2 ? e2 : early;
        if (!e2) {
          daw_plan_fail(build, "out of memory");
          break;
        }

        plan->n_bufs = n_bufs + 1;
        lat[n_bufs] = lat[op.src];
        early[n_bufs] = 0;
        daw_plan_emit(build,
                      (OP){.kind = OP_COPY, .dst = n_bufs, .src = op.src});
        delay_put(build, lat, n_bufs, lat[op.dst] - lat[n_bufs], op.key | role);
        op.src = n_bufs;
      }

      else if (!ex && !early[op.dst]) {
        meet(build, lat, op.src, op.dst, op.key | role,
             op.key | (uint64_t)ROLE_DST << 56);
      }

      if (op.key >> 60 == K_OUT) {
        const int track_index = daw_plan_track_by_id(build->p, key_id(op.key));
        if (track_index >= 0) {
          plan->heard[track_index].lat =
              lat[op.src] == LAT_NONE ? 0 : lat[op.src];
          plan->heard[track_index].own = own;
        }
      }

      break;
    }

    case OP_STEM:
      /* its delay set once the master's is known */
      op.delay = lat[op.src] == LAT_NONE ? 0 : (uint32_t)lat[op.src];
      break;
    default:
      break;
    }

    daw_plan_emit(build, op);
  }

  /* the master's latency: every stem delayed to it */
  const int64_t total = lat[plan->master] == LAT_NONE ? 0 : lat[plan->master];
  for (size_t k = 0; k < plan->n_slots; k++) {
    const int64_t latency = lat[plan->slot_buf[k]];
    plan->slot_lat[k] = latency == LAT_NONE ? 0 : latency;
  }

  free(ops);
  free(lat);
  free(early);

  if (build->failed) {
    return;
  }

  plan->latency = total;
  for (size_t i = 0; i < plan->n_ops && !build->failed; i++) {
    OP *op = &plan->ops[i];
    if (op->kind != OP_STEM) {
      continue;
    }

    const int64_t by = total - (int64_t)op->delay;
    op->delay = 0;

    if (by > 0) {
      const uint32_t d =
          delay_make(build, op->key, by > DELAY_MAX ? DELAY_MAX : (uint32_t)by);
      op = &plan->ops[i];
      op->delay = build->failed ? 0 : 1 + d;
    }
  }
}
