/* An FL project's tracks: its channels and its mixer (fl2; the user's
 * calls, ctui-wm's notes/flp.md "fl2"). FL routes any insert into any
 * others; ours is a tree of groups and up to DAW_SENDS returns:
 *
 * - an insert a channel or another insert routes into is a group track
 *   holding them, its effects (its slots) its chain, its fader and pan
 *   its mixer's; the master's effects the project's master chain;
 * - one only ever routed to beside somewhere else (a reverb or delay
 *   bus) is a return, fed by sends at the routes' levels;
 * - an insert's first other target is where its group sits (a bus
 *   before the master, whose route FL leaves on by default); a further
 *   one is reported;
 * - one fed by a single channel and nothing else is flattened: its
 *   effects after the channel's instrument on the channel's track, its
 *   fader folded into the track's;
 * - a slot's mix below 100 % is a rack: the plugin in one chain at the
 *   wet level, an empty one at the dry; a slot off is bypassed -- one
 *   whose on switch or mix is automated a rack too, its levels each a
 *   Utility's gain (the plugin's after it in the wet chain, the dry
 *   chain's alone) for the lanes to move;
 * - a route at level 0 (FL's sidechain-only) keys the target's first
 *   effect.
 *
 * FL's fader curve isn't in the file: 12800 is 0 dB and 16000 the top
 * (+5.6 dB); a power curve through both stands for it (reported). */

#include "flp_internal.h"

#include "engine/device.h"
#include "engine/effects/utility.h"
#include "engine/effects/vocoder.h"
#include "fx/eq.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* (16000 / 12800) ^ K = +5.6 dB */
#define FADER_TOP_DB 5.6

double daw_flp_fader(int32_t v) {
  if (v == FLP_UNSET) {
    return 1;
  }
  if (v <= 0) {
    return 0;
  }
  const double k = FADER_TOP_DB / 20 / log10(16000.0 / 12800.0);
  return pow(v / 12800.0, k);
}

/* a channel's volume knob (12800 = 100 %, FL's default 78 %): a square
 * law, provisional too */
double daw_flp_channel_gain(int32_t v) {
  if (v == FLP_UNSET) {
    return 1;
  }
  const double x = v <= 0 ? 0 : v / 12800.0;
  return x * x;
}

static float pan_of(int32_t v, int32_t centre, int32_t range) {
  if (v == FLP_UNSET) {
    return 0;
  }
  const double x = (double)(v - centre) / range;
  return (float)(x < -1 ? -1 : x > 1 ? 1 : x);
}

typedef struct {
  int fed;           /* sounds: a channel feeds it, or an insert that's fed */
  int n_ch;          /* channels feeding it (that have tracks) */
  int only_ch;       /* the one when n_ch is 1 (its index in doc->ch) */
  int ret;           /* a return: its order (-1 not one) */
  int parent;        /* the insert its track sits in (0 the master) */
  int n_kids;        /* inserts sitting in it */
  int sent;          /* a send or a sidechain comes into it */
  int flat;          /* its effects on its one channel's track */
  DAW_TRACK *track;  /* its group, return, or flattened channel's */
  DAW_DEVICE *first; /* its first effect (a sidechain's target) */
  size_t fx_at;      /* where its effects start in its track's chain */
} NODE;

typedef struct {
  FLP_BUILD *b;
  FLP_DOC *d;
  int n; /* inserts stored */
  NODE *node;
  int *ch_ins; /* each channel's insert (0 the master; -1 no track) */
} MIX;

/* --- the channels ----------------------------------------------------------
 */

/* a channel's name: its own, else its plugin's or sample's */
static void channel_name(const FLP_CHANNEL *c, char *out, size_t cap) {
  if (c->name && c->name[0]) {
    snprintf(out, cap, "%s", c->name);
  } else if (c->sample && c->sample[0]) {
    snprintf(out, cap, "%s", daw_flp_base(c->sample));
  } else if (c->plugin && c->plugin[0]) {
    snprintf(out, cap, "%s", c->plugin);
  } else {
    snprintf(out, cap, "Channel %d", c->num + 1);
  }
}

/* whether an audio clip channel has a clip on the playlist, a muted one
 * too (FL keeps every one it ever made in the rack, hidden) */
static int placed(const FLP_DOC *d, const FLP_CHANNEL *c) {
  for (size_t i = 0; i < d->n_items; i++) {
    if (d->items[i].item == c->num) {
      return 1;
    }
  }
  return 0;
}

/* whether a pattern on the playlist has notes for channel c (an audio
 * clip channel's play its sample, as a sampler's) */
