#include "dawproject_internal.h"
#include "engine/automation.h"
#include "engine/clips.h"
#include "json/buf.h"
#include "json/xml.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- devices ------------------------------------------------------------ */

/* a parameter element's value in our unit: "dB", "ms", "ratio", else
 * as it daw_dp_is (Hz, a Q) */
static double param(const CTX *ctx, int device_node, const char *name,
                    const char *want, double def) {
  int i = daw_dp_child(ctx, device_node, name);
  if (i < 0) {
    return def;
  }

  const NODE *node = daw_dp_node(ctx, i);
  double value = daw_dp_attr_num(node, "value", def);
  char unit[32];

  daw_dp_attr_str(node, "unit", unit, sizeof unit);
  if (!strcmp(want, "dB") && !strcmp(unit, "linear")) {
    return value > 0 ? 20 * log10(value) : -150;
  }

  if (!strcmp(want, "ms") && !strcmp(unit, "seconds")) {
    return value * 1000;
  }

  if (!strcmp(want, "ratio") && !strcmp(unit, "percent")) {
    /* a ratio as the way to infinity: 0 % 1:1, 100 % a limiter */
    return value >= 100 ? 100 : 100 / (100 - value);
  }

  if (!strcmp(want, "ratio") && !strcmp(unit, "normalized")) {
    return value >= 1 ? 100 : 1 / (1 - value);
  }

  return value;
}

static int enabled(const CTX *ctx, int device_node) {
  int e = daw_dp_child(ctx, device_node, "Enabled");
  return e < 0 || daw_dp_attr_bool(daw_dp_node(ctx, e), "value", 1);
}

static void set(DAW_DEVICE *device, const char *name, double value) {
  daw_device_set(device, name, (float)value);
}

static DAW_DEVICE *add(CTX *ctx, DAW_CHAIN *chain, const char *type) {
  DAW_DEVICE *device = daw_chain_add(chain, type);
  if (!device) {
    ctx->failed = 1;
  }

  return device;
}

/* the spec's band types as EQ Eight's shapes (eq8.c's SHAPES' order) */
static int band_shape(CTX *ctx, const char *type, int order,
                      const char *track) {
  if (!strcmp(type, "highPass")) {
    return order > 2 ? 0 : 1;
  }

  if (!strcmp(type, "lowPass")) {
    return order > 2 ? 7 : 6;
  }

  if (!strcmp(type, "lowShelf")) {
    return 2;
  }

  if (!strcmp(type, "highShelf")) {
    return 5;
  }

  if (!strcmp(type, "notch")) {
    return 4;
  }

  if (!strcmp(type, "bandPass")) {
    daw_dp_report(ctx, "%s: an Equalizer's band pass: a bell", track);
  }

  return 3;
}

static void equalizer(CTX *ctx, DAW_CHAIN *chain, int device_node,
                      const char *track) {
  DAW_DEVICE *eq8 = add(ctx, chain, "daw.eq8");
  if (!eq8) {
    return;
  }

  char key[32];
  for (int band = 0; band < 8; band++) {
    snprintf(key, sizeof key, "band%d on", band + 1);
    set(eq8, key, 0);
  }

  int band = 0;
  FOR_CHILDREN(ctx, device_node, i) {
    if (!daw_dp_is(daw_dp_node(ctx, i), "Band")) {
      continue;
    }

    if (band == 8) {
      daw_dp_report(ctx, "%s: an Equalizer of more than 8 bands: the first 8",
                    track);
      break;
    }

    char type[32];
    daw_dp_attr_str(daw_dp_node(ctx, i), "type", type, sizeof type);
    double order = daw_dp_attr_num(daw_dp_node(ctx, i), "order", 2);
    int shape = band_shape(ctx, type, order > 2 ? 4 : 2, track);

    snprintf(key, sizeof key, "band%d on", band + 1);
    set(eq8, key, enabled(ctx, i));
    snprintf(key, sizeof key, "band%d shape", band + 1);
    set(eq8, key, shape);
    snprintf(key, sizeof key, "band%d freq", band + 1);
    set(eq8, key, param(ctx, i, "Freq", "Hz", 1000));
    snprintf(key, sizeof key, "band%d gain", band + 1);
    set(eq8, key, param(ctx, i, "Gain", "dB", 0));
    snprintf(key, sizeof key, "band%d q", band + 1);
    set(eq8, key, param(ctx, i, "Q", "", 0.71));
    band++;
  }

  set(eq8, "output",
      param(ctx, device_node, "OutputGain", "dB", 0) +
          param(ctx, device_node, "InputGain", "dB", 0));
  eq8->bypass = !enabled(ctx, device_node);
}

