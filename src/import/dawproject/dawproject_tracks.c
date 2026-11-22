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
static double param(const CTX *c, int dev, const char *name, const char *want,
                    double def) {
  int i = daw_dp_child(c, dev, name);
  if (i < 0) {
    return def;
  }
  const NODE *p = daw_dp_node(c, i);
  double v = daw_dp_attr_num(p, "value", def);
  char u[32];
  daw_dp_attr_str(p, "unit", u, sizeof u);
  if (!strcmp(want, "dB") && !strcmp(u, "linear")) {
    return v > 0 ? 20 * log10(v) : -150;
  }
  if (!strcmp(want, "ms") && !strcmp(u, "seconds")) {
    return v * 1000;
  }
  if (!strcmp(want, "ratio") && !strcmp(u, "percent")) {
    /* a ratio as the way to infinity: 0 % 1:1, 100 % a limiter */
    return v >= 100 ? 100 : 100 / (100 - v);
  }
  if (!strcmp(want, "ratio") && !strcmp(u, "normalized")) {
    return v >= 1 ? 100 : 1 / (1 - v);
  }
  return v;
}

static int enabled(const CTX *c, int dev) {
  int e = daw_dp_child(c, dev, "Enabled");
  return e < 0 || daw_dp_attr_bool(daw_dp_node(c, e), "value", 1);
}

static void set(DAW_DEVICE *d, const char *name, double v) {
  daw_device_set(d, name, (float)v);
}

static DAW_DEVICE *add(CTX *c, DAW_CHAIN *ch, const char *type) {
  DAW_DEVICE *d = daw_chain_add(ch, type);
  if (!d) {
    c->failed = 1;
  }
  return d;
}

/* the spec's band types as EQ Eight's shapes (eq8.c's SHAPES' order) */
static int band_shape(CTX *c, const char *type, int order, const char *track) {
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
    daw_dp_report(c, "%s: an Equalizer's band pass: a bell", track);
  }
  return 3;
}

static void equalizer(CTX *c, DAW_CHAIN *ch, int dev, const char *track) {
  DAW_DEVICE *d = add(c, ch, "daw.eq8");
  if (!d) {
    return;
  }
  char k[32];
  for (int b = 0; b < 8; b++) {
    snprintf(k, sizeof k, "band%d on", b + 1);
    set(d, k, 0);
  }
  int b = 0;
  FOR_CHILDREN(c, dev, i) {
    if (!daw_dp_is(daw_dp_node(c, i), "Band")) {
      continue;
    }
    if (b == 8) {
      daw_dp_report(c, "%s: an Equalizer of more than 8 bands: the first 8",
                    track);
      break;
    }
    char type[32];
    daw_dp_attr_str(daw_dp_node(c, i), "type", type, sizeof type);
    double order = daw_dp_attr_num(daw_dp_node(c, i), "order", 2);
    int shape = band_shape(c, type, order > 2 ? 4 : 2, track);
    snprintf(k, sizeof k, "band%d on", b + 1);
    set(d, k, enabled(c, i));
    snprintf(k, sizeof k, "band%d shape", b + 1);
    set(d, k, shape);
    snprintf(k, sizeof k, "band%d freq", b + 1);
    set(d, k, param(c, i, "Freq", "Hz", 1000));
    snprintf(k, sizeof k, "band%d gain", b + 1);
    set(d, k, param(c, i, "Gain", "dB", 0));
    snprintf(k, sizeof k, "band%d q", b + 1);
    set(d, k, param(c, i, "Q", "", 0.71));
    b++;
  }
  set(d, "output",
      param(c, dev, "OutputGain", "dB", 0) +
          param(c, dev, "InputGain", "dB", 0));
  d->bypass = !enabled(c, dev);
}