static int noted(const FLP_DOC *d, const FLP_CHANNEL *c) {
  for (size_t i = 0; i < d->n_items; i++) {
    if (d->items[i].item < FLP_PATTERN_BASE) {
      continue;
    }
    const int num = (int)(d->items[i].item - FLP_PATTERN_BASE);
    for (size_t p = 0; p < d->n_pat; p++) {
      if (d->pat[p].num != num) {
        continue;
      }
      for (size_t n = 0; n < d->pat[p].n_notes; n++) {
        if (d->pat[p].notes[n].chan == c->num) {
          return 1;
        }
      }
    }
  }
  return 0;
}

/* whether channel c gets a track (no layer, automation clip, or audio
 * clip channel neither placed nor played by notes) */
static int wanted(const FLP_DOC *d, const FLP_CHANNEL *c) {
  return c->type != FLP_AUTOMATION && c->type != FLP_LAYER &&
         !(c->type == FLP_AUDIO && !placed(d, c) && !noted(d, c));
}

/* whether channel c plays: an unmuted playlist item of its own (an audio
 * clip's) or of a pattern with notes for it */
static int sounds(const FLP_DOC *d, const FLP_CHANNEL *c) {
  for (size_t i = 0; i < d->n_items; i++) {
    const FLP_ITEM *it = &d->items[i];
    if (it->flags & FLP_ITEM_MUTED) {
      continue;
    }
    if (it->item < FLP_PATTERN_BASE) {
      if (it->item == c->num) {
        return 1;
      }
      continue;
    }
    const int num = (int)(it->item - FLP_PATTERN_BASE);
    for (size_t p = 0; p < d->n_pat; p++) {
      for (size_t n = 0; d->pat[p].num == num && n < d->pat[p].n_notes; n++) {
        if (d->pat[p].notes[n].chan == c->num) {
          return 1;
        }
      }
    }
  }
  return 0;
}

/* the tracks channel c makes: an audio clip channel both placed and
 * played by notes makes two (its clips', its notes') */
static int tracks_of(const FLP_DOC *d, const FLP_CHANNEL *c) {
  return 1 + (c->type == FLP_AUDIO && placed(d, c) && noted(d, c));
}

/* channel i's track inside group parent (-1 the master), its instrument */
static DAW_TRACK *channel_track(FLP_BUILD *b, size_t i, int parent) {
  FLP_DOC *d = b->doc;
  const FLP_CHANNEL *c = &d->ch[i];
  char name[256];
  channel_name(c, name, sizeof name);
  const int clips = c->type == FLP_AUDIO && placed(d, c),
            notes = c->type == FLP_AUDIO && noted(d, c);
  DAW_TRACK *t = daw_track_add(
      b->p, name, clips ? DAW_TRACK_AUDIO : DAW_TRACK_MIDI, parent);
  if (!t) {
    daw_flp_failed(b);
    return NULL;
  }
  b->track[i] = t;
  t->color = c->color != d->ch_color ? c->color : 0; /* FL's default: none */
  t->chain.mixer.mute = !c->enabled;
  t->chain.mixer.volume = (float)daw_flp_channel_gain(c->volume);
  t->chain.mixer.pan = pan_of(c->pan, 6400, 6400);
  char prefix[16];
  snprintf(prefix, sizeof prefix, "%03d", c->num + 1);
  if (notes) {
    /* its notes: its sample on our sampler, beside its clips' track */
    DAW_TRACK *nt = t;
    if (clips) {
      char nn[300];
      snprintf(nn, sizeof nn, "%.250s (notes)", name);
      nt = daw_track_add(b->p, nn, DAW_TRACK_MIDI, parent);
      if (!nt) {
        daw_flp_failed(b);
        return NULL;
      }
      nt->chain.mixer = t->chain.mixer;
      nt->color = t->color;
    }
    b->noted[i] = nt;
    daw_flp_sampler(b, nt, c);
    daw_flp_report(d, "an audio clip channel played by notes: its sample on "
                      "our sampler");
  }
  if (c->type == FLP_SAMPLER) {
    daw_flp_sampler(b, t, c);
  } else if (c->type == FLP_PLUGIN) {
    daw_flp_plugin(b, &t->chain, c->plugin, c->state, c->state_len, name,
                   prefix, 1);
    if (t->chain.n_devices) {
      b->inst[i] = t->chain.devices[t->chain.n_devices - 1];
    }
  } else if (c->type != FLP_AUDIO) {
    daw_flp_report(d,
                   "%s: a channel of a kind unknown here (%d): no "
                   "instrument",
                   name, c->type);
  }
  return t;
}

