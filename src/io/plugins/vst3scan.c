#define _GNU_SOURCE

#include "vst3scan.h"
#include "io/installed.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "os/os.h"
#include "vst3_bundle.h"
#include "vst3link.h"
#include "wine.h"
#include "json/json.h"

#define CACHE_FORMAT "vst3-cache"
#define CACHE_VERSION 1
#define SCAN_VERSION 3 /* src/vst3/scan.h's DAW_VST3_SCAN_VERSION */

static char *dup_str(const CTUI_JSON *value) {
  return strdup(ctui_json_str(value, ""));
}

static int buses(const CTUI_JSON *array, DAW_VST3_BUS **out, uint32_t *count) {
  *count = 0;
  *out = NULL;

  if (!array || array->type != CTUI_JSON_ARRAY || !array->count) {
    return 1;
  }

  *out = calloc((size_t)array->count, sizeof(**out));
  if (!*out) {
    return 0;
  }

  for (int i = 0; i < array->count; i++) {
    const CTUI_JSON *item = &array->items[i];
    DAW_VST3_BUS *bus = &(*out)[(*count)++];

    bus->name = dup_str(ctui_json_get(item, "name"));
    bus->aux = ctui_json_int(ctui_json_get(item, "aux"), 0);
    bus->channels = ctui_json_uint(ctui_json_get(item, "channels"), 0);
    bus->active = ctui_json_int(ctui_json_get(item, "active"), 0);
  }

  return 1;
}

static int read_class(const CTUI_JSON *value, DAW_VST3_CLASS *class_info) {
  snprintf(class_info->cid, sizeof class_info->cid, "%s",
           ctui_json_str(ctui_json_get(value, "cid"), ""));
  class_info->name = dup_str(ctui_json_get(value, "name"));
  class_info->vendor = dup_str(ctui_json_get(value, "vendor"));
  class_info->version = dup_str(ctui_json_get(value, "version"));
  class_info->sub = dup_str(ctui_json_get(value, "sub"));
  const CTUI_JSON *error = ctui_json_get(value, "error");

  if (error) {
    class_info->error = dup_str(error);
    return 1;
  }

  /* "Instrument" a whole word among the |-separated subcategories */
  for (const char *sub = class_info->sub ? class_info->sub : ""; *sub;) {
    size_t len = strcspn(sub, "|");
    if (len == 10 && strncmp(sub, "Instrument", 10) == 0) {
      class_info->instrument = 1;
    }

    sub += len + (sub[len] == '|');
  }

  if (!buses(ctui_json_get(value, "inputs"), &class_info->inputs,
             &class_info->n_inputs) ||
      !buses(ctui_json_get(value, "outputs"), &class_info->outputs,
             &class_info->n_outputs)) {
    return 0;
  }

  class_info->events = ctui_json_uint(ctui_json_get(value, "events"), 0);
  class_info->events_out =
      ctui_json_uint(ctui_json_get(value, "events_out"), 0);
  const CTUI_JSON *params = ctui_json_get(value, "params");

  if (params && params->type == CTUI_JSON_ARRAY && params->count) {
    class_info->params =
        calloc((size_t)params->count, sizeof(*class_info->params));
    if (!class_info->params) {
      return 0;
    }

    for (int i = 0; i < params->count; i++) {
      const CTUI_JSON *item = &params->items[i];
      DAW_VST3_PARAM *param = &class_info->params[class_info->n_params++];

      param->id = ctui_json_uint(ctui_json_get(item, "id"), 0);
      param->title = dup_str(ctui_json_get(item, "title"));
      param->short_title = dup_str(ctui_json_get(item, "short"));
      param->units = dup_str(ctui_json_get(item, "units"));
      param->steps = ctui_json_int(ctui_json_get(item, "steps"), 0);
      double d = ctui_json_num(ctui_json_get(item, "default"), 0);

      param->def = d >= 0 && d <= 1 ? d : 0;
      param->unit = ctui_json_int(ctui_json_get(item, "unit"), 0);
      param->flags = (uint32_t)ctui_json_int(ctui_json_get(item, "flags"), 0);
    }
  }

  const CTUI_JSON *midi = ctui_json_get(value, "midi");
  if (midi && midi->type == CTUI_JSON_ARRAY && midi->count) {
    class_info->midi = calloc((size_t)midi->count, sizeof(*class_info->midi));
    if (!class_info->midi) {
      return 0;
    }

    for (int i = 0; i < midi->count; i++) {
      const CTUI_JSON *item = &midi->items[i];
      if (item->type != CTUI_JSON_ARRAY || item->count != 3) {
        continue;
      }

      DAW_VST3_MIDI *other_midi = &class_info->midi[class_info->n_midi++];
      other_midi->channel = (uint8_t)ctui_json_uint(&item->items[0], 0);
      other_midi->controller = (uint8_t)ctui_json_uint(&item->items[1], 0);
      other_midi->id = ctui_json_uint(&item->items[2], 0);
    }
  }

  const CTUI_JSON *units = ctui_json_get(value, "units");
  if (units && units->type == CTUI_JSON_ARRAY && units->count) {
    class_info->units =
        calloc((size_t)units->count, sizeof(*class_info->units));
    if (!class_info->units) {
      return 0;
    }

    for (int i = 0; i < units->count; i++) {
      const CTUI_JSON *item = &units->items[i];
      DAW_VST3_UNIT *unit = &class_info->units[class_info->n_units++];

      unit->id = ctui_json_int(ctui_json_get(item, "id"), 0);
      unit->parent = ctui_json_int(ctui_json_get(item, "parent"), -1);
      unit->name = dup_str(ctui_json_get(item, "name"));
    }
  }

  return 1;
}

