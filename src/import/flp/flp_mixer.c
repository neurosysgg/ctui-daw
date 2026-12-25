/* An FL project's tracks: its channels and its mixer (fl2; the calls made,
 * notes/flp.md "fl2"). FL routes any insert into any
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

double daw_flp_fader(int32_t value) {
  if (value == FLP_UNSET) {
    return 1;
  }

  if (value <= 0) {
    return 0;
  }

  const double per_decade = FADER_TOP_DB / 20 / log10(16000.0 / 12800.0);
  return pow(value / 12800.0, per_decade);
}

/* a channel's volume knob (12800 = 100 %, FL's default 78 %): a square
 * law, provisional too */
double daw_flp_channel_gain(int32_t value) {
  if (value == FLP_UNSET) {
    return 1;
  }

  const double x = value <= 0 ? 0 : value / 12800.0;
  return x * x;
}

static float pan_of(int32_t value, int32_t centre, int32_t range) {
  if (value == FLP_UNSET) {
    return 0;
  }

  const double x = (double)(value - centre) / range;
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
static void channel_name(const FLP_CHANNEL *channel, char *out, size_t cap) {
  if (channel->name && channel->name[0]) {
    snprintf(out, cap, "%s", channel->name);
  }

  else if (channel->sample && channel->sample[0]) {
    snprintf(out, cap, "%s", daw_flp_base(channel->sample));
  }

  else if (channel->plugin && channel->plugin[0]) {
    snprintf(out, cap, "%s", channel->plugin);
  }

  else {
    snprintf(out, cap, "Channel %d", channel->num + 1);
  }
}

/* whether an audio clip channel has a clip on the playlist, a muted one
 * too (FL keeps every one it ever made in the rack, hidden) */
static int placed(const FLP_DOC *doc, const FLP_CHANNEL *channel) {
  for (size_t i = 0; i < doc->n_items; i++) {
    if (doc->items[i].item == channel->num) {
      return 1;
    }
  }

  return 0;
}

/* whether a pattern on the playlist has notes for `channel` (an audio
 * clip channel's play its sample, as a sampler's) */
static int noted(const FLP_DOC *doc, const FLP_CHANNEL *channel) {
  for (size_t i = 0; i < doc->n_items; i++) {
    if (doc->items[i].item < FLP_PATTERN_BASE) {
      continue;
    }

    const int num = (int)(doc->items[i].item - FLP_PATTERN_BASE);
    for (size_t pat = 0; pat < doc->n_pat; pat++) {
      if (doc->pat[pat].num != num) {
        continue;
      }

      for (size_t count = 0; count < doc->pat[pat].n_notes; count++) {
        if (doc->pat[pat].notes[count].chan == channel->num) {
          return 1;
        }
      }
    }
  }

  return 0;
}

/* whether `channel` gets a track (no layer, automation clip, or audio
 * clip channel neither placed nor played by notes) */
static int wanted(const FLP_DOC *doc, const FLP_CHANNEL *channel) {
  return channel->type != FLP_AUTOMATION && channel->type != FLP_LAYER &&
         !(channel->type == FLP_AUDIO && !placed(doc, channel) &&
           !noted(doc, channel));
}

/* whether `channel` plays: an unmuted playlist item of its own (an audio
 * clip's) or of a pattern with notes for it */
static int sounds(const FLP_DOC *doc, const FLP_CHANNEL *channel) {
  for (size_t i = 0; i < doc->n_items; i++) {
    const FLP_ITEM *item = &doc->items[i];
    if (item->flags & FLP_ITEM_MUTED) {
      continue;
    }

    if (item->item < FLP_PATTERN_BASE) {
      if (item->item == channel->num) {
        return 1;
      }

      continue;
    }

    const int num = (int)(item->item - FLP_PATTERN_BASE);
    for (size_t pat = 0; pat < doc->n_pat; pat++) {
      for (size_t count = 0;
           doc->pat[pat].num == num && count < doc->pat[pat].n_notes; count++) {
        if (doc->pat[pat].notes[count].chan == channel->num) {
          return 1;
        }
      }
    }
  }

  return 0;
}

/* the tracks `channel` makes: an audio clip channel both placed and
 * played by notes makes two (its clips', its notes') */
static int tracks_of(const FLP_DOC *doc, const FLP_CHANNEL *channel) {
  return 1 + (channel->type == FLP_AUDIO && placed(doc, channel) &&
              noted(doc, channel));
}

/* channel i's track inside group parent (-1 the master), its instrument */
static DAW_TRACK *channel_track(FLP_BUILD *build, size_t i, int parent) {
  FLP_DOC *doc = build->doc;
  const FLP_CHANNEL *channel = &doc->ch[i];
  char name[256];
  channel_name(channel, name, sizeof name);
  const int clips = channel->type == FLP_AUDIO && placed(doc, channel);
  const int notes = channel->type == FLP_AUDIO && noted(doc, channel);
  DAW_TRACK *track = daw_track_add(
      build->p, name, clips ? DAW_TRACK_AUDIO : DAW_TRACK_MIDI, parent);

  if (!track) {
    daw_flp_failed(build);
    return NULL;
  }

  build->track[i] = track;
  track->color = channel->color != doc->ch_color ? channel->color
                                                 : 0; /* FL's default: none */
  track->chain.mixer.mute = !channel->enabled;
  track->chain.mixer.volume = (float)daw_flp_channel_gain(channel->volume);
  track->chain.mixer.pan = pan_of(channel->pan, 6400, 6400);
  char prefix[16];

  snprintf(prefix, sizeof prefix, "%03d", channel->num + 1);
  if (notes) {
    /* its notes: its sample on our sampler, beside its clips' track */
    DAW_TRACK *new_track = track;
    if (clips) {
      char nn[300];
      snprintf(nn, sizeof nn, "%.250s (notes)", name);
      new_track = daw_track_add(build->p, nn, DAW_TRACK_MIDI, parent);

      if (!new_track) {
        daw_flp_failed(build);
        return NULL;
      }

      new_track->chain.mixer = track->chain.mixer;
      new_track->color = track->color;
    }

    build->noted[i] = new_track;
    daw_flp_sampler(build, new_track, channel);
    daw_flp_report(doc, "an audio clip channel played by notes: its sample on "
                        "our sampler");
  }

  if (channel->type == FLP_SAMPLER) {
    daw_flp_sampler(build, track, channel);
  }

  else if (channel->type == FLP_PLUGIN) {
    daw_flp_plugin(build, &track->chain, channel->plugin, channel->state,
                   channel->state_len, name, prefix, 1);
    if (track->chain.n_devices) {
      build->inst[i] = track->chain.devices[track->chain.n_devices - 1];
    }
  }

  else if (channel->type != FLP_AUDIO) {
    daw_flp_report(doc,
                   "%s: a channel of a kind unknown here (%d): no "
                   "instrument",
                   name, channel->type);
  }

  return track;
}

/* --- the graph --------------------------------------------------------------
 */

/* the route from insert i to `dest` sounds (a level above 0) */
static int audible(const MIX *mix, int i, int dest) {
  const FLP_INSERT *in = &mix->d->ins[i];
  return dest != i && dest < mix->n && in->route[dest] && in->level[dest] != 0;
}

static void graph(MIX *mix) {
  FLP_DOC *doc = mix->d;
  for (int i = 0; i < mix->n; i++) {
    mix->node[i] = (NODE){.ret = -1, .only_ch = -1};
  }

  /* the channels' inserts */
  for (size_t i = 0; i < doc->n_ch; i++) {
    const FLP_CHANNEL *channel = &doc->ch[i];
    if (!wanted(doc, channel)) {
      mix->ch_ins[i] = -1;
      continue;
    }

    int ins = channel->insert < 0 ? 0 : channel->insert;
    if (ins >= mix->n || !doc->ins[ins].stored) {
      daw_flp_report(doc,
                     "%s: routed to insert %d, not in the file: to the "
                     "master",
                     channel->name ? channel->name : "a channel", ins);
      ins = 0;
    }

    mix->ch_ins[i] = ins;
    NODE *node = &mix->node[ins];

    node->only_ch = node->n_ch ? -1 : (int)i;
    node->n_ch += tracks_of(doc, channel); /* two tracks: never flattened */
    node->only_ch = node->n_ch == 1 ? node->only_ch : -1;
    node->fed = 1;
  }

  /* what sounds: fed by a channel or a fed insert (FL has no cycles; n
   * passes reach the end of any chain) */
  mix->node[0].fed = 1;
  for (int pass = 0; pass < mix->n; pass++) {
    int more = 0;
    for (int i = 1; i < mix->n; i++) {
      for (int dest = 0; mix->node[i].fed && dest < mix->n; dest++) {
        if (audible(mix, i, dest) && !mix->node[dest].fed) {
          mix->node[dest].fed = more = 1;
        }
      }
    }

    if (!more) {
      break;
    }
  }

  /* returns: never a fed insert's only target, no channel of their own */
  int n_ret = 0;
  for (int r = 1; r < mix->n; r++) {
    if (!mix->node[r].fed || mix->node[r].n_ch) {
      continue;
    }

    int into = 0;
    int only = 0;

    for (int i = 1; i < mix->n; i++) {
      if (!mix->node[i].fed || !audible(mix, i, r)) {
        continue;
      }

      into++;
      int targets = 0;

      for (int dest = 0; dest < mix->n; dest++) {
        targets += audible(mix, i, dest);
      }

      only |= targets == 1;
    }

    if (!into || only) {
      continue;
    }

    if (n_ret == DAW_SENDS) {
      daw_flp_report(doc, "more than %d send buses: the rest groups",
                     DAW_SENDS);
      continue;
    }

    mix->node[r].ret = n_ret++;
  }

  /* each other fed insert's place: its first target that isn't a return */
  for (int i = 1; i < mix->n; i++) {
    NODE *node = &mix->node[i];
    if (!node->fed || node->ret >= 0) {
      continue;
    }

    /* the master's route is FL's default, often left on beside the bus
     * routed to on purpose: a bus first */
    int parent = -1;
    int more = 0;

    for (int dest = 1; dest <= mix->n; dest++) {
      const int to = dest % mix->n;
      if (!audible(mix, i, to) || mix->node[to].ret >= 0) {
        continue;
      }

      if (parent < 0) {
        parent = to;
      }

      else {
        more++;
      }
    }

    const char *name = doc->ins[i].name ? doc->ins[i].name : "an insert";
    if (more) {
      daw_flp_report(doc, "%s: also routed to %s: a Receive there", name,
                     audible(mix, i, 0) && parent > 0 ? "the master"
                                                      : "another insert");
    }

    if (parent < 0) {
      parent = 0;
      int sends = 0;

      for (int dest = 0; dest < mix->n; dest++) {
        sends += audible(mix, i, dest);
      }

      daw_flp_report(doc, "%s: %s: to the master", name,
                     sends ? "routed only to send buses"
                           : "routed nowhere (silent in FL)");
    }

    node->parent = parent;
  }

  /* a chain that loops back (FL allows none): to the master */
  for (int i = 1; i < mix->n; i++) {
    int at = i;
    int steps = 0;

    while (at != 0 && steps++ <= mix->n) {
      at = mix->node[at].ret >= 0 ? 0 : mix->node[at].parent;
    }

    if (at != 0) {
      mix->node[i].parent = 0;
    }
  }

  for (int i = 1; i < mix->n; i++) {
    NODE *node = &mix->node[i];
    if (node->fed && node->ret < 0) {
      mix->node[node->parent].n_kids++;
    }

    for (int dest = 1; node->fed && dest < mix->n; dest++) {
      if (doc->ins[i].route[dest] && dest != i && dest < mix->n &&
          (mix->node[dest].ret >= 0 || doc->ins[i].level[dest] == 0)) {
        mix->node[dest].sent = 1;
      }
    }
  }

  for (int i = 1; i < mix->n; i++) {
    NODE *node = &mix->node[i];
    node->flat = node->fed && node->ret < 0 && node->n_ch == 1 && !node->n_kids;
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
static int inside(const MIX *mix, int j, int i) {
  for (int steps = 0; j > 0 && steps <= mix->n; steps++) {
    if (j == i) {
      return 1;
    }

    j = mix->node[j].ret >= 0 ? 0 : mix->node[j].parent;
  }

  return j == i;
}

/* the kick the LFOTools' Ducks key from: the outermost insert named
 * "kick" that a playing channel feeds (the most of them breaking a tie),
 * else a playing channel named so; none: the LFOTools stay racks */
static void kick(MIX *mix) {
  FLP_BUILD *build = mix->b;
  const FLP_DOC *doc = mix->d;
  int best = -1;
  size_t best_n = 0;

  for (int i = 1; i < mix->n; i++) {
    if (!mix->node[i].fed || mix->node[i].ret >= 0 ||
        !kickish(doc->ins[i].name)) {
      continue;
    }

    int outer = 1;
    for (int k = 1; k < mix->n && outer; k++) {
      outer = !(k != i && mix->node[k].fed && mix->node[k].ret < 0 &&
                kickish(doc->ins[k].name) && inside(mix, i, k));
    }

    size_t len = 0;
    for (size_t c = 0; c < doc->n_ch; c++) {
      len += mix->ch_ins[c] >= 0 && inside(mix, mix->ch_ins[c], i) &&
             sounds(doc, &doc->ch[c]);
    }

    if (outer && len > best_n) {
      best = i;
      best_n = len;
    }
  }

  build->kick_ins = best;
  for (size_t c = 0; best < 0 && c < doc->n_ch; c++) {
    if (mix->ch_ins[c] >= 0 && kickish(doc->ch[c].name) &&
        sounds(doc, &doc->ch[c])) {
      build->kick_ch = (int)c;
      break;
    }
  }

  build->in_kick = calloc(mix->n ? (size_t)mix->n : 1, 1);
  if (!build->in_kick) {
    daw_flp_failed(build);
    return;
  }

  /* a Duck there would key itself: the kick insert and what routes into
   * it, or the kick channel's own track (an insert flattened onto it) */
  for (int i = 1; i < mix->n; i++) {
    build->in_kick[i] = best > 0 ? inside(mix, i, best)
                                 : build->kick_ch >= 0 && mix->node[i].flat &&
                                       mix->node[i].only_ch == build->kick_ch;
  }
}

/* the Ducks keyed by the kick's track, after its fader */
static void duck_keys(MIX *mix) {
  FLP_BUILD *build = mix->b;
  const DAW_TRACK *track = build->kick_ins > 0
                               ? mix->node[build->kick_ins].track
                           : build->kick_ch >= 0 ? build->track[build->kick_ch]
                                                 : NULL;

  for (size_t i = 0; i < build->n_ducks; i++) {
    build->ducks[i]->input[1] =
        (DAW_ROUTE){track ? track->id : 0, DAW_TAP_POST_MIXER};
  }

  if (build->n_ducks && track) {
    daw_flp_report(mix->d, "LFOTool: its ducks keyed by %s's audio",
                   track->name);
  }
}

/* --- an insert's effects and levels ------------------------------------------
 */

/* a gain as a Utility's: its floor silence */
static double utility_db(double gain) {
  return gain > 0 ? fmin(fmax(20 * log10(gain), DAW_UTILITY_FLOOR_DB), 35)
                  : DAW_UTILITY_FLOOR_DB;
}

/* an automated slot's levels: a Utility at the end of its wet chain, one
 * in its dry chain, at what the slot's mix and on switch make them */
static int slot_levels(MIX *other_mix, int i, int idx, DAW_CHAIN *wet,
                       DAW_CHAIN *dry, double mix, int on) {
  DAW_DEVICE *utility = daw_chain_add(wet, "daw.utility");
  DAW_DEVICE *utility_device =
      utility ? daw_chain_add(dry, "daw.utility") : NULL;

  if (!utility_device) {
    daw_flp_failed(other_mix->b);
    return 0;
  }

  mix = fmin(fmax(mix, 0), 1);
  daw_device_set(utility, "gain", (float)utility_db(on ? mix : 0));
  daw_device_set(utility_device, "gain", (float)utility_db(on ? 1 - mix : 1));
  other_mix->b->placed[i].wet[idx] = utility;
  other_mix->b->placed[i].dry[idx] = utility_device;

  return 1;
}

/* the insert's own EQ (FL's mixer EQ: a low shelf, a peak, a high shelf,
 * after the slots) as an EQ Eight's first three bands, when a level isn't
 * 0. Its frequencies DawVert's law (90 Hz, 1.9 and 9 kHz the defaults);
 * the widths read as Parametric EQ 2's and the shelves' curves guessed */
static void mixer_eq(MIX *mix, int i, DAW_CHAIN *chain) {
  const FLP_INSERT *in = &mix->d->ins[i];
  if (!in->eq_level[0] && !in->eq_level[1] && !in->eq_level[2]) {
    return;
  }

  DAW_DEVICE *eq = daw_chain_add(chain, "daw.eq8");
  if (!eq) {
    daw_flp_failed(mix->b);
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

    const double value = fmin(fmax(in->eq_freq[k] / 65536.0, 0), 1);
    const double w = fmin(fmax(in->eq_width[k] / 65536.0, 0), 1);
    const double q = k == 1 ? 1 / ((w + 0.01) * 3) : fmax((1 - w) * 1.2, 0.1);

    snprintf(name, sizeof name, "band%d shape", k + 1);
    daw_device_set(eq, name, (float)shape[k]);
    snprintf(name, sizeof name, "band%d freq", k + 1);
    daw_device_set(eq, name, (float)(10 * pow(1600, sqrt(value))));
    snprintf(name, sizeof name, "band%d gain", k + 1);
    daw_device_set(eq, name,
                   (float)fmin(fmax(in->eq_level[k] / 100.0, -18), 18));
    snprintf(name, sizeof name, "band%d q", k + 1);
    daw_device_set(eq, name, (float)q);
  }

  daw_flp_report(mix->d, "the inserts' own EQ: Parametric EQ (its widths and "
                         "curves guessed)");
}

static void effects(MIX *other_mix, int i, DAW_CHAIN *chain) {
  FLP_BUILD *build = other_mix->b;
  other_mix->node[i].fx_at = chain->n_devices;
  build->cur_ins = i;
  const FLP_INSERT *in = &other_mix->d->ins[i];
  const int fx_on = (in->flags & FLP_INSERT_FX_ON) != 0;

  for (int k = 0; k < FLP_SLOTS; k++) {
    const FLP_SLOT *slot = &in->slot[k];
    if (!slot->used) {
      continue;
    }

    char prefix[32];
    snprintf(prefix, sizeof prefix, "mixer %03d-%d", i, k + 1);
    const char *display = slot->name     ? slot->name
                          : slot->plugin ? slot->plugin
                                         : "?";
    DAW_CHAIN *into = chain;
    DAW_CHAIN *dry_chain = NULL;
    DAW_DEVICE *rack = NULL;
    const double mix = slot->mix == FLP_UNSET ? 1 : slot->mix / 12800.0;
    /* its on switch or mix automated -- but FL bypasses a slot switched
     * off: its mix moving moves nothing then, unless its switch moves too
     * (a buildup seen: an EQ off, its mix ramped, the bass
     * cut by it here, not in FL) */
    const int bits =
        i > 0 && build->placed ? daw_flp_slot_automated(build, i, k) : 0;
    const int moved = (bits & 1) || (bits && slot->on != 0);

    if (moved) {
      rack = daw_chain_add(chain, DAW_EFFECT_RACK);
      into = rack ? daw_rack_add_chain(rack, "Wet") : NULL;
      dry_chain = into ? daw_rack_add_chain(rack, "Dry") : NULL;

      if (!dry_chain) {
        daw_flp_failed(build);
        return;
      }
    }

    else if (mix < 1) {
      rack = daw_chain_add(chain, DAW_EFFECT_RACK);
      DAW_CHAIN *wet_chain = rack ? daw_rack_add_chain(rack, "Wet") : NULL;
      DAW_CHAIN *other_chain =
          wet_chain ? daw_rack_add_chain(rack, "Dry") : NULL;

      if (!other_chain) {
        daw_flp_failed(build);
        return;
      }

      wet_chain->mixer.volume = (float)(mix < 0 ? 0 : mix);
      other_chain->mixer.volume = (float)(mix < 0 ? 1 : 1 - mix);
      into = wet_chain;
    }

    const size_t before = into->n_devices;
    daw_flp_plugin(build, into, slot->plugin, slot->state, slot->state_len,
                   display, prefix, 0);
    const size_t added = into->n_devices - before;

    /* the levels even with nothing made: an empty wet chain at unity
     * beside the dry would double the signal */
    if (moved &&
        !slot_levels(other_mix, i, k, into, dry_chain, mix, slot->on != 0)) {
      return;
    }

    if (!added) {
      continue;
    }

    DAW_DEVICE *device = into->devices[before + added - 1];
    DAW_DEVICE *top = rack ? rack : device;

    if (build->placed) {
      build->placed[i].slot[k] = device;
    }

    /* a device made off already (a Kilohearts module's own switch) stays
     * so */
    top->bypass = (top == device && device->bypass) || !fx_on ||
                  (slot->on == 0 && !moved);
    if (!other_mix->node[i].first) {
      other_mix->node[i].first = device;
    }
  }

  mixer_eq(other_mix, i, chain);
  build->cur_ins = -1;
}

/* the report's lines for what an insert has that doesn't come across */
static void insert_leftovers(MIX *mix, int i) {
  const FLP_INSERT *in = &mix->d->ins[i];
  const char *name = in->name ? in->name : i ? "an insert" : "the master";

  if (in->separation != FLP_UNSET && in->separation != 0) {
    daw_flp_report(mix->d, "%s: its stereo separation: left out", name);
  }

  if (in->flags & (FLP_INSERT_POLARITY | FLP_INSERT_SWAP)) {
    daw_flp_report(mix->d, "%s: its polarity / L-R swap: left out", name);
  }
}

/* insert i's fader, its route into its parent folded in */
static double insert_gain(const MIX *mix, int i) {
  const FLP_INSERT *in = &mix->d->ins[i];
  double gain = daw_flp_fader(in->volume);

  if (i > 0 && mix->node[i].ret < 0) {
    gain *= daw_flp_fader(in->level[mix->node[i].parent]);
  }

  return gain;
}

/* --- the tree
 * ------------------------------------------------------------------ */

static void place_insert(MIX *mix, int i, int parent);

/* insert i's contents inside group track index gi (-1 the master) */
static void contents(MIX *mix, int i, int gi) {
  FLP_DOC *doc = mix->d;
  for (size_t c = 0; c < doc->n_ch && !doc->failed; c++) {
    if (mix->ch_ins[c] == i) {
      channel_track(mix->b, c, gi);
    }
  }

  for (int k = 1; k < mix->n && !doc->failed; k++) {
    const NODE *node = &mix->node[k];
    if (node->fed && node->ret < 0 && node->parent == i) {
      place_insert(mix, k, gi);
    }
  }
}

static void place_insert(MIX *mix, int i, int parent) {
  FLP_BUILD *build = mix->b;
  NODE *node = &mix->node[i];
  const FLP_INSERT *in = &mix->d->ins[i];

  insert_leftovers(mix, i);
  if (node->flat) {
    DAW_TRACK *track = channel_track(build, (size_t)node->only_ch, parent);
    if (!track) {
      return;
    }

    node->track = track;
    track->color =
        in->color ? in->color : track->color; /* the insert's first */
    effects(mix, i, &track->chain);
    track->chain.mixer.volume *= (float)insert_gain(mix, i);
    const float ip = pan_of(in->pan, 0, 6400);

    if (ip != 0 && track->chain.mixer.pan != 0) {
      daw_flp_report(mix->d,
                     "%s: panned on its channel and its insert: the "
                     "channel's",
                     track->name);
    }

    else if (ip != 0) {
      track->chain.mixer.pan = ip;
    }

    track->chain.mixer.mute |= !(in->flags & FLP_INSERT_ENABLED);
    track->chain.mixer.solo = (in->flags & FLP_INSERT_SOLO) != 0;
    return;
  }

  char name[64];
  snprintf(name, sizeof name, "Insert %d", i);
  DAW_TRACK *group =
      daw_track_add(build->p, in->name && in->name[0] ? in->name : name,
                    DAW_TRACK_GROUP, parent);

  if (!group) {
    daw_flp_failed(build);
    return;
  }

  node->track = group;
  group->color = in->color;
  effects(mix, i, &group->chain);
  group->chain.mixer.volume = (float)insert_gain(mix, i);
  group->chain.mixer.pan = pan_of(in->pan, 0, 6400);
  group->chain.mixer.mute = !(in->flags & FLP_INSERT_ENABLED);
  group->chain.mixer.solo = (in->flags & FLP_INSERT_SOLO) != 0;
  contents(mix, i, daw_track_index(build->p, group));
}

/* insert i's route into `dest` past its parent (FL sums every route that's
 * on): a Receive where `dest`'s effects start, keyed by i's track after its
 * mixer -- whose volume has i's route into its parent folded in
 * (insert_gain), so the Receive's gain is this route's over that one */
static void receive(MIX *mix, int i, int dest) {
  NODE *node = &mix->node[i];
  NODE *to = &mix->node[dest];
  const FLP_INSERT *in = &mix->d->ins[i];
  DAW_CHAIN *chain = dest == 0   ? &mix->b->p->master
                     : to->track ? &to->track->chain
                                 : NULL;

  if (!chain) {
    return;
  }

  DAW_DEVICE *receive = daw_chain_insert(chain, to->fx_at, "daw.receive");
  if (!receive) {
    daw_flp_failed(mix->b);
    return;
  }

  to->fx_at++; /* the next Receive after this one */
  const double here = daw_flp_fader(in->level[dest]);
  const double folded = daw_flp_fader(in->level[node->parent]);
  const double gain = folded > 0 ? here / folded : here;

  daw_device_set(receive, "gain",
                 (float)(gain > 0 ? fmax(20 * log10(gain), -70) : -70));
  receive->input[1] = (DAW_ROUTE){node->track->id, DAW_TAP_POST_MIXER};
}

/* whether `device`'s second input is a free sidechain (a placeholder keeps
 * what its plugin was fed: model.c's route) */
static int takes_key(const DAW_DEVICE *device) {
  const DAW_DEVICE_TYPE *type = device->type;
  return device->input[1].track == 0 &&
         (daw_device_missing(device) ||
          (type && type->n_inputs > 1 && type->inputs[1].type == DAW_BUS_AUX));
}

/* what a sidechain route keys (FL offers it to whichever plugin takes
 * one): the insert's first effect if it does, else the first after it
 * in `chain` from at on that does; NULL none */
static DAW_DEVICE *keyable(DAW_CHAIN *chain, size_t at, DAW_DEVICE *first) {
  if (first && takes_key(first)) {
    return first;
  }

  for (size_t k = at; k < chain->n_devices; k++) {
    if (takes_key(chain->devices[k])) {
      return chain->devices[k];
    }
  }

  return NULL;
}

/* a vocoder modulated by its sidechain with nothing routed there would
 * be silence -- on a bus (a pre-master bus) the song's: off,
 * its input passing, as the placeholder it was played (FL plays the
 * song); how many, in `chain` and the racks in it */
static size_t unkeyed(DAW_CHAIN *chain) {
  size_t count = 0;
  for (size_t k = 0; k < chain->n_devices; k++) {
    DAW_DEVICE *device = chain->devices[k];
    for (size_t c = 0; c < device->n_chains; c++) {
      count += unkeyed(device->chains[c]);
    }

    if (!strcmp(device->type->id, "daw.vocoder") && !device->bypass &&
        device->params[VOC_SOURCE] == DAW_VOCODER_FROM_SIDECHAIN &&
        device->input[1].track == 0) {
      device->bypass = 1;
      count++;
    }
  }

  return count;
}

/* the sends into returns, the routes past a parent and the sidechains,
 * every track made */
static void wires(MIX *mix) {
  FLP_DOC *doc = mix->d;
  for (int i = 1; i < mix->n; i++) {
    const NODE *node = &mix->node[i];
    const FLP_INSERT *in = &doc->ins[i];

    if (!node->fed || !node->track) {
      continue;
    }

    for (int dest = 0; dest < mix->n; dest++) {
      if (!in->route[dest] || dest == i) {
        continue;
      }

      const NODE *to = &mix->node[dest];
      if (in->level[dest] == 0) {
        /* a sidechain only */
        DAW_CHAIN *chain = dest == 0   ? &mix->b->p->master
                           : to->track ? &to->track->chain
                                       : NULL;
        DAW_DEVICE *keyed = chain ? keyable(chain, to->fx_at, to->first) : NULL;

        if (!keyed) {
          if (to->first) {
            daw_flp_report(doc, "sidechains: a target with no effect taking "
                                "one: left out");
          }

          continue;
        }

        keyed->input[1] = (DAW_ROUTE){node->track->id, DAW_TAP_POST_MIXER};
        daw_flp_report(doc, "sidechains: into the target's first effect "
                            "taking one, its first side input");
        continue;
      }

      if (to->ret < 0) {
        if (node->ret < 0 && dest != node->parent && audible(mix, i, dest) &&
            (dest == 0 || to->fed)) {
          receive(mix, i, dest);
        }

        continue;
      }

      if (node->ret >= 0 && to->ret <= node->ret) {
        daw_flp_report(doc, "%s: a send to an earlier send bus: left out",
                       in->name ? in->name : "a send bus");
        continue;
      }

      node->track->chain.mixer.send[to->ret] =
          (float)daw_flp_fader(in->level[dest]);
    }
  }
}

void daw_flp_tracks(FLP_BUILD *build) {
  FLP_DOC *doc = build->doc;
  MIX mix = {.b = build, .d = doc, .n = doc->ins ? doc->n_ins : 0};

  mix.node = calloc(mix.n ? (size_t)mix.n : 1, sizeof *mix.node);
  mix.ch_ins = calloc(doc->n_ch ? doc->n_ch : 1, sizeof *mix.ch_ins);
  build->placed = mix.n ? calloc((size_t)mix.n, sizeof *build->placed) : NULL;

  if (!mix.node || !mix.ch_ins || (mix.n && !build->placed)) {
    daw_flp_failed(build);
    free(mix.node);
    free(mix.ch_ins);

    return;
  }

  size_t unplaced = 0;
  for (size_t i = 0; i < doc->n_ch; i++) {
    const FLP_CHANNEL *channel = &doc->ch[i];
    unplaced += channel->type == FLP_AUDIO && !placed(doc, channel);

    if (channel->type == FLP_LAYER) {
      char name[256];
      channel_name(channel, name, sizeof name);
      daw_flp_report(doc, "%s: a layer -- its notes on its %zu channel%s", name,
                     channel->n_layer, channel->n_layer == 1 ? "" : "s");
    }
  }

  if (!mix.n) {
    /* no mixer: every channel on the master */
    for (size_t i = 0; i < doc->n_ch && !doc->failed; i++) {
      if (wanted(doc, &doc->ch[i])) {
        channel_track(build, i, -1);
      }
    }
  }

  else {
    graph(&mix);
    kick(&mix);
    insert_leftovers(&mix, 0);
    effects(&mix, 0, &build->p->master);
    build->p->master.mixer.volume = (float)daw_flp_fader(doc->ins[0].volume);
    build->p->master.mixer.pan = pan_of(doc->ins[0].pan, 0, 6400);
    contents(&mix, 0, -1);

    for (int r = 0; r < DAW_SENDS && !doc->failed; r++) {
      for (int i = 1; i < mix.n; i++) {
        if (mix.node[i].ret != r) {
          continue;
        }

        const FLP_INSERT *in = &doc->ins[i];
        char name[64];
        snprintf(name, sizeof name, "Insert %d", i);
        DAW_TRACK *track =
            daw_track_add(build->p, in->name && in->name[0] ? in->name : name,
                          DAW_TRACK_RETURN, -1);

        if (!track) {
          daw_flp_failed(build);
          break;
        }

        mix.node[i].track = track;
        track->color = in->color;
        insert_leftovers(&mix, i);
        effects(&mix, i, &track->chain);
        track->chain.mixer.volume = (float)daw_flp_fader(in->volume);
        track->chain.mixer.pan = pan_of(in->pan, 0, 6400);
        track->chain.mixer.mute = !(in->flags & FLP_INSERT_ENABLED);

        if (!audible(&mix, i, 0)) {
          daw_flp_report(doc,
                         "%s: a send bus routed past the master: to the "
                         "master",
                         track->name);
        }
      }
    }

    wires(&mix);
    duck_keys(&mix);
    size_t off = unkeyed(&build->p->master);

    for (size_t i = 0; i < build->p->n_tracks; i++) {
      off += unkeyed(&build->p->tracks[i]->chain);
    }

    if (off) {
      daw_flp_report(doc,
                     "Vocodex: its modulator's sidechain with nothing "
                     "routed into it: our vocoder off, its input passing "
                     "(%zux)",
                     off);
    }

    for (int i = 0; build->placed && i < mix.n; i++) {
      const NODE *node = &mix.node[i];
      FLP_PLACED *placed = &build->placed[i];

      placed->track = node->track;
      placed->parent = node->parent;
      placed->ret = node->ret;
      placed->flat = node->flat ? node->only_ch : -1;
    }

    daw_flp_report(doc, "the mixer's faders and the channels' volume: FL's "
                        "curves guessed (0 dB at 80 %%, +5.6 dB at the top)");
  }

  if (unplaced) {
    daw_flp_report(doc,
                   "%zu audio clip channel%s not on the playlist: left out",
                   unplaced, unplaced == 1 ? "" : "s");
  }

  free(mix.node);
  free(mix.ch_ins);
}
