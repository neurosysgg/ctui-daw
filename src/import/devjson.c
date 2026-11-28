#define _POSIX_C_SOURCE 200809L

#include "devjson.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/control.h"
#include "folder.h"
#include "import/sfz/sfz.h"
#include "sample_load.h"

/* racks in racks a file may nest (a broken or hostile one can't recurse
 * the reader to death) */
#define MAX_DEPTH 16

static const char *const SOURCES[] = {
    [DAW_KEYMAP_MADE] = "made",     [DAW_KEYMAP_SFZ] = "sfz",
    [DAW_KEYMAP_FOLDER] = "folder", [DAW_KEYMAP_FILE] = "file",
    [DAW_KEYMAP_PAD] = "pad",       [DAW_KEYMAP_KIT] = "kit",
};
#define N_SOURCES (sizeof SOURCES / sizeof SOURCES[0])

static int is_sampler(const DAW_DEVICE_TYPE *t) {
  return !strcmp(t->id, "daw.sampler");
}

/* a device whose data is one sample read whole: device.h's (utrk.voice's
 * sample is the project's own, project.c) */
static int takes_sample(const DAW_DEVICE_TYPE *t) {
  return daw_type_takes_sample(t);
}

static const char B64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* --- writing ----------------------------------------------------------- */

static void base64(CTUI_BUF *b, const unsigned char *s, size_t n) {
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)s[i] << 16;
    v |= i + 1 < n ? (uint32_t)s[i + 1] << 8 : 0;
    v |= i + 2 < n ? s[i + 2] : 0;
    char q[4] = {B64[v >> 18], B64[(v >> 12) & 63],
                 i + 1 < n ? B64[(v >> 6) & 63] : '=',
                 i + 2 < n ? B64[v & 63] : '='};
    ctui_buf_add(b, q, 4);
  }
}

static void indent(CTUI_BUF *b, int depth) {
  ctui_buf_printf(b, "\n%*s", depth * 2, "");
}

/* a float as the shortest text that reads back to the same bits (0.2,
 * not 0.200000003), a '.' whatever the locale */
void daw_devjson_number(CTUI_BUF *b, float v) {
  char s[32];
  for (int digits = 6; digits <= 9; digits++) {
    snprintf(s, sizeof s, "%.*g", digits, (double)v);
    if ((float)strtod(s, NULL) == v) {
      break; /* both in the same locale: the comparison holds */
    }
  }
  for (char *c = s; *c; c++) {
    if (*c == ',') {
      *c = '.';
    }
  }
  ctui_buf_add(b, s, strlen(s));
}

/* the path from rack to the device with id, its indices into out (chain,
 * device, ...): how many, -1 if it isn't inside */
static int path_to(const DAW_DEVICE *rack, uint32_t id, int *out, int cap) {
  if (cap < 2) {
    return -1;
  }
  for (size_t k = 0; k < daw_rack_inner_n(rack); k++) {
    const DAW_CHAIN *c = daw_rack_inner(rack, k);
    for (size_t i = 0; i < c->n_devices; i++) {
      out[0] = (int)k;
      out[1] = (int)i;
      if (c->devices[i]->id == id) {
        return 2;
      }
      int n = path_to(c->devices[i], id, out + 2, cap - 2);
      if (n >= 0) {
        return n + 2;
      }
    }
  }
  return -1;
}

void daw_devjson_chain(DAW_DEVJSON *j, CTUI_BUF *b, const DAW_CHAIN *c,
                       int in) {
  ctui_buf_add(b, "{", 1);
  indent(b, in + 1);
  ctui_buf_add(b, "\"name\": ", 8);
  ctui_json_quote(b, c->name);
  ctui_buf_printf(b, ",");
  indent(b, in + 1);
  ctui_buf_printf(b, "\"volume\": ");
  daw_devjson_number(b, c->mixer.volume);
  ctui_buf_printf(b, ", \"pan\": ");
  daw_devjson_number(b, c->mixer.pan);
  ctui_buf_printf(b, ", \"mute\": %s, \"solo\": %s,",
                  c->mixer.mute ? "true" : "false",
                  c->mixer.solo ? "true" : "false");
  /* its sends up to the last one on (d5b); a return's pre */
  int sends = DAW_SENDS;
  while (sends > 0 && c->mixer.send[sends - 1] == 0.0f) {
    sends--;
  }
  if (sends || c->pre) {
    indent(b, in + 1);
  }
  if (sends) {
    ctui_buf_printf(b, "\"sends\": [");
    for (int k = 0; k < sends; k++) {
      daw_devjson_number(b, c->mixer.send[k]);
      ctui_buf_printf(b, "%s", k + 1 < sends ? ", " : "],");
    }
  }
  if (c->pre) {
    ctui_buf_printf(b, "%s\"pre\": true,", sends ? " " : "");
  }
  indent(b, in + 1);
  ctui_buf_printf(b, "\"keys\": [%u, %u], \"velocity\": [", c->key_lo,
                  c->key_hi);
  daw_devjson_number(b, c->vel_lo);
  ctui_buf_printf(b, ", ");
  daw_devjson_number(b, c->vel_hi);
  ctui_buf_printf(b, "], \"selector\": [");
  daw_devjson_number(b, c->sel_lo);
  ctui_buf_printf(b, ", ");
  daw_devjson_number(b, c->sel_hi);
  ctui_buf_printf(b, "], \"play\": %d, \"choke\": %u,", c->play_note, c->choke);
  indent(b, in + 1);
  ctui_buf_printf(b, "\"devices\": [");
  for (size_t i = 0; i < c->n_devices; i++) {
    indent(b, in + 2);
    daw_devjson_device(j, b, c->devices[i], in + 2);
    if (i + 1 < c->n_devices) {
      ctui_buf_add(b, ",", 1);
    }
  }
  if (c->n_devices) {
    indent(b, in + 1);
  }
  ctui_buf_add(b, "]", 1);
  indent(b, in);
  ctui_buf_add(b, "}", 1);
}

