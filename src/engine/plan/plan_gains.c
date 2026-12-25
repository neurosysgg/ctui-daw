#include "plan_internal.h"

static void pan_gains(float volume, float pan, float *gain_l, float *gain_r) {
  udsp_pan_gains(pan, UDSP_PAN_BALANCE, gain_l, gain_r);
  *gain_l *= volume;
  *gain_r *= volume;
}

/* `gain`'s gains: its fader's or its send's, times whether it's heard */
static void gain_target(const GAIN *gain, float *gain_l, float *gain_r) {
  if (gain->which) {
    *gain_l = *gain_r = gain->level;
  }

  else {
    pan_gains(gain->volume, gain->pan, gain_l, gain_r);
  }

  if (gain->follows) {
    *gain_l *= gain->on;
    *gain_r *= gain->on;
  }
}

/* `gain` gliding to its gains (jump: there at once) */
void daw_plan_gain_set(GAIN *gain, int jump) {
  float gain_l;
  float gain_r;
  gain_target(gain, &gain_l, &gain_r);

  if (jump) {
    udsp_smooth_init(&gain->l, gain_l, gain->l.frames);
    udsp_smooth_init(&gain->r, gain_r, gain->r.frames);
  }

  else {
    udsp_smooth_to(&gain->l, gain_l);
    udsp_smooth_to(&gain->r, gain_r);
  }
}

/* `gain` heard or not, gliding there */
static void gain_on(GAIN *gain, int on) {
  const float value = on ? 1.0f : 0.0f;
  if (gain->follows && gain->on != value) {
    gain->on = value;
    daw_plan_gain_set(gain, 0);
  }
}

GAIN *daw_plan_gain_find(const DAW_PLAN *plan, uint32_t track_id, uint32_t rack,
                         uint32_t chain, uint32_t which) {
  for (size_t i = 0; i < plan->n_gains; i++) {
    GAIN *gain = &plan->gains[i];
    if (gain->track_id == track_id && gain->rack == rack &&
        gain->chain == chain && gain->which == which) {
      return gain;
    }
  }

  return NULL;
}

/* the live gain keyed as `like` (its track, its follows): 1 + its index
 * (OP.gain), made the first time from `mixer`, heard or not */
static uint32_t gain_make(BUILD *build, GAIN like, const DAW_MIXER *mixer,
                          int heard) {
  DAW_PLAN *plan = build->pl;
  GAIN *gain = daw_plan_gain_find(plan, like.track_id, like.rack, like.chain,
                                  like.which);

  if (gain) {
    return 1 + (uint32_t)(gain - plan->gains);
  }

  if (!daw_plan_grow(&plan->gains, &plan->cap_gains, plan->n_gains,
                     sizeof(GAIN))) {
    daw_plan_fail(build, "out of memory");
    return 0;
  }

  const uint32_t glide = build->p->rate * GLIDE_MS / 1000;
  gain = &plan->gains[plan->n_gains];
  *gain = like;
  gain->volume = mixer->volume;
  gain->pan = mixer->pan;
  gain->level = like.which ? mixer->send[like.which - 1] : 0.0f;
  gain->on = heard ? 1.0f : 0.0f;
  udsp_smooth_init(&gain->l, 0.0f, glide);
  udsp_smooth_init(&gain->r, 0.0f, glide);
  daw_plan_gain_set(gain, 1);

  return 1 + (uint32_t)plan->n_gains++;
}

int daw_plan_track_by_id(const DAW_PROJECT *project, uint32_t id);

/* track_id's live gains (0: the master's) -- its fader's (which 0, from
 * `mixer`'s volume and pan), or its send k's (which 1 + k; pre: taken before
 * the fader, so heard or not on its own) */
uint32_t daw_plan_gain_of(BUILD *build, uint32_t track_id, uint32_t which,
                          const DAW_MIXER *mixer, int pre) {
  const int track_index = daw_plan_track_by_id(build->p, track_id);
  return gain_make(build,
                   (GAIN){.track_id = track_id,
                          .which = which,
                          .track = track_index,
                          .follows = track_index >= 0 && (!which || pre)},
                   mixer, track_index < 0 || build->pl->heard[track_index].on);
}