/* a scan's tree into `bundle` */
static int read_scan(const CTUI_JSON *root, DAW_VST3_BUNDLE *bundle, char *err,
                     size_t cap) {
  memset(bundle, 0, sizeof(*bundle));
  if (strcmp(ctui_json_str(ctui_json_get(root, "ctui-daw-vst3"), ""), "scan") !=
      0) {
    snprintf(err, cap, "not a scan");
    return 0;
  }

  if (ctui_json_int(ctui_json_get(root, "version"), 0) != SCAN_VERSION) {
    snprintf(err, cap, "a scan of another version");
    return 0;
  }

  bundle->path = dup_str(ctui_json_get(root, "bundle"));
  bundle->vendor = dup_str(ctui_json_get(root, "vendor"));
  const CTUI_JSON *error = ctui_json_get(root, "error");

  if (error) {
    bundle->error = dup_str(error);
    return 1;
  }

  const CTUI_JSON *classes = ctui_json_get(root, "classes");
  if (classes && classes->type == CTUI_JSON_ARRAY && classes->count) {
    bundle->classes = calloc((size_t)classes->count, sizeof(*bundle->classes));
    if (!bundle->classes) {
      snprintf(err, cap, "out of memory");
      return 0;
    }

    for (int i = 0; i < classes->count; i++) {
      if (!read_class(&classes->items[i],
                      &bundle->classes[bundle->n_classes++])) {
        snprintf(err, cap, "out of memory");
        return 0;
      }
    }
  }

  return 1;
}

int daw_vst3_parse_scan(const char *json, DAW_VST3_BUNDLE *bundle, char *err,
                        size_t cap) {
  memset(bundle, 0, sizeof(*bundle));
  CTUI_JSON *root = ctui_json_parse(json, err, cap);

  if (!root) {
    return 0;
  }

  int ok = read_scan(root, bundle, err, cap);
  ctui_json_free(root);

  if (!ok) {
    daw_vst3_bundle_free(bundle);
  }

  return ok;
}

static void class_free(DAW_VST3_CLASS *class_info) {
  free(class_info->name);
  free(class_info->vendor);
  free(class_info->version);
  free(class_info->sub);
  free(class_info->error);

  for (uint32_t i = 0; i < class_info->n_inputs; i++) {
    free(class_info->inputs[i].name);
  }

  for (uint32_t i = 0; i < class_info->n_outputs; i++) {
    free(class_info->outputs[i].name);
  }

  free(class_info->inputs);
  free(class_info->outputs);

  for (uint32_t i = 0; i < class_info->n_params; i++) {
    free(class_info->params[i].title);
    free(class_info->params[i].short_title);
    free(class_info->params[i].units);
  }

  free(class_info->params);
  for (uint32_t i = 0; i < class_info->n_units; i++) {
    free(class_info->units[i].name);
  }

  free(class_info->units);
  free(class_info->midi);
}

void daw_vst3_bundle_free(DAW_VST3_BUNDLE *bundle) {
  for (uint32_t i = 0; i < bundle->n_classes; i++) {
    class_free(&bundle->classes[i]);
  }

  free(bundle->classes);
  free(bundle->path);
  free(bundle->error);
  free(bundle->vendor);
  memset(bundle, 0, sizeof(*bundle));
}

void daw_vst3_plugins_free(DAW_VST3_PLUGINS *plugins) {
  for (uint32_t i = 0; i < plugins->n; i++) {
    daw_vst3_bundle_free(&plugins->bundles[i]);
  }

  free(plugins->bundles);
  plugins->bundles = NULL;
  plugins->n = 0;
}