/* --- the graph --------------------------------------------------------------
 */

/* the route from insert i to t sounds (a level above 0) */
static int audible(const MIX *m, int i, int t) {
  const FLP_INSERT *in = &m->d->ins[i];
  return t != i && t < m->n && in->route[t] && in->level[t] != 0;
}

static void graph(MIX *m) {
  FLP_DOC *d = m->d;
  for (int i = 0; i < m->n; i++) {
    m->node[i] = (NODE){.ret = -1, .only_ch = -1};
  }
  /* the channels' inserts */
  for (size_t i = 0; i < d->n_ch; i++) {
    const FLP_CHANNEL *c = &d->ch[i];
    if (!wanted(d, c)) {
      m->ch_ins[i] = -1;
      continue;
    }
    int ins = c->insert < 0 ? 0 : c->insert;
    if (ins >= m->n || !d->ins[ins].stored) {
      daw_flp_report(d,
                     "%s: routed to insert %d, not in the file: to the "
                     "master",
                     c->name ? c->name : "a channel", ins);
      ins = 0;
    }
    m->ch_ins[i] = ins;
    NODE *nd = &m->node[ins];
    nd->only_ch = nd->n_ch ? -1 : (int)i;
    nd->n_ch += tracks_of(d, c); /* two tracks: never flattened */
    nd->only_ch = nd->n_ch == 1 ? nd->only_ch : -1;
    nd->fed = 1;
  }
  /* what sounds: fed by a channel or a fed insert (FL has no cycles; n
   * passes reach the end of any chain) */
  m->node[0].fed = 1;
  for (int pass = 0; pass < m->n; pass++) {
    int more = 0;
    for (int i = 1; i < m->n; i++) {
      for (int t = 0; m->node[i].fed && t < m->n; t++) {
        if (audible(m, i, t) && !m->node[t].fed) {
          m->node[t].fed = more = 1;
        }
      }
    }
    if (!more) {
      break;
    }
  }
  /* returns: never a fed insert's only target, no channel of their own */
  int n_ret = 0;
  for (int r = 1; r < m->n; r++) {
    if (!m->node[r].fed || m->node[r].n_ch) {
      continue;
    }
    int into = 0, only = 0;
    for (int i = 1; i < m->n; i++) {
      if (!m->node[i].fed || !audible(m, i, r)) {
        continue;
      }
      into++;
      int targets = 0;
      for (int t = 0; t < m->n; t++) {
        targets += audible(m, i, t);
      }
      only |= targets == 1;
    }
    if (!into || only) {
      continue;
    }
    if (n_ret == DAW_SENDS) {
      daw_flp_report(d, "more than %d send buses: the rest groups", DAW_SENDS);
      continue;
    }
    m->node[r].ret = n_ret++;
  }
  /* each other fed insert's place: its first target that isn't a return */
  for (int i = 1; i < m->n; i++) {
    NODE *nd = &m->node[i];
    if (!nd->fed || nd->ret >= 0) {
      continue;
    }
    /* the master's route is FL's default, often left on beside the bus
     * routed to on purpose: a bus first */
    int parent = -1, more = 0;
    for (int t = 1; t <= m->n; t++) {
      const int to = t % m->n;
      if (!audible(m, i, to) || m->node[to].ret >= 0) {
        continue;
      }
      if (parent < 0) {
        parent = to;
      } else {
        more++;
      }
    }
    const char *name = d->ins[i].name ? d->ins[i].name : "an insert";
    if (more) {
      daw_flp_report(d, "%s: also routed to %s: a Receive there", name,
                     audible(m, i, 0) && parent > 0 ? "the master"
                                                    : "another insert");
    }
    if (parent < 0) {
      parent = 0;
      int sends = 0;
      for (int t = 0; t < m->n; t++) {
        sends += audible(m, i, t);
      }
      daw_flp_report(d, "%s: %s: to the master", name,
                     sends ? "routed only to send buses"
                           : "routed nowhere (silent in FL)");
    }
    nd->parent = parent;
  }
  /* a chain that loops back (FL allows none): to the master */
  for (int i = 1; i < m->n; i++) {
    int at = i, steps = 0;
    while (at != 0 && steps++ <= m->n) {
      at = m->node[at].ret >= 0 ? 0 : m->node[at].parent;
    }
    if (at != 0) {
      m->node[i].parent = 0;
    }
  }
  for (int i = 1; i < m->n; i++) {
    NODE *nd = &m->node[i];
    if (nd->fed && nd->ret < 0) {
      m->node[nd->parent].n_kids++;
    }
    for (int t = 1; nd->fed && t < m->n; t++) {
      if (d->ins[i].route[t] && t != i && t < m->n &&
          (m->node[t].ret >= 0 || d->ins[i].level[t] == 0)) {
        m->node[t].sent = 1;
      }
    }
  }
  for (int i = 1; i < m->n; i++) {
    NODE *nd = &m->node[i];
    nd->flat = nd->fed && nd->ret < 0 && nd->n_ch == 1 && !nd->n_kids;
  }
}