static void dynamics(CTX *ctx, DAW_CHAIN *chain, int device_node,
                     const char *track) {
  const NODE *node = daw_dp_node(ctx, device_node);
  DAW_DEVICE *device;

  if (daw_dp_is(node, "Compressor")) {
    if (!(device = add(ctx, chain, "daw.compressor"))) {
      return;
    }

    set(device, "threshold", param(ctx, device_node, "Threshold", "dB", -18));
    set(device, "ratio", param(ctx, device_node, "Ratio", "ratio", 4));
    set(device, "attack", param(ctx, device_node, "Attack", "ms", 5));
    set(device, "release", param(ctx, device_node, "Release", "ms", 100));
    set(device, "makeup",
        param(ctx, device_node, "OutputGain", "dB", 0) +
            param(ctx, device_node, "InputGain", "dB", 0));
    int am = daw_dp_child(ctx, device_node, "AutoMakeup");

    if (am >= 0 && daw_dp_attr_bool(daw_dp_node(ctx, am), "value", 0)) {
      daw_dp_report(ctx, "%s: a Compressor's auto makeup: off", track);
    }
  }

  else if (daw_dp_is(node, "NoiseGate")) {
    if (!(device = add(ctx, chain, "daw.gate"))) {
      return;
    }

    set(device, "threshold", param(ctx, device_node, "Threshold", "dB", -40));
    set(device, "attack", param(ctx, device_node, "Attack", "ms", 0.1));
    set(device, "release", param(ctx, device_node, "Release", "ms", 100));
    /* the range: how far down it closes */
    double range = param(ctx, device_node, "Range", "dB", -100);

    set(device, "floor", range > 0 ? -range : range);
  }

  else {
    if (!(device = add(ctx, chain, "daw.limiter"))) {
      return;
    }

    set(device, "gain", param(ctx, device_node, "InputGain", "dB", 0));
    set(device, "ceiling",
        param(ctx, device_node, "Threshold", "dB", -0.3) +
            param(ctx, device_node, "OutputGain", "dB", 0));
    set(device, "release", param(ctx, device_node, "Release", "ms", 50));
  }

  device->bypass = !enabled(ctx, device_node);
}

static const char *plugin_format(const NODE *node) {
  return daw_dp_is(node, "Vst3Plugin")   ? "vst3"
         : daw_dp_is(node, "ClapPlugin") ? "clap"
         : daw_dp_is(node, "Vst2Plugin") ? "vst2"
         : daw_dp_is(node, "AuPlugin")   ? "au"
                                         : "builtin";
}

static void plugin(CTX *ctx, DAW_CHAIN *chain, int device_node,
                   DAW_TRACK_KIND kind, const char *track) {
  const NODE *node = daw_dp_node(ctx, device_node);
  char name[256];
  char vendor[256];
  char id[256];
  char role[32];

  daw_dp_attr_str(node, "deviceName", name, sizeof name);
  if (!name[0]) {
    daw_dp_attr_str(node, "name", name, sizeof name);
  }

  daw_dp_attr_str(node, "deviceVendor", vendor, sizeof vendor);
  daw_dp_attr_str(node, "deviceID", id, sizeof id);
  daw_dp_attr_str(node, "deviceRole", role, sizeof role);
  int instrument =
      !strcmp(role, "instrument") ||
      (!role[0] && kind == DAW_TRACK_MIDI && chain->n_devices == 0);
  DAW_PLUGIN *plugin =
      daw_plugin_add(ctx->p, plugin_format(node), name, vendor, id);
  DAW_DEVICE *missing_instrument =
      plugin ? add(ctx, chain,
                   instrument ? "daw.missing_instrument" : "daw.missing")
             : NULL;

  if (!missing_instrument) {
    ctx->failed = 1;
    return;
  }

  missing_instrument->data = plugin;
  missing_instrument->bypass = !enabled(ctx, device_node);

  if (!strcmp(role, "noteFX")) {
    daw_dp_report(ctx, "%s: a note effect (%s): in the chain, passing audio",
                  track, name);
  }

  int status = daw_dp_child(ctx, device_node, "State");
  if (status >= 0 && ctx->files && ctx->files->state) {
    char path[1024];
    daw_dp_attr_str(daw_dp_node(ctx, status), "path", path, sizeof path);

    if (path[0]) {
      plugin->state = ctx->files->state(
          ctx->files->user, path,
          daw_dp_attr_bool(daw_dp_node(ctx, status), "external", 0));
      if (!plugin->state) {
        daw_dp_report(ctx, "a plugin's state missing: %s", path);
      }
    }
  }

  if (!strcmp(plugin->format, "vst3")) {
    daw_dp_report(ctx, "%s",
                  "vst3 plugins: played if installed here, else kept as "
                  "placeholders");
  }

  else {
    daw_dp_report(ctx,
                  "%s plugins: kept as placeholders (only VST3s are hosted)",
                  strcmp(plugin->format, "builtin") ? plugin->format
                                                    : "another DAW's built-in");
  }
}

