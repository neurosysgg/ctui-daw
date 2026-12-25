#include "khs_internal.h"

#include "engine/control.h"
#include "engine/device.h"
#include "json/buf.h"

#include <stdlib.h>
#include <string.h>

/* --- the containers (v4a) -------------------------------------------------
 */

/* the lanes a container has at most (Kilohearts' 7), a Multipass' bands
 * among them, and how deep containers nest before the rest is left
 * placeholders (the corpus: 3; ctui's JSON reads about 9) */
#define LANES 7
#define BANDS 5
#define DEPTH 6

/* a gain as the rack's (dB; what's past it reported) */
static double rack_db(DAW_KHS_BUILD *build, double gain) {
  const double d = db(gain > 0 ? gain : 0);
  if (d > 24) {
    report(build, "a gain of %.1f dB: held to the rack's +24", d);
  }

  return clamp(d, -70, 24);
}

/* where devices mixed at mix with what came in, at gain and pan, go: `chain`
 * itself at unity (unless forced), else a rack's one chain named name
 * (panned pan), the rack's own dry / wet and gain at mix and gain --
 * *wrap the rack; NULL out of memory */
static DAW_CHAIN *mixed(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                        const char *name, double mix, double gain, double pan,
                        int force, DAW_DEVICE **wrap) {
  *wrap = NULL;
  mix = clamp(mix, 0, 1);
  pan = clamp(pan, -1, 1);

  if (!force && mix == 1 && gain == 1 && pan == 0) {
    return chain;
  }

  DAW_DEVICE *rack = add(build, chain, DAW_EFFECT_RACK);
  DAW_CHAIN *other_chain = rack ? daw_rack_add_chain(rack, name) : NULL;

  if (!other_chain) {
    build->failed = 1;
    return NULL;
  }

  other_chain->mixer.pan = (float)pan;
  rack->params[DAW_RACK_MIX] = (float)(mix * 100);
  rack->params[DAW_RACK_GAIN] = (float)rack_db(build, gain);
  *wrap = rack;

  return other_chain;
}

/* --- the containers' modulations (v4b) ------------------------------------
 */

/* a snap-in made: its instance id, its model, a nested one's proxy, and
 * the device made of it (a container: its outer rack) -- what a
 * container's modulations name */
typedef struct {
  const char *id;
  const CTUI_JSON *model, *proxy;
  DAW_DEVICE *d;
} MADE;

typedef struct {
  MADE *v;
  size_t n, cap;
} MADES;

static void made_add(DAW_KHS_BUILD *build, const char *id,
                     const CTUI_JSON *module, const CTUI_JSON *proxy,
                     DAW_DEVICE *device) {
  MADES *mades = build->made_list;
  if (!mades || !id) {
    return;
  }

  if (mades->n == mades->cap) {
    const size_t cap = mades->cap ? 2 * mades->cap : 16;
    MADE *grown = realloc(mades->v, cap * sizeof *grown);

    if (!grown) {
      build->failed = 1;
      return;
    }

    mades->v = grown;
    mades->cap = cap;
  }

  mades->v[mades->n++] = (MADE){id, module, proxy, device};
}

static const MADE *made_find(const MADES *mades, const char *id) {
  for (size_t i = 0; id && i < mades->n; i++) {
    if (!strcmp(mades->v[i].id, id)) {
      return &mades->v[i];
    }
  }

  return NULL;
}

/* `device`, or the first of id inside its rack (a made module's devices round
 * it: a Utility before a saturator) */
static DAW_DEVICE *device_in(DAW_DEVICE *device, const char *id) {
  if (!device || !strcmp(device->type->id, id)) {
    return device;
  }

  for (size_t k = 0; k < device->n_chains; k++) {
    for (size_t i = 0; i < device->chains[k]->n_devices; i++) {
      DAW_DEVICE *in = device_in(device->chains[k]->devices[i], id);
      if (in) {
        return in;
      }
    }
  }

  return NULL;
}