static void dynamics(CTX *c, DAW_CHAIN *ch, int dev, const char *track) {
  const NODE *n = daw_dp_node(c, dev);
  DAW_DEVICE *d;
  if (daw_dp_is(n, "Compressor")) {
    if (!(d = add(c, ch, "daw.compressor"))) {
      return;
    }
    set(d, "threshold", param(c, dev, "Threshold", "dB", -18));
    set(d, "ratio", param(c, dev, "Ratio", "ratio", 4));
    set(d, "attack", param(c, dev, "Attack", "ms", 5));
    set(d, "release", param(c, dev, "Release", "ms", 100));
    set(d, "makeup",
        param(c, dev, "OutputGain", "dB", 0) +
            param(c, dev, "InputGain", "dB", 0));
    int am = daw_dp_child(c, dev, "AutoMakeup");
    if (am >= 0 && daw_dp_attr_bool(daw_dp_node(c, am), "value", 0)) {
      daw_dp_report(c, "%s: a Compressor's auto makeup: off", track);
    }
  } else if (daw_dp_is(n, "NoiseGate")) {
    if (!(d = add(c, ch, "daw.gate"))) {
      return;
    }
    set(d, "threshold", param(c, dev, "Threshold", "dB", -40));
    set(d, "attack", param(c, dev, "Attack", "ms", 0.1));
    set(d, "release", param(c, dev, "Release", "ms", 100));
    /* the range: how far down it closes */
    double range = param(c, dev, "Range", "dB", -100);
    set(d, "floor", range > 0 ? -range : range);
  } else {
    if (!(d = add(c, ch, "daw.limiter"))) {
      return;
    }
    set(d, "gain", param(c, dev, "InputGain", "dB", 0));
    set(d, "ceiling",
        param(c, dev, "Threshold", "dB", -0.3) +
            param(c, dev, "OutputGain", "dB", 0));
    set(d, "release", param(c, dev, "Release", "ms", 50));
  }
  d->bypass = !enabled(c, dev);
}

static const char *plugin_format(const NODE *n) {
  return daw_dp_is(n, "Vst3Plugin")   ? "vst3"
         : daw_dp_is(n, "ClapPlugin") ? "clap"
         : daw_dp_is(n, "Vst2Plugin") ? "vst2"
         : daw_dp_is(n, "AuPlugin")   ? "au"
                                      : "builtin";
}

static void plugin(CTX *c, DAW_CHAIN *ch, int dev, DAW_TRACK_KIND kind,
                   const char *track) {
  const NODE *n = daw_dp_node(c, dev);
  char name[256], vendor[256], id[256], role[32];
  daw_dp_attr_str(n, "deviceName", name, sizeof name);
  if (!name[0]) {
    daw_dp_attr_str(n, "name", name, sizeof name);
  }
  daw_dp_attr_str(n, "deviceVendor", vendor, sizeof vendor);
  daw_dp_attr_str(n, "deviceID", id, sizeof id);
  daw_dp_attr_str(n, "deviceRole", role, sizeof role);
  int instrument = !strcmp(role, "instrument") ||
                   (!role[0] && kind == DAW_TRACK_MIDI && ch->n_devices == 0);
  DAW_PLUGIN *pl = daw_plugin_add(c->p, plugin_format(n), name, vendor, id);
  DAW_DEVICE *d =
      pl ? add(c, ch, instrument ? "daw.missing_instrument" : "daw.missing")
         : NULL;
  if (!d) {
    c->failed = 1;
    return;
  }
  d->data = pl;
  d->bypass = !enabled(c, dev);
  if (!strcmp(role, "noteFX")) {
    daw_dp_report(c, "%s: a note effect (%s): in the chain, passing audio",
                  track, name);
  }
  int st = daw_dp_child(c, dev, "State");
  if (st >= 0 && c->files && c->files->state) {
    char path[1024];
    daw_dp_attr_str(daw_dp_node(c, st), "path", path, sizeof path);
    if (path[0]) {
      pl->state =
          c->files->state(c->files->user, path,
                          daw_dp_attr_bool(daw_dp_node(c, st), "external", 0));
      if (!pl->state) {
        daw_dp_report(c, "a plugin's state missing: %s", path);
      }
    }
  }
  if (!strcmp(pl->format, "vst3")) {
    daw_dp_report(c, "%s",
                  "vst3 plugins: played if installed here, else kept as "
                  "placeholders");
  } else {
    daw_dp_report(c, "%s plugins: kept as placeholders (only VST3s are hosted)",
                  strcmp(pl->format, "builtin") ? pl->format
                                                : "another DAW's built-in");
  }
}

static int is_device(const NODE *n) {
  return daw_dp_is(n, "Vst3Plugin") || daw_dp_is(n, "ClapPlugin") ||
         daw_dp_is(n, "Vst2Plugin") || daw_dp_is(n, "AuPlugin") ||
         daw_dp_is(n, "BuiltinDevice") || daw_dp_is(n, "Device");
}

static void devices(CTX *c, DAW_CHAIN *ch, int parent, DAW_TRACK_KIND kind,
                    const char *track) {
  FOR_CHILDREN(c, parent, i) {
    const NODE *n = daw_dp_node(c, i);
    if (daw_dp_is(n, "Devices")) {
      devices(c, ch, i, kind, track);
    } else if (daw_dp_is(n, "Equalizer")) {
      equalizer(c, ch, i, track);
    } else if (daw_dp_is(n, "Compressor") || daw_dp_is(n, "NoiseGate") ||
               daw_dp_is(n, "Limiter")) {
      dynamics(c, ch, i, track);
    } else if (is_device(n)) {
      plugin(c, ch, i, kind, track);
    }
  }
}

