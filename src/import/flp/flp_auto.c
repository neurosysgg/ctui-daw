/* An FL project's automation onto the tracks' lanes (fl3; the user's
 * calls, ctui-wm's notes/flp.md "fl3"):
 *
 * - an automation clip (a channel of type 5: its points, 234) moves what
 *   its remote controls name (227; several: a lane each); each of its
 *   playlist items lays its window of the points onto the lane, the
 *   value held between items (FL's and ours) and the knob's own before
 *   the first, where it's known;
 * - FL's shapes exact through extra points: a single curve one of our
 *   bends, a double curve two, a hold a jump, the rest -- and any value
 *   that isn't linear in ours (a fader's dB) -- sampled and thinned to
 *   a tolerance. FL's tension formula isn't in the file: a power bend
 *   stands for it (reported) until FL itself pins it;
 * - a plugin's parameter on its device, a placeholder's too, by FL's
 *   index (inert until the plugin's there: model.h's lanes);
 * - a fader folded into a flattened track's (fl2) moves the track's
 *   volume, the other part's level added in dB;
 * - a mixer slot's on switch or mix moves the Utilities flp_mixer.c put
 *   in its rack (v1): a lane on the wet one's gain, one on the dry's;
 * - the tempo onto the tempo map (60 + 120 x the value, BPM; ramps);
 * - a pattern's recorded values (223) as steps at every placement.
 *
 * The master has no lanes here: its automation is reported, as are the
 * main pitch, the channel's envelopes and what isn't decoded. */

#include "flp_internal.h"

#include "engine/automation.h"
#include "engine/device.h"
#include "engine/effects/utility.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* a sampled segment: so many points before thinning */
#define SAMPLES 32
/* how far (of a lane's travel) thinning may move a sampled curve, and a
 * tempo's (BPM) */
#define TOLERANCE 0.002
#define TEMPO_TOLERANCE 0.05
/* FL's tempo automation: 60 BPM at 0, 180 at 1 (past it too) */
#define TEMPO_LOW 60.0
#define TEMPO_SPAN 120.0
/* a plugin's parameter in a target: its index past this bit */
#define PLUGIN_BIT 0x8000u
#define PI 3.14159265358979323846

/* --- targets ------------------------------------------------------------ */

typedef enum {
  T_NONE,
  T_CHAN,        /* num a channel, param its own (0 volume, 1 pan, ...) */
  T_CHAN_PLUGIN, /* num a channel, param its plugin's */
  T_INS,         /* num an insert, param (0xc0 volume, 0xc1 pan, ...) */
  T_INS_SLOT,    /* num an insert, slot, param (0 on, 1 mix) */
  T_INS_ROUTE,   /* num an insert, param the insert routed to */
  T_INS_PLUGIN,  /* num an insert, slot, param its plugin's */
  T_MAIN,        /* param 0 volume, 1 swing, 2 pitch, 5 tempo */
} TKIND;

typedef struct {
  TKIND kind;
  int num, slot;
  uint32_t param;
} TARGET;

/* a target's id (ctui-wm's notes/flp.md; DawVert's auto.py the map, FL
 * 2025's mixer ids as fl2's init values) */
static TARGET decode(uint32_t id) {
  const uint32_t hi = id >> 16, lo = id & 0xffff;
  TARGET t = {T_NONE, 0, 0, 0};
  if (hi >> 13 == 0) {
    t.num = (int)(hi & 0x0fff);
    if (lo >> 13 == 4 && lo >> 8 > 127) {
      t.kind = T_CHAN_PLUGIN;
      t.param = lo - PLUGIN_BIT;
    } else if (lo >> 8 == 0) {
      t.kind = T_CHAN;
      t.param = lo & 0xff;
    }
    return t;
  }
  if (hi >> 12 == 7 || hi >> 13 == 1) {
    const int fl25 = hi >> 12 == 7;
    t.num = fl25 ? (int)((hi & 0xfff) >> 6) : (int)(hi >> 6) - 128;
    t.slot = (int)(hi & (fl25 ? 0x3f : 0xf));
    if (lo & PLUGIN_BIT) {
      t.kind = T_INS_PLUGIN;
      t.param = lo - PLUGIN_BIT;
    } else if (fl25) {
      t.kind = lo >> 8 == 0x20      ? T_INS_ROUTE
               : lo >> 8 != 0x1f    ? T_NONE
               : (lo & 0xff) < 0xc0 ? T_INS_SLOT
                                    : T_INS;
      t.param = lo & 0xff;
    } else {
      const uint32_t byte = lo & 0xff, grp = byte >> 6;
      t.kind = grp == 0 ? T_INS_SLOT : grp == 3 ? T_INS : T_INS_ROUTE;
      t.param = grp == 1 ? (byte & 0x3f) : grp == 2 ? (byte & 0x3f) + 64 : byte;
    }
    if (t.num < 0) {
      t.kind = T_NONE;
    }
    return t;
  }
  if (hi >> 13 == 2) {
    t.kind = T_MAIN;
    t.param = lo & 0x0fff;
  }
  return t;
}

/* --- lanes -------------------------------------------------------------- */