/* --- the kick (the Duck's key, session 91) ----------------------------------
 */

static int kickish(const char *name) {
  for (const char *c = name; c && *c; c++) {
    if (!strncasecmp(c, "kick", 4)) {
      return 1;
    }
  }
  return 0;
}

/* whether insert j is i or routed (through its parents) into i */
static int inside(const MIX *m, int j, int i) {
  for (int steps = 0; j > 0 && steps <= m->n; steps++) {
    if (j == i) {
      return 1;
    }
    j = m->node[j].ret >= 0 ? 0 : m->node[j].parent;
  }
  return j == i;
}

/* the kick the LFOTools' Ducks key from: the outermost insert named
 * "kick" that a playing channel feeds (the most of them breaking a tie),
 * else a playing channel named so; none: the LFOTools stay racks */
static void kick(MIX *m) {
  FLP_BUILD *b = m->b;
  const FLP_DOC *d = m->d;
  int best = -1;
  size_t best_n = 0;
  for (int i = 1; i < m->n; i++) {
    if (!m->node[i].fed || m->node[i].ret >= 0 || !kickish(d->ins[i].name)) {
      continue;
    }
    int outer = 1;
    for (int k = 1; k < m->n && outer; k++) {
      outer = !(k != i && m->node[k].fed && m->node[k].ret < 0 &&
                kickish(d->ins[k].name) && inside(m, i, k));
    }
    size_t n = 0;
    for (size_t c = 0; c < d->n_ch; c++) {
      n += m->ch_ins[c] >= 0 && inside(m, m->ch_ins[c], i) &&
           sounds(d, &d->ch[c]);
    }
    if (outer && n > best_n) {
      best = i;
      best_n = n;
    }
  }
  b->kick_ins = best;
  for (size_t c = 0; best < 0 && c < d->n_ch; c++) {
    if (m->ch_ins[c] >= 0 && kickish(d->ch[c].name) && sounds(d, &d->ch[c])) {
      b->kick_ch = (int)c;
      break;
    }
  }
  b->in_kick = calloc(m->n ? (size_t)m->n : 1, 1);
  if (!b->in_kick) {
    daw_flp_failed(b);
    return;
  }
  /* a Duck there would key itself: the kick insert and what routes into
   * it, or the kick channel's own track (an insert flattened onto it) */
  for (int i = 1; i < m->n; i++) {
    b->in_kick[i] = best > 0 ? inside(m, i, best)
                             : b->kick_ch >= 0 && m->node[i].flat &&
                                   m->node[i].only_ch == b->kick_ch;
  }
}

/* the Ducks keyed by the kick's track, after its fader */
static void duck_keys(MIX *m) {
  FLP_BUILD *b = m->b;
  const DAW_TRACK *k = b->kick_ins > 0   ? m->node[b->kick_ins].track
                       : b->kick_ch >= 0 ? b->track[b->kick_ch]
                                         : NULL;
  for (size_t i = 0; i < b->n_ducks; i++) {
    b->ducks[i]->input[1] = (DAW_ROUTE){k ? k->id : 0, DAW_TAP_POST_MIXER};
  }
  if (b->n_ducks && k) {
    daw_flp_report(m->d, "LFOTool: its ducks keyed by %s's audio", k->name);
  }
}

/* --- an insert's effects and levels ------------------------------------------
 */

/* a gain as a Utility's: its floor silence */
static double utility_db(double g) {
  return g > 0 ? fmin(fmax(20 * log10(g), DAW_UTILITY_FLOOR_DB), 35)
               : DAW_UTILITY_FLOOR_DB;
}

/* an automated slot's levels: a Utility at the end of its wet chain, one
 * in its dry chain, at what the slot's mix and on switch make them */