/* how Kilohearts' knob for a parameter travels and what ours takes of it
 * -- LIN: lo..hi in its unit; DB: a gain, in dB; LOG: lo..hi evenly in
 * octaves; HI_RATIO a slope 2 * 60^-n (1:2 .. 30:1, 1:1 at 0.17) and
 * LO_RATIO 30^(1 - 2n) (1:30 .. 30:1), Dynamics' (measured, its own
 * texts); ATTACK / RELEASE its 0.2 .. 5 multipliers in octaves as our ms
 * (att_ms, rel_ms). Every range the plugin's own (its texts through
 * vst3host's sweep: notes/render-tests.md) */
enum { LIN, DB, LOG, HI_RATIO, LO_RATIO, ATTACK, RELEASE };
typedef struct {
  const char *type, *param; /* Kilohearts' module and parameter */
  const char *dev, *ours;   /* our device and its parameter */
  int scale;
  double lo, hi, times; /* ours = its value * times (DB: in dB) */
} KNOB;

static const KNOB KNOBS[] = {
    {"gain", "gain", "daw.utility", "gain", DB, -30, 30, 1},
    {"distortion", "mix", "daw.saturator", "dry/wet", LIN, 0, 1, 100},
    {"distortion", "drive", "daw.saturator", "drive", DB, -6.0206, 20, 1},
    {"distortion", "bias", "daw.saturator", "bias", LIN, -1, 1, 1},
    {"distortion", "spread", "daw.saturator", "spread", LIN, 0, 1, 1},
    {"distortion", "dynamics", "daw.saturator", "dynamics", LIN, 0, 1, 100},
    {"convolver", "mix", "daw.convolver", "dry/wet", LIN, 0, 1, 100},
    {"dynamics", "in_gain", "daw.dynamics", "in gain", LIN, -24, 24, 1},
    {"dynamics", "out_gain", "daw.dynamics", "out gain", LIN, -24, 24, 1},
    {"dynamics", "low_threshold", "daw.dynamics", "low threshold", LIN, -50, 0,
     1},
    {"dynamics", "high_threshold", "daw.dynamics", "high threshold", LIN, -50,
     0, 1},
    {"dynamics", "low_ratio", "daw.dynamics", "low ratio", LO_RATIO, 0, 1, 1},
    {"dynamics", "high_ratio", "daw.dynamics", "high ratio", HI_RATIO, 0, 1, 1},
    {"dynamics", "knee", "daw.dynamics", "knee", LIN, 0, 25, 1},
    {"dynamics", "attack", "daw.dynamics", "attack", ATTACK, 0.2, 5, 1},
    {"dynamics", "release", "daw.dynamics", "release", RELEASE, 0.2, 5, 1},
    {"dynamics", "mix", "daw.dynamics", "mix", LIN, 0, 1, 100},
    {"filter", "cutoff", "daw.eq8", "band1 freq", LOG, 20, 20480, 1},
    {"filter", "gain", "daw.eq8", "band1 gain", LIN, -12, 12, 1},
    {"vocal_filter", "cutoff_1", "daw.eq8", "band1 freq", LIN, 200, 900, 1},
    {"vocal_filter", "cutoff_2", "daw.eq8", "band2 freq", LIN, 500, 2500, 1},
    {"delay", "delay_time", "daw.delay", "time left", LOG, 0.01, 5, 1000},
    {"delay", "feedback", "daw.delay", "feedback", LIN, 0, 1, 100},
    {"delay", "duck", "daw.delay", "duck", LIN, 0, 1, 100},
    {"delay", "pan", "daw.delay", "pan", LIN, -1, 1, 1},
    {"delay", "mix", "daw.delay", "dry/wet", LIN, 0, 1, 100},
    {"delay", "tone", "daw.delay", "tone", LIN, -1, 1, 100},
    {"chorus", "mix", "daw.chorus", "dry/wet", LIN, 0, 1, 100},
    {"unison", "mix", "daw.ensemble", "dry/wet", LIN, 0, 1, 100},
    {"unison", "detune", "daw.ensemble", "detune", LIN, 0, 1, 100},
    {"unison", "spread", "daw.ensemble", "spread", LIN, 0, 1, 100},
    {"reverb", "decay", "daw.reverb", "decay", LOG, 0.5, 30, 1},
    {"reverb", "mix", "daw.reverb", "dry/wet", LIN, 0, 1, 100},
    {"graphic_eq", "current_state/mix", "daw.graphiceq", "amount", LIN, 0, 1,
     100},
    {"graphic_eq", "current_state/gain", "daw.graphiceq", "output", LIN, -30,
     30, 1},
    {"quick_eq", "low_gain", "daw.eq3", "low", LIN, -16, 16, 1},
    {"quick_eq", "mid_gain", "daw.eq3", "mid", LIN, -16, 16, 1},
    {"quick_eq", "high_gain", "daw.eq3", "high", LIN, -16, 16, 1},
    {"phaser", "mix", "daw.phaser", "dry/wet", LIN, 0, 1, 100},
    {"phaser", "cutoff", "daw.phaser", "freq", LOG, 40, 10000, 1},
    {"phaser", "depth", "daw.phaser", "amount", LIN, 0, 1, 80},
    {"flanger", "mix", "daw.phaser", "dry/wet", LIN, 0, 1, 100},
    {"reverser", "mix", "daw.reverser", "dry/wet", LIN, 0, 1, 100},
    {"reverser", "crossfade", "daw.reverser", "crossfade", LIN, 0, 1, 100},
    {"frequency_shifter", "shift", "daw.shifter", "shift", LIN, -5000, 5000, 1},
    {"transient_shaper", "attack", "daw.transient", "attack", LIN, -1, 1, 100},
    {"transient_shaper", "sustain", "daw.transient", "sustain", LIN, -1, 1,
     100},
    {"transient_shaper", "pump", "daw.transient", "pump", LIN, 0, 1, 100},
    {"pitch_shift", "pitch", "daw.pitchshift", "pitch", LIN, -24, 24, 1},
    {"pitch_shift", "mix", "daw.pitchshift", "dry/wet", LIN, 0, 1, 100},
};