/* how a value of FL's (0..1 of its control) becomes a lane's */
typedef enum {
  CONV_NORM,     /* as it is (a plugin's normalized value) */
  CONV_CHAN_VOL, /* a channel's volume knob, 12800 = 100 % */
  CONV_FADER,    /* a fader or a route's level, 16000 the top */
  CONV_PAN,      /* -1..1 */
  CONV_SEND,     /* a route's level into a return's send */
  CONV_TEMPO,    /* BPM */
  CONV_PLAIN,    /* one of ours from FL's plugin: plain(), then its scale */
  CONV_SLOT,     /* a slot's on switch or mix as a Utility's gain */
} CONV;

typedef struct {
  DAW_TRACK *t;
  DAW_ENVELOPE *e;
  CONV conv;
  double offset; /* dB added (a folded fader's other parts) */
  /* CONV_PLAIN's: FL's 0..1 as the parameter's value, its info (and
   * CONV_SLOT's: the Utility's gain) */
  double (*plain)(double v);
  const DAW_PARAM_INFO *info;
  /* CONV_SLOT's: the on switch (0) or the mix (1), the dry chain's
   * Utility (1) or the wet one's, the slot's mix as set */
  int part, dry;
  double mix;
} LANE;

/* the lanes a target makes at most (a slot's: wet and dry) */
#define LANES 2

/* what moves a lane several of FL's parts may: a track's volume (1 the
 * channel's knob, 2 the fader, 3 the route) or a slot's levels (its on
 * switch 0, its mix 1) */
typedef struct {
  const void *key;
  int part;
} OWNER;

typedef struct {
  int64_t tick;
  float v;
  float curve;
} PT;

typedef struct {
  FLP_BUILD *b;
  FLP_DOC *d;
  PT *pt; /* the window being laid out */
  size_t n, cap;
  OWNER *own;
  size_t n_own, cap_own;
  size_t lanes, clipped; /* lanes made; points clipped at a fader's top */
} AUTO;

static double gain_db(double g) { return g > 0 ? 20 * log10(g) : -INFINITY; }

/* FL's value v (0..1) as the lane's (0..1 of its travel), a tempo's in
 * BPM */
static float lane_value(AUTO *a, const LANE *l, double v) {
  double db;
  switch (l->conv) {
  case CONV_CHAN_VOL:
    db = gain_db(daw_flp_channel_gain((int32_t)lround(fmax(v, 0) * 12800)));
    break;
  case CONV_FADER:
  case CONV_SEND:
    db = gain_db(daw_flp_fader((int32_t)lround(fmax(v, 0) * 16000)));
    break;
  case CONV_PAN:
    return (float)daw_param_to_norm(&daw_mixer_params[DAW_MIXER_PAN],
                                    (float)(fmin(fmax(v, 0), 1) * 2 - 1));
  case CONV_TEMPO:
    return (float)(TEMPO_LOW + TEMPO_SPAN * v);
  case CONV_PLAIN:
    return (float)daw_param_to_norm(l->info,
                                    (float)l->plain(fmin(fmax(v, 0), 1)));
  case CONV_SLOT: {
    v = fmin(fmax(v, 0), 1);
    const int on = v >= 0.5;
    const double g = l->part  ? (l->dry ? 1 - v : v)
                     : l->dry ? (on ? 1 - l->mix : 1)
                              : (on ? l->mix : 0);
    db = gain_db(g);
    return (float)daw_param_to_norm(
        l->info,
        (float)(isfinite(db) ? fmin(fmax(db, l->info->min), l->info->max)
                             : l->info->min));
  }
  default:
    return (float)fmin(fmax(v, 0), 1);
  }
  db += l->offset;
  const DAW_PARAM_INFO *pi =
      daw_mixer_param(l->conv == CONV_SEND ? DAW_MIXER_SEND : DAW_MIXER_VOLUME);
  if (db > pi->max + 1e-6) {
    a->clipped++;
    db = pi->max;
  }
  db = isfinite(db) && db > pi->min ? db : pi->min;
  return (float)daw_param_to_norm(pi, (float)db);
}

/* the lane's value before anything moves it (the knob's own), -1 not
 * known */
static float static_value(const LANE *l) {
  const DAW_MIXER *m = &l->t->chain.mixer;
  if (l->e->kind != DAW_AUTO_MIXER) {
    return -1;
  }
  if (l->e->param == DAW_MIXER_PAN) {
    return (float)daw_param_to_norm(&daw_mixer_params[DAW_MIXER_PAN], m->pan);
  }
  const DAW_PARAM_INFO *pi = daw_mixer_param(l->e->param);
  const double g = l->e->param == DAW_MIXER_VOLUME
                       ? m->volume
                       : m->send[l->e->param - DAW_MIXER_SEND];
  const double db = gain_db(g);
  return (float)daw_param_to_norm(
      pi, (float)(isfinite(db) ? fmin(fmax(db, pi->min), pi->max) : pi->min));
}

/* whether part may move what key's lanes move: the first part asking
 * does (0: another did first, clash its report's line) */