/* --- the tracks --------------------------------------------------------- */

static void id_add(CTX *c, const NODE *n, const DAW_TRACK *track) {
  char id[256];
  if (!daw_dp_attr_str(n, "id", id, sizeof id) || !id[0]) {
    return;
  }
  char *d = malloc(strlen(id) + 1);
  if (!d || !daw_dp_grow(&c->ids, &c->cap_ids, c->n_ids, sizeof *c->ids)) {
    free(d);
    c->failed = 1;
    return;
  }
  strcpy(d, id);
  c->ids[c->n_ids++] = (TRACK_ID){d, track};
}

/* the track the id names (a track's or its channel's), -1 the master,
 * -2 none */
int daw_dp_track_by_id(const CTX *c, const char *id) {
  for (size_t i = 0; i < c->n_ids; i++) {
    if (!strcmp(c->ids[i].xml_id, id)) {
      return c->ids[i].track ? daw_track_index(c->p, c->ids[i].track) : -1;
    }
  }
  return -2;
}

/* parameter element n (if it has an id) as t's mixer param (d5c4) */
static void param_add(CTX *c, int n, DAW_TRACK *t, uint32_t param) {
  char id[256];
  if (n < 0 || !daw_dp_attr_str(daw_dp_node(c, n), "id", id, sizeof id) ||
      !id[0]) {
    return;
  }
  char *d = malloc(strlen(id) + 1);
  if (!d ||
      !daw_dp_grow(&c->params, &c->cap_params, c->n_params, sizeof(PARAM_ID))) {
    free(d);
    c->failed = 1;
    return;
  }
  strcpy(d, id);
  PARAM_ID *pi = &c->params[c->n_params++];
  *pi = (PARAM_ID){d, t, param, ""};
  daw_dp_attr_str(daw_dp_node(c, n), "unit", pi->unit, sizeof pi->unit);
}

/* one Send of t's: its level into the return it names; its type the
 * return's Pre / Post (one for all its sends here) */
static void send(CTX *c, DAW_TRACK *t, int s) {
  const NODE *n = daw_dp_node(c, s);
  char dest[256];
  int e = daw_dp_child(c, s, "Enable");
  if (e >= 0 && !daw_dp_attr_bool(daw_dp_node(c, e), "value", 1)) {
    return;
  }
  const int k = daw_dp_attr_str(n, "destination", dest, sizeof dest)
                    ? daw_return_order(c->p, daw_dp_track_by_id(c, dest))
                    : -1;
  if (k < 0) {
    daw_dp_report(c, "sends to something other than a return track: dropped");
    return;
  }
  const int from = daw_track_index(c->p, t);
  if (k <= daw_return_order(c->p, from)) {
    daw_dp_report(c, "a return's send to itself or one before it: dropped");
    return;
  }
  if (!daw_send_reaches(c->p, from, k)) {
    daw_dp_report(c, "a send into a group's return from outside the group: "
                     "dropped");
    return;
  }
  double g = 1;
  int v = daw_dp_child(c, s, "Volume");
  if (v >= 0) {
    const NODE *vn = daw_dp_node(c, v);
    const double x = daw_dp_attr_num(vn, "value", 1);
    g = daw_dp_attr_is(vn, "unit", "decibel") ? pow(10, x / 20)
                                              : (x > 0 ? x : 0);
  }
  t->chain.mixer.send[k] = (float)g;
  param_add(c, v, t, DAW_MIXER_SEND + (uint32_t)k);
  DAW_CHAIN *ret = &c->p->tracks[daw_return_track(c->p, k)]->chain;
  const int pre = daw_dp_attr_is(n, "type", "pre");
  if (!c->ret_type[k]) {
    c->ret_type[k] = 1 + pre;
    ret->pre = pre;
  } else if (c->ret_type[k] != 1 + pre) {
    daw_dp_report(c, "pre and post sends into one return: as its first (%s)",
                  ret->pre ? "pre" : "post");
  }
}

/* every track's sends, the returns all there */
void daw_dp_sends(CTX *c) {
  for (size_t i = 0; i < c->n_senders; i++) {
    const int ch = c->senders[i].channel;
    int ss = daw_dp_child(c, ch, "Sends");
    FOR_CHILDREN(c, ss >= 0 ? ss : ch, s) {
      if (daw_dp_is(daw_dp_node(c, s), "Send")) {
        send(c, c->senders[i].t, s);
      }
    }
  }
}