const DAW_VST3_CLASS *daw_vst3_class(const DAW_VST3_PLUGINS *plugins,
                                     const char *cid,
                                     const DAW_VST3_BUNDLE **bundle) {
  for (uint32_t i = 0; i < plugins->n; i++) {
    for (uint32_t k = 0; k < plugins->bundles[i].n_classes; k++) {
      if (strcmp(plugins->bundles[i].classes[k].cid, cid) == 0) {
        if (bundle) {
          *bundle = &plugins->bundles[i];
        }

        return &plugins->bundles[i].classes[k];
      }
    }
  }

  return NULL;
}

/* --- the helper run ------------------------------------------------------- */

/* an error scan for a bundle the helper didn't scan */
static char *error_scan(const char *bundle, const char *why) {
  CTUI_BUF buf = {0};
  ctui_buf_printf(&buf,
                  "{\"ctui-daw-vst3\": \"scan\", \"version\": %d, "
                  "\"bundle\": ",
                  SCAN_VERSION);
  ctui_json_quote(&buf, bundle);
  ctui_buf_add(&buf, ", \"error\": ", 11);
  ctui_json_quote(&buf, why);
  ctui_buf_add(&buf, "}", 1);

  return buf.s;
}

/* a Windows bundle, with a wine prefix to run it in */
static int wine_bundle(const char *bundle) {
  char so_path[4096];
  char prefix[4096];
  return !daw_vst3_bundle_so(bundle, so_path, sizeof so_path) &&
         daw_wine_prefix(prefix, sizeof prefix) &&
         daw_wine_module(bundle, NULL, 0);
}

/* the helper's scan of a bundle (its stdout), or an error scan saying
 * how it ended: a crash, a timeout, a failed start */
static char *run_scan(const char *helper, const char *bundle,
                      unsigned timeout_ms, int *timed) {
  char why[512];
  char *out =
      daw_vst3_link_scan(helper, bundle, timeout_ms, timed, why, sizeof why);
  return out ? out : error_scan(bundle, why);
}

/* --- the cache ------------------------------------------------------------ */

/* what the cache keys a bundle on: its module's mtime and size, as text
 * ("SEC.NSEC SIZE": a number in nanoseconds is past what JSON's doubles
 * hold exactly) */
static int module_stamp(const char *bundle, char *out, size_t cap) {
  char so_path[4096];
  struct stat file_info;

  if ((!daw_vst3_bundle_so(bundle, so_path, sizeof so_path) &&
       !(wine_bundle(bundle) &&
         daw_wine_module(bundle, so_path, sizeof so_path))) ||
      stat(so_path, &file_info) != 0) {
    return 0;
  }

  struct timespec mt = {0, 0};
  daw_os_mtime(so_path, &mt);
  snprintf(out, cap, "%lld.%09ld %lld", (long long)mt.tv_sec, (long)mt.tv_nsec,
           (long long)file_info.st_size);

  return 1;
}

static char *read_file(const char *path) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    return NULL;
  }

  CTUI_BUF other_buf = {0};
  char buf[65536];
  size_t len;

  while ((len = fread(buf, 1, sizeof buf, file)) > 0) {
    ctui_buf_add(&other_buf, buf, len);
  }

  fclose(file);
  return other_buf.s;
}

/* the cache's entry for a bundle as it is now, or NULL */
static const CTUI_JSON *cached(const CTUI_JSON *cache, const char *bundle,
                               const char *stamp) {
  const CTUI_JSON *bundles = ctui_json_get(cache, "bundles");
  for (int i = 0;
       bundles && bundles->type == CTUI_JSON_ARRAY && i < bundles->count; i++) {
    const CTUI_JSON *item = &bundles->items[i];
    if (strcmp(ctui_json_str(ctui_json_get(item, "path"), ""), bundle) == 0 &&
        strcmp(ctui_json_str(ctui_json_get(item, "stamp"), ""), stamp) == 0 &&
        ctui_json_int(ctui_json_get(ctui_json_get(item, "scan"), "version"),
                      0) == SCAN_VERSION) {
      /* a scan of another version is scanned again */
      return ctui_json_get(item, "scan");
    }
  }

  return NULL;
}

/* folders made up to path's last slash */
static void make_dirs(const char *path) {
  char file_path[4096];
  snprintf(file_path, sizeof file_path, "%s", path);

  for (char *text = file_path + 1; *text; text++) {
    if (*text == '/') {
      *text = 0;
      daw_os_mkdir(file_path, 0755);
      *text = '/';
    }
  }
}

/* written whole to a temporary name, then renamed over the old one */
static void write_cache(const char *path, const CTUI_BUF *buf) {
  char tmp[4096];
  if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
    return;
  }

  make_dirs(path);
  FILE *file = fopen(tmp, "wb");

  if (!file) {
    return;
  }

  int ok = fwrite(buf->s, 1, buf->len, file) == buf->len;
  ok = fclose(file) == 0 && ok;

  if (!ok || daw_os_rename(tmp, path) != 0) {
    unlink(tmp);
  }
}