/* where Kilohearts' knob sits (0..1) at its stored `value` */
static double knob_pos(const KNOB *knob, double value) {
  switch (knob->scale) {
  case DB:
    return (db(value) - knob->lo) / (knob->hi - knob->lo);
  case LOG:
  case ATTACK:
  case RELEASE:
    return log(clamp(value, knob->lo, knob->hi) / knob->lo) /
           log(knob->hi / knob->lo);
  case HI_RATIO:
    return log(2 / clamp(value, 1.0 / 30, 2)) / log(60.0);
  case LO_RATIO:
    return 0.5 * (1 - log(clamp(value, 1.0 / 30, 30)) / log(30.0));
  default:
    return (value - knob->lo) / (knob->hi - knob->lo);
  }
}

/* ours at the knob's n */
static double knob_ours(const KNOB *knob, double n) {
  switch (knob->scale) {
  case LOG:
    return knob->lo * pow(knob->hi / knob->lo, n) * knob->times;
  case ATTACK:
    return daw_khs_att_ms(knob->lo * pow(knob->hi / knob->lo, n));
  case RELEASE:
    return daw_khs_rel_ms(knob->lo * pow(knob->hi / knob->lo, n));
  case HI_RATIO:
    return daw_khs_high_ratio(2 * pow(60.0, -n));
  case LO_RATIO:
    return daw_khs_low_ratio(pow(30.0, 1 - 2 * n));
  default: /* LIN, DB */
    return (knob->lo + n * (knob->hi - knob->lo)) * knob->times;
  }
}

/* a modulated knob resolved: our device and parameter, its knob's
 * travel, and where it sits */
typedef struct {
  DAW_DEVICE *d;
  uint32_t param;
  KNOB k;
  double base;
} TARGET;

/* the number at a modulation's path ("current_state/mix": a member's
 * member); 0 if there's none */
static double num_at(const CTUI_JSON *object, const char *path) {
  const char *slash;
  while (object && (slash = strchr(path, '/')) != NULL) {
    char key[64];
    const size_t len = (size_t)(slash - path);

    if (len >= sizeof key) {
      return 0;
    }

    memcpy(key, path, len);
    key[len] = 0;
    object = ctui_json_get(object, key);
    path = slash + 1;
  }

  return daw_khs_num(object, path, 0);
}