static int is_device(const NODE *node) {
  return daw_dp_is(node, "Vst3Plugin") || daw_dp_is(node, "ClapPlugin") ||
         daw_dp_is(node, "Vst2Plugin") || daw_dp_is(node, "AuPlugin") ||
         daw_dp_is(node, "BuiltinDevice") || daw_dp_is(node, "Device");
}

static void devices(CTX *ctx, DAW_CHAIN *chain, int parent, DAW_TRACK_KIND kind,
                    const char *track) {
  FOR_CHILDREN(ctx, parent, i) {
    const NODE *node = daw_dp_node(ctx, i);
    if (daw_dp_is(node, "Devices")) {
      devices(ctx, chain, i, kind, track);
    }

    else if (daw_dp_is(node, "Equalizer")) {
      equalizer(ctx, chain, i, track);
    }

    else if (daw_dp_is(node, "Compressor") || daw_dp_is(node, "NoiseGate") ||
             daw_dp_is(node, "Limiter")) {
      dynamics(ctx, chain, i, track);
    }

    else if (is_device(node)) {
      plugin(ctx, chain, i, kind, track);
    }
  }
}

/* --- the tracks --------------------------------------------------------- */

static void id_add(CTX *ctx, const NODE *node, const DAW_TRACK *track) {
  char id[256];
  if (!daw_dp_attr_str(node, "id", id, sizeof id) || !id[0]) {
    return;
  }

  char *buf = malloc(strlen(id) + 1);
  if (!buf ||
      !daw_dp_grow(&ctx->ids, &ctx->cap_ids, ctx->n_ids, sizeof *ctx->ids)) {
    free(buf);
    ctx->failed = 1;
    return;
  }

  strcpy(buf, id);
  ctx->ids[ctx->n_ids++] = (TRACK_ID){buf, track};
}

/* the track the id names (a track's or its channel's), -1 the master,
 * -2 none */
int daw_dp_track_by_id(const CTX *ctx, const char *id) {
  for (size_t i = 0; i < ctx->n_ids; i++) {
    if (!strcmp(ctx->ids[i].xml_id, id)) {
      return ctx->ids[i].track ? daw_track_index(ctx->p, ctx->ids[i].track)
                               : -1;
    }
  }

  return -2;
}

/* parameter element `node` (if it has an id) as `track`'s mixer param (d5c4) */
static void param_add(CTX *ctx, int node, DAW_TRACK *track, uint32_t param) {
  char id[256];
  if (node < 0 ||
      !daw_dp_attr_str(daw_dp_node(ctx, node), "id", id, sizeof id) || !id[0]) {
    return;
  }

  char *buf = malloc(strlen(id) + 1);
  if (!buf || !daw_dp_grow(&ctx->params, &ctx->cap_params, ctx->n_params,
                           sizeof(PARAM_ID))) {
    free(buf);
    ctx->failed = 1;
    return;
  }

  strcpy(buf, id);
  PARAM_ID *param_id = &ctx->params[ctx->n_params++];

  *param_id = (PARAM_ID){buf, track, param, ""};
  daw_dp_attr_str(daw_dp_node(ctx, node), "unit", param_id->unit,
                  sizeof param_id->unit);
}