static int own(AUTO *a, const void *key, int part, const char *clash) {
  for (size_t i = 0; i < a->n_own; i++) {
    if (a->own[i].key == key) {
      if (a->own[i].part != part) {
        daw_flp_report(a->d, "%s", clash);
        return 0;
      }
      return 1;
    }
  }
  if (!daw_flp_grow(&a->own, &a->cap_own, a->n_own, sizeof *a->own)) {
    daw_flp_failed(a->b);
    return 0;
  }
  a->own[a->n_own++] = (OWNER){key, part};
  return 1;
}

/* whether part may move t's volume lane */
static int own_volume(AUTO *a, const DAW_TRACK *t, int part) {
  char clash[160];
  snprintf(clash, sizeof clash,
           "%s: its channel's volume, its fader or its route automated "
           "together: the first kept",
           t->name);
  return own(a, t, part, clash);
}

/* the channel's index whose number is num, -1 none */
static int chan_index(const FLP_DOC *d, int num) {
  const FLP_CHANNEL *c = daw_flp_channel(d, num);
  return c ? (int)(c - d->ch) : -1;
}

/* the static dB of insert i's fader and of its route into its parent;
 * its one channel's knob (flattened), else 0 dB */
static double fader_db(const FLP_DOC *d, int i) {
  return gain_db(daw_flp_fader(d->ins[i].volume));
}
static double route_db(const FLP_BUILD *b, int i) {
  const FLP_PLACED *pl = &b->placed[i];
  return i > 0 && pl->ret < 0
             ? gain_db(daw_flp_fader(b->doc->ins[i].level[pl->parent]))
             : 0;
}
static double flat_db(const FLP_BUILD *b, int i) {
  const int c = b->placed[i].flat;
  return c >= 0 ? gain_db(daw_flp_channel_gain(b->doc->ch[c].volume)) : 0;
}

/* the insert a flattened channel's is (-1 none) */
static int flat_insert(const FLP_BUILD *b, int ch) {
  for (int i = 1; b->placed && i < b->doc->n_ins; i++) {
    if (b->placed[i].flat == ch) {
      return i;
    }
  }
  return -1;
}

static int make_lane(AUTO *a, LANE *l, DAW_TRACK *t, DAW_AUTO_KIND kind,
                     uint32_t device, uint32_t param, CONV conv,
                     double offset) {
  *l = (LANE){0};
  l->t = t;
  l->conv = conv;
  l->offset = offset;
  l->e = daw_env_get(t, kind, device, param);
  if (!l->e) {
    daw_flp_failed(a->b);
    return 0;
  }
  return 1;
}

static void left_out(AUTO *a, const char *what) {
  daw_flp_report(a->d, "automation of %s: left out", what);
}

/* a channel's own parameter (DawVert's names) */
static int chan_lane(AUTO *a, const TARGET *tg, LANE *l) {
  static const char *const NAMES[] = {
      "a channel's volume",     "a channel's pan",
      "a channel's mod X",      "a channel's mod Y",
      "a channel's pitch",      "a channel's filter type",
      "a channel's portamento", "a channel's mute",
      "a channel's insert",     "a channel's gate",
      "a channel's knob 10",    "a channel's time shift",
      "a channel's swing",      "a channel's start offset",
      "a channel's stretching",
  };
  FLP_BUILD *b = a->b;
  const int k = chan_index(a->d, tg->num);
  DAW_TRACK *t = k >= 0 ? b->track[k] : NULL;
  if (tg->param > DAW_MIXER_PAN) {
    left_out(a, tg->param < sizeof NAMES / sizeof *NAMES
                    ? NAMES[tg->param]
                    : "a channel's parameter not decoded here");
    return 0;
  }
  if (!t) {
    left_out(a, k >= 0 && a->d->ch[k].type == FLP_LAYER
                    ? "a layer's volume or pan"
                    : "a channel with no track");
    return 0;
  }
  const int ins = flat_insert(b, k);
  if (tg->param == 1) {
    if (ins >= 0 && a->d->ins[ins].pan != FLP_UNSET && a->d->ins[ins].pan) {
      daw_flp_report(a->d,
                     "%s: its channel's pan automated, its insert's "
                     "set: the channel's",
                     t->name);
    }
    return make_lane(a, l, t, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN, CONV_PAN, 0);
  }
  if (!own_volume(a, t, 1)) {
    return 0;
  }
  const double off = ins >= 0 ? fader_db(a->d, ins) + route_db(b, ins) : 0;
  return make_lane(a, l, t, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME, CONV_CHAN_VOL,
                   off);
}

/* a plugin's parameter: on its device by FL's index -- one of FL's own
 * made ours (flp_fx.c) on the parameter it became */