static int resolve(const MADE *made, const char *path, TARGET *out) {
  const char *type = daw_khs_str(made->model, "$type", "");
  const DAW_KHS_MODULE *module = daw_khs_module(type);

  if (module && module->kind == DAW_KHS_CONTAINER && made->proxy) {
    int idx;
    char rest[32];

    if (!strcmp(path, "mix")) {
      *out = (TARGET){made->d,
                      DAW_RACK_MIX,
                      {.scale = LIN, .hi = 1, .times = 100},
                      daw_khs_num(made->proxy, "mix", 1)};
      return 1;
    }

    if (sscanf(path, "macro_modulation_sources/%d/%31s", &idx, rest) == 2 &&
        idx >= 0 && idx < DAW_MACROS && !strcmp(rest, "macro_value")) {
      const CTUI_JSON *macro_modulation_sources =
          ctui_json_get(made->proxy, "macro_modulation_sources");
      const double value =
          macro_modulation_sources &&
                  macro_modulation_sources->type == CTUI_JSON_ARRAY &&
                  idx < macro_modulation_sources->count
              ? daw_khs_num(&macro_modulation_sources->items[idx],
                            "macro_value", 0)
              : 0;

      *out = (TARGET){made->d,
                      DAW_RACK_MACRO(idx),
                      {.scale = LIN, .hi = 1, .times = 127},
                      value};
      return 1;
    }

    return 0;
  }

  for (size_t i = 0; i < sizeof KNOBS / sizeof *KNOBS; i++) {
    const KNOB *knob = &KNOBS[i];
    DAW_DEVICE *device = !strcmp(type, knob->type) && !strcmp(path, knob->param)
                             ? device_in(made->d, knob->dev)
                             : NULL;
    const int at = device ? daw_param_index(device->type, knob->ours) : -1;

    if (at >= 0) {
      *out = (TARGET){device, (uint32_t)at, *knob, num_at(made->model, path)};
      return 1;
    }
  }

  return 0;
}

/* where the knob is, its travel moved by delta (0..1, clamped), as ours */
static float ours_at(const TARGET *target, double delta) {
  return (float)knob_ours(
      &target->k, clamp(knob_pos(&target->k, target->base) + delta, 0, 1));
}

/* a macro's source at its 0 and its 1 (Kilohearts' range modes:
 * unipolar 0..1, bipolar -1..1, inverted 1..0) */
static void source_ends(const CTUI_JSON *macro, double *at0, double *at1) {
  const char *mode = daw_khs_str(macro, "range_mode", "unipolar");
  *at0 = !strcmp(mode, "bipolar") ? -1 : !strcmp(mode, "inverted") ? 1 : 0;
  *at1 = !strcmp(mode, "inverted") ? 0 : 1;
}

/* the i-th entry of an item_path's entries, "" none */
static const char *entry(const CTUI_JSON *path, int i) {
  const CTUI_JSON *entries = ctui_json_get(path, "entries");
  return entries && entries->type == CTUI_JSON_ARRAY && i < entries->count
             ? ctui_json_str(&entries->items[i], "")
             : "";
}

/* an item_path's entries joined by '/' into out */
static void joined(const CTUI_JSON *path, char *out, size_t cap) {
  const CTUI_JSON *entries = ctui_json_get(path, "entries");
  size_t at = 0;

  out[0] = '\0';
  for (int i = 0;
       entries && entries->type == CTUI_JSON_ARRAY && i < entries->count; i++) {
    at += (size_t)snprintf(out + at, at < cap ? cap - at : 0, "%s%s",
                           i ? "/" : "", ctui_json_str(&entries->items[i], ""));
  }
}