/* an effect rack's split (d10d), by model.h's DAW_RACK_SPLIT_MODE */
static const char *const SPLITS[] = {"whole",      "bands",    "mid_side",
                                     "left_right", "bands_12", "bands_linear"};

/* a mapping's or a route's target inside rack d: head ("{\"macro\": 1, "),
 * its path ([] the rack itself) and its parameter by id, the object left
 * open; 0 (nothing written) when it's gone */
static int target_out(CTUI_BUF *b, const DAW_DEVICE *d, uint32_t id,
                      uint32_t param, int by_id, const char *head, int n_out,
                      int in) {
  int path[2 * MAX_DEPTH + 2];
  int n = id == d->id ? 0 : path_to(d, id, path, 2 * MAX_DEPTH + 2);
  const DAW_DEVICE *to = NULL;
  if (n == 0) {
    to = d;
  } else if (n > 0) {
    to = d;
    for (int i = 0; i < n; i += 2) {
      to = daw_rack_inner(to, (size_t)path[i])->devices[path[i + 1]];
    }
  }
  /* by_id: a placeholder's, the plugin's id as it came */
  if (!to ||
      (by_id ? !daw_type_missing(to->type) : param >= to->type->n_params)) {
    return 0;
  }
  ctui_buf_printf(b, "%s", n_out ? "," : "");
  indent(b, in + 2);
  ctui_buf_printf(b, "%s\"device\": [", head);
  for (int i = 0; i < n; i++) {
    ctui_buf_printf(b, "%s%d", i ? ", " : "", path[i]);
  }
  ctui_buf_printf(b, "], \"param\": %u",
                  by_id ? param : to->type->params[param].id);
  return 1;
}