static int plugin_lane(AUTO *a, DAW_TRACK *t, DAW_DEVICE *dev, uint32_t param,
                       LANE *l) {
  if (!t || !dev) {
    left_out(a, "a plugin's parameter where no plugin was made");
    return 0;
  }
  FLP_FXPARAM fx;
  const int native = daw_flp_fx_param(a->b, dev, param, &fx);
  if (native == 0) {
    left_out(a, daw_flp_native_kind(a->b, dev) == FLP_NATIVE_KHS
                    ? "a Kilohearts plugin made ours: its parameters' "
                      "automation (their order unknown)"
                    : "an effect made ours: a parameter not mapped onto "
                      "ours");
    return 0;
  }
  if (native > 0) {
    if (!make_lane(a, l, t, DAW_AUTO_DEVICE, fx.dev->id, fx.param, CONV_PLAIN,
                   0)) {
      return 0;
    }
    l->plain = fx.plain;
    l->info = &fx.dev->type->params[fx.param];
    return 1;
  }
  return make_lane(a, l, t, DAW_AUTO_DEVICE, dev->id, param, CONV_NORM, 0);
}

/* a slot's on switch or mix: its Utilities' gains (lanes made, 0 none) */
static int slot_lanes(AUTO *a, const TARGET *tg, LANE *l) {
  const int i = tg->num, k = tg->slot;
  const FLP_PLACED *pl = &a->b->placed[i];
  DAW_DEVICE *uw = k < FLP_SLOTS ? pl->wet[k] : NULL;
  DAW_DEVICE *ud = k < FLP_SLOTS ? pl->dry[k] : NULL;
  if (tg->param == 1 && !uw && k < FLP_SLOTS && a->d->ins[i].slot[k].on == 0) {
    left_out(a, "a mixer slot's mix while it's switched off (FL plays it "
                "dry)");
    return 0;
  }
  if (tg->param > 1 || !uw || !ud) {
    left_out(a, tg->param == 0   ? "a mixer slot's on switch"
                : tg->param == 1 ? "a mixer slot's mix"
                                 : "a mixer slot's control not decoded here");
    return 0;
  }
  char clash[160];
  snprintf(clash, sizeof clash,
           "%s: a slot's on switch and its mix automated together: the "
           "first kept",
           pl->track->name);
  const int part = tg->param == 1;
  if (!own(a, uw, part, clash)) {
    return 0;
  }
  const int32_t raw = a->d->ins[i].slot[k].mix;
  const double mix = raw == FLP_UNSET ? 1 : fmin(fmax(raw / 12800.0, 0), 1);
  for (int w = 0; w < 2; w++) {
    DAW_DEVICE *u = w ? ud : uw;
    const int gi = daw_param_index(u->type, "gain");
    if (gi < 0 || !make_lane(a, &l[w], pl->track, DAW_AUTO_DEVICE, u->id,
                             (uint32_t)gi, CONV_SLOT, 0)) {
      return 0;
    }
    l[w].info = &u->type->params[gi];
    l[w].part = part;
    l[w].dry = w;
    l[w].mix = mix;
  }
  return 2;
}

/* insert i's lanes (made, 0 none) */
static int ins_lane(AUTO *a, const TARGET *tg, LANE *l) {
  FLP_BUILD *b = a->b;
  FLP_DOC *d = a->d;
  const int i = tg->num;
  if (!b->placed || i >= d->n_ins) {
    left_out(a, "an insert not in the file");
    return 0;
  }
  if (i == 0) {
    left_out(a, "the master (no lanes on the master)");
    return 0;
  }
  const FLP_PLACED *pl = &b->placed[i];
  DAW_TRACK *t = pl->track;
  if (!t) {
    left_out(a, "an insert nothing sounds through");
    return 0;
  }
  switch (tg->kind) {
  case T_INS_PLUGIN:
    return plugin_lane(a, t, tg->slot < FLP_SLOTS ? pl->slot[tg->slot] : NULL,
                       tg->param, l);
  case T_INS_SLOT:
    return slot_lanes(a, tg, l);
  case T_INS_ROUTE: {
    const int r = (int)tg->param;
    if (r < d->n_ins && b->placed[r].ret >= 0) {
      return make_lane(a, l, t, DAW_AUTO_MIXER, 0,
                       DAW_MIXER_SEND + (uint32_t)b->placed[r].ret, CONV_SEND,
                       0);
    }
    if (r == pl->parent && pl->ret < 0 && own_volume(a, t, 3)) {
      return make_lane(a, l, t, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME, CONV_FADER,
                       fader_db(d, i) + flat_db(b, i));
    }
    if (r != pl->parent) {
      left_out(a, "a route that isn't a send or the insert's own");
    }
    return 0;
  }
  default:
    break;
  }
  if (tg->param == 0xc0) {
    if (!own_volume(a, t, 2)) {
      return 0;
    }
    return make_lane(a, l, t, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME, CONV_FADER,
                     route_db(b, i) + flat_db(b, i));
  }
  if (tg->param == 0xc1) {
    return make_lane(a, l, t, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN, CONV_PAN, 0);
  }
  left_out(a, tg->param == 0xc2                        ? "an insert's stereo "
                                                         "separation"
              : tg->param >= 0xd0 && tg->param <= 0xe2 ? "an insert's EQ"
                                                       : "an insert's "
                                                         "parameter not "
                                                         "decoded here");
  return 0;
}

/* the lanes target id moves (l: LANES of them): how many, 0 none
 * (reported) */
