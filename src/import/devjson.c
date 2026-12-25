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

static int is_sampler(const DAW_DEVICE_TYPE *type) {
  return !strcmp(type->id, "daw.sampler");
}

/* a device whose data is one sample read whole: device.h's (utrk.voice's
 * sample is the project's own, project.c) */
static int takes_sample(const DAW_DEVICE_TYPE *type) {
  return daw_type_takes_sample(type);
}

static const char B64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* --- writing ----------------------------------------------------------- */

static void base64(CTUI_BUF *buf, const unsigned char *bytes, size_t len) {
  for (size_t i = 0; i < len; i += 3) {
    uint32_t value = (uint32_t)bytes[i] << 16;
    value |= i + 1 < len ? (uint32_t)bytes[i + 1] << 8 : 0;
    value |= i + 2 < len ? bytes[i + 2] : 0;
    char q[4] = {B64[value >> 18], B64[(value >> 12) & 63],
                 i + 1 < len ? B64[(value >> 6) & 63] : '=',
                 i + 2 < len ? B64[value & 63] : '='};

    ctui_buf_add(buf, q, 4);
  }
}

static void indent(CTUI_BUF *buf, int depth) {
  ctui_buf_printf(buf, "\n%*s", depth * 2, "");
}

/* a float as the shortest text that reads back to the same bits (0.2,
 * not 0.200000003), a '.' whatever the locale */
void daw_devjson_number(CTUI_BUF *buf, float value) {
  char text[32];
  for (int digits = 6; digits <= 9; digits++) {
    snprintf(text, sizeof text, "%.*g", digits, (double)value);
    if ((float)strtod(text, NULL) == value) {
      break; /* both in the same locale: the comparison holds */
    }
  }

  for (char *c = text; *c; c++) {
    if (*c == ',') {
      *c = '.';
    }
  }

  ctui_buf_add(buf, text, strlen(text));
}

/* the path from rack to the device with id, its indices into out (chain,
 * device, ...): how many, -1 if it isn't inside */
static int path_to(const DAW_DEVICE *rack, uint32_t id, int *out, int cap) {
  if (cap < 2) {
    return -1;
  }

  for (size_t k = 0; k < daw_rack_inner_n(rack); k++) {
    const DAW_CHAIN *chain = daw_rack_inner(rack, k);
    for (size_t i = 0; i < chain->n_devices; i++) {
      out[0] = (int)k;
      out[1] = (int)i;

      if (chain->devices[i]->id == id) {
        return 2;
      }

      int count = path_to(chain->devices[i], id, out + 2, cap - 2);
      if (count >= 0) {
        return count + 2;
      }
    }
  }

  return -1;
}

void daw_devjson_chain(DAW_DEVJSON *json_io, CTUI_BUF *buf,
                       const DAW_CHAIN *chain, int in) {
  ctui_buf_add(buf, "{", 1);
  indent(buf, in + 1);
  ctui_buf_add(buf, "\"name\": ", 8);
  ctui_json_quote(buf, chain->name);
  ctui_buf_printf(buf, ",");
  indent(buf, in + 1);
  ctui_buf_printf(buf, "\"volume\": ");
  daw_devjson_number(buf, chain->mixer.volume);
  ctui_buf_printf(buf, ", \"pan\": ");
  daw_devjson_number(buf, chain->mixer.pan);
  ctui_buf_printf(buf, ", \"mute\": %s, \"solo\": %s,",
                  chain->mixer.mute ? "true" : "false",
                  chain->mixer.solo ? "true" : "false");
  /* its sends up to the last one on (d5b); a return's pre */
  int sends = DAW_SENDS;

  while (sends > 0 && chain->mixer.send[sends - 1] == 0.0f) {
    sends--;
  }

  if (sends || chain->pre) {
    indent(buf, in + 1);
  }

  if (sends) {
    ctui_buf_printf(buf, "\"sends\": [");
    for (int k = 0; k < sends; k++) {
      daw_devjson_number(buf, chain->mixer.send[k]);
      ctui_buf_printf(buf, "%s", k + 1 < sends ? ", " : "],");
    }
  }

  if (chain->pre) {
    ctui_buf_printf(buf, "%s\"pre\": true,", sends ? " " : "");
  }

  indent(buf, in + 1);
  ctui_buf_printf(buf, "\"keys\": [%u, %u], \"velocity\": [", chain->key_lo,
                  chain->key_hi);
  daw_devjson_number(buf, chain->vel_lo);
  ctui_buf_printf(buf, ", ");
  daw_devjson_number(buf, chain->vel_hi);
  ctui_buf_printf(buf, "], \"selector\": [");
  daw_devjson_number(buf, chain->sel_lo);
  ctui_buf_printf(buf, ", ");
  daw_devjson_number(buf, chain->sel_hi);
  ctui_buf_printf(buf, "], \"play\": %d, \"choke\": %u,", chain->play_note,
                  chain->choke);
  indent(buf, in + 1);
  ctui_buf_printf(buf, "\"devices\": [");

  for (size_t i = 0; i < chain->n_devices; i++) {
    indent(buf, in + 2);
    daw_devjson_device(json_io, buf, chain->devices[i], in + 2);

    if (i + 1 < chain->n_devices) {
      ctui_buf_add(buf, ",", 1);
    }
  }

  if (chain->n_devices) {
    indent(buf, in + 1);
  }

  ctui_buf_add(buf, "]", 1);
  indent(buf, in);
  ctui_buf_add(buf, "}", 1);
}

