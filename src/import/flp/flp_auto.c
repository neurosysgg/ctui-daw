/* An FL project's automation onto the tracks' lanes (fl3; the calls made,
 * notes/flp.md "fl3"):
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

/* a target's id (notes/flp.md; DawVert's auto.py the map, FL
 * 2025's mixer ids as fl2's init values) */
static TARGET decode(uint32_t id) {
  const uint32_t hi = id >> 16;
  const uint32_t lo = id & 0xffff;
  TARGET target = {T_NONE, 0, 0, 0};

  if (hi >> 13 == 0) {
    target.num = (int)(hi & 0x0fff);
    if (lo >> 13 == 4 && lo >> 8 > 127) {
      target.kind = T_CHAN_PLUGIN;
      target.param = lo - PLUGIN_BIT;
    }

    else if (lo >> 8 == 0) {
      target.kind = T_CHAN;
      target.param = lo & 0xff;
    }

    return target;
  }

  if (hi >> 12 == 7 || hi >> 13 == 1) {
    const int fl25 = hi >> 12 == 7;
    target.num = fl25 ? (int)((hi & 0xfff) >> 6) : (int)(hi >> 6) - 128;
    target.slot = (int)(hi & (fl25 ? 0x3f : 0xf));

    if (lo & PLUGIN_BIT) {
      target.kind = T_INS_PLUGIN;
      target.param = lo - PLUGIN_BIT;
    }

    else if (fl25) {
      target.kind = lo >> 8 == 0x20      ? T_INS_ROUTE
                    : lo >> 8 != 0x1f    ? T_NONE
                    : (lo & 0xff) < 0xc0 ? T_INS_SLOT
                                         : T_INS;
      target.param = lo & 0xff;
    }

    else {
      const uint32_t byte = lo & 0xff;
      const uint32_t grp = byte >> 6;

      target.kind = grp == 0 ? T_INS_SLOT : grp == 3 ? T_INS : T_INS_ROUTE;
      target.param = grp == 1   ? (byte & 0x3f)
                     : grp == 2 ? (byte & 0x3f) + 64
                                : byte;
    }

    if (target.num < 0) {
      target.kind = T_NONE;
    }

    return target;
  }

  if (hi >> 13 == 2) {
    target.kind = T_MAIN;
    target.param = lo & 0x0fff;
  }

  return target;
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
  double (*plain)(double value);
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

static double gain_db(double gain) {
  return gain > 0 ? 20 * log10(gain) : -INFINITY;
}

/* FL's `value` (0..1) as the lane's (0..1 of its travel), a tempo's in
 * BPM */
static float lane_value(AUTO *lane, const LANE *one_lane, double value) {
  double db;
  switch (one_lane->conv) {
  case CONV_CHAN_VOL:
    db = gain_db(daw_flp_channel_gain((int32_t)lround(fmax(value, 0) * 12800)));
    break;
  case CONV_FADER:
  case CONV_SEND:
    db = gain_db(daw_flp_fader((int32_t)lround(fmax(value, 0) * 16000)));
    break;
  case CONV_PAN:
    return (float)daw_param_to_norm(&daw_mixer_params[DAW_MIXER_PAN],
                                    (float)(fmin(fmax(value, 0), 1) * 2 - 1));
  case CONV_TEMPO:
    return (float)(TEMPO_LOW + TEMPO_SPAN * value);
  case CONV_PLAIN:
    return (float)daw_param_to_norm(
        one_lane->info, (float)one_lane->plain(fmin(fmax(value, 0), 1)));
  case CONV_SLOT: {
    value = fmin(fmax(value, 0), 1);
    const int on = value >= 0.5;
    const double gain = one_lane->part  ? (one_lane->dry ? 1 - value : value)
                        : one_lane->dry ? (on ? 1 - one_lane->mix : 1)
                                        : (on ? one_lane->mix : 0);

    db = gain_db(gain);
    return (float)daw_param_to_norm(
        one_lane->info,
        (float)(isfinite(db)
                    ? fmin(fmax(db, one_lane->info->min), one_lane->info->max)
                    : one_lane->info->min));
  }

  default:
    return (float)fmin(fmax(value, 0), 1);
  }

  db += one_lane->offset;
  const DAW_PARAM_INFO *info = daw_mixer_param(
      one_lane->conv == CONV_SEND ? DAW_MIXER_SEND : DAW_MIXER_VOLUME);

  if (db > info->max + 1e-6) {
    lane->clipped++;
    db = info->max;
  }

  db = isfinite(db) && db > info->min ? db : info->min;
  return (float)daw_param_to_norm(info, (float)db);
}

/* the lane's value before anything moves it (the knob's own), -1 not
 * known */
static float static_value(const LANE *lane) {
  const DAW_MIXER *mixer = &lane->t->chain.mixer;
  if (lane->e->kind != DAW_AUTO_MIXER) {
    return -1;
  }

  if (lane->e->param == DAW_MIXER_PAN) {
    return (float)daw_param_to_norm(&daw_mixer_params[DAW_MIXER_PAN],
                                    mixer->pan);
  }

  const DAW_PARAM_INFO *info = daw_mixer_param(lane->e->param);
  const double volume = lane->e->param == DAW_MIXER_VOLUME
                            ? mixer->volume
                            : mixer->send[lane->e->param - DAW_MIXER_SEND];
  const double db = gain_db(volume);

  return (float)daw_param_to_norm(
      info,
      (float)(isfinite(db) ? fmin(fmax(db, info->min), info->max) : info->min));
}

/* whether part may move what key's lanes move: the first part asking
 * does (0: another did first, clash its report's line) */
static int own(AUTO *lane, const void *key, int part, const char *clash) {
  for (size_t i = 0; i < lane->n_own; i++) {
    if (lane->own[i].key == key) {
      if (lane->own[i].part != part) {
        daw_flp_report(lane->d, "%s", clash);
        return 0;
      }

      return 1;
    }
  }

  if (!daw_flp_grow(&lane->own, &lane->cap_own, lane->n_own,
                    sizeof *lane->own)) {
    daw_flp_failed(lane->b);
    return 0;
  }

  lane->own[lane->n_own++] = (OWNER){key, part};
  return 1;
}

/* whether part may move `track`'s volume lane */
static int own_volume(AUTO *lane, const DAW_TRACK *track, int part) {
  char clash[160];
  snprintf(clash, sizeof clash,
           "%s: its channel's volume, its fader or its route automated "
           "together: the first kept",
           track->name);
  return own(lane, track, part, clash);
}

/* the channel's index whose number is num, -1 none */
static int chan_index(const FLP_DOC *doc, int num) {
  const FLP_CHANNEL *channel = daw_flp_channel(doc, num);
  return channel ? (int)(channel - doc->ch) : -1;
}

/* the static dB of insert i's fader and of its route into its parent;
 * its one channel's knob (flattened), else 0 dB */
static double fader_db(const FLP_DOC *doc, int i) {
  return gain_db(daw_flp_fader(doc->ins[i].volume));
}
static double route_db(const FLP_BUILD *build, int i) {
  const FLP_PLACED *placed = &build->placed[i];
  return i > 0 && placed->ret < 0
             ? gain_db(daw_flp_fader(build->doc->ins[i].level[placed->parent]))
             : 0;
}
static double flat_db(const FLP_BUILD *build, int i) {
  const int flat = build->placed[i].flat;
  return flat >= 0 ? gain_db(daw_flp_channel_gain(build->doc->ch[flat].volume))
                   : 0;
}

/* the insert a flattened channel's is (-1 none) */
static int flat_insert(const FLP_BUILD *build, int ch) {
  for (int i = 1; build->placed && i < build->doc->n_ins; i++) {
    if (build->placed[i].flat == ch) {
      return i;
    }
  }

  return -1;
}

static int make_lane(AUTO *lane, LANE *one_lane, DAW_TRACK *track,
                     DAW_AUTO_KIND kind, uint32_t device, uint32_t param,
                     CONV conv, double offset) {
  *one_lane = (LANE){0};
  one_lane->t = track;
  one_lane->conv = conv;
  one_lane->offset = offset;
  one_lane->e = daw_env_get(track, kind, device, param);

  if (!one_lane->e) {
    daw_flp_failed(lane->b);
    return 0;
  }

  return 1;
}

static void left_out(AUTO *lane, const char *what) {
  daw_flp_report(lane->d, "automation of %s: left out", what);
}

/* a channel's own parameter (DawVert's names) */
static int chan_lane(AUTO *lane, const TARGET *target, LANE *one_lane) {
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
  FLP_BUILD *build = lane->b;
  const int at = chan_index(lane->d, target->num);
  DAW_TRACK *track = at >= 0 ? build->track[at] : NULL;

  if (target->param > DAW_MIXER_PAN) {
    left_out(lane, target->param < sizeof NAMES / sizeof *NAMES
                       ? NAMES[target->param]
                       : "a channel's parameter not decoded here");
    return 0;
  }

  if (!track) {
    left_out(lane, at >= 0 && lane->d->ch[at].type == FLP_LAYER
                       ? "a layer's volume or pan"
                       : "a channel with no track");
    return 0;
  }

  const int ins = flat_insert(build, at);
  if (target->param == 1) {
    if (ins >= 0 && lane->d->ins[ins].pan != FLP_UNSET &&
        lane->d->ins[ins].pan) {
      daw_flp_report(lane->d,
                     "%s: its channel's pan automated, its insert's "
                     "set: the channel's",
                     track->name);
    }

    return make_lane(lane, one_lane, track, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN,
                     CONV_PAN, 0);
  }

  if (!own_volume(lane, track, 1)) {
    return 0;
  }

  const double off =
      ins >= 0 ? fader_db(lane->d, ins) + route_db(build, ins) : 0;
  return make_lane(lane, one_lane, track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME,
                   CONV_CHAN_VOL, off);
}

/* a plugin's parameter: on its device by FL's index -- one of FL's own
 * made ours (flp_fx.c) on the parameter it became */
static int plugin_lane(AUTO *lane, DAW_TRACK *track, DAW_DEVICE *device,
                       uint32_t param, LANE *one_lane) {
  if (!track || !device) {
    left_out(lane, "a plugin's parameter where no plugin was made");
    return 0;
  }

  FLP_FXPARAM fx;
  const int native = daw_flp_fx_param(lane->b, device, param, &fx);

  if (native == 0) {
    left_out(lane, daw_flp_native_kind(lane->b, device) == FLP_NATIVE_KHS
                       ? "a Kilohearts plugin made ours: its parameters' "
                         "automation (their order unknown)"
                       : "an effect made ours: a parameter not mapped onto "
                         "ours");
    return 0;
  }

  if (native > 0) {
    if (!make_lane(lane, one_lane, track, DAW_AUTO_DEVICE, fx.dev->id, fx.param,
                   CONV_PLAIN, 0)) {
      return 0;
    }

    one_lane->plain = fx.plain;
    one_lane->info = &fx.dev->type->params[fx.param];
    return 1;
  }

  return make_lane(lane, one_lane, track, DAW_AUTO_DEVICE, device->id, param,
                   CONV_NORM, 0);
}

/* a slot's on switch or mix: its Utilities' gains (lanes made, 0 none) */
static int slot_lanes(AUTO *lane, const TARGET *target, LANE *one_lane) {
  const int i = target->num;
  const int slot = target->slot;
  const FLP_PLACED *placed = &lane->b->placed[i];
  DAW_DEVICE *uw = slot < FLP_SLOTS ? placed->wet[slot] : NULL;
  DAW_DEVICE *ud = slot < FLP_SLOTS ? placed->dry[slot] : NULL;

  if (target->param == 1 && !uw && slot < FLP_SLOTS &&
      lane->d->ins[i].slot[slot].on == 0) {
    left_out(lane, "a mixer slot's mix while it's switched off (FL plays it "
                   "dry)");
    return 0;
  }

  if (target->param > 1 || !uw || !ud) {
    left_out(lane, target->param == 0 ? "a mixer slot's on switch"
                   : target->param == 1
                       ? "a mixer slot's mix"
                       : "a mixer slot's control not decoded here");
    return 0;
  }

  char clash[160];
  snprintf(clash, sizeof clash,
           "%s: a slot's on switch and its mix automated together: the "
           "first kept",
           placed->track->name);
  const int part = target->param == 1;

  if (!own(lane, uw, part, clash)) {
    return 0;
  }

  const int32_t raw = lane->d->ins[i].slot[slot].mix;
  const double mix = raw == FLP_UNSET ? 1 : fmin(fmax(raw / 12800.0, 0), 1);

  for (int w = 0; w < 2; w++) {
    DAW_DEVICE *device = w ? ud : uw;
    const int at = daw_param_index(device->type, "gain");

    if (at < 0 || !make_lane(lane, &one_lane[w], placed->track, DAW_AUTO_DEVICE,
                             device->id, (uint32_t)at, CONV_SLOT, 0)) {
      return 0;
    }

    one_lane[w].info = &device->type->params[at];
    one_lane[w].part = part;
    one_lane[w].dry = w;
    one_lane[w].mix = mix;
  }

  return 2;
}

/* insert i's lanes (made, 0 none) */
static int ins_lane(AUTO *lane, const TARGET *target, LANE *one_lane) {
  FLP_BUILD *build = lane->b;
  FLP_DOC *doc = lane->d;
  const int i = target->num;

  if (!build->placed || i >= doc->n_ins) {
    left_out(lane, "an insert not in the file");
    return 0;
  }

  if (i == 0) {
    left_out(lane, "the master (no lanes on the master)");
    return 0;
  }

  const FLP_PLACED *placed = &build->placed[i];
  DAW_TRACK *track = placed->track;

  if (!track) {
    left_out(lane, "an insert nothing sounds through");
    return 0;
  }

  switch (target->kind) {
  case T_INS_PLUGIN:
    return plugin_lane(lane, track,
                       target->slot < FLP_SLOTS ? placed->slot[target->slot]
                                                : NULL,
                       target->param, one_lane);
  case T_INS_SLOT:
    return slot_lanes(lane, target, one_lane);
  case T_INS_ROUTE: {
    const int param = (int)target->param;
    if (param < doc->n_ins && build->placed[param].ret >= 0) {
      return make_lane(lane, one_lane, track, DAW_AUTO_MIXER, 0,
                       DAW_MIXER_SEND + (uint32_t)build->placed[param].ret,
                       CONV_SEND, 0);
    }

    if (param == placed->parent && placed->ret < 0 &&
        own_volume(lane, track, 3)) {
      return make_lane(lane, one_lane, track, DAW_AUTO_MIXER, 0,
                       DAW_MIXER_VOLUME, CONV_FADER,
                       fader_db(doc, i) + flat_db(build, i));
    }

    if (param != placed->parent) {
      left_out(lane, "a route that isn't a send or the insert's own");
    }

    return 0;
  }

  default:
    break;
  }

  if (target->param == 0xc0) {
    if (!own_volume(lane, track, 2)) {
      return 0;
    }

    return make_lane(lane, one_lane, track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME,
                     CONV_FADER, route_db(build, i) + flat_db(build, i));
  }

  if (target->param == 0xc1) {
    return make_lane(lane, one_lane, track, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN,
                     CONV_PAN, 0);
  }

  left_out(lane, target->param == 0xc2 ? "an insert's stereo "
                                         "separation"
                 : target->param >= 0xd0 && target->param <= 0xe2
                     ? "an insert's EQ"
                     : "an insert's "
                       "parameter not "
                       "decoded here");
  return 0;
}

/* the lanes target id moves (`one_lane`: LANES of them): how many, 0 none
 * (reported) */
static int lane_of(AUTO *lane, uint32_t id, LANE *one_lane) {
  const TARGET target = decode(id);
  FLP_BUILD *build = lane->b;

  switch (target.kind) {
  case T_CHAN:
    return chan_lane(lane, &target, one_lane);
  case T_CHAN_PLUGIN: {
    const int at = chan_index(lane->d, target.num);
    return plugin_lane(lane, at >= 0 ? build->track[at] : NULL,
                       at >= 0 ? build->inst[at] : NULL, target.param,
                       one_lane);
  }

  case T_INS:
  case T_INS_SLOT:
  case T_INS_ROUTE:
  case T_INS_PLUGIN:
    return ins_lane(lane, &target, one_lane);
  case T_MAIN:
    if (target.param != 5) {
      left_out(lane, target.param == 0
                         ? "the main volume (no lanes on the master)"
                     : target.param == 2 ? "the main pitch"
                     : target.param == 1 ? "the main swing"
                                         : "a main control not decoded here");
    }

    return 0; /* the tempo's: daw_flp_tempo_auto */
  default:
    left_out(lane, "a target not decoded here");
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
static double value_at(const FLP_APOINT *point, size_t count, double x) {
  if (x <= point[0].beat) {
    return point[0].value;
  }

  if (x >= point[count - 1].beat) {
    return point[count - 1].value;
  }

  size_t idx = 1;
  while (point[idx].beat <= x) {
    idx++;
  }

  const double len = point[idx].beat - point[idx - 1].beat;
  const double s = len > 0 ? shape(point[idx].type, point[idx].tension,
                                   (x - point[idx - 1].beat) / len)
                           : 1;
  return point[idx - 1].value + (point[idx].value - point[idx - 1].value) * s;
}

/* --- a window of points ----------------------------------------------------
 */

/* a point after the others: two at one tick at most (the last replaced),
 * the same twice once */
static void push(AUTO *lane, int64_t tick, float value, float curve) {
  if (lane->n && lane->pt[lane->n - 1].tick == tick &&
      lane->pt[lane->n - 1].v == value) {
    return;
  }

  if (lane->n >= 2 && lane->pt[lane->n - 1].tick == tick &&
      lane->pt[lane->n - 2].tick == tick) {
    lane->pt[lane->n - 1] = (PT){tick, value, curve};
    return;
  }

  if (!daw_flp_grow(&lane->pt, &lane->cap, lane->n, sizeof *lane->pt)) {
    daw_flp_failed(lane->b);
    return;
  }

  lane->pt[lane->n++] = (PT){tick, value, curve};
}

/* the straight points in a->pt within `tolerance` of the line through the ones
 * kept around them taken out (a jump's and a bend's kept) */
static void thin(AUTO *lane, double tolerance) {
  if (lane->n < 3) {
    return;
  }

  size_t out = 1;
  size_t anchor = 0;

  for (size_t j = 1; j + 1 < lane->n; j++) {
    const PT *p0 = &lane->pt[anchor];
    const PT *pn = &lane->pt[j + 1];
    int keep = p0->curve != 0 || lane->pt[j].curve != 0 ||
               lane->pt[j].tick == p0->tick || lane->pt[j].tick == pn->tick ||
               j - anchor > 256;

    for (size_t count = anchor + 1; !keep && count <= j; count++) {
      const PT *q = &lane->pt[count];
      const double x =
          (double)(q->tick - p0->tick) / (double)(pn->tick - p0->tick);

      keep = fabs(p0->v + (pn->v - p0->v) * x - q->v) > tolerance;
    }

    if (keep) {
      lane->pt[out++] = lane->pt[j];
      anchor = j;
    }
  }

  lane->pt[out++] = lane->pt[lane->n - 1];
  lane->n = out;
}

/* clip points `point` (`count` of them) in beats [from, to] laid out in a->pt
 * from tick at, as lane `one_lane`'s values */
static void window(AUTO *lane, const LANE *one_lane, const FLP_APOINT *point,
                   size_t count, double from, double to, int64_t at) {
  lane->n = 0;
#define TICK(beat) (at + (int64_t)llround(((beat) - from) * DAW_PPQN))
  push(lane, at, lane_value(lane, one_lane, value_at(point, count, from)), 0);
  /* FL's straight segments straight in ours, its bends ours too */
  const int straight = one_lane->conv == CONV_NORM ||
                       one_lane->conv == CONV_PAN ||
                       one_lane->conv == CONV_TEMPO;
  const int bends = one_lane->conv == CONV_NORM || one_lane->conv == CONV_PAN;

  for (size_t k = 1; k < count; k++) {
    const double x0 = point[k - 1].beat;
    const double x1 = point[k].beat;
    const double s0 = fmax(x0, from);
    const double s1 = fmin(x1, to);

    if (s1 < s0 || (s1 == s0 && x1 > x0) || s0 >= to) {
      continue;
    }

    const float va = lane_value(lane, one_lane, point[k - 1].value);
    const float vb = lane_value(lane, one_lane, point[k].value);
    const uint16_t type = point[k].type;

    if (x1 == x0) {
      /* a jump */
      push(lane, TICK(x1), vb, 0);
      continue;
    }

    if (type == FLP_SHAPE_HOLD) {
      push(lane, TICK(s1),
           lane_value(lane, one_lane, value_at(point, count, s0)), 0);
      if (s1 == x1) {
        push(lane, TICK(s1), vb, 0);
      }

      continue;
    }

    const int whole = s0 == x0 && s1 == x1;
    const int linear = type == FLP_SHAPE_SINGLE && point[k].tension == 0;

    if (whole && straight &&
        (linear ||
         (bends && (type == FLP_SHAPE_SINGLE || type == FLP_SHAPE_DOUBLE)))) {
      const float c = linear ? 0 : bend_of(point[k].tension);
      if (lane->n) {
        lane->pt[lane->n - 1].curve = c;
      }

      if (type == FLP_SHAPE_DOUBLE && !linear) {
        push(lane, TICK((x0 + x1) / 2), (va + vb) / 2, -c);
      }

      push(lane, TICK(x1), vb, 0);
      continue;
    }

    for (int i = 1; i <= SAMPLES; i++) {
      const double x = s0 + (s1 - s0) * i / SAMPLES;
      /* a short segment's samples closer than a tick: one there (a jump
       * is only FL's own) */
      if (i < SAMPLES && lane->n && lane->pt[lane->n - 1].tick == TICK(x)) {
        continue;
      }

      push(lane, TICK(x), lane_value(lane, one_lane, value_at(point, count, x)),
           0);
    }
  }

  push(lane, TICK(to), lane_value(lane, one_lane, value_at(point, count, to)),
       0);
#undef TICK
  thin(lane, one_lane->conv == CONV_TEMPO ? TEMPO_TOLERANCE : TOLERANCE);
}

/* a->pt onto lane `one_lane` over [first, last tick]: the value held before
 * it a jump into it */
static void lay(AUTO *lane, const LANE *one_lane) {
  if (!lane->n || lane->d->failed) {
    return;
  }

  DAW_ENVELOPE *env = one_lane->e;
  const int64_t from = lane->pt[0].tick;
  const int64_t to = lane->pt[lane->n - 1].tick;
  const double held =
      env->n_points ? daw_env_at(env, from) : static_value(one_lane);
  daw_env_clear(env, from, to + 1);
  const int jump = lane->n > 1 && lane->pt[1].tick == from;

  if (held >= 0 && !jump && (float)held != lane->pt[0].v &&
      daw_env_insert(env, from, (float)held) < 0) {
    daw_flp_failed(lane->b);
    return;
  }

  for (size_t i = 0; i < lane->n; i++) {
    const int at = daw_env_insert(env, lane->pt[i].tick, lane->pt[i].v);
    if (at < 0) {
      daw_flp_failed(lane->b);
      return;
    }

    env->points[at].curve = lane->pt[i].curve;
  }
}

/* --- clips ---------------------------------------------------------------- */

static int item_cmp(const void *x, const void *y) {
  const FLP_ITEM *a = *(const FLP_ITEM *const *)x;
  const FLP_ITEM *b = *(const FLP_ITEM *const *)y;
  return a->pos < b->pos ? -1 : a->pos > b->pos;
}

/* the first arrangement's items that aren't muted, by position (malloc'd,
 * `count`; NULL none) */
static const FLP_ITEM **sorted_items(FLP_BUILD *build, size_t *count) {
  FLP_DOC *doc = build->doc;
  *count = 0;
  const FLP_ITEM **items =
      doc->n_items ? malloc(doc->n_items * sizeof *items) : NULL;

  if (doc->n_items && !items) {
    daw_flp_failed(build);
    return NULL;
  }

  for (size_t i = 0; i < doc->n_items; i++) {
    if (!(doc->items[i].flags & FLP_ITEM_MUTED)) {
      items[(*count)++] = &doc->items[i];
    }
  }

  if (*count > 1) {
    qsort(items, *count, sizeof *items, item_cmp);
  }

  return items;
}

/* an automation item's window in its clip's beats: its start offset (an
 * f32 of beats, -1 none) and its length */
static void item_window(const FLP_BUILD *build, const FLP_ITEM *item,
                        double *from, double *to) {
  float s;
  memcpy(&s, &item->start, sizeof s);
  *from = isfinite(s) && s > 0 && s < 1e9f ? s : 0;
  *to = *from + (double)item->len / build->doc->ppq;
}

/* clip channel `channel`'s items onto lane `one_lane` */
static void clip_items(AUTO *lane, const LANE *one_lane,
                       const FLP_CHANNEL *channel, const FLP_ITEM **items,
                       size_t n_items) {
  FLP_BUILD *build = lane->b;
  for (size_t i = 0; i < n_items && !lane->d->failed; i++) {
    const FLP_ITEM *item = items[i];
    if (item->item != channel->num || !item->len) {
      continue;
    }

    double from;
    double to;
    item_window(build, item, &from, &to);
    window(lane, one_lane, channel->points, channel->n_points, from, to,
           daw_flp_tick(build, item->pos));
    lay(lane, one_lane);
  }
}

FLP_TEMPO *daw_flp_tempo_auto(FLP_BUILD *build, size_t *count) {
  FLP_DOC *doc = build->doc;
  AUTO lane = {.b = build, .d = doc};
  *count = 0;
  FLP_TEMPO *ev = NULL;
  size_t cap = 0;
  size_t n_items = 0;
  const FLP_ITEM **items = NULL;
  int any = 0;

  for (size_t r = 0; r < doc->n_remotes && !doc->failed; r++) {
    const TARGET target = decode(doc->remotes[r].target);
    const FLP_CHANNEL *channel = daw_flp_channel(doc, doc->remotes[r].chan);

    if (target.kind != T_MAIN || target.param != 5 || !channel ||
        !channel->n_points || channel->type != FLP_AUTOMATION) {
      continue;
    }

    if (!any++) {
      items = sorted_items(build, &n_items);
    }

    LANE one_lane = {.conv = CONV_TEMPO};
    for (size_t i = 0; i < n_items && !doc->failed; i++) {
      const FLP_ITEM *item = items[i];
      if (item->item != channel->num || !item->len) {
        continue;
      }

      double from;
      double to;
      item_window(build, item, &from, &to);
      window(&lane, &one_lane, channel->points, channel->n_points, from, to,
             daw_flp_tick(build, item->pos));

      for (size_t k = 0; k < lane.n; k++) {
        if (!daw_flp_grow(&ev, &cap, *count, sizeof *ev)) {
          daw_flp_failed(build);
          break;
        }

        const PT *q = &lane.pt[k];
        /* a ramp to the next point, unless it's a jump or the last */
        const int ramp = k + 1 < lane.n && lane.pt[k + 1].tick > q->tick &&
                         lane.pt[k + 1].v != q->v;

        ev[(*count)++] = (FLP_TEMPO){q->tick, q->v, ramp};
      }
    }
  }

  free(items);
  free(lane.pt);

  if (doc->failed) {
    free(ev);
    *count = 0;
    return NULL;
  }

  return ev;
}

/* --- patterns' values --------------------------------------------------- */

/* a pattern's raw value as FL's 0..1 of the control `lane` moves; -1 not
 * known (a plugin's: its units aren't said) */
static double raw_value(const LANE *lane, uint32_t target, int32_t raw) {
  const TARGET the_target = decode(target);
  switch (lane->conv) {
  case CONV_CHAN_VOL:
    return raw / 12800.0;
  case CONV_FADER:
  case CONV_SEND:
    return raw / 16000.0;
  case CONV_PAN: /* a channel's 0..12800, an insert's -6400..6400 */
    return the_target.kind == T_CHAN ? raw / 12800.0 : (raw + 6400) / 12800.0;
  default:
    return -1;
  }
}

/* a value from tick on, held: a jump from what the lane holds there */
static void step(AUTO *lane, const LANE *one_lane, int64_t tick, float value) {
  DAW_ENVELOPE *env = one_lane->e;
  daw_env_clear(env, tick, tick + 1);
  const double held =
      env->n_points ? daw_env_at(env, tick) : static_value(one_lane);

  if (held >= 0 && (float)held != value &&
      daw_env_insert(env, tick, (float)held) < 0) {
    daw_flp_failed(lane->b);
    return;
  }

  if (daw_env_insert(env, tick, value) < 0) {
    daw_flp_failed(lane->b);
  }
}

static int pauto_cmp(const void *x, const void *y) {
  const FLP_PAUTO *a = x;
  const FLP_PAUTO *b = y;
  return a->pos < b->pos ? -1 : a->pos > b->pos;
}

/* a target's lane, looked up once (ok 0: none, reported once) */
typedef struct {
  uint32_t target;
  int ok;
  LANE l[LANES];
} CACHED;

static void pattern_values(AUTO *lane, const FLP_ITEM **items, size_t n_items) {
  FLP_BUILD *build = lane->b;
  FLP_DOC *doc = lane->d;
  CACHED *cache = NULL;
  size_t n_cache = 0;
  size_t cap_cache = 0;

  for (size_t i = 0; i < n_items && !doc->failed; i++) {
    const FLP_ITEM *item = items[i];
    if (item->item < FLP_PATTERN_BASE) {
      continue;
    }

    FLP_PATTERN *pattern = NULL;
    for (size_t k = 0; k < doc->n_pat && !pattern; k++) {
      pattern = doc->pat[k].num == item->item - FLP_PATTERN_BASE ? &doc->pat[k]
                                                                 : NULL;
    }

    if (!pattern || !pattern->n_autos) {
      continue;
    }

    qsort(pattern->autos, pattern->n_autos, sizeof *pattern->autos, pauto_cmp);
    const uint32_t start = item->start == 0xffffffffu ? 0 : item->start;

    for (size_t k = 0; k < pattern->n_autos && !doc->failed; k++) {
      const FLP_PAUTO *recorded = &pattern->autos[k];
      if (recorded->pos < start || recorded->pos - start >= item->len) {
        continue;
      }

      CACHED *cached = NULL;
      for (size_t count = 0; count < n_cache && !cached; count++) {
        cached = cache[count].target == recorded->target ? &cache[count] : NULL;
      }

      if (!cached) {
        if (!daw_flp_grow(&cache, &cap_cache, n_cache, sizeof *cache)) {
          daw_flp_failed(build);
          break;
        }

        cached = &cache[n_cache++];
        cached->target = recorded->target;
        const TARGET target = decode(recorded->target);

        if (target.kind == T_MAIN && target.param == 5) {
          left_out(lane, "the tempo in a pattern");
          cached->ok = 0;
        }

        else if (target.kind == T_INS_SLOT) {
          left_out(lane, "a mixer slot's value in a pattern (its units "
                         "unknown)");
          cached->ok = 0;
        }

        else {
          cached->ok = lane_of(lane, recorded->target, cached->l) == 1;
          if (cached->ok && raw_value(&cached->l[0], recorded->target, 0) < 0) {
            left_out(lane, "a plugin's parameter in a pattern (its units "
                           "unknown)");
            cached->ok = 0;
          }
        }
      }

      if (cached->ok) {
        step(lane, &cached->l[0],
             daw_flp_tick(build, (uint64_t)item->pos + (recorded->pos - start)),
             lane_value(
                 lane, &cached->l[0],
                 raw_value(&cached->l[0], recorded->target, recorded->value)));
      }
    }
  }

  free(cache);
}

/* --- the whole -------------------------------------------------------- */

void daw_flp_target_owner(uint32_t target, int *chan, int *ins) {
  const TARGET the_target = decode(target);
  *chan = the_target.kind == T_CHAN || the_target.kind == T_CHAN_PLUGIN
              ? the_target.num
              : -1;
  *ins = the_target.kind == T_INS || the_target.kind == T_INS_SLOT ||
                 the_target.kind == T_INS_ROUTE ||
                 the_target.kind == T_INS_PLUGIN
             ? the_target.num
             : -1;
}

int daw_flp_slot_automated(const FLP_BUILD *build, int ins, int slot) {
  const FLP_DOC *doc = build->doc;
  int bits = 0;

  for (size_t r = 0; r < doc->n_remotes; r++) {
    const TARGET target = decode(doc->remotes[r].target);
    const FLP_CHANNEL *channel = daw_flp_channel(doc, doc->remotes[r].chan);

    if (target.kind != T_INS_SLOT || target.num != ins || target.slot != slot ||
        target.param > 1 || !channel || channel->type != FLP_AUTOMATION ||
        !channel->n_points) {
      continue;
    }

    for (size_t i = 0; i < doc->n_items; i++) {
      if (doc->items[i].item == channel->num && doc->items[i].len &&
          !(doc->items[i].flags & FLP_ITEM_MUTED)) {
        bits |= 1 << target.param;
        break;
      }
    }
  }

  return bits;
}

void daw_flp_automation(FLP_BUILD *build) {
  FLP_DOC *doc = build->doc;
  AUTO lane = {.b = build, .d = doc};
  size_t n_items = 0;
  size_t clips = 0;
  size_t placed = 0;
  size_t tempo = 0;
  const FLP_ITEM **items = sorted_items(build, &n_items);
  size_t on_list = 0;

  for (size_t i = 0; i < doc->n_ch; i++) {
    if (doc->ch[i].type != FLP_AUTOMATION) {
      continue;
    }

    clips++;
    for (size_t k = 0; k < n_items; k++) {
      if (items[k]->item == doc->ch[i].num) {
        on_list++;
        break;
      }
    }
  }

  for (size_t r = 0; r < doc->n_remotes && !doc->failed; r++) {
    const FLP_CHANNEL *channel = daw_flp_channel(doc, doc->remotes[r].chan);
    if (!channel || channel->type != FLP_AUTOMATION || !channel->n_points) {
      continue;
    }

    size_t on = 0;
    for (size_t i = 0; i < n_items; i++) {
      on += items[i]->item == channel->num;
    }

    if (!on) {
      continue; /* never placed: nothing moves */
    }

    const TARGET target = decode(doc->remotes[r].target);
    if (target.kind == T_MAIN && target.param == 5) {
      placed++;
      tempo++; /* the tempo map's, made before the tracks */
      continue;
    }

    LANE lanes[LANES];
    const int count = lane_of(&lane, doc->remotes[r].target, lanes);

    for (int k = 0; k < count; k++) {
      clip_items(&lane, &lanes[k], channel, items, n_items);
    }

    placed += count > 0;
  }

  pattern_values(&lane, items, n_items);
  /* the lanes that came of it (FL lists a target more than once) */
  size_t lanes = 0;

  for (size_t i = 0; i < build->p->n_tracks; i++) {
    for (size_t k = 0; k < build->p->tracks[i]->n_envs; k++) {
      lanes += build->p->tracks[i]->envs[k]->n_points > 0;
    }
  }

  lanes += tempo > 0;
  if (clips) {
    daw_flp_report(doc,
                   "%zu automation clip%s (%zu on the playlist): %zu "
                   "lane%s",
                   clips, clips == 1 ? "" : "s", on_list, lanes,
                   lanes == 1 ? "" : "s");
  }

  if (placed) {
    daw_flp_report(doc, "automation curves: FL's tension guessed (a power "
                        "bend; smooth as a cosine)");
  }

  if (lane.clipped) {
    daw_flp_report(doc,
                   "%zu automation point%s above our faders' +6 dB: "
                   "clipped",
                   lane.clipped, lane.clipped == 1 ? "" : "s");
  }

  free(items);
  free(lane.pt);
  free(lane.own);
}