void daw_devjson_device(DAW_DEVJSON *j, CTUI_BUF *b, const DAW_DEVICE *d,
                        int in) {
  const DAW_DEVICE_TYPE *t = d->type;
  ctui_buf_add(b, "{", 1);
  indent(b, in + 1);
  ctui_buf_printf(b, "\"type\": ");
  ctui_json_quote(b, t->id);
  if (d->bypass) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"bypass\": true");
  }
  for (uint32_t k = 0, any = 0; k < DAW_MACROS; k++) {
    if (d->macro_name[k][0]) {
      ctui_buf_printf(b, "%s", any++ ? ", " : ",");
      if (any == 1) {
        indent(b, in + 1);
        ctui_buf_printf(b, "\"macro_names\": {");
      }
      ctui_buf_printf(b, "\"%u\": ", k + 1);
      ctui_json_quote(b, d->macro_name[k]);
    }
    if (k + 1 == DAW_MACROS && any) {
      ctui_buf_printf(b, "}");
    }
  }
  if (d->macro_notes) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"macro_notes\": %u", d->macro_notes);
  }
  if (d->folded) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"folded\": true");
  }
  if (d->band > 0) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"band\": %d", d->band);
  }
  if (d->show_list || d->show_knobs) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"rack_view\": {");
    if (d->show_list) {
      ctui_buf_printf(b, "\"list\": %s", d->show_list > 0 ? "true" : "false");
    }
    if (d->show_knobs) {
      ctui_buf_printf(b, "%s\"knobs\": %s", d->show_list ? ", " : "",
                      d->show_knobs > 0 ? "true" : "false");
    }
    ctui_buf_add(b, "}", 1);
  }
  /* its groups folded, by name; written empty too for a type that starts
   * some folded (absent: as the type starts them) */
  if (t->groups && (d->folded_groups || t->folded)) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"folded_groups\": [");
    int any = 0;
    for (uint32_t g = 0; g < t->n_groups && g < 32; g++) {
      if (d->folded_groups & (1u << g)) {
        ctui_buf_printf(b, "%s", any++ ? ", " : "");
        ctui_json_quote(b, t->groups[g]);
      }
    }
    ctui_buf_add(b, "]", 1);
  }
  if (j->extra) {
    j->extra(j, b, d, in);
  }
  const DAW_BRIDGE_PLUGIN *pl = t->plugin;
  if (pl) { /* what a host without it keeps it as (missing.h) */
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"plugin\": {\"format\": \"vst3\", \"name\": ");
    ctui_json_quote(b, t->name);
    ctui_buf_printf(b, ", \"vendor\": ");
    ctui_json_quote(b, pl->vendor ? pl->vendor : "");
    ctui_buf_printf(b, ", \"id\": ");
    ctui_json_quote(b, pl->cid);
    ctui_buf_printf(b, ", \"instrument\": %s}",
                    t->role == DAW_ROLE_INSTRUMENT ? "true" : "false");
  }
  const DAW_BRIDGE_DATA *bd = pl ? d->data : NULL;
  if (bd && bd->fresh) { /* never played: its values still its own */
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"fresh\": true");
  }
  if (bd && bd->state && bd->state_len) {
    char buf[4096];
    const char *path =
        j->state_out
            ? j->state_out(j, d, bd->state, bd->state_len, buf, sizeof buf)
            : NULL;
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    if (path) {
      ctui_buf_printf(b, "\"state\": ");
      ctui_json_quote(b, path);
    } else {
      ctui_buf_printf(b, "\"state64\": \"");
      base64(b, bd->state, bd->state_len);
      ctui_buf_add(b, "\"", 1);
    }
  }
  ctui_buf_printf(b, ",");
  indent(b, in + 1);
  ctui_buf_printf(b, "\"params\": {");
  int first = 1;
  for (uint32_t i = 0; i < t->n_params; i++) {
    /* a rack's modulators (d13) only where they're set: 64 lines of
     * defaults in every rack otherwise */
    if ((t->params[i].flags & DAW_PARAM_HIDDEN) ||
        (t->role == DAW_ROLE_RACK && daw_rack_mod_of(i) >= 0 &&
         d->params[i] == t->params[i].def)) {
      continue;
    }
    ctui_buf_printf(b, "%s", first ? "" : ",");
    indent(b, in + 2);
    ctui_buf_printf(b, "\"%u\": ", t->params[i].id);
    daw_devjson_number(b, d->params[i]);
    first = 0;
  }
  if (!first) {
    indent(b, in + 1);
  }
  ctui_buf_add(b, "}", 1);
  if (d->configured) { /* a plugin's knobs, as picked (d6c2) */
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"shown\": [");
    for (size_t i = 0; i < d->n_shown; i++) {
      ctui_buf_printf(b, "%s%u", i ? ", " : "", t->params[d->shown[i]].id);
    }
    ctui_buf_add(b, "]", 1);
  }
  const DAW_KEYMAP *k = is_sampler(t) ? d->data : NULL;
  if (k && k->source != DAW_KEYMAP_MADE && k->source < N_SOURCES && k->path) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(
        b, "\"keymap\": {\"source\": \"%s\", \"path\": ", SOURCES[k->source]);
    char buf[4096];
    const char *path = j->path_out ? j->path_out(j, k, buf, sizeof buf) : NULL;
    ctui_json_quote(b, path ? path : k->path);
    ctui_buf_printf(b, ", \"name\": ");
    ctui_json_quote(b, k->name);
    ctui_buf_add(b, "}", 1);
  }
  const DAW_SAMPLE *smp = takes_sample(t) ? d->data : NULL;
  if (smp && smp->path) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"sample\": ");
    char buf[4096];
    const char *path =
        j->sample_out ? j->sample_out(j, smp, buf, sizeof buf) : NULL;
    ctui_json_quote(b, path ? path : smp->path);
  }
  if (t->role == DAW_ROLE_RACK && d->split > DAW_RACK_WHOLE &&
      d->split < (int)(sizeof SPLITS / sizeof *SPLITS)) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"split\": ");
    ctui_json_quote(b, SPLITS[d->split]);
  }
  if (t->sends_midi && d->port) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"port\": ");
    ctui_json_quote(b, d->port);
  }
  if (t->takes_audio && d->audio_in.source) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"audio_from\": {\"source\": ");
    ctui_json_quote(b, d->audio_in.source);
    ctui_buf_printf(b, ", \"channel\": %" PRIu32 ", \"channels\": %" PRIu32 "}",
                    d->audio_in.channel, d->audio_in.channels);
  }
  if (t->role == DAW_ROLE_RACK && d->dry_bands) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"dry\": \"bands\"");
  }
  if (t->role == DAW_ROLE_RACK) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"chains\": [");
    for (size_t i = 0; i < d->n_chains; i++) {
      indent(b, in + 2);
      daw_devjson_chain(j, b, d->chains[i], in + 2);
      if (i + 1 < d->n_chains) {
        ctui_buf_add(b, ",", 1);
      }
    }
    if (d->n_chains) {
      indent(b, in + 1);
    }
    ctui_buf_printf(b, "],");
    if (d->n_returns) { /* a drum rack's returns (d5b) */
      indent(b, in + 1);
      ctui_buf_printf(b, "\"returns\": [");
      for (size_t i = 0; i < d->n_returns; i++) {
        indent(b, in + 2);
        daw_devjson_chain(j, b, d->returns[i], in + 2);
        if (i + 1 < d->n_returns) {
          ctui_buf_add(b, ",", 1);
        }
      }
      indent(b, in + 1);
      ctui_buf_printf(b, "],");
    }
    indent(b, in + 1);
    ctui_buf_printf(b, "\"macros\": [");
    int n_out = 0;
    for (size_t m = 0; m < d->n_maps; m++) {
      const DAW_MACRO_MAP *mp = &d->maps[m];
      char head[32];
      snprintf(head, sizeof head, "{\"macro\": %u, ", mp->macro + 1);
      if (!target_out(b, d, mp->device, mp->param, mp->by_id, head, n_out,
                      in)) {
        continue; /* gone: nothing to write */
      }
      n_out++;
      ctui_buf_printf(b, ", \"min\": ");
      daw_devjson_number(b, mp->min);
      ctui_buf_printf(b, ", \"max\": ");
      daw_devjson_number(b, mp->max);
      ctui_buf_add(b, "}", 1);
    }
    if (n_out) {
      indent(b, in + 1);
    }
    ctui_buf_add(b, "]", 1);
    if (d->n_routes) { /* its modulators' routes (d13) */
      ctui_buf_printf(b, ",");
      indent(b, in + 1);
      ctui_buf_printf(b, "\"modulation\": [");
      n_out = 0;
      for (size_t m = 0; m < d->n_routes; m++) {
        const DAW_MOD_ROUTE *r = &d->routes[m];
        char head[32];
        snprintf(head, sizeof head, "{\"mod\": %u, ", r->mod + 1);
        if (!target_out(b, d, r->device, r->param, r->by_id, head, n_out, in)) {
          continue;
        }
        n_out++;
        ctui_buf_printf(b, ", \"depth\": ");
        daw_devjson_number(b, r->depth);
        ctui_buf_add(b, "}", 1);
      }
      if (n_out) {
        indent(b, in + 1);
      }
      ctui_buf_add(b, "]", 1);
    }
  }
  indent(b, in);
  ctui_buf_add(b, "}", 1);
}