/* an effect rack's split (d10d), by model.h's DAW_RACK_SPLIT_MODE */
static const char *const SPLITS[] = {"whole",      "bands",    "mid_side",
                                     "left_right", "bands_12", "bands_linear"};

/* a mapping's or a route's target inside rack `device`: head ("{\"macro\": 1,
 * "), its path ([] the rack itself) and its parameter by id, the object left
 * open; 0 (nothing written) when it's gone */
static int target_out(CTUI_BUF *buf, const DAW_DEVICE *device, uint32_t id,
                      uint32_t param, int by_id, const char *head, int n_out,
                      int in) {
  int path[2 * MAX_DEPTH + 2];
  int count =
      id == device->id ? 0 : path_to(device, id, path, 2 * MAX_DEPTH + 2);
  const DAW_DEVICE *to = NULL;

  if (count == 0) {
    to = device;
  }

  else if (count > 0) {
    to = device;
    for (int i = 0; i < count; i += 2) {
      to = daw_rack_inner(to, (size_t)path[i])->devices[path[i + 1]];
    }
  }

  /* by_id: a placeholder's, the plugin's id as it came */
  if (!to ||
      (by_id ? !daw_type_missing(to->type) : param >= to->type->n_params)) {
    return 0;
  }

  ctui_buf_printf(buf, "%s", n_out ? "," : "");
  indent(buf, in + 2);
  ctui_buf_printf(buf, "%s\"device\": [", head);

  for (int i = 0; i < count; i++) {
    ctui_buf_printf(buf, "%s%d", i ? ", " : "", path[i]);
  }

  ctui_buf_printf(buf, "], \"param\": %u",
                  by_id ? param : to->type->params[param].id);
  return 1;
}