/* one modulation of the container onto rack (its outer rack) */
static void modulation(DAW_KHS_BUILD *build, DAW_DEVICE *rack,
                       const CTUI_JSON *module, const MADES *made,
                       const CTUI_JSON *md) {
  const CTUI_JSON *target = ctui_json_get(md, "target");
  const CTUI_JSON *src = ctui_json_get(ctui_json_get(md, "source"), "path");
  const char *from = entry(src, 0);

  if (!strcmp(from, "modulators")) {
    const CTUI_JSON *mods = ctui_json_get(module, "modulators");
    const int value = atoi(entry(src, 1));
    const CTUI_JSON *mod = mods && mods->type == CTUI_JSON_ARRAY &&
                                   value >= 0 && value < mods->count
                               ? &mods->items[value]
                               : NULL;

    report(build, "a modulator's (%s) route: left out",
           daw_khs_str(mod, "type", "unknown"));
    return;
  }

  const CTUI_JSON *macros = ctui_json_get(module, "macros");
  const int value = atoi(entry(src, 1));

  if (strcmp(from, "macros") || !macros || macros->type != CTUI_JSON_ARRAY ||
      value < 0 || value >= macros->count || value >= DAW_MACROS) {
    report(build, "a modulation from %s: left out", from[0] ? from : "nowhere");
    return;
  }

  if (!ctui_json_get(target, "path")) {
    report(build, "a macro on another modulation's depth: left out");
    return;
  }

  char path[128];
  joined(ctui_json_get(target, "path"), path, sizeof path);
  const MADE *other_made = made_find(made, daw_khs_str(target, "module", NULL));
  TARGET to;

  if (!other_made || !resolve(other_made, path, &to)) {
    const DAW_KHS_MODULE *other_module =
        other_made ? daw_khs_module(daw_khs_str(other_made->model, "$type", ""))
                   : NULL;
    const char *name = other_module ? other_module->name : "snap-in";
    const size_t len = strlen(name);

    if (!other_made) {
      report(build, "a macro on the container's %s: left out",
             path[0] ? path : "?");
    }

    else {
      report(build, "a macro on a %s%s %s: left out", name,
             len && name[len - 1] == 's' ? "'" : "'s", path);
    }

    return;
  }

  if (!build->p) {
    return;
  }

  DAW_DEVICE *already = NULL;
  if (daw_macro_of(build->p, to.d->id, to.param, &already)) {
    report(build, "a second macro on a %s: the first kept",
           to.d->type->params[to.param].name);
    return;
  }

  double at0;
  double at1;
  source_ends(&macros->items[value], &at0, &at1);

  const double amount = daw_khs_num(md, "amount", 0);
  DAW_MACRO_MAP *mapped =
      daw_macro_map(build->p, rack, (uint32_t)value, to.d, to.param);

  if (!mapped) {
    report(build, "a macro on a %s: ours can't be moved so",
           to.d->type->params[to.param].name);
    return;
  }

  mapped->min = ours_at(&to, amount * at0);
  mapped->max = ours_at(&to, amount * at1);
}

/* the container's (`module`, built as rack) macros onto ours: its modulations
 * as their mappings, then their values -- a nested one's its proxy's --
 * moving what they map */
static void macros_of(DAW_KHS_BUILD *build, DAW_DEVICE *rack,
                      const CTUI_JSON *module, const CTUI_JSON *proxy,
                      const MADES *made) {
  const CTUI_JSON *globals = ctui_json_get(module, "globals");
  const CTUI_JSON *mods = ctui_json_get(globals, "modulations");

  if (mods && mods->type == CTUI_JSON_ARRAY) {
    const double n = daw_khs_num(globals, "numModulations", mods->count);
    for (int i = 0; i < mods->count && i < n && !build->failed; i++) {
      const CTUI_JSON *mod = &mods->items[i];
      if (daw_khs_bool(mod, "enabled", 1)) {
        modulation(build, rack, module, made, mod);
      }
    }
  }

  const CTUI_JSON *macros = ctui_json_get(module, "macros");
  const CTUI_JSON *macro_modulation_sources =
      ctui_json_get(proxy, "macro_modulation_sources");

  for (int k = 0; k < DAW_MACROS; k++) {
    const CTUI_JSON *item =
        macro_modulation_sources &&
                macro_modulation_sources->type == CTUI_JSON_ARRAY &&
                k < macro_modulation_sources->count
            ? &macro_modulation_sources->items[k]
        : macros && macros->type == CTUI_JSON_ARRAY && k < macros->count
            ? &macros->items[k]
            : NULL;
    const double x =
        clamp(daw_khs_num(
                  item, macro_modulation_sources ? "macro_value" : "value", 0),
              0, 1) *
        127;

    if (build->p) {
      daw_control_move(build->p, rack, DAW_RACK_MACRO(k), (float)x, NULL, NULL);
    }

    else {
      rack->params[DAW_RACK_MACRO(k)] = (float)x;
    }
  }
}