/* --- reading ----------------------------------------------------------- */

static void *fail(DAW_DEVJSON *r, const char *what, const char *why) {
  snprintf(r->err, r->errlen, "%s%s%s", what, why[0] ? ": " : "", why);
  return NULL;
}

static const DAW_KEYMAP *keymap(DAW_DEVJSON *r, const CTUI_JSON *v) {
  const char *src = ctui_json_str(ctui_json_get(v, "source"), "");
  const char *path = ctui_json_str(ctui_json_get(v, "path"), "");
  char buf[4096];
  if (r->path_in && path[0]) {
    path = r->path_in(r, path, buf, sizeof buf);
  }
  const char *name = ctui_json_str(ctui_json_get(v, "name"), "");
  size_t s = 1;
  while (s < N_SOURCES && strcmp(SOURCES[s], src)) {
    s++;
  }
  if (s == N_SOURCES || !path[0]) {
    return fail(r, "a keymap", "no source this version knows");
  }
  /* the project's own, loaded once already */
  for (size_t i = 0; i < r->p->n_keymaps; i++) {
    const DAW_KEYMAP *k = r->p->keymaps[i];
    if (k->source == s && k->path && !strcmp(k->path, path) &&
        (s != DAW_KEYMAP_KIT || !strcmp(k->name, name))) {
      return k;
    }
  }
  DAW_KEYMAP *k = NULL;
  DAW_FOLDER f;
  switch ((DAW_KEYMAP_SOURCE)s) {
  case DAW_KEYMAP_SFZ:
    k = daw_sfz_load(r->p, path, r->head, NULL, r->err, r->errlen);
    break;
  case DAW_KEYMAP_FILE:
  case DAW_KEYMAP_PAD:
    k = daw_folder_single(r->p, path, r->head, s == DAW_KEYMAP_PAD, r->err,
                          r->errlen);
    break;
  case DAW_KEYMAP_FOLDER:
  case DAW_KEYMAP_KIT:
    if (!daw_folder_load(r->p, path, r->head, &f, r->err, r->errlen)) {
      return NULL;
    }
    k = s == DAW_KEYMAP_FOLDER ? f.map : NULL;
    for (size_t i = 0; s == DAW_KEYMAP_KIT && i < f.n_pads && !k; i++) {
      k = !strcmp(f.pads[i].map->name, name) ? f.pads[i].map : NULL;
    }
    daw_folder_free(&f);
    if (!k) {
      return fail(r, path,
                  s == DAW_KEYMAP_KIT ? "no such pad in it any more"
                                      : "not an instrument any more");
    }
    break;
  default:
    break;
  }
  return k;
}