void daw_devjson_device(DAW_DEVJSON *json_io, CTUI_BUF *other_buf,
                        const DAW_DEVICE *device, int in) {
  const DAW_DEVICE_TYPE *type = device->type;
  ctui_buf_add(other_buf, "{", 1);
  indent(other_buf, in + 1);
  ctui_buf_printf(other_buf, "\"type\": ");
  ctui_json_quote(other_buf, type->id);

  if (device->bypass) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"bypass\": true");
  }

  for (uint32_t k = 0, any = 0; k < DAW_MACROS; k++) {
    if (device->macro_name[k][0]) {
      ctui_buf_printf(other_buf, "%s", any++ ? ", " : ",");
      if (any == 1) {
        indent(other_buf, in + 1);
        ctui_buf_printf(other_buf, "\"macro_names\": {");
      }

      ctui_buf_printf(other_buf, "\"%u\": ", k + 1);
      ctui_json_quote(other_buf, device->macro_name[k]);
    }

    if (k + 1 == DAW_MACROS && any) {
      ctui_buf_printf(other_buf, "}");
    }
  }

  if (device->macro_notes) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"macro_notes\": %u", device->macro_notes);
  }

  if (device->folded) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"folded\": true");
  }

  if (device->band > 0) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"band\": %d", device->band);
  }

  if (device->show_list || device->show_knobs) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"rack_view\": {");

    if (device->show_list) {
      ctui_buf_printf(other_buf, "\"list\": %s",
                      device->show_list > 0 ? "true" : "false");
    }

    if (device->show_knobs) {
      ctui_buf_printf(other_buf, "%s\"knobs\": %s",
                      device->show_list ? ", " : "",
                      device->show_knobs > 0 ? "true" : "false");
    }

    ctui_buf_add(other_buf, "}", 1);
  }

  /* its groups folded, by name; written empty too for a type that starts
   * some folded (absent: as the type starts them) */
  if (type->groups && (device->folded_groups || type->folded)) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"folded_groups\": [");
    int any = 0;

    for (uint32_t g = 0; g < type->n_groups && g < 32; g++) {
      if (device->folded_groups & (1u << g)) {
        ctui_buf_printf(other_buf, "%s", any++ ? ", " : "");
        ctui_json_quote(other_buf, type->groups[g]);
      }
    }

    ctui_buf_add(other_buf, "]", 1);
  }

  if (json_io->extra) {
    json_io->extra(json_io, other_buf, device, in);
  }

  const DAW_BRIDGE_PLUGIN *plugin = type->plugin;
  if (plugin) {
    /* what a host without it keeps it as (missing.h) */
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"plugin\": {\"format\": \"vst3\", \"name\": ");
    ctui_json_quote(other_buf, type->name);
    ctui_buf_printf(other_buf, ", \"vendor\": ");
    ctui_json_quote(other_buf, plugin->vendor ? plugin->vendor : "");
    ctui_buf_printf(other_buf, ", \"id\": ");
    ctui_json_quote(other_buf, plugin->cid);
    ctui_buf_printf(other_buf, ", \"instrument\": %s}",
                    type->role == DAW_ROLE_INSTRUMENT ? "true" : "false");
  }

  const DAW_BRIDGE_DATA *data = plugin ? device->data : NULL;
  if (data && data->fresh) {
    /* never played: its values still its own */
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"fresh\": true");
  }

  if (data && data->state && data->state_len) {
    char buf[4096];
    const char *path =
        json_io->state_out
            ? json_io->state_out(json_io, device, data->state, data->state_len,
                                 buf, sizeof buf)
            : NULL;

    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);

    if (path) {
      ctui_buf_printf(other_buf, "\"state\": ");
      ctui_json_quote(other_buf, path);
    }

    else {
      ctui_buf_printf(other_buf, "\"state64\": \"");
      base64(other_buf, data->state, data->state_len);
      ctui_buf_add(other_buf, "\"", 1);
    }
  }

  ctui_buf_printf(other_buf, ",");
  indent(other_buf, in + 1);
  ctui_buf_printf(other_buf, "\"params\": {");
  int first = 1;

  for (uint32_t i = 0; i < type->n_params; i++) {
    /* a rack's modulators (d13) only where they're set: 64 lines of
     * defaults in every rack otherwise */
    if ((type->params[i].flags & DAW_PARAM_HIDDEN) ||
        (type->role == DAW_ROLE_RACK && daw_rack_mod_of(i) >= 0 &&
         device->params[i] == type->params[i].def)) {
      continue;
    }

    ctui_buf_printf(other_buf, "%s", first ? "" : ",");
    indent(other_buf, in + 2);
    ctui_buf_printf(other_buf, "\"%u\": ", type->params[i].id);
    daw_devjson_number(other_buf, device->params[i]);
    first = 0;
  }

  if (!first) {
    indent(other_buf, in + 1);
  }

  ctui_buf_add(other_buf, "}", 1);
  if (device->configured) {
    /* a plugin's knobs, as picked (d6c2) */
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"shown\": [");

    for (size_t i = 0; i < device->n_shown; i++) {
      ctui_buf_printf(other_buf, "%s%u", i ? ", " : "",
                      type->params[device->shown[i]].id);
    }

    ctui_buf_add(other_buf, "]", 1);
  }

  const DAW_KEYMAP *keymap = is_sampler(type) ? device->data : NULL;
  if (keymap && keymap->source != DAW_KEYMAP_MADE &&
      keymap->source < N_SOURCES && keymap->path) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"keymap\": {\"source\": \"%s\", \"path\": ",
                    SOURCES[keymap->source]);
    char buf[4096];
    const char *path = json_io->path_out
                           ? json_io->path_out(json_io, keymap, buf, sizeof buf)
                           : NULL;

    ctui_json_quote(other_buf, path ? path : keymap->path);
    ctui_buf_printf(other_buf, ", \"name\": ");
    ctui_json_quote(other_buf, keymap->name);
    ctui_buf_add(other_buf, "}", 1);
  }

  const DAW_SAMPLE *sample = takes_sample(type) ? device->data : NULL;
  if (sample && sample->path) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"sample\": ");
    char buf[4096];
    const char *path =
        json_io->sample_out
            ? json_io->sample_out(json_io, sample, buf, sizeof buf)
            : NULL;

    ctui_json_quote(other_buf, path ? path : sample->path);
  }

  if (type->role == DAW_ROLE_RACK && device->split > DAW_RACK_WHOLE &&
      device->split < (int)(sizeof SPLITS / sizeof *SPLITS)) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"split\": ");
    ctui_json_quote(other_buf, SPLITS[device->split]);
  }

  if (type->sends_midi && device->port) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"port\": ");
    ctui_json_quote(other_buf, device->port);
  }

  if (type->takes_audio && device->audio_in.source) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"audio_from\": {\"source\": ");
    ctui_json_quote(other_buf, device->audio_in.source);
    ctui_buf_printf(other_buf,
                    ", \"channel\": %" PRIu32 ", \"channels\": %" PRIu32 "}",
                    device->audio_in.channel, device->audio_in.channels);
  }

  if (type->role == DAW_ROLE_RACK && device->dry_bands) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"dry\": \"bands\"");
  }

  if (type->role == DAW_ROLE_RACK) {
    ctui_buf_printf(other_buf, ",");
    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"chains\": [");

    for (size_t i = 0; i < device->n_chains; i++) {
      indent(other_buf, in + 2);
      daw_devjson_chain(json_io, other_buf, device->chains[i], in + 2);

      if (i + 1 < device->n_chains) {
        ctui_buf_add(other_buf, ",", 1);
      }
    }

    if (device->n_chains) {
      indent(other_buf, in + 1);
    }

    ctui_buf_printf(other_buf, "],");
    if (device->n_returns) {
      /* a drum rack's returns (d5b) */
      indent(other_buf, in + 1);
      ctui_buf_printf(other_buf, "\"returns\": [");

      for (size_t i = 0; i < device->n_returns; i++) {
        indent(other_buf, in + 2);
        daw_devjson_chain(json_io, other_buf, device->returns[i], in + 2);

        if (i + 1 < device->n_returns) {
          ctui_buf_add(other_buf, ",", 1);
        }
      }

      indent(other_buf, in + 1);
      ctui_buf_printf(other_buf, "],");
    }

    indent(other_buf, in + 1);
    ctui_buf_printf(other_buf, "\"macros\": [");
    int n_out = 0;

    for (size_t count = 0; count < device->n_maps; count++) {
      const DAW_MACRO_MAP *mapped = &device->maps[count];
      char head[32];

      snprintf(head, sizeof head, "{\"macro\": %u, ", mapped->macro + 1);
      if (!target_out(other_buf, device, mapped->device, mapped->param,
                      mapped->by_id, head, n_out, in)) {
        continue; /* gone: nothing to write */
      }

      n_out++;
      ctui_buf_printf(other_buf, ", \"min\": ");
      daw_devjson_number(other_buf, mapped->min);
      ctui_buf_printf(other_buf, ", \"max\": ");
      daw_devjson_number(other_buf, mapped->max);
      ctui_buf_add(other_buf, "}", 1);
    }

    if (n_out) {
      indent(other_buf, in + 1);
    }

    ctui_buf_add(other_buf, "]", 1);
    if (device->n_routes) {
      /* its modulators' routes (d13) */
      ctui_buf_printf(other_buf, ",");
      indent(other_buf, in + 1);
      ctui_buf_printf(other_buf, "\"modulation\": [");
      n_out = 0;

      for (size_t count = 0; count < device->n_routes; count++) {
        const DAW_MOD_ROUTE *route = &device->routes[count];
        char head[32];

        snprintf(head, sizeof head, "{\"mod\": %u, ", route->mod + 1);
        if (!target_out(other_buf, device, route->device, route->param,
                        route->by_id, head, n_out, in)) {
          continue;
        }

        n_out++;
        ctui_buf_printf(other_buf, ", \"depth\": ");
        daw_devjson_number(other_buf, route->depth);
        ctui_buf_add(other_buf, "}", 1);
      }

      if (n_out) {
        indent(other_buf, in + 1);
      }

      ctui_buf_add(other_buf, "]", 1);
    }
  }

  indent(other_buf, in);
  ctui_buf_add(other_buf, "}", 1);
}