static void mixer(CTX *c, DAW_CHAIN *ch, int channel) {
  DAW_MIXER *m = &ch->mixer;
  int v = daw_dp_child(c, channel, "Volume");
  if (v >= 0) {
    const NODE *n = daw_dp_node(c, v);
    double x = daw_dp_attr_num(n, "value", 1);
    m->volume = daw_dp_attr_is(n, "unit", "decibel") ? (float)pow(10, x / 20)
                                                     : (float)(x > 0 ? x : 0);
  }
  int p = daw_dp_child(c, channel, "Pan");
  if (p >= 0) {
    const NODE *n = daw_dp_node(c, p);
    double x = daw_dp_attr_num(n, "value", 0.5);
    /* normalized: 0 left .. 1 right; else as -1 .. 1 */
    if (daw_dp_attr_is(n, "unit", "normalized") ||
        daw_dp_attr_num(n, "min", 0) >= 0) {
      x = x * 2 - 1;
    }
    m->pan = (float)(x < -1 ? -1 : x > 1 ? 1 : x);
  }
  int mu = daw_dp_child(c, channel, "Mute");
  if (mu >= 0) {
    m->mute = daw_dp_attr_bool(daw_dp_node(c, mu), "value", 0);
  }
  m->solo = daw_dp_attr_bool(daw_dp_node(c, channel), "solo", 0);
}

void daw_dp_track(CTX *c, int tr, int parent, int *master_seen) {
  const NODE *n = daw_dp_node(c, tr);
  char name[256], content[64], role[32] = "";
  daw_dp_attr_str(n, "name", name, sizeof name);
  daw_dp_attr_str(n, "contentType", content, sizeof content);
  int channel = daw_dp_child(c, tr, "Channel");
  size_t len;
  int dest = 0;
  if (channel >= 0) {
    daw_dp_attr_str(daw_dp_node(c, channel), "role", role, sizeof role);
    dest =
        daw_dp_attr_raw(daw_dp_node(c, channel), "destination", &len) != NULL;
  }
  int nested = daw_dp_child(c, tr, "Track") >= 0;
  if (!strcmp(role, "master") && !nested && !dest && !*master_seen) {
    /* the project's master */
    *master_seen = 1;
    id_add(c, n, NULL);
    if (channel >= 0) {
      id_add(c, daw_dp_node(c, channel), NULL);
      mixer(c, &c->p->master, channel);
      devices(c, &c->p->master, channel, DAW_TRACK_AUDIO, "the master");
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
    if (!nested && daw_project_returns(c->p) < DAW_SENDS) {
      kind = DAW_TRACK_RETURN;
      into = parent >= 0 ? c->p->tracks[parent]->id : 0;
      parent = -1;
    } else {
      daw_dp_report(c,
                    "return tracks holding tracks or past %d: kept as audio "
                    "tracks",
                    DAW_SENDS);
    }
  }
  if (!name[0]) {
    /* unnamed (DawVert's audio tracks): by kind, numbered */
    const char *k = kind == DAW_TRACK_GROUP  ? "Group"
                    : kind == DAW_TRACK_MIDI ? "MIDI"
                                             : "Audio";
    int same = 1;
    for (size_t i = 0; i < c->p->n_tracks; i++) {
      same += c->p->tracks[i]->kind == kind;
    }
    snprintf(name, sizeof name, "%s %d", k, same);
  }
  DAW_TRACK *t = daw_track_add(c->p, name, kind, parent);
  if (!t) {
    c->failed = 1;
    return;
  }
  t->into = into;
  int index = daw_track_index(c->p, t);
  char color[16];
  daw_dp_attr_str(n, "color", color, sizeof color);
  t->color = daw_color_parse(color); /* "#rrggbb", Lane's */
  id_add(c, n, t);
  if (channel >= 0) {
    id_add(c, daw_dp_node(c, channel), t);
    mixer(c, &t->chain, channel);
    param_add(c, daw_dp_child(c, channel, "Volume"), t, DAW_MIXER_VOLUME);
    param_add(c, daw_dp_child(c, channel, "Pan"), t, DAW_MIXER_PAN);
    devices(c, &t->chain, channel, kind, t->name);
    if (!daw_dp_grow(&c->senders, &c->cap_senders, c->n_senders,
                     sizeof(SENDER))) {
      c->failed = 1;
      return;
    }
    c->senders[c->n_senders++] = (SENDER){t, channel};
  }
  FOR_CHILDREN(c, tr, i) {
    if (daw_dp_is(daw_dp_node(c, i), "Track")) {
      daw_dp_track(c, i, index, master_seen);
    }
  }
}