/* a device's sample read whole; one that won't read, with r->warn: an
 * empty one keeping its path (the device silent, saved again as it
 * was), the reason a line there */
static const DAW_SAMPLE *sample(DAW_DEVJSON *r, const char *path) {
  char buf[4096];
  if (r->path_in) {
    path = r->path_in(r, path, buf, sizeof buf);
  }
  const DAW_SAMPLE *s = daw_sample_load_ir(r->p, path, r->err, r->errlen);
  if (s || !r->warn) {
    return s;
  }
  size_t used = strlen(r->warn);
  snprintf(r->warn + used, r->warnlen - used, "%s\n", r->err);
  s = daw_sample_add(r->p, path, NULL, 0, 0, 0);
  if (!s) {
    fail(r, path, "out of memory");
  }
  return s;
}

/* a keymap that didn't load (r->err says why): an empty one keeping its
 * source, the reason a line of r->warn; NULL out of memory */
static const DAW_KEYMAP *placeholder(DAW_DEVJSON *r, const CTUI_JSON *v) {
  const char *src = ctui_json_str(ctui_json_get(v, "source"), "");
  const char *path = ctui_json_str(ctui_json_get(v, "path"), "");
  char buf[4096];
  if (r->path_in && path[0]) {
    path = r->path_in(r, path, buf, sizeof buf);
  }
  size_t s = 1;
  while (s < N_SOURCES && strcmp(SOURCES[s], src)) {
    s++;
  }
  size_t used = strlen(r->warn);
  snprintf(r->warn + used, r->warnlen - used, "%s\n", r->err);
  DAW_KEYMAP *k = daw_keymap_add(
      r->p, ctui_json_str(ctui_json_get(v, "name"), "(missing)"));
  if (k && s < N_SOURCES && path[0] &&
      !daw_keymap_source(k, (DAW_KEYMAP_SOURCE)s, path)) {
    return NULL;
  }
  return k;
}

static float num_or(const CTUI_JSON *v, float def) {
  return v && v->type == CTUI_JSON_NUMBER ? (float)v->number : def;
}

int daw_devjson_chain_fields(DAW_DEVJSON *r, DAW_CHAIN *ch, const CTUI_JSON *v,
                             int depth) {
  const CTUI_JSON *keys = ctui_json_get(v, "keys");
  const CTUI_JSON *vel = ctui_json_get(v, "velocity");
  const CTUI_JSON *sel = ctui_json_get(v, "selector");
  ch->mixer.volume = num_or(ctui_json_get(v, "volume"), 1.0f);
  ch->mixer.pan = num_or(ctui_json_get(v, "pan"), 0.0f);
  ch->mixer.mute = ctui_json_bool(ctui_json_get(v, "mute"), 0);
  ch->mixer.solo = ctui_json_bool(ctui_json_get(v, "solo"), 0);
  const CTUI_JSON *sends = ctui_json_get(v, "sends");
  for (int k = 0; sends && sends->type == CTUI_JSON_ARRAY && k < sends->count &&
                  k < DAW_SENDS;
       k++) {
    const float g = num_or(&sends->items[k], 0.0f);
    ch->mixer.send[k] = g > 0.0f ? g : 0.0f;
  }
  ch->pre = ctui_json_bool(ctui_json_get(v, "pre"), 0);
  if (keys && keys->type == CTUI_JSON_ARRAY && keys->count == 2) {
    ch->key_lo = (uint8_t)(ctui_json_int(&keys->items[0], 0) & 127);
    ch->key_hi = (uint8_t)(ctui_json_int(&keys->items[1], 127) & 127);
  }
  if (vel && vel->type == CTUI_JSON_ARRAY && vel->count == 2) {
    ch->vel_lo = num_or(&vel->items[0], 0.0f);
    ch->vel_hi = num_or(&vel->items[1], 1.0f);
  }
  if (sel && sel->type == CTUI_JSON_ARRAY && sel->count == 2) {
    ch->sel_lo = num_or(&sel->items[0], 0.0f);
    ch->sel_hi = num_or(&sel->items[1], 127.0f);
  }
  int play = ctui_json_int(ctui_json_get(v, "play"), -1);
  ch->play_note = play >= 0 && play < 128 ? play : -1;
  ch->choke = ctui_json_uint(ctui_json_get(v, "choke"), 0);
  const CTUI_JSON *devs = ctui_json_get(v, "devices");
  for (int i = 0; devs && devs->type == CTUI_JSON_ARRAY && i < devs->count;
       i++) {
    if (!daw_devjson_build(r, ch, ch->n_devices, &devs->items[i], depth + 1)) {
      return 0;
    }
  }
  return 1;
}