/* --- reading ----------------------------------------------------------- */

static void *fail(DAW_DEVJSON *json_io, const char *what, const char *why) {
  snprintf(json_io->err, json_io->errlen, "%s%s%s", what, why[0] ? ": " : "",
           why);
  return NULL;
}

static const DAW_KEYMAP *keymap(DAW_DEVJSON *json_io, const CTUI_JSON *value) {
  const char *src = ctui_json_str(ctui_json_get(value, "source"), "");
  const char *path = ctui_json_str(ctui_json_get(value, "path"), "");
  char buf[4096];

  if (json_io->path_in && path[0]) {
    path = json_io->path_in(json_io, path, buf, sizeof buf);
  }

  const char *name = ctui_json_str(ctui_json_get(value, "name"), "");
  size_t s = 1;

  while (s < N_SOURCES && strcmp(SOURCES[s], src)) {
    s++;
  }

  if (s == N_SOURCES || !path[0]) {
    return fail(json_io, "a keymap", "no source this version knows");
  }

  /* the project's own, loaded once already */
  for (size_t i = 0; i < json_io->p->n_keymaps; i++) {
    const DAW_KEYMAP *keymap = json_io->p->keymaps[i];
    if (keymap->source == s && keymap->path && !strcmp(keymap->path, path) &&
        (s != DAW_KEYMAP_KIT || !strcmp(keymap->name, name))) {
      return keymap;
    }
  }

  DAW_KEYMAP *keymap = NULL;
  DAW_FOLDER folder;

  switch ((DAW_KEYMAP_SOURCE)s) {
  case DAW_KEYMAP_SFZ:
    keymap = daw_sfz_load(json_io->p, path, json_io->head, NULL, json_io->err,
                          json_io->errlen);
    break;
  case DAW_KEYMAP_FILE:
  case DAW_KEYMAP_PAD:
    keymap =
        daw_folder_single(json_io->p, path, json_io->head, s == DAW_KEYMAP_PAD,
                          json_io->err, json_io->errlen);
    break;
  case DAW_KEYMAP_FOLDER:
  case DAW_KEYMAP_KIT:
    if (!daw_folder_load(json_io->p, path, json_io->head, &folder, json_io->err,
                         json_io->errlen)) {
      return NULL;
    }

    keymap = s == DAW_KEYMAP_FOLDER ? folder.map : NULL;
    for (size_t i = 0; s == DAW_KEYMAP_KIT && i < folder.n_pads && !keymap;
         i++) {
      keymap =
          !strcmp(folder.pads[i].map->name, name) ? folder.pads[i].map : NULL;
    }

    daw_folder_free(&folder);
    if (!keymap) {
      return fail(json_io, path,
                  s == DAW_KEYMAP_KIT ? "no such pad in it any more"
                                      : "not an instrument any more");
    }

    break;
  default:
    break;
  }

  return keymap;
}