static int lane_of(AUTO *a, uint32_t id, LANE *l) {
  const TARGET tg = decode(id);
  FLP_BUILD *b = a->b;
  switch (tg.kind) {
  case T_CHAN:
    return chan_lane(a, &tg, l);
  case T_CHAN_PLUGIN: {
    const int k = chan_index(a->d, tg.num);
    return plugin_lane(a, k >= 0 ? b->track[k] : NULL,
                       k >= 0 ? b->inst[k] : NULL, tg.param, l);
  }
  case T_INS:
  case T_INS_SLOT:
  case T_INS_ROUTE:
  case T_INS_PLUGIN:
    return ins_lane(a, &tg, l);
  case T_MAIN:
    if (tg.param != 5) {
      left_out(a, tg.param == 0   ? "the main volume (no lanes on the master)"
                  : tg.param == 2 ? "the main pitch"
                  : tg.param == 1 ? "the main swing"
                                  : "a main control not decoded here");
    }
    return 0; /* the tempo's: daw_flp_tempo_auto */
  default:
    left_out(a, "a target not decoded here");
    return 0;
  }
}

/* --- FL's shapes ---------------------------------------------------------- */

/* FL's tension as our bend: a guess (FL's formula isn't in the file) */
static float bend_of(float tension) {
  return tension < -1 ? 1 : tension > 1 ? -1 : -tension;
}

/* how far along (0..1) a segment of shape type and tension is at x */
static double shape(uint16_t type, float tension, double x) {
  const float c = bend_of(tension);
  switch (type) {
  case FLP_SHAPE_HOLD:
    return 0;
  case FLP_SHAPE_DOUBLE:
    return x < 0.5 ? daw_env_shape(2 * x, c) / 2
                   : 0.5 + daw_env_shape(2 * x - 1, -c) / 2;
  case FLP_SHAPE_SMOOTH:
    return (1 - cos(PI * x)) / 2;
  case FLP_SHAPE_SINGLE:
    return daw_env_shape(x, c);
  default:
    return x;
  }
}

/* the clip's value at beat x: the first point's before it, the last's
 * after */
static double value_at(const FLP_APOINT *p, size_t n, double x) {
  if (x <= p[0].beat) {
    return p[0].value;
  }
  if (x >= p[n - 1].beat) {
    return p[n - 1].value;
  }
  size_t k = 1;
  while (p[k].beat <= x) {
    k++;
  }
  const double len = p[k].beat - p[k - 1].beat;
  const double s =
      len > 0 ? shape(p[k].type, p[k].tension, (x - p[k - 1].beat) / len) : 1;
  return p[k - 1].value + (p[k].value - p[k - 1].value) * s;
}

/* --- a window of points ----------------------------------------------------
 */

/* a point after the others: two at one tick at most (the last replaced),
 * the same twice once */
static void push(AUTO *a, int64_t tick, float v, float curve) {
  if (a->n && a->pt[a->n - 1].tick == tick && a->pt[a->n - 1].v == v) {
    return;
  }
  if (a->n >= 2 && a->pt[a->n - 1].tick == tick &&
      a->pt[a->n - 2].tick == tick) {
    a->pt[a->n - 1] = (PT){tick, v, curve};
    return;
  }
  if (!daw_flp_grow(&a->pt, &a->cap, a->n, sizeof *a->pt)) {
    daw_flp_failed(a->b);
    return;
  }
  a->pt[a->n++] = (PT){tick, v, curve};
}

/* the straight points in a->pt within tol of the line through the ones
 * kept around them taken out (a jump's and a bend's kept) */
static void thin(AUTO *a, double tol) {
  if (a->n < 3) {
    return;
  }
  size_t out = 1, anchor = 0;
  for (size_t j = 1; j + 1 < a->n; j++) {
    const PT *p0 = &a->pt[anchor], *pn = &a->pt[j + 1];
    int keep = p0->curve != 0 || a->pt[j].curve != 0 ||
               a->pt[j].tick == p0->tick || a->pt[j].tick == pn->tick ||
               j - anchor > 256;
    for (size_t m = anchor + 1; !keep && m <= j; m++) {
      const PT *q = &a->pt[m];
      const double x =
          (double)(q->tick - p0->tick) / (double)(pn->tick - p0->tick);
      keep = fabs(p0->v + (pn->v - p0->v) * x - q->v) > tol;
    }
    if (keep) {
      a->pt[out++] = a->pt[j];
      anchor = j;
    }
  }
  a->pt[out++] = a->pt[a->n - 1];
  a->n = out;
}

/* clip points p (n of them) in beats [from, to] laid out in a->pt from
 * tick at, as lane l's values */