/* rack's chain `idx`'s (daw_rack_inner's) fader or send, as gain_of */
uint32_t daw_plan_chain_gain(BUILD *build, const DAW_DEVICE *rack, size_t idx,
                             uint32_t which, int pre, int heard) {
  return gain_make(build,
                   (GAIN){.rack = rack->id,
                          .chain = (uint32_t)idx,
                          .which = which,
                          .track = -1,
                          .follows = !which || pre},
                   &daw_rack_inner(rack, idx)->mixer, heard);
}

/* --- what's heard (d9a) ----------------------------------------------------
 * Ableton's rules: a muted track never; a soloed one, what's inside it
 * and the groups it's in; a return unless soloed while others are (a
 * solo leaves the returns playing); everything while nothing's soloed.
 * Children come after their group, so one pass up and one down. */

void daw_plan_heard_work(DAW_PLAN *plan) {
  HEARD *h = plan->heard;
  int solo_any = 0;

  for (size_t i = 0; i < plan->n_heard; i++) {
    h[i].below = h[i].solo;
    solo_any |= h[i].solo;
  }

  for (size_t i = plan->n_heard; i-- > 0;) {
    if (h[i].parent >= 0) {
      h[h[i].parent].below |= h[i].below;
    }
  }

  for (size_t i = 0; i < plan->n_heard; i++) {
    const int parent = h[i].parent;
    h[i].above = parent >= 0 && (h[parent].solo || h[parent].above);
    h[i].on = !h[i].mute && ((h[i].ret && !h[i].solo) || !solo_any ||
                             h[i].below || h[i].above);
  }
}

/* a rack's chains: unmuted, soloed if any is, answering the selector; its
 * returns unmuted */
void daw_plan_chains_work(DAW_PLAN *plan, uint32_t rack, float sel) {
  int solo = 0;
  for (size_t i = 0; i < plan->n_chains; i++) {
    const CHAIN_HEARD *chain_heard = &plan->chains[i];
    solo |= chain_heard->rack == rack && !chain_heard->ret && chain_heard->solo;
  }

  for (size_t i = 0; i < plan->n_chains; i++) {
    CHAIN_HEARD *chain_heard = &plan->chains[i];
    if (chain_heard->rack == rack) {
      chain_heard->on = !chain_heard->mute &&
                        (chain_heard->ret || ((!solo || chain_heard->solo) &&
                                              sel >= chain_heard->sel_lo &&
                                              sel <= chain_heard->sel_hi));
    }
  }
}

CHAIN_HEARD *daw_plan_chain_find(const DAW_PLAN *plan, uint32_t rack,
                                 uint32_t index) {
  for (size_t i = 0; i < plan->n_chains; i++) {
    if (plan->chains[i].rack == rack && plan->chains[i].index == index) {
      return &plan->chains[i];
    }
  }

  return NULL;
}

/* realtime: the heard worked out again, the gains following */
void daw_plan_tracks_heard(DAW_PLAN *plan) {
  daw_plan_heard_work(plan);
  for (size_t i = 0; i < plan->n_gains; i++) {
    GAIN *gain = &plan->gains[i];
    if (!gain->rack && gain->track >= 0) {
      gain_on(gain, plan->heard[gain->track].on);
    }
  }
}

void daw_plan_chains_heard(DAW_PLAN *plan, uint32_t rack, float sel) {
  daw_plan_chains_work(plan, rack, sel);
  for (size_t i = 0; i < plan->n_gains; i++) {
    GAIN *gain = &plan->gains[i];
    const CHAIN_HEARD *chain_heard =
        gain->rack == rack ? daw_plan_chain_find(plan, rack, gain->chain)
                           : NULL;

    if (chain_heard) {
      gain_on(gain, chain_heard->on);
    }
  }
}