static int slot_levels(MIX *m, int i, int k, DAW_CHAIN *wet, DAW_CHAIN *dry,
                       double mix, int on) {
  DAW_DEVICE *uw = daw_chain_add(wet, "daw.utility");
  DAW_DEVICE *ud = uw ? daw_chain_add(dry, "daw.utility") : NULL;
  if (!ud) {
    daw_flp_failed(m->b);
    return 0;
  }
  mix = fmin(fmax(mix, 0), 1);
  daw_device_set(uw, "gain", (float)utility_db(on ? mix : 0));
  daw_device_set(ud, "gain", (float)utility_db(on ? 1 - mix : 1));
  m->b->placed[i].wet[k] = uw;
  m->b->placed[i].dry[k] = ud;
  return 1;
}

/* the insert's own EQ (FL's mixer EQ: a low shelf, a peak, a high shelf,
 * after the slots) as an EQ Eight's first three bands, when a level isn't
 * 0. Its frequencies DawVert's law (90 Hz, 1.9 and 9 kHz the defaults);
 * the widths read as Parametric EQ 2's and the shelves' curves guessed */
static void mixer_eq(MIX *m, int i, DAW_CHAIN *ch) {
  const FLP_INSERT *in = &m->d->ins[i];
  if (!in->eq_level[0] && !in->eq_level[1] && !in->eq_level[2]) {
    return;
  }
  DAW_DEVICE *eq = daw_chain_add(ch, "daw.eq8");
  if (!eq) {
    daw_flp_failed(m->b);
    return;
  }
  static const int shape[3] = {UDSP_EQ_LOW_SHELF, UDSP_EQ_BELL,
                               UDSP_EQ_HIGH_SHELF};
  for (int k = 0; k < 8; k++) {
    char name[32];
    snprintf(name, sizeof name, "band%d on", k + 1);
    daw_device_set(eq, name, k < 3 && in->eq_level[k] != 0);
    if (k >= 3) {
      continue;
    }
    const double v = fmin(fmax(in->eq_freq[k] / 65536.0, 0), 1),
                 w = fmin(fmax(in->eq_width[k] / 65536.0, 0), 1);
    const double q = k == 1 ? 1 / ((w + 0.01) * 3) : fmax((1 - w) * 1.2, 0.1);
    snprintf(name, sizeof name, "band%d shape", k + 1);
    daw_device_set(eq, name, (float)shape[k]);
    snprintf(name, sizeof name, "band%d freq", k + 1);
    daw_device_set(eq, name, (float)(10 * pow(1600, sqrt(v))));
    snprintf(name, sizeof name, "band%d gain", k + 1);
    daw_device_set(eq, name,
                   (float)fmin(fmax(in->eq_level[k] / 100.0, -18), 18));
    snprintf(name, sizeof name, "band%d q", k + 1);
    daw_device_set(eq, name, (float)q);
  }
  daw_flp_report(m->d, "the inserts' own EQ: Parametric EQ (its widths and "
                       "curves guessed)");
}

static void effects(MIX *m, int i, DAW_CHAIN *ch) {
  FLP_BUILD *b = m->b;
  m->node[i].fx_at = ch->n_devices;
  b->cur_ins = i;
  const FLP_INSERT *in = &m->d->ins[i];
  const int fx_on = (in->flags & FLP_INSERT_FX_ON) != 0;
  for (int k = 0; k < FLP_SLOTS; k++) {
    const FLP_SLOT *s = &in->slot[k];
    if (!s->used) {
      continue;
    }
    char prefix[32];
    snprintf(prefix, sizeof prefix, "mixer %03d-%d", i, k + 1);
    const char *display = s->name ? s->name : s->plugin ? s->plugin : "?";
    DAW_CHAIN *into = ch, *dry_chain = NULL;
    DAW_DEVICE *rack = NULL;
    const double mix = s->mix == FLP_UNSET ? 1 : s->mix / 12800.0;
    /* its on switch or mix automated -- but FL bypasses a slot switched
     * off: its mix moving moves nothing then, unless its switch moves too
     * (who are u idea 2's buildup: an EQ off, its mix ramped, the bass
     * cut by it here, not in FL) */
    const int bits = i > 0 && b->placed ? daw_flp_slot_automated(b, i, k) : 0;
    const int moved = (bits & 1) || (bits && s->on != 0);
    if (moved) {
      rack = daw_chain_add(ch, DAW_EFFECT_RACK);
      into = rack ? daw_rack_add_chain(rack, "Wet") : NULL;
      dry_chain = into ? daw_rack_add_chain(rack, "Dry") : NULL;
      if (!dry_chain) {
        daw_flp_failed(b);
        return;
      }
    } else if (mix < 1) {
      rack = daw_chain_add(ch, DAW_EFFECT_RACK);
      DAW_CHAIN *wet = rack ? daw_rack_add_chain(rack, "Wet") : NULL;
      DAW_CHAIN *dry = wet ? daw_rack_add_chain(rack, "Dry") : NULL;
      if (!dry) {
        daw_flp_failed(b);
        return;
      }
      wet->mixer.volume = (float)(mix < 0 ? 0 : mix);
      dry->mixer.volume = (float)(mix < 0 ? 1 : 1 - mix);
      into = wet;
    }
    const size_t before = into->n_devices;
    daw_flp_plugin(b, into, s->plugin, s->state, s->state_len, display, prefix,
                   0);
    const size_t added = into->n_devices - before;
    /* the levels even with nothing made: an empty wet chain at unity
     * beside the dry would double the signal */
    if (moved && !slot_levels(m, i, k, into, dry_chain, mix, s->on != 0)) {
      return;
    }
    if (!added) {
      continue;
    }
    DAW_DEVICE *dev = into->devices[before + added - 1];
    DAW_DEVICE *top = rack ? rack : dev;
    if (b->placed) {
      b->placed[i].slot[k] = dev;
    }
    /* a device made off already (a Kilohearts module's own switch) stays
     * so */
    top->bypass =
        (top == dev && dev->bypass) || !fx_on || (s->on == 0 && !moved);
    if (!m->node[i].first) {
      m->node[i].first = dev;
    }
  }
  mixer_eq(m, i, ch);
  b->cur_ins = -1;
}