static void window(AUTO *a, const LANE *l, const FLP_APOINT *p, size_t n,
                   double from, double to, int64_t at) {
  a->n = 0;
#define TICK(x) (at + (int64_t)llround(((x) - from) * DAW_PPQN))
  push(a, at, lane_value(a, l, value_at(p, n, from)), 0);
  /* FL's straight segments straight in ours, its bends ours too */
  const int straight =
      l->conv == CONV_NORM || l->conv == CONV_PAN || l->conv == CONV_TEMPO;
  const int bends = l->conv == CONV_NORM || l->conv == CONV_PAN;
  for (size_t k = 1; k < n; k++) {
    const double x0 = p[k - 1].beat, x1 = p[k].beat;
    const double s0 = fmax(x0, from), s1 = fmin(x1, to);
    if (s1 < s0 || (s1 == s0 && x1 > x0) || s0 >= to) {
      continue;
    }
    const float va = lane_value(a, l, p[k - 1].value),
                vb = lane_value(a, l, p[k].value);
    const uint16_t type = p[k].type;
    if (x1 == x0) { /* a jump */
      push(a, TICK(x1), vb, 0);
      continue;
    }
    if (type == FLP_SHAPE_HOLD) {
      push(a, TICK(s1), lane_value(a, l, value_at(p, n, s0)), 0);
      if (s1 == x1) {
        push(a, TICK(s1), vb, 0);
      }
      continue;
    }
    const int whole = s0 == x0 && s1 == x1;
    const int linear = type == FLP_SHAPE_SINGLE && p[k].tension == 0;
    if (whole && straight &&
        (linear ||
         (bends && (type == FLP_SHAPE_SINGLE || type == FLP_SHAPE_DOUBLE)))) {
      const float c = linear ? 0 : bend_of(p[k].tension);
      if (a->n) {
        a->pt[a->n - 1].curve = c;
      }
      if (type == FLP_SHAPE_DOUBLE && !linear) {
        push(a, TICK((x0 + x1) / 2), (va + vb) / 2, -c);
      }
      push(a, TICK(x1), vb, 0);
      continue;
    }
    for (int i = 1; i <= SAMPLES; i++) {
      const double x = s0 + (s1 - s0) * i / SAMPLES;
      /* a short segment's samples closer than a tick: one there (a jump
       * is only FL's own) */
      if (i < SAMPLES && a->n && a->pt[a->n - 1].tick == TICK(x)) {
        continue;
      }
      push(a, TICK(x), lane_value(a, l, value_at(p, n, x)), 0);
    }
  }
  push(a, TICK(to), lane_value(a, l, value_at(p, n, to)), 0);
#undef TICK
  thin(a, l->conv == CONV_TEMPO ? TEMPO_TOLERANCE : TOLERANCE);
}

/* a->pt onto lane l over [first, last tick]: the value held before it a
 * jump into it */
static void lay(AUTO *a, const LANE *l) {
  if (!a->n || a->d->failed) {
    return;
  }
  DAW_ENVELOPE *e = l->e;
  const int64_t from = a->pt[0].tick, to = a->pt[a->n - 1].tick;
  const double held = e->n_points ? daw_env_at(e, from) : static_value(l);
  daw_env_clear(e, from, to + 1);
  const int jump = a->n > 1 && a->pt[1].tick == from;
  if (held >= 0 && !jump && (float)held != a->pt[0].v &&
      daw_env_insert(e, from, (float)held) < 0) {
    daw_flp_failed(a->b);
    return;
  }
  for (size_t i = 0; i < a->n; i++) {
    const int at = daw_env_insert(e, a->pt[i].tick, a->pt[i].v);
    if (at < 0) {
      daw_flp_failed(a->b);
      return;
    }
    e->points[at].curve = a->pt[i].curve;
  }
}

/* --- clips ---------------------------------------------------------------- */

static int item_cmp(const void *x, const void *y) {
  const FLP_ITEM *a = *(const FLP_ITEM *const *)x,
                 *b = *(const FLP_ITEM *const *)y;
  return a->pos < b->pos ? -1 : a->pos > b->pos;
}

/* the first arrangement's items that aren't muted, by position (malloc'd,
 * n; NULL none) */
static const FLP_ITEM **sorted_items(FLP_BUILD *b, size_t *n) {
  FLP_DOC *d = b->doc;
  *n = 0;
  const FLP_ITEM **v = d->n_items ? malloc(d->n_items * sizeof *v) : NULL;
  if (d->n_items && !v) {
    daw_flp_failed(b);
    return NULL;
  }
  for (size_t i = 0; i < d->n_items; i++) {
    if (!(d->items[i].flags & FLP_ITEM_MUTED)) {
      v[(*n)++] = &d->items[i];
    }
  }
  if (*n > 1) {
    qsort(v, *n, sizeof *v, item_cmp);
  }
  return v;
}

/* an automation item's window in its clip's beats: its start offset (an
 * f32 of beats, -1 none) and its length */
static void item_window(const FLP_BUILD *b, const FLP_ITEM *it, double *from,
                        double *to) {
  float s;
  memcpy(&s, &it->start, sizeof s);
  *from = isfinite(s) && s > 0 && s < 1e9f ? s : 0;
  *to = *from + (double)it->len / b->doc->ppq;
}

/* clip channel ch's items onto lane l */
static void clip_items(AUTO *a, const LANE *l, const FLP_CHANNEL *ch,
                       const FLP_ITEM **items, size_t n_items) {
  FLP_BUILD *b = a->b;
  for (size_t i = 0; i < n_items && !a->d->failed; i++) {
    const FLP_ITEM *it = items[i];
    if (it->item != ch->num || !it->len) {
      continue;
    }
    double from, to;
    item_window(b, it, &from, &to);
    window(a, l, ch->points, ch->n_points, from, to, daw_flp_tick(b, it->pos));
    lay(a, l);
  }
}