/* a device's sample read whole; one that won't read, with json_io->warn: an
 * empty one keeping its path (the device silent, saved again as it
 * was), the reason a line there */
static const DAW_SAMPLE *sample(DAW_DEVJSON *json_io, const char *path) {
  char buf[4096];
  if (json_io->path_in) {
    path = json_io->path_in(json_io, path, buf, sizeof buf);
  }

  const DAW_SAMPLE *sample =
      daw_sample_load_ir(json_io->p, path, json_io->err, json_io->errlen);
  if (sample || !json_io->warn) {
    return sample;
  }

  size_t used = strlen(json_io->warn);
  snprintf(json_io->warn + used, json_io->warnlen - used, "%s\n", json_io->err);
  sample = daw_sample_add(json_io->p, path, NULL, 0, 0, 0);

  if (!sample) {
    fail(json_io, path, "out of memory");
  }

  return sample;
}

/* a keymap that didn't load (json_io->err says why): an empty one keeping its
 * source, the reason a line of json_io->warn; NULL out of memory */
static const DAW_KEYMAP *placeholder(DAW_DEVJSON *json_io,
                                     const CTUI_JSON *value) {
  const char *src = ctui_json_str(ctui_json_get(value, "source"), "");
  const char *path = ctui_json_str(ctui_json_get(value, "path"), "");
  char buf[4096];

  if (json_io->path_in && path[0]) {
    path = json_io->path_in(json_io, path, buf, sizeof buf);
  }

  size_t s = 1;
  while (s < N_SOURCES && strcmp(SOURCES[s], src)) {
    s++;
  }

  size_t used = strlen(json_io->warn);
  snprintf(json_io->warn + used, json_io->warnlen - used, "%s\n", json_io->err);
  DAW_KEYMAP *keymap = daw_keymap_add(
      json_io->p, ctui_json_str(ctui_json_get(value, "name"), "(missing)"));

  if (keymap && s < N_SOURCES && path[0] &&
      !daw_keymap_source(keymap, (DAW_KEYMAP_SOURCE)s, path)) {
    return NULL;
  }

  return keymap;
}

static float num_or(const CTUI_JSON *value, float def) {
  return value && value->type == CTUI_JSON_NUMBER ? (float)value->number : def;
}