/* the report's lines for what an insert has that doesn't come across */
static void insert_leftovers(MIX *m, int i) {
  const FLP_INSERT *in = &m->d->ins[i];
  const char *name = in->name ? in->name : i ? "an insert" : "the master";
  if (in->separation != FLP_UNSET && in->separation != 0) {
    daw_flp_report(m->d, "%s: its stereo separation: left out", name);
  }
  if (in->flags & (FLP_INSERT_POLARITY | FLP_INSERT_SWAP)) {
    daw_flp_report(m->d, "%s: its polarity / L-R swap: left out", name);
  }
}

/* insert i's fader, its route into its parent folded in */
static double insert_gain(const MIX *m, int i) {
  const FLP_INSERT *in = &m->d->ins[i];
  double g = daw_flp_fader(in->volume);
  if (i > 0 && m->node[i].ret < 0) {
    g *= daw_flp_fader(in->level[m->node[i].parent]);
  }
  return g;
}

/* --- the tree
 * ------------------------------------------------------------------ */

static void place_insert(MIX *m, int i, int parent);

/* insert i's contents inside group track index gi (-1 the master) */
static void contents(MIX *m, int i, int gi) {
  FLP_DOC *d = m->d;
  for (size_t c = 0; c < d->n_ch && !d->failed; c++) {
    if (m->ch_ins[c] == i) {
      channel_track(m->b, c, gi);
    }
  }
  for (int k = 1; k < m->n && !d->failed; k++) {
    const NODE *nd = &m->node[k];
    if (nd->fed && nd->ret < 0 && nd->parent == i) {
      place_insert(m, k, gi);
    }
  }
}

static void place_insert(MIX *m, int i, int parent) {
  FLP_BUILD *b = m->b;
  NODE *nd = &m->node[i];
  const FLP_INSERT *in = &m->d->ins[i];
  insert_leftovers(m, i);
  if (nd->flat) {
    DAW_TRACK *t = channel_track(b, (size_t)nd->only_ch, parent);
    if (!t) {
      return;
    }
    nd->track = t;
    t->color = in->color ? in->color : t->color; /* the insert's first */
    effects(m, i, &t->chain);
    t->chain.mixer.volume *= (float)insert_gain(m, i);
    const float ip = pan_of(in->pan, 0, 6400);
    if (ip != 0 && t->chain.mixer.pan != 0) {
      daw_flp_report(m->d,
                     "%s: panned on its channel and its insert: the "
                     "channel's",
                     t->name);
    } else if (ip != 0) {
      t->chain.mixer.pan = ip;
    }
    t->chain.mixer.mute |= !(in->flags & FLP_INSERT_ENABLED);
    t->chain.mixer.solo = (in->flags & FLP_INSERT_SOLO) != 0;
    return;
  }
  char name[64];
  snprintf(name, sizeof name, "Insert %d", i);
  DAW_TRACK *g = daw_track_add(b->p, in->name && in->name[0] ? in->name : name,
                               DAW_TRACK_GROUP, parent);
  if (!g) {
    daw_flp_failed(b);
    return;
  }
  nd->track = g;
  g->color = in->color;
  effects(m, i, &g->chain);
  g->chain.mixer.volume = (float)insert_gain(m, i);
  g->chain.mixer.pan = pan_of(in->pan, 0, 6400);
  g->chain.mixer.mute = !(in->flags & FLP_INSERT_ENABLED);
  g->chain.mixer.solo = (in->flags & FLP_INSERT_SOLO) != 0;
  contents(m, i, daw_track_index(b->p, g));
}