FLP_TEMPO *daw_flp_tempo_auto(FLP_BUILD *b, size_t *n) {
  FLP_DOC *d = b->doc;
  AUTO a = {.b = b, .d = d};
  *n = 0;
  FLP_TEMPO *ev = NULL;
  size_t cap = 0, n_items = 0;
  const FLP_ITEM **items = NULL;
  int any = 0;
  for (size_t r = 0; r < d->n_remotes && !d->failed; r++) {
    const TARGET tg = decode(d->remotes[r].target);
    const FLP_CHANNEL *ch = daw_flp_channel(d, d->remotes[r].chan);
    if (tg.kind != T_MAIN || tg.param != 5 || !ch || !ch->n_points ||
        ch->type != FLP_AUTOMATION) {
      continue;
    }
    if (!any++) {
      items = sorted_items(b, &n_items);
    }
    LANE l = {.conv = CONV_TEMPO};
    for (size_t i = 0; i < n_items && !d->failed; i++) {
      const FLP_ITEM *it = items[i];
      if (it->item != ch->num || !it->len) {
        continue;
      }
      double from, to;
      item_window(b, it, &from, &to);
      window(&a, &l, ch->points, ch->n_points, from, to,
             daw_flp_tick(b, it->pos));
      for (size_t k = 0; k < a.n; k++) {
        if (!daw_flp_grow(&ev, &cap, *n, sizeof *ev)) {
          daw_flp_failed(b);
          break;
        }
        const PT *q = &a.pt[k];
        /* a ramp to the next point, unless it's a jump or the last */
        const int ramp =
            k + 1 < a.n && a.pt[k + 1].tick > q->tick && a.pt[k + 1].v != q->v;
        ev[(*n)++] = (FLP_TEMPO){q->tick, q->v, ramp};
      }
    }
  }
  free(items);
  free(a.pt);
  if (d->failed) {
    free(ev);
    *n = 0;
    return NULL;
  }
  return ev;
}

/* --- patterns' values --------------------------------------------------- */

/* a pattern's raw value as FL's 0..1 of the control lane l moves; -1 not
 * known (a plugin's: its units aren't said) */
static double raw_value(const LANE *l, uint32_t target, int32_t raw) {
  const TARGET tg = decode(target);
  switch (l->conv) {
  case CONV_CHAN_VOL:
    return raw / 12800.0;
  case CONV_FADER:
  case CONV_SEND:
    return raw / 16000.0;
  case CONV_PAN: /* a channel's 0..12800, an insert's -6400..6400 */
    return tg.kind == T_CHAN ? raw / 12800.0 : (raw + 6400) / 12800.0;
  default:
    return -1;
  }
}

/* a value from tick on, held: a jump from what the lane holds there */
static void step(AUTO *a, const LANE *l, int64_t tick, float v) {
  DAW_ENVELOPE *e = l->e;
  daw_env_clear(e, tick, tick + 1);
  const double held = e->n_points ? daw_env_at(e, tick) : static_value(l);
  if (held >= 0 && (float)held != v &&
      daw_env_insert(e, tick, (float)held) < 0) {
    daw_flp_failed(a->b);
    return;
  }
  if (daw_env_insert(e, tick, v) < 0) {
    daw_flp_failed(a->b);
  }
}

static int pauto_cmp(const void *x, const void *y) {
  const FLP_PAUTO *a = x, *b = y;
  return a->pos < b->pos ? -1 : a->pos > b->pos;
}

/* a target's lane, looked up once (ok 0: none, reported once) */
typedef struct {
  uint32_t target;
  int ok;
  LANE l[LANES];
} CACHED;

static void pattern_values(AUTO *a, const FLP_ITEM **items, size_t n_items) {
  FLP_BUILD *b = a->b;
  FLP_DOC *d = a->d;
  CACHED *cache = NULL;
  size_t n_cache = 0, cap_cache = 0;
  for (size_t i = 0; i < n_items && !d->failed; i++) {
    const FLP_ITEM *it = items[i];
    if (it->item < FLP_PATTERN_BASE) {
      continue;
    }
    FLP_PATTERN *pat = NULL;
    for (size_t k = 0; k < d->n_pat && !pat; k++) {
      pat = d->pat[k].num == it->item - FLP_PATTERN_BASE ? &d->pat[k] : NULL;
    }
    if (!pat || !pat->n_autos) {
      continue;
    }
    qsort(pat->autos, pat->n_autos, sizeof *pat->autos, pauto_cmp);
    const uint32_t so = it->start == 0xffffffffu ? 0 : it->start;
    for (size_t k = 0; k < pat->n_autos && !d->failed; k++) {
      const FLP_PAUTO *v = &pat->autos[k];
      if (v->pos < so || v->pos - so >= it->len) {
        continue;
      }
      CACHED *c = NULL;
      for (size_t m = 0; m < n_cache && !c; m++) {
        c = cache[m].target == v->target ? &cache[m] : NULL;
      }
      if (!c) {
        if (!daw_flp_grow(&cache, &cap_cache, n_cache, sizeof *cache)) {
          daw_flp_failed(b);
          break;
        }
        c = &cache[n_cache++];
        c->target = v->target;
        const TARGET tg = decode(v->target);
        if (tg.kind == T_MAIN && tg.param == 5) {
          left_out(a, "the tempo in a pattern");
          c->ok = 0;
        } else if (tg.kind == T_INS_SLOT) {
          left_out(a, "a mixer slot's value in a pattern (its units "
                      "unknown)");
          c->ok = 0;
        } else {
          c->ok = lane_of(a, v->target, c->l) == 1;
          if (c->ok && raw_value(&c->l[0], v->target, 0) < 0) {
            left_out(a, "a plugin's parameter in a pattern (its units "
                        "unknown)");
            c->ok = 0;
          }
        }
      }
      if (c->ok) {
        step(a, &c->l[0], daw_flp_tick(b, (uint64_t)it->pos + (v->pos - so)),
             lane_value(a, &c->l[0], raw_value(&c->l[0], v->target, v->value)));
      }
    }
  }
  free(cache);
}