/* a macro's target from its path inside rack ([] the rack itself) */
static DAW_DEVICE *walk(DAW_DEVICE *rack, const CTUI_JSON *path) {
  if (!path || path->type != CTUI_JSON_ARRAY || path->count % 2) {
    return NULL;
  }
  DAW_DEVICE *d = rack;
  for (int i = 0; i < path->count; i += 2) {
    int k = ctui_json_int(&path->items[i], -1);
    int n = ctui_json_int(&path->items[i + 1], -1);
    if (k < 0 || (size_t)k >= daw_rack_inner_n(d) || n < 0 ||
        (size_t)n >= daw_rack_inner(d, (size_t)k)->n_devices) {
      return NULL;
    }
    d = daw_rack_inner(d, (size_t)k)->devices[n];
  }
  return d;
}

/* base64 text as bytes (malloc'd, their number in *len); NULL if it
 * isn't */
static void *unbase64(const char *s, size_t *len) {
  size_t n = strlen(s);
  unsigned char *out = n % 4 ? NULL : malloc(n / 4 * 3 + 1);
  size_t o = 0;
  for (size_t i = 0; out && i < n; i += 4) {
    uint32_t v = 0;
    int pad = 0;
    for (int k = 0; k < 4; k++) {
      const char *at = s[i + k] ? strchr(B64, s[i + k]) : NULL;
      if (s[i + k] == '=' && i + 4 == n && k >= 2) {
        pad++;
      } else if (!at || pad) {
        free(out);
        return NULL;
      }
      v = v << 6 | (uint32_t)(at ? at - B64 : 0);
    }
    out[o++] = (unsigned char)(v >> 16);
    if (pad < 2) {
      out[o++] = (unsigned char)(v >> 8);
    }
    if (pad < 1) {
      out[o++] = (unsigned char)v;
    }
  }
  *len = o;
  return out;
}

static void warn_add(DAW_DEVJSON *r, const char *line) {
  if (!r->warn) { /* the caller asked for none */
    return;
  }
  size_t used = strlen(r->warn);
  snprintf(r->warn + used, r->warnlen - used, "%s\n", line);
}

/* a plugin device's data: the state in v (a file's or inline), else
 * none -- its values the file's, unless it never played (fresh: they're
 * the plugin's to read back) */
static int plugin_data(DAW_DEVJSON *r, DAW_DEVICE *d, const CTUI_JSON *v) {
  const char *file = ctui_json_str(ctui_json_get(v, "state"), "");
  const char *inl = ctui_json_str(ctui_json_get(v, "state64"), "");
  void *st = NULL;
  size_t len = 0;
  if (file[0] && r->state_in) {
    st = r->state_in(r, file, &len);
  } else if (inl[0] && !(st = unbase64(inl, &len)) && r->warn) {
    warn_add(r, "a plugin's state isn't base64: it starts from its values");
  }
  DAW_BRIDGE_DATA *bd = daw_bridge_data_add(r->p, st, len);
  free(st);
  if (!bd) {
    snprintf(r->err, r->errlen, "out of memory");
    return 0;
  }
  bd->fresh = ctui_json_bool(ctui_json_get(v, "fresh"), 0);
  d->data = bd;
  return 1;
}