/* insert i's route into t past its parent (FL sums every route that's
 * on): a Receive where t's effects start, keyed by i's track after its
 * mixer -- whose volume has i's route into its parent folded in
 * (insert_gain), so the Receive's gain is this route's over that one */
static void receive(MIX *m, int i, int t) {
  NODE *nd = &m->node[i], *to = &m->node[t];
  const FLP_INSERT *in = &m->d->ins[i];
  DAW_CHAIN *ch = t == 0      ? &m->b->p->master
                  : to->track ? &to->track->chain
                              : NULL;
  if (!ch) {
    return;
  }
  DAW_DEVICE *r = daw_chain_insert(ch, to->fx_at, "daw.receive");
  if (!r) {
    daw_flp_failed(m->b);
    return;
  }
  to->fx_at++; /* the next Receive after this one */
  const double here = daw_flp_fader(in->level[t]),
               folded = daw_flp_fader(in->level[nd->parent]);
  const double g = folded > 0 ? here / folded : here;
  daw_device_set(r, "gain", (float)(g > 0 ? fmax(20 * log10(g), -70) : -70));
  r->input[1] = (DAW_ROUTE){nd->track->id, DAW_TAP_POST_MIXER};
}

/* whether dv's second input is a free sidechain (a placeholder keeps
 * what its plugin was fed: model.c's route) */
static int takes_key(const DAW_DEVICE *dv) {
  const DAW_DEVICE_TYPE *ty = dv->type;
  return dv->input[1].track == 0 &&
         (daw_device_missing(dv) ||
          (ty && ty->n_inputs > 1 && ty->inputs[1].type == DAW_BUS_AUX));
}

/* what a sidechain route keys (FL offers it to whichever plugin takes
 * one): the insert's first effect if it does, else the first after it
 * in ch from at on that does; NULL none */
static DAW_DEVICE *keyable(DAW_CHAIN *ch, size_t at, DAW_DEVICE *first) {
  if (first && takes_key(first)) {
    return first;
  }
  for (size_t k = at; k < ch->n_devices; k++) {
    if (takes_key(ch->devices[k])) {
      return ch->devices[k];
    }
  }
  return NULL;
}

/* a vocoder modulated by its sidechain with nothing routed there would
 * be silence -- on a bus (who are u idea 2's pre master) the song's: off,
 * its input passing, as the placeholder it was played (FL plays the
 * song); how many, in ch and the racks in it */
static size_t unkeyed(DAW_CHAIN *ch) {
  size_t n = 0;
  for (size_t k = 0; k < ch->n_devices; k++) {
    DAW_DEVICE *d = ch->devices[k];
    for (size_t c = 0; c < d->n_chains; c++) {
      n += unkeyed(d->chains[c]);
    }
    if (!strcmp(d->type->id, "daw.vocoder") && !d->bypass &&
        d->params[VOC_SOURCE] == DAW_VOCODER_FROM_SIDECHAIN &&
        d->input[1].track == 0) {
      d->bypass = 1;
      n++;
    }
  }
  return n;
}

/* the sends into returns, the routes past a parent and the sidechains,
 * every track made */
static void wires(MIX *m) {
  FLP_DOC *d = m->d;
  for (int i = 1; i < m->n; i++) {
    const NODE *nd = &m->node[i];
    const FLP_INSERT *in = &d->ins[i];
    if (!nd->fed || !nd->track) {
      continue;
    }
    for (int t = 0; t < m->n; t++) {
      if (!in->route[t] || t == i) {
        continue;
      }
      const NODE *to = &m->node[t];
      if (in->level[t] == 0) { /* a sidechain only */
        DAW_CHAIN *ch = t == 0      ? &m->b->p->master
                        : to->track ? &to->track->chain
                                    : NULL;
        DAW_DEVICE *keyed = ch ? keyable(ch, to->fx_at, to->first) : NULL;
        if (!keyed) {
          if (to->first) {
            daw_flp_report(d, "sidechains: a target with no effect taking "
                              "one: left out");
          }
          continue;
        }
        keyed->input[1] = (DAW_ROUTE){nd->track->id, DAW_TAP_POST_MIXER};
        daw_flp_report(d, "sidechains: into the target's first effect "
                          "taking one, its first side input");
        continue;
      }
      if (to->ret < 0) {
        if (nd->ret < 0 && t != nd->parent && audible(m, i, t) &&
            (t == 0 || to->fed)) {
          receive(m, i, t);
        }
        continue;
      }
      if (nd->ret >= 0 && to->ret <= nd->ret) {
        daw_flp_report(d, "%s: a send to an earlier send bus: left out",
                       in->name ? in->name : "a send bus");
        continue;
      }
      nd->track->chain.mixer.send[to->ret] = (float)daw_flp_fader(in->level[t]);
    }
  }
}