int daw_vst3_scan_bundles(DAW_VST3_PLUGINS *out, const char *const *bundles,
                          const DAW_VST3_SCAN_OPTS *opts, uint32_t *scanned) {
  memset(out, 0, sizeof(*out));
  size_t count = 0;

  while (bundles && bundles[count]) {
    count++;
  }

  if (scanned) {
    *scanned = 0;
  }

  if (!count) {
    return 1;
  }

  out->bundles = calloc(count, sizeof(*out->bundles));
  if (!out->bundles) {
    return 0;
  }

  char *text = opts->cache ? read_file(opts->cache) : NULL;
  char err[256];
  CTUI_JSON *cache = text ? ctui_json_parse(text, err, sizeof err) : NULL;

  free(text);
  if (cache &&
      (strcmp(ctui_json_str(ctui_json_get(cache, "ctui-daw"), ""),
              CACHE_FORMAT) != 0 ||
       ctui_json_int(ctui_json_get(cache, "version"), 0) != CACHE_VERSION)) {
    ctui_json_free(cache);
    cache = NULL;
  }

  CTUI_BUF buf = {0};
  ctui_buf_printf(&buf,
                  "{\"ctui-daw\": \"%s\", \"version\": %d, \"bundles\": [",
                  CACHE_FORMAT, CACHE_VERSION);
  uint32_t fresh = 0;
  uint32_t cached_n = 0;

  for (size_t i = 0; i < count; i++) {
    char stamp[96];
    int stamped = module_stamp(bundles[i], stamp, sizeof stamp);
    const CTUI_JSON *hit =
        stamped && cache ? cached(cache, bundles[i], stamp) : NULL;
    CTUI_JSON *made = NULL;
    /* a scan that timed out says nothing of the plugin (a busy machine, wine
     * updating its prefix): tried again next time, not cached */
    int timed = 0;

    if (!hit && opts->cache_only) {
      continue;
    }

    if (!hit) {
      char *json =
          stamped
              ? run_scan(opts->helper, bundles[i],
                         opts->timeout_ms ? opts->timeout_ms : 20000, &timed)
              : error_scan(bundles[i], "no module for this machine");
      fresh += stamped;
      made = json ? ctui_json_parse(json, err, sizeof err) : NULL;

      if (!made && json) {
        free(json);
        json = error_scan(bundles[i], "its scan wasn't JSON");
        made = json ? ctui_json_parse(json, err, sizeof err) : NULL;
      }

      free(json);
      hit = made;
    }

    DAW_VST3_BUNDLE *bundle = &out->bundles[out->n];
    if (hit && read_scan(hit, bundle, err, sizeof err)) {
      out->n++;
      /* the path as asked, whatever the scan says */
      free(bundle->path);
      bundle->path = strdup(bundles[i]);

      if (stamped && !timed) {
        ctui_buf_add(&buf, cached_n ? ", {\"path\": " : "{\"path\": ",
                     cached_n ? 11 : 9);
        cached_n++;
        ctui_json_quote(&buf, bundles[i]);
        ctui_buf_add(&buf, ", \"stamp\": ", 11);
        ctui_json_quote(&buf, stamp);
        ctui_buf_add(&buf, ", \"scan\": ", 10);
        ctui_json_write(&buf, hit);
        ctui_buf_add(&buf, "}", 1);
      }
    }

    else {
      daw_vst3_bundle_free(bundle);
    }

    ctui_json_free(made);
  }

  ctui_buf_add(&buf, "]}\n", 3);
  if (fresh && opts->cache && buf.s) {
    write_cache(opts->cache, &buf);
  }

  free(buf.s);
  ctui_json_free(cache);

  if (scanned) {
    *scanned = fresh;
  }

  return 1;
}

int daw_vst3_helper_path(char *out, size_t cap) {
  const char *env = getenv("CTUI_DAW_VST3");
  if (env && *env) {
    return snprintf(out, cap, "%s", env) < (int)cap;
  }
#ifdef _WIN32
  return daw_installed("lib", "ctui-daw-vst3.exe", out, cap);
#else
  return daw_installed("lib", "ctui-daw-vst3", out, cap);
#endif
}

int daw_vst3_cache_path(char *out, size_t cap) {
  char cache[4096];
  return daw_os_folder(DAW_OS_CACHE, cache, sizeof cache) &&
         snprintf(out, cap, "%s/ctui-daw/vst3.json", cache) < (int)cap;
}

int daw_vst3_class_note_fx(const DAW_VST3_CLASS *class_info) {
  return !class_info->instrument && class_info->events > 0 &&
         class_info->events_out > 0 && class_info->n_outputs == 0;
}
