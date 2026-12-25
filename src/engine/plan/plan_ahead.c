#include "plan_internal.h"

/* --- playing ahead (notes/daw-threads.md "a") --------------------
 * The project in two plans: an ahead one with the tracks that can be
 * rendered ahead of time, each one's chain output (before its fader) in
 * a slot, and a live one around it, everything else, those outputs taken
 * from the slots where their chains were. The cut is a track's chain
 * output: its sends, meter, fader and mute stay in the live plan, so an
 * ahead group's children's outputs are taken too, for their sends -- in
 * the order the whole plan has them, so each return's sum is the same
 * bits. */

/* a device inside `chain` keyed by another track: both marked live */
static void keyed(const DAW_PROJECT *project, const DAW_CHAIN *chain, int owner,
                  uint8_t *ahead) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      keyed(project, daw_rack_inner(device, k), owner, ahead);
    }

    uint32_t count;
    const DAW_BUS_INFO *bus_info = daw_device_inputs(device->type, &count);

    for (uint32_t k = 0; k < count && k < DAW_MAX_BUSES; k++) {
      const int src = daw_plan_track_by_id(project, device->input[k].track);
      if (bus_info[k].type != DAW_BUS_AUX || src < 0) {
        continue;
      }

      ahead[src] = 0;
      if (owner >= 0) {
        ahead[owner] = 0;
      }
    }
  }
}

/* device id is in `chain` (or in a rack inside it), or is a rack there */
static int chain_has(const DAW_CHAIN *chain, uint32_t id) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    if (device->id == id) {
      return 1;
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      if (chain_has(daw_rack_inner(device, k), id)) {
        return 1;
      }
    }
  }

  return 0;
}

/* a MIDI Out in `chain` (or in a rack inside it): what it sends goes out as
 * it plays, never a window early */
static int chain_sends(const DAW_CHAIN *chain) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    if (device->type->sends_midi) {
      return 1;
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      if (chain_sends(daw_rack_inner(device, k))) {
        return 1;
      }
    }
  }

  return 0;
}

void daw_plan_ahead_tracks(const DAW_PROJECT *project, uint32_t keep,
                           uint8_t *ahead) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    const DAW_TRACK *track = project->tracks[i];
    /* an input (armed, monitored: an audio track with one routed, a
     * MIDI track on In), the MIDI keyboard's, a return (every track's
     * sends meet there), a MIDI Out's */
    ahead[i] =
        track->kind != DAW_TRACK_RETURN && !track->arm && track->id != keep &&
        !(track->kind == DAW_TRACK_AUDIO && track->input.source) &&
        !(track->kind == DAW_TRACK_MIDI && track->monitor == DAW_MONITOR_IN) &&
        !chain_sends(&track->chain);
  }

  for (size_t i = 0; i < project->n_tracks; i++) {
    keyed(project, &project->tracks[i]->chain, (int)i, ahead);
  }

  keyed(project, &project->master, -1, ahead);
  /* a learned controller's device: turned on hardware, heard at once
   * (and its controller kept from the MIDI track's instruments where
   * the live side sees it) */
  for (size_t count = 0; count < project->n_learn; count++) {
    for (size_t i = 0; i < project->n_tracks; i++) {
      if (chain_has(&project->tracks[i]->chain, project->learn[count].device)) {
        ahead[i] = 0;
      }
    }
  }

  daw_plan_ahead_settle(project, ahead);
}

void daw_plan_ahead_settle(const DAW_PROJECT *project, uint8_t *ahead) {
  /* a group with a live track inside is live, a return into it too (a
   * parent comes before its children, a group before the returns: from
   * the last up, a grandparent hears of it too) */
  for (size_t i = project->n_tracks; i-- > 0;) {
    const int parent = daw_track_up(project, (int)i);
    if (!ahead[i] && parent >= 0) {
      ahead[parent] = 0;
    }
  }
}

int daw_plan_ahead_has(const DAW_PLAN *plan, uint32_t track_id) {
  for (size_t k = 0; plan && k < plan->n_slots; k++) {
    if (plan->slot_id[k] == track_id) {
      return 1;
    }
  }

  return 0;
}

int daw_plan_slot_add(BUILD *build, int track, uint32_t buf) {
  DAW_PLAN *plan = build->pl;
  const size_t n_tracks = build->p->n_tracks;

  if (!plan->slot_of) {
    plan->slot_of = malloc(n_tracks * sizeof(*plan->slot_of));
    plan->slot_track = malloc(n_tracks * sizeof(*plan->slot_track));
    plan->slot_buf = malloc(n_tracks * sizeof(*plan->slot_buf));
    plan->slot_lat = calloc(n_tracks, sizeof(*plan->slot_lat));
    plan->slot_id = malloc(n_tracks * sizeof(*plan->slot_id));

    if (!plan->slot_of || !plan->slot_track || !plan->slot_buf ||
        !plan->slot_lat || !plan->slot_id) {
      daw_plan_fail(build, "out of memory");
      return 0;
    }

    for (size_t i = 0; i < n_tracks; i++) {
      plan->slot_of[i] = -1;
    }
  }

  /* a buffer of its own: an op later may delay buf in place (its group's
   * sum meeting it), after where the whole plan's sends read it */
  const uint32_t own = plan->n_bufs++;
  daw_plan_emit(build, (OP){.kind = OP_COPY, .dst = own, .src = buf});
  const size_t n_slots = plan->n_slots++;

  plan->slot_track[n_slots] = (uint32_t)track;
  plan->slot_id[n_slots] = build->p->tracks[track]->id;
  plan->slot_buf[n_slots] = own;
  plan->slot_of[track] = (int32_t)n_slots;

  return 1;
}

uint32_t daw_plan_take_track(BUILD *build, int track) {
  const DAW_PROJECT *project = build->p;
  if (build->n_ret && project->tracks[track]->kind == DAW_TRACK_GROUP) {
    /* its children's sends, where its build would have made them */
    for (size_t i = (size_t)track + 1; i < project->n_tracks; i++) {
      if (project->tracks[i]->parent == track) {
        daw_plan_take_track(build, (int)i);
      }
    }
  }

  const uint32_t n_bufs = build->pl->n_bufs++;
  const int32_t slot_of =
      build->from->slot_of ? build->from->slot_of[track] : -1;

  if (slot_of < 0) {
    daw_plan_fail(build, "a track ahead without a slot");
    return n_bufs;
  }

  daw_plan_emit(
      build, (OP){.kind = OP_TAKE, .dst = n_bufs, .inst = (uint32_t)slot_of});
  daw_plan_track_sends(build, track, n_bufs);
  return n_bufs;
}

const DAW_PLAN *daw_plan_with(const DAW_PLAN *plan) { return plan->with; }

size_t daw_plan_slots(const DAW_PLAN *plan) { return plan->n_slots; }

const float *daw_plan_slot(const DAW_PLAN *plan, size_t idx) {
  return plan->bufs + (size_t)plan->slot_buf[idx] * DAW_MAX_BLOCK * 2;
}

void daw_plan_takes(DAW_PLAN *plan, const float *const *slots) {
  for (size_t k = 0; k < plan->n_take; k++) {
    plan->take[k] = slots ? slots[k] : NULL;
  }
}