void daw_flp_tracks(FLP_BUILD *b) {
  FLP_DOC *d = b->doc;
  MIX m = {.b = b, .d = d, .n = d->ins ? d->n_ins : 0};
  m.node = calloc(m.n ? (size_t)m.n : 1, sizeof *m.node);
  m.ch_ins = calloc(d->n_ch ? d->n_ch : 1, sizeof *m.ch_ins);
  b->placed = m.n ? calloc((size_t)m.n, sizeof *b->placed) : NULL;
  if (!m.node || !m.ch_ins || (m.n && !b->placed)) {
    daw_flp_failed(b);
    free(m.node);
    free(m.ch_ins);
    return;
  }
  size_t unplaced = 0;
  for (size_t i = 0; i < d->n_ch; i++) {
    const FLP_CHANNEL *c = &d->ch[i];
    unplaced += c->type == FLP_AUDIO && !placed(d, c);
    if (c->type == FLP_LAYER) {
      char name[256];
      channel_name(c, name, sizeof name);
      daw_flp_report(d, "%s: a layer -- its notes on its %zu channel%s", name,
                     c->n_layer, c->n_layer == 1 ? "" : "s");
    }
  }
  if (!m.n) {
    /* no mixer: every channel on the master */
    for (size_t i = 0; i < d->n_ch && !d->failed; i++) {
      if (wanted(d, &d->ch[i])) {
        channel_track(b, i, -1);
      }
    }
  } else {
    graph(&m);
    kick(&m);
    insert_leftovers(&m, 0);
    effects(&m, 0, &b->p->master);
    b->p->master.mixer.volume = (float)daw_flp_fader(d->ins[0].volume);
    b->p->master.mixer.pan = pan_of(d->ins[0].pan, 0, 6400);
    contents(&m, 0, -1);
    for (int r = 0; r < DAW_SENDS && !d->failed; r++) {
      for (int i = 1; i < m.n; i++) {
        if (m.node[i].ret != r) {
          continue;
        }
        const FLP_INSERT *in = &d->ins[i];
        char name[64];
        snprintf(name, sizeof name, "Insert %d", i);
        DAW_TRACK *t =
            daw_track_add(b->p, in->name && in->name[0] ? in->name : name,
                          DAW_TRACK_RETURN, -1);
        if (!t) {
          daw_flp_failed(b);
          break;
        }
        m.node[i].track = t;
        t->color = in->color;
        insert_leftovers(&m, i);
        effects(&m, i, &t->chain);
        t->chain.mixer.volume = (float)daw_flp_fader(in->volume);
        t->chain.mixer.pan = pan_of(in->pan, 0, 6400);
        t->chain.mixer.mute = !(in->flags & FLP_INSERT_ENABLED);
        if (!audible(&m, i, 0)) {
          daw_flp_report(d,
                         "%s: a send bus routed past the master: to the "
                         "master",
                         t->name);
        }
      }
    }
    wires(&m);
    duck_keys(&m);
    size_t off = unkeyed(&b->p->master);
    for (size_t i = 0; i < b->p->n_tracks; i++) {
      off += unkeyed(&b->p->tracks[i]->chain);
    }
    if (off) {
      daw_flp_report(d,
                     "Vocodex: its modulator's sidechain with nothing "
                     "routed into it: our vocoder off, its input passing "
                     "(%zux)",
                     off);
    }
    for (int i = 0; b->placed && i < m.n; i++) {
      const NODE *nd = &m.node[i];
      FLP_PLACED *pl = &b->placed[i];
      pl->track = nd->track;
      pl->parent = nd->parent;
      pl->ret = nd->ret;
      pl->flat = nd->flat ? nd->only_ch : -1;
    }
    daw_flp_report(d, "the mixer's faders and the channels' volume: FL's "
                      "curves guessed (0 dB at 80 %%, +5.6 dB at the top)");
  }
  if (unplaced) {
    daw_flp_report(d, "%zu audio clip channel%s not on the playlist: left out",
                   unplaced, unplaced == 1 ? "" : "s");
  }
  free(m.node);
  free(m.ch_ins);
}