/* one Send of `track`'s: its level into the return it names; its type the
 * return's Pre / Post (one for all its sends here) */
static void send(CTX *ctx, DAW_TRACK *track, int s) {
  const NODE *node = daw_dp_node(ctx, s);
  char dest[256];
  int e = daw_dp_child(ctx, s, "Enable");

  if (e >= 0 && !daw_dp_attr_bool(daw_dp_node(ctx, e), "value", 1)) {
    return;
  }

  const int idx = daw_dp_attr_str(node, "destination", dest, sizeof dest)
                      ? daw_return_order(ctx->p, daw_dp_track_by_id(ctx, dest))
                      : -1;
  if (idx < 0) {
    daw_dp_report(ctx, "sends to something other than a return track: dropped");
    return;
  }

  const int from = daw_track_index(ctx->p, track);
  if (idx <= daw_return_order(ctx->p, from)) {
    daw_dp_report(ctx, "a return's send to itself or one before it: dropped");
    return;
  }

  if (!daw_send_reaches(ctx->p, from, idx)) {
    daw_dp_report(ctx, "a send into a group's return from outside the group: "
                       "dropped");
    return;
  }

  double gain = 1;
  int value = daw_dp_child(ctx, s, "Volume");

  if (value >= 0) {
    const NODE *vn = daw_dp_node(ctx, value);
    const double x = daw_dp_attr_num(vn, "value", 1);

    gain = daw_dp_attr_is(vn, "unit", "decibel") ? pow(10, x / 20)
                                                 : (x > 0 ? x : 0);
  }

  track->chain.mixer.send[idx] = (float)gain;
  param_add(ctx, value, track, DAW_MIXER_SEND + (uint32_t)idx);
  DAW_CHAIN *ret = &ctx->p->tracks[daw_return_track(ctx->p, idx)]->chain;
  const int pre = daw_dp_attr_is(node, "type", "pre");

  if (!ctx->ret_type[idx]) {
    ctx->ret_type[idx] = 1 + pre;
    ret->pre = pre;
  }

  else if (ctx->ret_type[idx] != 1 + pre) {
    daw_dp_report(ctx, "pre and post sends into one return: as its first (%s)",
                  ret->pre ? "pre" : "post");
  }
}

/* every track's sends, the returns all there */
void daw_dp_sends(CTX *ctx) {
  for (size_t i = 0; i < ctx->n_senders; i++) {
    const int ch = ctx->senders[i].channel;
    int ss = daw_dp_child(ctx, ch, "Sends");

    FOR_CHILDREN(ctx, ss >= 0 ? ss : ch, child) {
      if (daw_dp_is(daw_dp_node(ctx, child), "Send")) {
        send(ctx, ctx->senders[i].t, child);
      }
    }
  }
}

static void mixer(CTX *ctx, DAW_CHAIN *chain, int channel) {
  DAW_MIXER *mixer = &chain->mixer;
  int value = daw_dp_child(ctx, channel, "Volume");

  if (value >= 0) {
    const NODE *node = daw_dp_node(ctx, value);
    double x = daw_dp_attr_num(node, "value", 1);

    mixer->volume = daw_dp_attr_is(node, "unit", "decibel")
                        ? (float)pow(10, x / 20)
                        : (float)(x > 0 ? x : 0);
  }

  int p = daw_dp_child(ctx, channel, "Pan");
  if (p >= 0) {
    const NODE *node = daw_dp_node(ctx, p);
    double x = daw_dp_attr_num(node, "value", 0.5);

    /* normalized: 0 left .. 1 right; else as -1 .. 1 */
    if (daw_dp_attr_is(node, "unit", "normalized") ||
        daw_dp_attr_num(node, "min", 0) >= 0) {
      x = x * 2 - 1;
    }

    mixer->pan = (float)(x < -1 ? -1 : x > 1 ? 1 : x);
  }

  int mu = daw_dp_child(ctx, channel, "Mute");
  if (mu >= 0) {
    mixer->mute = daw_dp_attr_bool(daw_dp_node(ctx, mu), "value", 0);
  }

  mixer->solo = daw_dp_attr_bool(daw_dp_node(ctx, channel), "solo", 0);
}