/* --- the whole -------------------------------------------------------- */

void daw_flp_target_owner(uint32_t target, int *chan, int *ins) {
  const TARGET tg = decode(target);
  *chan = tg.kind == T_CHAN || tg.kind == T_CHAN_PLUGIN ? tg.num : -1;
  *ins = tg.kind == T_INS || tg.kind == T_INS_SLOT || tg.kind == T_INS_ROUTE ||
                 tg.kind == T_INS_PLUGIN
             ? tg.num
             : -1;
}

int daw_flp_slot_automated(const FLP_BUILD *b, int ins, int slot) {
  const FLP_DOC *d = b->doc;
  int bits = 0;
  for (size_t r = 0; r < d->n_remotes; r++) {
    const TARGET tg = decode(d->remotes[r].target);
    const FLP_CHANNEL *ch = daw_flp_channel(d, d->remotes[r].chan);
    if (tg.kind != T_INS_SLOT || tg.num != ins || tg.slot != slot ||
        tg.param > 1 || !ch || ch->type != FLP_AUTOMATION || !ch->n_points) {
      continue;
    }
    for (size_t i = 0; i < d->n_items; i++) {
      if (d->items[i].item == ch->num && d->items[i].len &&
          !(d->items[i].flags & FLP_ITEM_MUTED)) {
        bits |= 1 << tg.param;
        break;
      }
    }
  }
  return bits;
}

void daw_flp_automation(FLP_BUILD *b) {
  FLP_DOC *d = b->doc;
  AUTO a = {.b = b, .d = d};
  size_t n_items = 0, clips = 0, placed = 0, tempo = 0;
  const FLP_ITEM **items = sorted_items(b, &n_items);
  size_t on_list = 0;
  for (size_t i = 0; i < d->n_ch; i++) {
    if (d->ch[i].type != FLP_AUTOMATION) {
      continue;
    }
    clips++;
    for (size_t k = 0; k < n_items; k++) {
      if (items[k]->item == d->ch[i].num) {
        on_list++;
        break;
      }
    }
  }
  for (size_t r = 0; r < d->n_remotes && !d->failed; r++) {
    const FLP_CHANNEL *ch = daw_flp_channel(d, d->remotes[r].chan);
    if (!ch || ch->type != FLP_AUTOMATION || !ch->n_points) {
      continue;
    }
    size_t on = 0;
    for (size_t i = 0; i < n_items; i++) {
      on += items[i]->item == ch->num;
    }
    if (!on) {
      continue; /* never placed: nothing moves */
    }
    const TARGET tg = decode(d->remotes[r].target);
    if (tg.kind == T_MAIN && tg.param == 5) {
      placed++;
      tempo++; /* the tempo map's, made before the tracks */
      continue;
    }
    LANE l[LANES];
    const int n = lane_of(&a, d->remotes[r].target, l);
    for (int k = 0; k < n; k++) {
      clip_items(&a, &l[k], ch, items, n_items);
    }
    placed += n > 0;
  }
  pattern_values(&a, items, n_items);
  /* the lanes that came of it (FL lists a target more than once) */
  size_t lanes = 0;
  for (size_t i = 0; i < b->p->n_tracks; i++) {
    for (size_t k = 0; k < b->p->tracks[i]->n_envs; k++) {
      lanes += b->p->tracks[i]->envs[k]->n_points > 0;
    }
  }
  lanes += tempo > 0;
  if (clips) {
    daw_flp_report(d,
                   "%zu automation clip%s (%zu on the playlist): %zu "
                   "lane%s",
                   clips, clips == 1 ? "" : "s", on_list, lanes,
                   lanes == 1 ? "" : "s");
  }
  if (placed) {
    daw_flp_report(d, "automation curves: FL's tension guessed (a power "
                      "bend; smooth as a cosine)");
  }
  if (a.clipped) {
    daw_flp_report(d,
                   "%zu automation point%s above our faders' +6 dB: "
                   "clipped",
                   a.clipped, a.clipped == 1 ? "" : "s");
  }
  free(items);
  free(a.pt);
  free(a.own);
}