/* a snap-in we've no device for (or whose couldn't be made): a
 * placeholder, its model kept as a file */
static DAW_DEVICE *placeholder(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                               const CTUI_JSON *module, const char *type_id) {
  const char *type = daw_khs_str(module, "$type", "");
  const DAW_KHS_MODULE *other_module = daw_khs_module(type);
  const char *name = other_module ? other_module->name
                     : type[0]    ? type
                                  : "an unknown snap-in";
  const char *arg = strchr("AEIOU", name[0]) && name[0] ? "an" : "a";

  if (daw_khs_buildable(type)) {
    report(build, "%s %s inside: a placeholder", arg, name);
  }

  else {
    report(build, "%s %s inside: none of our devices for it yet, a placeholder",
           arg, name);
  }

  DAW_PLUGIN *plugin =
      build->p ? daw_plugin_add(build->p, "kilohearts", name, "Kilohearts",
                                type_id ? type_id : type)
               : NULL;
  DAW_DEVICE *missing = plugin ? add(build, chain, "daw.missing") : NULL;

  if (!missing) {
    build->failed = 1;
    return NULL;
  }

  missing->data = plugin;
  if (build->keep && module) {
    CTUI_BUF buf = {0};
    ctui_json_write(&buf, module);
    char file[200];

    snprintf(file, sizeof file, "Kilohearts %s.json", name);
    plugin->state =
        buf.s ? build->keep(build->files, file, buf.s, buf.len) : NULL;
    free(buf.s);
  }

  build->placeholders++;
  return missing;
}

/* lane's snap-in i at the end of `chain` -- a container nested at its
 * proxy's mix and gain --, bypassed with bypass, recorded for the
 * container's modulations; NULL none */
static DAW_DEVICE *snapin(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                          const CTUI_JSON *lane, size_t i, int bypass) {
  const CTUI_JSON *proxy;
  const CTUI_JSON *module = daw_khs_snapin(lane, i, &proxy);
  const CTUI_JSON *value = daw_khs_snapin_entry(lane, i);
  const char *type_id = daw_khs_str(value, "type_id", NULL);

  if (!module) {
    report(build, "a snap-in unreadable: left out");
    return NULL;
  }

  const DAW_KHS_MODULE *other_module =
      daw_khs_module(daw_khs_str(module, "$type", ""));
  const int box = other_module && other_module->kind == DAW_KHS_CONTAINER;
  DAW_DEVICE *device = NULL;

  if (other_module && other_module->kind != DAW_KHS_INSTRUMENT &&
      (!box || build->depth < DEPTH)) {
    build->depth++;
    build->proxy = box ? proxy : NULL;
    device = daw_khs_build(build, chain, module);
    build->proxy = NULL;
    build->depth--;
  }

  else if (box) {
    report(build, "containers nested past %d deep: the rest placeholders",
           DEPTH);
  }

  if (device) {
    build->ours += !box;
  }

  else if (!build->failed) {
    device = placeholder(build, chain, module, type_id);
  }

  if (device && bypass) {
    device->bypass = 1;
  }

  if (device) {
    made_add(build, daw_khs_str(value, "instance_id", NULL), module,
             box ? proxy : NULL, device);
  }

  return device;
}

static void snapins(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                    const CTUI_JSON *lane, int bypass) {
  for (size_t i = 0; i < daw_khs_snapins(lane) && !build->failed; i++) {
    snapin(build, chain, lane, i, bypass);
  }
}

/* lane into `chain`, a rack's chain: its gain and pan `chain`'s, its mix
 * through a Dry / Wet rack in it; off muting `chain`, solo soloing it; muted,
 * its snap-ins bypassed and its mixing too */