void daw_dp_track(CTX *ctx, int tr, int parent, int *master_seen) {
  const NODE *node = daw_dp_node(ctx, tr);
  char name[256];
  char content[64];
  char role[32] = "";

  daw_dp_attr_str(node, "name", name, sizeof name);
  daw_dp_attr_str(node, "contentType", content, sizeof content);
  int channel = daw_dp_child(ctx, tr, "Channel");
  size_t len;
  int dest = 0;

  if (channel >= 0) {
    daw_dp_attr_str(daw_dp_node(ctx, channel), "role", role, sizeof role);
    dest =
        daw_dp_attr_raw(daw_dp_node(ctx, channel), "destination", &len) != NULL;
  }

  int nested = daw_dp_child(ctx, tr, "Track") >= 0;
  if (!strcmp(role, "master") && !nested && !dest && !*master_seen) {
    /* the project's master */
    *master_seen = 1;
    id_add(ctx, node, NULL);

    if (channel >= 0) {
      id_add(ctx, daw_dp_node(ctx, channel), NULL);
      mixer(ctx, &ctx->p->master, channel);
      devices(ctx, &ctx->p->master, channel, DAW_TRACK_AUDIO, "the master");
    }

    return;
  }

  DAW_TRACK_KIND kind = nested                       ? DAW_TRACK_GROUP
                        : strstr(content, "notes")   ? DAW_TRACK_MIDI
                        : strstr(content, "audio")   ? DAW_TRACK_AUDIO
                        : !strcmp(content, "tracks") ? DAW_TRACK_GROUP
                                                     : DAW_TRACK_AUDIO;
  uint32_t into = 0;

  if (!strcmp(role, "effect")) {
    /* a return (d5b), twelve at most; one inside a group (Bitwig's
     * group FX tracks) a return into it */
    if (!nested && daw_project_returns(ctx->p) < DAW_SENDS) {
      kind = DAW_TRACK_RETURN;
      into = parent >= 0 ? ctx->p->tracks[parent]->id : 0;
      parent = -1;
    }

    else {
      daw_dp_report(ctx,
                    "return tracks holding tracks or past %d: kept as audio "
                    "tracks",
                    DAW_SENDS);
    }
  }

  if (!name[0]) {
    /* unnamed (DawVert's audio tracks): by kind, numbered */
    const char *key = kind == DAW_TRACK_GROUP  ? "Group"
                      : kind == DAW_TRACK_MIDI ? "MIDI"
                                               : "Audio";
    int same = 1;

    for (size_t i = 0; i < ctx->p->n_tracks; i++) {
      same += ctx->p->tracks[i]->kind == kind;
    }

    snprintf(name, sizeof name, "%s %d", key, same);
  }

  DAW_TRACK *track = daw_track_add(ctx->p, name, kind, parent);
  if (!track) {
    ctx->failed = 1;
    return;
  }

  track->into = into;
  int index = daw_track_index(ctx->p, track);
  char color[16];

  daw_dp_attr_str(node, "color", color, sizeof color);
  track->color = daw_color_parse(color); /* "#rrggbb", Lane's */
  id_add(ctx, node, track);

  if (channel >= 0) {
    id_add(ctx, daw_dp_node(ctx, channel), track);
    mixer(ctx, &track->chain, channel);
    param_add(ctx, daw_dp_child(ctx, channel, "Volume"), track,
              DAW_MIXER_VOLUME);
    param_add(ctx, daw_dp_child(ctx, channel, "Pan"), track, DAW_MIXER_PAN);
    devices(ctx, &track->chain, channel, kind, track->name);

    if (!daw_dp_grow(&ctx->senders, &ctx->cap_senders, ctx->n_senders,
                     sizeof(SENDER))) {
      ctx->failed = 1;
      return;
    }

    ctx->senders[ctx->n_senders++] = (SENDER){track, channel};
  }

  FOR_CHILDREN(ctx, tr, i) {
    if (daw_dp_is(daw_dp_node(ctx, i), "Track")) {
      daw_dp_track(ctx, i, index, master_seen);
    }
  }
}
