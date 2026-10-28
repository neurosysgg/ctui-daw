#include "plan_internal.h"

static void pan_gains(float volume, float pan, float *gl, float *gr) {
  udsp_pan_gains(pan, UDSP_PAN_BALANCE, gl, gr);
  *gl *= volume;
  *gr *= volume;
}

/* g's gains: its fader's or its send's, times whether it's heard */
static void gain_target(const GAIN *g, float *gl, float *gr) {
  if (g->which) {
    *gl = *gr = g->level;
  } else {
    pan_gains(g->volume, g->pan, gl, gr);
  }
  if (g->follows) {
    *gl *= g->on;
    *gr *= g->on;
  }
}

/* g gliding to its gains (jump: there at once) */
void daw_plan_gain_set(GAIN *g, int jump) {
  float gl, gr;
  gain_target(g, &gl, &gr);
  if (jump) {
    udsp_smooth_init(&g->l, gl, g->l.frames);
    udsp_smooth_init(&g->r, gr, g->r.frames);
  } else {
    udsp_smooth_to(&g->l, gl);
    udsp_smooth_to(&g->r, gr);
  }
}

/* g heard or not, gliding there */
static void gain_on(GAIN *g, int on) {
  const float v = on ? 1.0f : 0.0f;
  if (g->follows && g->on != v) {
    g->on = v;
    daw_plan_gain_set(g, 0);
  }
}

GAIN *daw_plan_gain_find(const DAW_PLAN *pl, uint32_t track_id, uint32_t rack,
                         uint32_t chain, uint32_t which) {
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    if (g->track_id == track_id && g->rack == rack && g->chain == chain &&
        g->which == which) {
      return g;
    }
  }
  return NULL;
}

/* the live gain keyed as `like` (its track, its follows): 1 + its index
 * (OP.gain), made the first time from m, heard or not */
static uint32_t gain_make(BUILD *b, GAIN like, const DAW_MIXER *m, int heard) {
  DAW_PLAN *pl = b->pl;
  GAIN *g =
      daw_plan_gain_find(pl, like.track_id, like.rack, like.chain, like.which);
  if (g) {
    return 1 + (uint32_t)(g - pl->gains);
  }
  if (!daw_plan_grow(&pl->gains, &pl->cap_gains, pl->n_gains, sizeof(GAIN))) {
    daw_plan_fail(b, "out of memory");
    return 0;
  }
  const uint32_t glide = b->p->rate * GLIDE_MS / 1000;
  g = &pl->gains[pl->n_gains];
  *g = like;
  g->volume = m->volume;
  g->pan = m->pan;
  g->level = like.which ? m->send[like.which - 1] : 0.0f;
  g->on = heard ? 1.0f : 0.0f;
  udsp_smooth_init(&g->l, 0.0f, glide);
  udsp_smooth_init(&g->r, 0.0f, glide);
  daw_plan_gain_set(g, 1);
  return 1 + (uint32_t)pl->n_gains++;
}

int daw_plan_track_by_id(const DAW_PROJECT *p, uint32_t id);

/* track_id's live gains (0: the master's) -- its fader's (which 0, from
 * m's volume and pan), or its send k's (which 1 + k; pre: taken before
 * the fader, so heard or not on its own) */
uint32_t daw_plan_gain_of(BUILD *b, uint32_t track_id, uint32_t which,
                          const DAW_MIXER *m, int pre) {
  const int t = daw_plan_track_by_id(b->p, track_id);
  return gain_make(b,
                   (GAIN){.track_id = track_id,
                          .which = which,
                          .track = t,
                          .follows = t >= 0 && (!which || pre)},
                   m, t < 0 || b->pl->heard[t].on);
}

/* rack's chain k's (daw_rack_inner's) fader or send, as gain_of */
uint32_t daw_plan_chain_gain(BUILD *b, const DAW_DEVICE *rack, size_t k,
                             uint32_t which, int pre, int heard) {
  return gain_make(b,
                   (GAIN){.rack = rack->id,
                          .chain = (uint32_t)k,
                          .which = which,
                          .track = -1,
                          .follows = !which || pre},
                   &daw_rack_inner(rack, k)->mixer, heard);
}

/* --- what's heard (d9a) ----------------------------------------------------
 * Ableton's rules: a muted track never; a soloed one, what's inside it
 * and the groups it's in; a return unless soloed while others are (a
 * solo leaves the returns playing); everything while nothing's soloed.
 * Children come after their group, so one pass up and one down. */

void daw_plan_heard_work(DAW_PLAN *pl) {
  HEARD *h = pl->heard;
  int solo_any = 0;
  for (size_t i = 0; i < pl->n_heard; i++) {
    h[i].below = h[i].solo;
    solo_any |= h[i].solo;
  }
  for (size_t i = pl->n_heard; i-- > 0;) {
    if (h[i].parent >= 0) {
      h[h[i].parent].below |= h[i].below;
    }
  }
  for (size_t i = 0; i < pl->n_heard; i++) {
    const int p = h[i].parent;
    h[i].above = p >= 0 && (h[p].solo || h[p].above);
    h[i].on = !h[i].mute && ((h[i].ret && !h[i].solo) || !solo_any ||
                             h[i].below || h[i].above);
  }
}

/* a rack's chains: unmuted, soloed if any is, answering the selector; its
 * returns unmuted */
void daw_plan_chains_work(DAW_PLAN *pl, uint32_t rack, float sel) {
  int solo = 0;
  for (size_t i = 0; i < pl->n_chains; i++) {
    const CHAIN_HEARD *c = &pl->chains[i];
    solo |= c->rack == rack && !c->ret && c->solo;
  }
  for (size_t i = 0; i < pl->n_chains; i++) {
    CHAIN_HEARD *c = &pl->chains[i];
    if (c->rack == rack) {
      c->on = !c->mute && (c->ret || ((!solo || c->solo) && sel >= c->sel_lo &&
                                      sel <= c->sel_hi));
    }
  }
}

CHAIN_HEARD *daw_plan_chain_find(const DAW_PLAN *pl, uint32_t rack,
                                 uint32_t index) {
  for (size_t i = 0; i < pl->n_chains; i++) {
    if (pl->chains[i].rack == rack && pl->chains[i].index == index) {
      return &pl->chains[i];
    }
  }
  return NULL;
}

/* realtime: the heard worked out again, the gains following */
void daw_plan_tracks_heard(DAW_PLAN *pl) {
  daw_plan_heard_work(pl);
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    if (!g->rack && g->track >= 0) {
      gain_on(g, pl->heard[g->track].on);
    }
  }
}

void daw_plan_chains_heard(DAW_PLAN *pl, uint32_t rack, float sel) {
  daw_plan_chains_work(pl, rack, sel);
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    const CHAIN_HEARD *c =
        g->rack == rack ? daw_plan_chain_find(pl, rack, g->chain) : NULL;
    if (c) {
      gain_on(g, c->on);
    }
  }
}