static void lane_chain(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                       const CTUI_JSON *lane) {
  const int mute = daw_khs_bool(lane, "mute", 0);
  chain->mixer.mute = !daw_khs_bool(lane, "enabled", 1);
  chain->mixer.solo = daw_khs_bool(lane, "solo", 0);
  DAW_CHAIN *in = chain;

  if (!mute) {
    const double gain = daw_khs_num(lane, "gain", 1);
    chain->mixer.volume = (float)(gain > 0 ? gain : 0);
    chain->mixer.pan = (float)clamp(daw_khs_num(lane, "pan", 0), -1, 1);
    DAW_DEVICE *wrap;
    in =
        mixed(build, chain, "Wet", daw_khs_num(lane, "mix", 1), 1, 0, 0, &wrap);
  }

  if (in) {
    snapins(build, in, lane, mute);
  }
}

/* lane in series at the end of `chain`: round a rack where it isn't at unity */
static void lane_serial(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                        const CTUI_JSON *lane) {
  const int off = !daw_khs_bool(lane, "enabled", 1);
  if (off && daw_khs_snapins(lane)) {
    report(build, "a lane off in series: passed through");
  }

  if (daw_khs_bool(lane, "solo", 0)) {
    report(build, "a lane soloed in series: heard as the rest");
  }

  if (off || daw_khs_bool(lane, "mute", 0)) {
    snapins(build, chain, lane, 1);
    return;
  }

  DAW_DEVICE *wrap;
  DAW_CHAIN *lane_chain = mixed(
      build, chain, "Lane", daw_khs_num(lane, "mix", 1),
      daw_khs_num(lane, "gain", 1), daw_khs_num(lane, "pan", 0), 0, &wrap);

  if (lane_chain) {
    snapins(build, lane_chain, lane, 0);
  }
}

/* a container's outer rack (*rack) at the end of `chain`: the chain its lanes
 * go into, at its master's gain and mix -- a nested one's its proxy's
 * (build->proxy, taken: the two are one knob, mirrored); NULL out of memory */
static DAW_CHAIN *outer(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                        const CTUI_JSON *module, const char *name,
                        DAW_DEVICE **rack, const CTUI_JSON **proxy) {
  *proxy = build->proxy;
  build->proxy = NULL;
  const CTUI_JSON *master = *proxy ? *proxy : ctui_json_get(module, "master");
  size_t len = daw_khs_lanes(module);

  if (len > LANES) {
    report(build, "%zu lanes: those past %d left out", len, LANES);
  }

  return mixed(build, chain, name, daw_khs_num(master, "mix", 1),
               daw_khs_num(master, "gain", 1), 0, 1, rack);
}

/* a container's snap-ins recorded while its lanes are built (*was: the
 * outer one's), then its macros; the list let go */
static void begin(DAW_KHS_BUILD *build, MADES *mades, void **was) {
  memset(mades, 0, sizeof *mades);
  *was = build->made_list;
  build->made_list = mades;
}

static void end(DAW_KHS_BUILD *build, MADES *mades, void *was, DAW_DEVICE *rack,
                const CTUI_JSON *module, const CTUI_JSON *proxy) {
  build->made_list = was;
  if (rack && !build->failed) {
    macros_of(build, rack, module, proxy, mades);
  }

  free(mades->v);
}

static void said(DAW_KHS_BUILD *build, const char *what, int ours0, int held0) {
  const int ours = build->ours - ours0;
  const int held = build->placeholders - held0;

  snprintf(build->said, sizeof build->said, "our rack, %s: %d snap-in%s ours%s",
           what, ours, ours == 1 ? "" : "s",
           held ? held == 1 ? ", 1 placeholder" : ", placeholders" : "");
  if (held > 1) {
    snprintf(build->said + strlen(build->said),
             sizeof build->said - strlen(build->said), " (%d)", held);
  }

  build->made = build->said;
}