DAW_DEVICE *daw_devjson_build(DAW_DEVJSON *r, DAW_CHAIN *c, size_t at,
                              const CTUI_JSON *v, int depth) {
  if (depth > MAX_DEPTH) {
    return fail(r, "the preset", "racks nested too deep");
  }
  const char *id = ctui_json_str(ctui_json_get(v, "type"), "");
  const DAW_DEVICE_TYPE *t = daw_device_type(id);
  const CTUI_JSON *pv = ctui_json_get(v, "plugin");
  if (!t && pv && pv->type == CTUI_JSON_OBJECT) {
    char what[160];
    snprintf(what, sizeof what, "%.64s (%.16s)",
             ctui_json_str(ctui_json_get(pv, "name"), "a plugin"),
             ctui_json_str(ctui_json_get(pv, "format"), "?"));
    if (!r->placeholders) {
      return fail(r, what, "not installed here");
    }
    id = ctui_json_bool(ctui_json_get(pv, "instrument"), 0)
             ? "daw.missing_instrument"
             : "daw.missing";
    t = daw_device_type(id);
    if (r->warn) {
      char line[256];
      snprintf(line, sizeof line, "%s isn't installed here: kept as it was",
               what);
      warn_add(r, line);
    }
  }
  if (!t) {
    char what[96];
    snprintf(what, sizeof what, "\"%.64s\"", id);
    return fail(r, what, "no such device here");
  }
  DAW_DEVICE *d = daw_chain_insert(c, at, id);
  if (!d) {
    return fail(r, "the preset", "out of memory");
  }
  d->bypass = ctui_json_bool(ctui_json_get(v, "bypass"), 0);
  const CTUI_JSON *ps = ctui_json_get(v, "params");
  for (int i = 0; ps && ps->type == CTUI_JSON_OBJECT && i < ps->count; i++) {
    char *end;
    unsigned long pid = strtoul(ps->keys[i], &end, 10);
    int idx = *end ? -1 : daw_param_by_id(t, (uint32_t)pid);
    if (idx >= 0 && ps->items[i].type == CTUI_JSON_NUMBER) {
      d->params[idx] =
          daw_param_clamp(&t->params[idx], (float)ps->items[i].number);
    }
  }
  d->folded = ctui_json_bool(ctui_json_get(v, "folded"), 0);
  {
    const double band = ctui_json_num(ctui_json_get(v, "band"), 0.0);
    d->band = band >= 0.0 && band < 16.0 ? (int)band : 0;
  }
  const CTUI_JSON *rv = ctui_json_get(v, "rack_view");
  const CTUI_JSON *rl = rv ? ctui_json_get(rv, "list") : NULL,
                  *rk = rv ? ctui_json_get(rv, "knobs") : NULL;
  d->show_list = rl ? (ctui_json_bool(rl, 0) ? 1 : -1) : 0;
  d->show_knobs = rk ? (ctui_json_bool(rk, 0) ? 1 : -1) : 0;
  const CTUI_JSON *names = ctui_json_get(v, "macro_names");
  for (int i = 0; names && names->type == CTUI_JSON_OBJECT && i < names->count;
       i++) {
    const int k = atoi(names->keys[i]) - 1;
    if (k >= 0 && k < DAW_MACROS) {
      snprintf(d->macro_name[k], sizeof d->macro_name[k], "%s",
               ctui_json_str(&names->items[i], ""));
    }
  }
  d->macro_notes = (uint8_t)ctui_json_uint(ctui_json_get(v, "macro_notes"), 0);
  const char *split = ctui_json_str(ctui_json_get(v, "split"), "");
  for (int k = 0;
       t->role == DAW_ROLE_RACK && k < (int)(sizeof SPLITS / sizeof *SPLITS);
       k++) {
    d->split = strcmp(split, SPLITS[k]) ? d->split : k;
  }
  if (t->sends_midi &&
      !daw_device_set_port(d, ctui_json_str(ctui_json_get(v, "port"), NULL))) {
    return fail(r, "the preset", "out of memory");
  }
  const CTUI_JSON *af = t->takes_audio ? ctui_json_get(v, "audio_from") : NULL;
  if (af &&
      !daw_device_set_audio(d, ctui_json_str(ctui_json_get(af, "source"), NULL),
                            ctui_json_uint(ctui_json_get(af, "channel"), 0),
                            ctui_json_uint(ctui_json_get(af, "channels"), 2))) {
    return fail(r, "the preset", "out of memory");
  }
  d->dry_bands = t->role == DAW_ROLE_RACK &&
                 !strcmp(ctui_json_str(ctui_json_get(v, "dry"), ""), "bands");
  const CTUI_JSON *fg = ctui_json_get(v, "folded_groups");
  if (fg && fg->type == CTUI_JSON_ARRAY) {
    d->folded_groups = 0;
    for (int i = 0; i < fg->count; i++) {
      const char *name = ctui_json_str(&fg->items[i], NULL);
      for (uint32_t g = 0; name && t->groups && g < t->n_groups && g < 32;
           g++) {
        if (!strcmp(t->groups[g], name)) {
          d->folded_groups |= 1u << g;
          break;
        }
      }
    }
  } else {
    daw_device_fold_default(d); /* from its parameters as read */
  }
  const CTUI_JSON *sh = ctui_json_get(v, "shown");
  /* a placeholder's are its plugin's ids: project.c's built() keeps them */
  if (sh && sh->type == CTUI_JSON_ARRAY && !daw_type_missing(t)) {
    d->configured = 1;
    for (int i = 0; i < sh->count; i++) {
      int idx = daw_param_by_id(t, (uint32_t)ctui_json_uint(&sh->items[i], 0));
      if (idx >= 0 && daw_device_shown(d, (uint32_t)idx) < 0 &&
          !daw_device_show(d, (uint32_t)idx, 1)) {
        return fail(r, "the preset", "out of memory");
      }
    }
  }
  if (t->plugin && !plugin_data(r, d, v)) {
    return NULL;
  }
  const CTUI_JSON *km = ctui_json_get(v, "keymap");
  if (km && is_sampler(t)) {
    d->data = keymap(r, km);
    if (!d->data && !(r->warn && (d->data = placeholder(r, km)))) {
      return NULL;
    }
  }
  const char *sp = ctui_json_str(ctui_json_get(v, "sample"), "");
  if (sp[0] && takes_sample(t) && !(d->data = sample(r, sp))) {
    return NULL;
  }
  if (r->built && !r->built(r, d, v)) {
    return NULL;
  }
  const CTUI_JSON *chains = ctui_json_get(v, "chains");
  for (int i = 0; t->role == DAW_ROLE_RACK && chains &&
                  chains->type == CTUI_JSON_ARRAY && i < chains->count;
       i++) {
    const CTUI_JSON *cv = &chains->items[i];
    DAW_CHAIN *ch =
        daw_rack_add_chain(d, ctui_json_str(ctui_json_get(cv, "name"), ""));
    if (!ch) {
      return fail(r, "the preset", "out of memory");
    }
    if (!daw_devjson_chain_fields(r, ch, cv, depth)) {
      return NULL;
    }
  }
  const CTUI_JSON *rets = ctui_json_get(v, "returns");
  for (int i = 0;
       t->role == DAW_ROLE_RACK && rets && rets->type == CTUI_JSON_ARRAY &&
       i < rets->count && i < DAW_SENDS;
       i++) {
    const CTUI_JSON *cv = &rets->items[i];
    DAW_CHAIN *ch =
        daw_rack_add_return(d, ctui_json_str(ctui_json_get(cv, "name"), ""));
    if (!ch) {
      return fail(r, "the preset", "out of memory");
    }
    if (!daw_devjson_chain_fields(r, ch, cv, depth)) {
      return NULL;
    }
  }
  const CTUI_JSON *macros = ctui_json_get(v, "macros");
  for (int i = 0; t->role == DAW_ROLE_RACK && macros &&
                  macros->type == CTUI_JSON_ARRAY && i < macros->count;
       i++) {
    const CTUI_JSON *mv = &macros->items[i];
    int macro = ctui_json_int(ctui_json_get(mv, "macro"), 0) - 1;
    DAW_DEVICE *to = walk(d, ctui_json_get(mv, "device"));
    const CTUI_JSON *pid = ctui_json_get(mv, "param");
    if (to && pid && macro >= 0 && daw_device_missing(to)) {
      /* a placeholder's: by the plugin's id, kept for when it's scanned */
      if (!daw_macro_map_by_id(d, (uint32_t)macro, to, ctui_json_uint(pid, 0),
                               num_or(ctui_json_get(mv, "min"), 0.0f),
                               num_or(ctui_json_get(mv, "max"), 1.0f)) &&
          macro < DAW_MACROS) {
        return fail(r, "the preset", "out of memory");
      }
      continue;
    }
    int idx = to ? daw_param_by_id(to->type, ctui_json_uint(pid, 0)) : -1;
    DAW_MACRO_MAP *m =
        idx >= 0 && macro >= 0
            ? daw_macro_map(r->p, d, (uint32_t)macro, to, (uint32_t)idx)
            : NULL;
    if (m) { /* else an older or a broken mapping: skipped */
      const DAW_PARAM_INFO *pi = &to->type->params[idx];
      m->min = daw_param_clamp(pi, num_or(ctui_json_get(mv, "min"), pi->min));
      m->max = daw_param_clamp(pi, num_or(ctui_json_get(mv, "max"), pi->max));
    }
  }
  const CTUI_JSON *mods = ctui_json_get(v, "modulation");
  for (int i = 0; t->role == DAW_ROLE_RACK && mods &&
                  mods->type == CTUI_JSON_ARRAY && i < mods->count;
       i++) {
    const CTUI_JSON *mv = &mods->items[i];
    int mod = ctui_json_int(ctui_json_get(mv, "mod"), 0) - 1;
    DAW_DEVICE *to = walk(d, ctui_json_get(mv, "device"));
    const CTUI_JSON *pid = ctui_json_get(mv, "param");
    if (to && pid && mod >= 0 && daw_device_missing(to)) {
      /* a placeholder's: by the plugin's id (the mappings' above) */
      if (!daw_mod_route_by_id(d, (uint32_t)mod, to, ctui_json_uint(pid, 0),
                               num_or(ctui_json_get(mv, "depth"), 0.0f)) &&
          mod < DAW_RACK_MODS) {
        return fail(r, "the preset", "out of memory");
      }
      continue;
    }
    int idx = to ? daw_param_by_id(to->type, ctui_json_uint(pid, 0)) : -1;
    if (idx >= 0 && mod >= 0 &&
        !daw_mod_route(d, (uint32_t)mod, to, (uint32_t)idx,
                       num_or(ctui_json_get(mv, "depth"), 0.0f)) &&
        r->warn) { /* a broken route: skipped */
      warn_add(r, "a modulator's route that doesn't fit: left out");
    }
  }
  return d;
}