int daw_devjson_chain_fields(DAW_DEVJSON *json_io, DAW_CHAIN *chain,
                             const CTUI_JSON *value, int depth) {
  const CTUI_JSON *keys = ctui_json_get(value, "keys");
  const CTUI_JSON *velocity = ctui_json_get(value, "velocity");
  const CTUI_JSON *selector = ctui_json_get(value, "selector");

  chain->mixer.volume = num_or(ctui_json_get(value, "volume"), 1.0f);
  chain->mixer.pan = num_or(ctui_json_get(value, "pan"), 0.0f);
  chain->mixer.mute = ctui_json_bool(ctui_json_get(value, "mute"), 0);
  chain->mixer.solo = ctui_json_bool(ctui_json_get(value, "solo"), 0);
  const CTUI_JSON *sends = ctui_json_get(value, "sends");

  for (int k = 0; sends && sends->type == CTUI_JSON_ARRAY && k < sends->count &&
                  k < DAW_SENDS;
       k++) {
    const float gain = num_or(&sends->items[k], 0.0f);
    chain->mixer.send[k] = gain > 0.0f ? gain : 0.0f;
  }

  chain->pre = ctui_json_bool(ctui_json_get(value, "pre"), 0);
  if (keys && keys->type == CTUI_JSON_ARRAY && keys->count == 2) {
    chain->key_lo = (uint8_t)(ctui_json_int(&keys->items[0], 0) & 127);
    chain->key_hi = (uint8_t)(ctui_json_int(&keys->items[1], 127) & 127);
  }

  if (velocity && velocity->type == CTUI_JSON_ARRAY && velocity->count == 2) {
    chain->vel_lo = num_or(&velocity->items[0], 0.0f);
    chain->vel_hi = num_or(&velocity->items[1], 1.0f);
  }

  if (selector && selector->type == CTUI_JSON_ARRAY && selector->count == 2) {
    chain->sel_lo = num_or(&selector->items[0], 0.0f);
    chain->sel_hi = num_or(&selector->items[1], 127.0f);
  }

  int play = ctui_json_int(ctui_json_get(value, "play"), -1);
  chain->play_note = play >= 0 && play < 128 ? play : -1;
  chain->choke = ctui_json_uint(ctui_json_get(value, "choke"), 0);
  const CTUI_JSON *devs = ctui_json_get(value, "devices");

  for (int i = 0; devs && devs->type == CTUI_JSON_ARRAY && i < devs->count;
       i++) {
    if (!daw_devjson_build(json_io, chain, chain->n_devices, &devs->items[i],
                           depth + 1)) {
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

  DAW_DEVICE *device = rack;
  for (int i = 0; i < path->count; i += 2) {
    int value = ctui_json_int(&path->items[i], -1);
    int number = ctui_json_int(&path->items[i + 1], -1);

    if (value < 0 || (size_t)value >= daw_rack_inner_n(device) || number < 0 ||
        (size_t)number >= daw_rack_inner(device, (size_t)value)->n_devices) {
      return NULL;
    }

    device = daw_rack_inner(device, (size_t)value)->devices[number];
  }

  return device;
}

/* base64 text as bytes (malloc'd, their number in *len); NULL if it
 * isn't */
static void *unbase64(const char *text, size_t *len) {
  size_t text_len = strlen(text);
  unsigned char *out = text_len % 4 ? NULL : malloc(text_len / 4 * 3 + 1);
  size_t off = 0;

  for (size_t i = 0; out && i < text_len; i += 4) {
    uint32_t value = 0;
    int pad = 0;

    for (int k = 0; k < 4; k++) {
      const char *at = text[i + k] ? strchr(B64, text[i + k]) : NULL;
      if (text[i + k] == '=' && i + 4 == text_len && k >= 2) {
        pad++;
      }

      else if (!at || pad) {
        free(out);
        return NULL;
      }

      value = value << 6 | (uint32_t)(at ? at - B64 : 0);
    }

    out[off++] = (unsigned char)(value >> 16);
    if (pad < 2) {
      out[off++] = (unsigned char)(value >> 8);
    }

    if (pad < 1) {
      out[off++] = (unsigned char)value;
    }
  }

  *len = off;
  return out;
}

static void warn_add(DAW_DEVJSON *json_io, const char *line) {
  if (!json_io->warn) {
    /* the caller asked for none */
    return;
  }

  size_t used = strlen(json_io->warn);
  snprintf(json_io->warn + used, json_io->warnlen - used, "%s\n", line);
}

/* a plugin device's data: the state in `value` (a file's or inline), else
 * none -- its values the file's, unless it never played (fresh: they're
 * the plugin's to read back) */
static int plugin_data(DAW_DEVJSON *json_io, DAW_DEVICE *device,
                       const CTUI_JSON *value) {
  const char *file = ctui_json_str(ctui_json_get(value, "state"), "");
  const char *state64 = ctui_json_str(ctui_json_get(value, "state64"), "");
  void *state = NULL;
  size_t len = 0;

  if (file[0] && json_io->state_in) {
    state = json_io->state_in(json_io, file, &len);
  }

  else if (state64[0] && !(state = unbase64(state64, &len)) && json_io->warn) {
    warn_add(json_io,
             "a plugin's state isn't base64: it starts from its values");
  }

  DAW_BRIDGE_DATA *data = daw_bridge_data_add(json_io->p, state, len);
  free(state);

  if (!data) {
    snprintf(json_io->err, json_io->errlen, "out of memory");
    return 0;
  }

  data->fresh = ctui_json_bool(ctui_json_get(value, "fresh"), 0);
  device->data = data;
  return 1;
}

DAW_DEVICE *daw_devjson_build(DAW_DEVJSON *json_io, DAW_CHAIN *chain, size_t at,
                              const CTUI_JSON *value, int depth) {
  if (depth > MAX_DEPTH) {
    return fail(json_io, "the preset", "racks nested too deep");
  }

  const char *id = ctui_json_str(ctui_json_get(value, "type"), "");
  const DAW_DEVICE_TYPE *type = daw_device_type(id);
  const CTUI_JSON *plugin = ctui_json_get(value, "plugin");

  if (!type && plugin && plugin->type == CTUI_JSON_OBJECT) {
    char what[160];
    snprintf(what, sizeof what, "%.64s (%.16s)",
             ctui_json_str(ctui_json_get(plugin, "name"), "a plugin"),
             ctui_json_str(ctui_json_get(plugin, "format"), "?"));

    if (!json_io->placeholders) {
      return fail(json_io, what, "not installed here");
    }

    id = ctui_json_bool(ctui_json_get(plugin, "instrument"), 0)
             ? "daw.missing_instrument"
             : "daw.missing";
    type = daw_device_type(id);

    if (json_io->warn) {
      char line[256];
      snprintf(line, sizeof line, "%s isn't installed here: kept as it was",
               what);
      warn_add(json_io, line);
    }
  }

  if (!type) {
    char what[96];
    snprintf(what, sizeof what, "\"%.64s\"", id);
    return fail(json_io, what, "no such device here");
  }

  DAW_DEVICE *device = daw_chain_insert(chain, at, id);
  if (!device) {
    return fail(json_io, "the preset", "out of memory");
  }

  device->bypass = ctui_json_bool(ctui_json_get(value, "bypass"), 0);
  const CTUI_JSON *params = ctui_json_get(value, "params");

  for (int i = 0;
       params && params->type == CTUI_JSON_OBJECT && i < params->count; i++) {
    char *end;
    unsigned long pid = strtoul(params->keys[i], &end, 10);
    int idx = *end ? -1 : daw_param_by_id(type, (uint32_t)pid);

    if (idx >= 0 && params->items[i].type == CTUI_JSON_NUMBER) {
      device->params[idx] =
          daw_param_clamp(&type->params[idx], (float)params->items[i].number);
    }
  }

  device->folded = ctui_json_bool(ctui_json_get(value, "folded"), 0);
  {
    const double band = ctui_json_num(ctui_json_get(value, "band"), 0.0);
    device->band = band >= 0.0 && band < 16.0 ? (int)band : 0;
  }

  const CTUI_JSON *rack_view = ctui_json_get(value, "rack_view");
  const CTUI_JSON *rl = rack_view ? ctui_json_get(rack_view, "list") : NULL;
  const CTUI_JSON *rk = rack_view ? ctui_json_get(rack_view, "knobs") : NULL;

  device->show_list = rl ? (ctui_json_bool(rl, 0) ? 1 : -1) : 0;
  device->show_knobs = rk ? (ctui_json_bool(rk, 0) ? 1 : -1) : 0;
  const CTUI_JSON *names = ctui_json_get(value, "macro_names");

  for (int i = 0; names && names->type == CTUI_JSON_OBJECT && i < names->count;
       i++) {
    const int idx = atoi(names->keys[i]) - 1;
    if (idx >= 0 && idx < DAW_MACROS) {
      snprintf(device->macro_name[idx], sizeof device->macro_name[idx], "%s",
               ctui_json_str(&names->items[i], ""));
    }
  }

  device->macro_notes =
      (uint8_t)ctui_json_uint(ctui_json_get(value, "macro_notes"), 0);
  const char *split = ctui_json_str(ctui_json_get(value, "split"), "");

  for (int k = 0;
       type->role == DAW_ROLE_RACK && k < (int)(sizeof SPLITS / sizeof *SPLITS);
       k++) {
    device->split = strcmp(split, SPLITS[k]) ? device->split : k;
  }

  if (type->sends_midi &&
      !daw_device_set_port(device,
                           ctui_json_str(ctui_json_get(value, "port"), NULL))) {
    return fail(json_io, "the preset", "out of memory");
  }

  const CTUI_JSON *af =
      type->takes_audio ? ctui_json_get(value, "audio_from") : NULL;
  if (af && !daw_device_set_audio(
                device, ctui_json_str(ctui_json_get(af, "source"), NULL),
                ctui_json_uint(ctui_json_get(af, "channel"), 0),
                ctui_json_uint(ctui_json_get(af, "channels"), 2))) {
    return fail(json_io, "the preset", "out of memory");
  }

  device->dry_bands =
      type->role == DAW_ROLE_RACK &&
      !strcmp(ctui_json_str(ctui_json_get(value, "dry"), ""), "bands");
  const CTUI_JSON *folded_groups = ctui_json_get(value, "folded_groups");

  if (folded_groups && folded_groups->type == CTUI_JSON_ARRAY) {
    device->folded_groups = 0;
    for (int i = 0; i < folded_groups->count; i++) {
      const char *name = ctui_json_str(&folded_groups->items[i], NULL);
      for (uint32_t g = 0; name && type->groups && g < type->n_groups && g < 32;
           g++) {
        if (!strcmp(type->groups[g], name)) {
          device->folded_groups |= 1u << g;
          break;
        }
      }
    }
  }

  else {
    daw_device_fold_default(device); /* from its parameters as read */
  }

  const CTUI_JSON *shown = ctui_json_get(value, "shown");
  /* a placeholder's are its plugin's ids: project.c's built() keeps them */
  if (shown && shown->type == CTUI_JSON_ARRAY && !daw_type_missing(type)) {
    device->configured = 1;
    for (int i = 0; i < shown->count; i++) {
      int idx =
          daw_param_by_id(type, (uint32_t)ctui_json_uint(&shown->items[i], 0));
      if (idx >= 0 && daw_device_shown(device, (uint32_t)idx) < 0 &&
          !daw_device_show(device, (uint32_t)idx, 1)) {
        return fail(json_io, "the preset", "out of memory");
      }
    }
  }

  if (type->plugin && !plugin_data(json_io, device, value)) {
    return NULL;
  }

  const CTUI_JSON *keymap_json = ctui_json_get(value, "keymap");
  if (keymap_json && is_sampler(type)) {
    device->data = keymap(json_io, keymap_json);
    if (!device->data && !(json_io->warn && (device->data = placeholder(
                                                 json_io, keymap_json)))) {
      return NULL;
    }
  }

  const char *text = ctui_json_str(ctui_json_get(value, "sample"), "");
  if (text[0] && takes_sample(type) &&
      !(device->data = sample(json_io, text))) {
    return NULL;
  }

  if (json_io->built && !json_io->built(json_io, device, value)) {
    return NULL;
  }

  const CTUI_JSON *chains = ctui_json_get(value, "chains");
  for (int i = 0; type->role == DAW_ROLE_RACK && chains &&
                  chains->type == CTUI_JSON_ARRAY && i < chains->count;
       i++) {
    const CTUI_JSON *item = &chains->items[i];
    DAW_CHAIN *name_chain = daw_rack_add_chain(
        device, ctui_json_str(ctui_json_get(item, "name"), ""));

    if (!name_chain) {
      return fail(json_io, "the preset", "out of memory");
    }

    if (!daw_devjson_chain_fields(json_io, name_chain, item, depth)) {
      return NULL;
    }
  }

  const CTUI_JSON *rets = ctui_json_get(value, "returns");
  for (int i = 0;
       type->role == DAW_ROLE_RACK && rets && rets->type == CTUI_JSON_ARRAY &&
       i < rets->count && i < DAW_SENDS;
       i++) {
    const CTUI_JSON *ret = &rets->items[i];
    DAW_CHAIN *name_chain = daw_rack_add_return(
        device, ctui_json_str(ctui_json_get(ret, "name"), ""));

    if (!name_chain) {
      return fail(json_io, "the preset", "out of memory");
    }

    if (!daw_devjson_chain_fields(json_io, name_chain, ret, depth)) {
      return NULL;
    }
  }

  const CTUI_JSON *macros = ctui_json_get(value, "macros");
  for (int i = 0; type->role == DAW_ROLE_RACK && macros &&
                  macros->type == CTUI_JSON_ARRAY && i < macros->count;
       i++) {
    const CTUI_JSON *item = &macros->items[i];
    int macro = ctui_json_int(ctui_json_get(item, "macro"), 0) - 1;
    DAW_DEVICE *dev = walk(device, ctui_json_get(item, "device"));
    const CTUI_JSON *param = ctui_json_get(item, "param");

    if (dev && param && macro >= 0 && daw_device_missing(dev)) {
      /* a placeholder's: by the plugin's id, kept for when it's scanned */
      if (!daw_macro_map_by_id(device, (uint32_t)macro, dev,
                               ctui_json_uint(param, 0),
                               num_or(ctui_json_get(item, "min"), 0.0f),
                               num_or(ctui_json_get(item, "max"), 1.0f)) &&
          macro < DAW_MACROS) {
        return fail(json_io, "the preset", "out of memory");
      }

      continue;
    }

    int idx = dev ? daw_param_by_id(dev->type, ctui_json_uint(param, 0)) : -1;
    DAW_MACRO_MAP *mapped =
        idx >= 0 && macro >= 0
            ? daw_macro_map(json_io->p, device, (uint32_t)macro, dev,
                            (uint32_t)idx)
            : NULL;

    if (mapped) {
      /* else an older or a broken mapping: skipped */
      const DAW_PARAM_INFO *info = &dev->type->params[idx];
      mapped->min =
          daw_param_clamp(info, num_or(ctui_json_get(item, "min"), info->min));
      mapped->max =
          daw_param_clamp(info, num_or(ctui_json_get(item, "max"), info->max));
    }
  }

  const CTUI_JSON *mods = ctui_json_get(value, "modulation");
  for (int i = 0; type->role == DAW_ROLE_RACK && mods &&
                  mods->type == CTUI_JSON_ARRAY && i < mods->count;
       i++) {
    const CTUI_JSON *item = &mods->items[i];
    int mod = ctui_json_int(ctui_json_get(item, "mod"), 0) - 1;
    DAW_DEVICE *dev = walk(device, ctui_json_get(item, "device"));
    const CTUI_JSON *param = ctui_json_get(item, "param");

    if (dev && param && mod >= 0 && daw_device_missing(dev)) {
      /* a placeholder's: by the plugin's id (the mappings' above) */
      if (!daw_mod_route_by_id(device, (uint32_t)mod, dev,
                               ctui_json_uint(param, 0),
                               num_or(ctui_json_get(item, "depth"), 0.0f)) &&
          mod < DAW_RACK_MODS) {
        return fail(json_io, "the preset", "out of memory");
      }

      continue;
    }

    int idx = dev ? daw_param_by_id(dev->type, ctui_json_uint(param, 0)) : -1;
    if (idx >= 0 && mod >= 0 &&
        !daw_mod_route(device, (uint32_t)mod, dev, (uint32_t)idx,
                       num_or(ctui_json_get(item, "depth"), 0.0f)) &&
        json_io->warn) {
      /* a broken route: skipped */
      warn_add(json_io, "a modulator's route that doesn't fit: left out");
    }
  }

  return device;
}
