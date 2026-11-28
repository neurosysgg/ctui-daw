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

/* a device inside c keyed by another track: both marked live */
static void keyed(const DAW_PROJECT *p, const DAW_CHAIN *c, int owner,
                  uint8_t *ahead) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      keyed(p, daw_rack_inner(d, k), owner, ahead);
    }
    uint32_t n;
    const DAW_BUS_INFO *bi = daw_device_inputs(d->type, &n);
    for (uint32_t k = 0; k < n && k < DAW_MAX_BUSES; k++) {
      const int src = daw_plan_track_by_id(p, d->input[k].track);
      if (bi[k].type != DAW_BUS_AUX || src < 0) {
        continue;
      }
      ahead[src] = 0;
      if (owner >= 0) {
        ahead[owner] = 0;
      }
    }
  }
}

/* device id is in c (or in a rack inside it), or is a rack there */
static int chain_has(const DAW_CHAIN *c, uint32_t id) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->id == id) {
      return 1;
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      if (chain_has(daw_rack_inner(d, k), id)) {
        return 1;
      }
    }
  }
  return 0;
}

/* a MIDI Out in c (or in a rack inside it): what it sends goes out as
 * it plays, never a window early */
static int chain_sends(const DAW_CHAIN *c) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->type->sends_midi) {
      return 1;
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      if (chain_sends(daw_rack_inner(d, k))) {
        return 1;
      }
    }
  }
  return 0;
}

void daw_plan_ahead_tracks(const DAW_PROJECT *p, uint32_t keep,
                           uint8_t *ahead) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    const DAW_TRACK *t = p->tracks[i];
    /* an input (armed, monitored: an audio track with one routed, a
     * MIDI track on In), the MIDI keyboard's, a return (every track's
     * sends meet there), a MIDI Out's */
    ahead[i] = t->kind != DAW_TRACK_RETURN && !t->arm && t->id != keep &&
               !(t->kind == DAW_TRACK_AUDIO && t->input.source) &&
               !(t->kind == DAW_TRACK_MIDI && t->monitor == DAW_MONITOR_IN) &&
               !chain_sends(&t->chain);
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    keyed(p, &p->tracks[i]->chain, (int)i, ahead);
  }
  keyed(p, &p->master, -1, ahead);
  /* a learned controller's device: turned on hardware, heard at once
   * (and its controller kept from the MIDI track's instruments where
   * the live side sees it) */
  for (size_t l = 0; l < p->n_learn; l++) {
    for (size_t i = 0; i < p->n_tracks; i++) {
      if (chain_has(&p->tracks[i]->chain, p->learn[l].device)) {
        ahead[i] = 0;
      }
    }
  }
  daw_plan_ahead_settle(p, ahead);
}

void daw_plan_ahead_settle(const DAW_PROJECT *p, uint8_t *ahead) {
  /* a group with a live track inside is live, a return into it too (a
   * parent comes before its children, a group before the returns: from
   * the last up, a grandparent hears of it too) */
  for (size_t i = p->n_tracks; i-- > 0;) {
    const int parent = daw_track_up(p, (int)i);
    if (!ahead[i] && parent >= 0) {
      ahead[parent] = 0;
    }
  }
}

int daw_plan_ahead_has(const DAW_PLAN *pl, uint32_t track_id) {
  for (size_t k = 0; pl && k < pl->n_slots; k++) {
    if (pl->slot_id[k] == track_id) {
      return 1;
    }
  }
  return 0;
}

int daw_plan_slot_add(BUILD *b, int track, uint32_t buf) {
  DAW_PLAN *pl = b->pl;
  const size_t n = b->p->n_tracks;
  if (!pl->slot_of) {
    pl->slot_of = malloc(n * sizeof(*pl->slot_of));
    pl->slot_track = malloc(n * sizeof(*pl->slot_track));
    pl->slot_buf = malloc(n * sizeof(*pl->slot_buf));
    pl->slot_lat = calloc(n, sizeof(*pl->slot_lat));
    pl->slot_id = malloc(n * sizeof(*pl->slot_id));
    if (!pl->slot_of || !pl->slot_track || !pl->slot_buf || !pl->slot_lat ||
        !pl->slot_id) {
      daw_plan_fail(b, "out of memory");
      return 0;
    }
    for (size_t i = 0; i < n; i++) {
      pl->slot_of[i] = -1;
    }
  }
  /* a buffer of its own: an op later may delay buf in place (its group's
   * sum meeting it), after where the whole plan's sends read it */
  const uint32_t own = pl->n_bufs++;
  daw_plan_emit(b, (OP){.kind = OP_COPY, .dst = own, .src = buf});
  const size_t k = pl->n_slots++;
  pl->slot_track[k] = (uint32_t)track;
  pl->slot_id[k] = b->p->tracks[track]->id;
  pl->slot_buf[k] = own;
  pl->slot_of[track] = (int32_t)k;
  return 1;
}

uint32_t daw_plan_take_track(BUILD *b, int track) {
  const DAW_PROJECT *p = b->p;
  if (b->n_ret && p->tracks[track]->kind == DAW_TRACK_GROUP) {
    /* its children's sends, where its build would have made them */
    for (size_t i = (size_t)track + 1; i < p->n_tracks; i++) {
      if (p->tracks[i]->parent == track) {
        daw_plan_take_track(b, (int)i);
      }
    }
  }
  const uint32_t tb = b->pl->n_bufs++;
  const int32_t k = b->from->slot_of ? b->from->slot_of[track] : -1;
  if (k < 0) {
    daw_plan_fail(b, "a track ahead without a slot");
    return tb;
  }
  daw_plan_emit(b, (OP){.kind = OP_TAKE, .dst = tb, .inst = (uint32_t)k});
  daw_plan_track_sends(b, track, tb);
  return tb;
}

const DAW_PLAN *daw_plan_with(const DAW_PLAN *pl) { return pl->with; }

size_t daw_plan_slots(const DAW_PLAN *pl) { return pl->n_slots; }

const float *daw_plan_slot(const DAW_PLAN *pl, size_t k) {
  return pl->bufs + (size_t)pl->slot_buf[k] * DAW_MAX_BLOCK * 2;
}

void daw_plan_takes(DAW_PLAN *pl, const float *const *slots) {
  for (size_t k = 0; k < pl->n_take; k++) {
    pl->take[k] = slots ? slots[k] : NULL;
  }
}