DAW_DEVICE *daw_khs_multipass(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                              const CTUI_JSON *module) {
  const int ours0 = build->ours;
  const int held0 = build->placeholders;
  DAW_DEVICE *rack;
  const CTUI_JSON *proxy;
  DAW_CHAIN *multipass_chain =
      outer(build, chain, module, "Multipass", &rack, &proxy);
  const size_t count = daw_khs_lanes(module);

  if (!multipass_chain) {
    return NULL;
  }

  /* its dry its split's bands summed, not what came in: at mix 0 the
   * input through its crossovers, whatever its lanes hold (measured) */
  rack->dry_bands = 1;
  MADES made;
  void *was;
  begin(build, &made, &was);

  if (count > BANDS) {
    lane_serial(build, multipass_chain, daw_khs_lane(module, BANDS));
  }

  DAW_DEVICE *bands = add(build, multipass_chain, DAW_EFFECT_RACK);
  if (!bands) {
    end(build, &made, was, NULL, module, proxy);
    return NULL;
  }

  /* its crossovers ours exactly (bilinear Linkwitz-Riley, 24 dB, the
   * lower bands through the allpasses above: its impulse within -127
   * dB), 784 frames late as a pure delay -- its latency, compensated
   * (measured through vst3host: notes/render-tests.md) */
  bands->split = DAW_RACK_BANDS;
  double lo = 20;

  for (int k = 0; k < BANDS - 1; k++) {
    char key[32];
    snprintf(key, sizeof key, "split_%d_frequency", k + 1);
    /* each above the one before: ours split in order */
    lo = clamp(daw_khs_num(module, key, lo), lo, 20000);
    bands->params[DAW_RACK_SPLIT(k)] = (float)lo;
  }

  for (size_t k = 0; k < count && k < BANDS && !build->failed; k++) {
    char name[16];
    snprintf(name, sizeof name, "Band %zu", k + 1);
    DAW_CHAIN *band = daw_rack_add_chain(bands, name);

    if (!band) {
      build->failed = 1;
      break;
    }

    lane_chain(build, band, daw_khs_lane(module, k));
    /* a band muted is silent (measured), not passed as it came */
    band->mixer.mute |= daw_khs_bool(daw_khs_lane(module, k), "mute", 0);
  }

  if (count > BANDS + 1 && !build->failed) {
    lane_serial(build, multipass_chain, daw_khs_lane(module, BANDS + 1));
  }

  end(build, &made, was, rack, module, proxy);
  said(build, "its bands", ours0, held0);
  return build->failed ? NULL : rack;
}

DAW_DEVICE *daw_khs_snap_heap(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                              const CTUI_JSON *module) {
  const int ours0 = build->ours;
  const int held0 = build->placeholders;
  DAW_DEVICE *rack;
  const CTUI_JSON *proxy;
  DAW_CHAIN *snap_heap_chain =
      outer(build, chain, module, "Snap Heap", &rack, &proxy);
  size_t count = daw_khs_lanes(module);
  MADES made;
  void *was;
  begin(build, &made, &was);
  count = count < LANES ? count : LANES;

  for (size_t len = 0; snap_heap_chain && len < count && !build->failed;) {
    /* routing_k links lane k (1-based) with lane k + 1 */
    size_t g = len;
    for (;;) {
      char key[16];
      snprintf(key, sizeof key, "routing_%zu", g + 1);

      if (g + 1 >= count || !daw_khs_bool(module, key, 0)) {
        break;
      }

      g++;
    }

    if (g == len) {
      lane_serial(build, snap_heap_chain, daw_khs_lane(module, len));
    }

    else {
      DAW_DEVICE *par = add(build, snap_heap_chain, DAW_EFFECT_RACK);
      for (size_t k = len; par && k <= g && !build->failed; k++) {
        char name[16];
        snprintf(name, sizeof name, "Lane %zu", k + 1);
        DAW_CHAIN *lane = daw_rack_add_chain(par, name);

        if (!lane) {
          build->failed = 1;
          break;
        }

        lane_chain(build, lane, daw_khs_lane(module, k));
      }
    }

    len = g + 1;
  }

  end(build, &made, was, snap_heap_chain ? rack : NULL, module, proxy);
  said(build, "its lanes", ours0, held0);
  return snap_heap_chain && !build->failed ? rack : NULL;
}
