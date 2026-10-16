#define _POSIX_C_SOURCE 200809L

#include "preset.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "json/json.h"

#include "engine/control.h"
#include "folder.h"
#include "sfz.h"

#define FORMAT "preset"
#define VERSION 1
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

/* --- writing ----------------------------------------------------------- */

static void indent(CTUI_BUF *b, int depth) {
  ctui_buf_printf(b, "\n%*s", depth * 2, "");
}

/* a float as the shortest text that reads back to the same bits (0.2,
 * not 0.200000003), a '.' whatever the locale */
static void number(CTUI_BUF *b, float v) {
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
  for (size_t k = 0; k < rack->n_chains; k++) {
    const DAW_CHAIN *c = rack->chains[k];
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

static void device(CTUI_BUF *b, const DAW_DEVICE *d, int in);

static void chain(CTUI_BUF *b, const DAW_CHAIN *c, int in) {
  ctui_buf_add(b, "{", 1);
  indent(b, in + 1);
  ctui_buf_add(b, "\"name\": ", 8);
  ctui_json_quote(b, c->name);
  ctui_buf_printf(b, ",");
  indent(b, in + 1);
  ctui_buf_printf(b, "\"volume\": ");
  number(b, c->mixer.volume);
  ctui_buf_printf(b, ", \"pan\": ");
  number(b, c->mixer.pan);
  ctui_buf_printf(b, ", \"mute\": %s, \"solo\": %s,",
                  c->mixer.mute ? "true" : "false",
                  c->mixer.solo ? "true" : "false");
  indent(b, in + 1);
  ctui_buf_printf(b, "\"keys\": [%u, %u], \"velocity\": [", c->key_lo,
                  c->key_hi);
  number(b, c->vel_lo);
  ctui_buf_printf(b, ", ");
  number(b, c->vel_hi);
  ctui_buf_printf(b, "], \"selector\": [");
  number(b, c->sel_lo);
  ctui_buf_printf(b, ", ");
  number(b, c->sel_hi);
  ctui_buf_printf(b, "], \"play\": %d, \"choke\": %u,", c->play_note, c->choke);
  indent(b, in + 1);
  ctui_buf_printf(b, "\"devices\": [");
  for (size_t i = 0; i < c->n_devices; i++) {
    indent(b, in + 2);
    device(b, c->devices[i], in + 2);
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

static void device(CTUI_BUF *b, const DAW_DEVICE *d, int in) {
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
  ctui_buf_printf(b, ",");
  indent(b, in + 1);
  ctui_buf_printf(b, "\"params\": {");
  int first = 1;
  for (uint32_t i = 0; i < t->n_params; i++) {
    if (t->params[i].flags & DAW_PARAM_HIDDEN) {
      continue;
    }
    ctui_buf_printf(b, "%s", first ? "" : ",");
    indent(b, in + 2);
    ctui_buf_printf(b, "\"%u\": ", t->params[i].id);
    number(b, d->params[i]);
    first = 0;
  }
  if (!first) {
    indent(b, in + 1);
  }
  ctui_buf_add(b, "}", 1);
  const DAW_KEYMAP *k = is_sampler(t) ? d->data : NULL;
  if (k && k->source != DAW_KEYMAP_MADE && k->source < N_SOURCES && k->path) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(
        b, "\"keymap\": {\"source\": \"%s\", \"path\": ", SOURCES[k->source]);
    ctui_json_quote(b, k->path);
    ctui_buf_printf(b, ", \"name\": ");
    ctui_json_quote(b, k->name);
    ctui_buf_add(b, "}", 1);
  }
  if (t->role == DAW_ROLE_RACK) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"chains\": [");
    for (size_t i = 0; i < d->n_chains; i++) {
      indent(b, in + 2);
      chain(b, d->chains[i], in + 2);
      if (i + 1 < d->n_chains) {
        ctui_buf_add(b, ",", 1);
      }
    }
    if (d->n_chains) {
      indent(b, in + 1);
    }
    ctui_buf_printf(b, "],");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"macros\": [");
    int n_out = 0;
    for (size_t m = 0; m < d->n_maps; m++) {
      const DAW_MACRO_MAP *mp = &d->maps[m];
      int path[2 * MAX_DEPTH + 2];
      int n = mp->device == d->id
                  ? 0
                  : path_to(d, mp->device, path, 2 * MAX_DEPTH + 2);
      const DAW_DEVICE *to = NULL;
      if (n == 0) {
        to = d;
      } else if (n > 0) {
        to = d;
        for (int i = 0; i < n; i += 2) {
          to = to->chains[path[i]]->devices[path[i + 1]];
        }
      }
      if (!to || mp->param >= to->type->n_params) {
        continue; /* gone: nothing to write */
      }
      ctui_buf_printf(b, "%s", n_out++ ? "," : "");
      indent(b, in + 2);
      ctui_buf_printf(b, "{\"macro\": %u, \"device\": [", mp->macro + 1);
      for (int i = 0; i < n; i++) {
        ctui_buf_printf(b, "%s%d", i ? ", " : "", path[i]);
      }
      ctui_buf_printf(
          b, "], \"param\": %u, \"min\": ", to->type->params[mp->param].id);
      number(b, mp->min);
      ctui_buf_printf(b, ", \"max\": ");
      number(b, mp->max);
      ctui_buf_add(b, "}", 1);
    }
    if (n_out) {
      indent(b, in + 1);
    }
    ctui_buf_add(b, "]", 1);
  }
  indent(b, in);
  ctui_buf_add(b, "}", 1);
}

char *daw_preset_text(const DAW_DEVICE *d) {
  CTUI_BUF b = {0};
  ctui_buf_printf(&b,
                  "{\n  \"ctui-daw\": \"%s\",\n  \"version\": %d,\n"
                  "  \"device\": ",
                  FORMAT, VERSION);
  device(&b, d, 1);
  ctui_buf_printf(&b, "\n}\n");
  return b.s;
}

/* --- reading ----------------------------------------------------------- */

typedef struct {
  DAW_PROJECT *p;
  uint64_t head;
  char *err;
  size_t errlen;
} READER;

static void *fail(READER *r, const char *what, const char *why) {
  snprintf(r->err, r->errlen, "%s%s%s", what, why[0] ? ": " : "", why);
  return NULL;
}

static const DAW_KEYMAP *keymap(READER *r, const CTUI_JSON *v) {
  const char *src = ctui_json_str(ctui_json_get(v, "source"), "");
  const char *path = ctui_json_str(ctui_json_get(v, "path"), "");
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

static float num_or(const CTUI_JSON *v, float def) {
  return v && v->type == CTUI_JSON_NUMBER ? (float)v->number : def;
}

static DAW_DEVICE *build(READER *r, DAW_CHAIN *c, size_t at, const CTUI_JSON *v,
                         int depth);

static int chain_fields(READER *r, DAW_CHAIN *ch, const CTUI_JSON *v,
                        int depth) {
  const CTUI_JSON *keys = ctui_json_get(v, "keys");
  const CTUI_JSON *vel = ctui_json_get(v, "velocity");
  const CTUI_JSON *sel = ctui_json_get(v, "selector");
  ch->mixer.volume = num_or(ctui_json_get(v, "volume"), 1.0f);
  ch->mixer.pan = num_or(ctui_json_get(v, "pan"), 0.0f);
  ch->mixer.mute = ctui_json_bool(ctui_json_get(v, "mute"), 0);
  ch->mixer.solo = ctui_json_bool(ctui_json_get(v, "solo"), 0);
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
    if (!build(r, ch, ch->n_devices, &devs->items[i], depth + 1)) {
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
    if (k < 0 || (size_t)k >= d->n_chains || n < 0 ||
        (size_t)n >= d->chains[k]->n_devices) {
      return NULL;
    }
    d = d->chains[k]->devices[n];
  }
  return d;
}

static DAW_DEVICE *build(READER *r, DAW_CHAIN *c, size_t at, const CTUI_JSON *v,
                         int depth) {
  if (depth > MAX_DEPTH) {
    return fail(r, "the preset", "racks nested too deep");
  }
  const char *id = ctui_json_str(ctui_json_get(v, "type"), "");
  const DAW_DEVICE_TYPE *t = daw_device_type(id);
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
  const CTUI_JSON *km = ctui_json_get(v, "keymap");
  if (km && is_sampler(t)) {
    d->data = keymap(r, km);
    if (!d->data) {
      return NULL;
    }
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
    if (!chain_fields(r, ch, cv, depth)) {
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
    int idx = to ? daw_param_by_id(
                       to->type, ctui_json_uint(ctui_json_get(mv, "param"), 0))
                 : -1;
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
  return d;
}

static CTUI_JSON *parse(const char *text, char *err, size_t errlen) {
  char why[128];
  CTUI_JSON *root = ctui_json_parse(text, why, sizeof why);
  if (!root) {
    snprintf(err, errlen, "not a preset: %s", why);
    return NULL;
  }
  if (strcmp(ctui_json_str(ctui_json_get(root, "ctui-daw"), ""), FORMAT) ||
      !ctui_json_get(root, "device")) {
    snprintf(err, errlen, "not a ctui-daw preset");
    ctui_json_free(root);
    return NULL;
  }
  if (ctui_json_int(ctui_json_get(root, "version"), 0) > VERSION) {
    snprintf(err, errlen, "a preset from a newer ctui-daw (version %d)",
             ctui_json_int(ctui_json_get(root, "version"), 0));
    ctui_json_free(root);
    return NULL;
  }
  return root;
}

DAW_DEVICE *daw_preset_build(DAW_PROJECT *p, DAW_CHAIN *c, size_t at,
                             const char *text, uint64_t head, char *err,
                             size_t errlen) {
  CTUI_JSON *root = parse(text, err, errlen);
  if (!root) {
    return NULL;
  }
  at = at > c->n_devices ? c->n_devices : at;
  READER r = {p, head, err, errlen};
  const size_t before = c->n_devices;
  DAW_DEVICE *d = build(&r, c, at, ctui_json_get(root, "device"), 0);
  ctui_json_free(root);
  if (!d && c->n_devices > before) {
    daw_chain_remove(c, at); /* what was built of it */
    daw_project_prune(p);
  }
  return d;
}

int daw_preset_type(const char *text, char *type, size_t cap) {
  char err[160];
  CTUI_JSON *root = parse(text, err, sizeof err);
  if (!root) {
    return 0;
  }
  snprintf(
      type, cap, "%s",
      ctui_json_str(ctui_json_get(ctui_json_get(root, "device"), "type"), ""));
  ctui_json_free(root);
  return type[0] != '\0';
}

/* --- files ------------------------------------------------------------- */

int daw_preset_dir(char *out, size_t cap) {
  const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
  int n;
  if (xdg && xdg[0] == '/') {
    n = snprintf(out, cap, "%s/ctui-daw/presets", xdg);
  } else if (home && home[0]) {
    n = snprintf(out, cap, "%s/.local/share/ctui-daw/presets", home);
  } else {
    return 0;
  }
  return n > 0 && (size_t)n < cap;
}

/* every folder of path made (mkdir -p) */
static int make_dirs(const char *path) {
  char p[4096];
  snprintf(p, sizeof p, "%s", path);
  for (char *s = p + 1; *s; s++) {
    if (*s == '/') {
      *s = '\0';
      if (mkdir(p, 0755) && errno != EEXIST) {
        return 0;
      }
      *s = '/';
    }
  }
  return !mkdir(p, 0755) || errno == EEXIST;
}

int daw_preset_save(const DAW_DEVICE *d, const char *dir, const char *name,
                    char *path, size_t cap, char *err, size_t errlen) {
  /* a name is one file's: no folders, not hidden */
  char safe[128];
  size_t n = 0;
  for (const char *s = name; *s && n + 1 < sizeof safe; s++) {
    safe[n++] = *s == '/' ? '-' : *s;
  }
  safe[n] = '\0';
  while (safe[0] == '.') {
    memmove(safe, safe + 1, strlen(safe));
  }
  if (!safe[0]) {
    snprintf(err, errlen, "a preset needs a name");
    return 0;
  }
  char folder[4096], tmp[4200];
  snprintf(folder, sizeof folder, "%s/%s", dir, d->type->id);
  int w = snprintf(path, cap, "%s/%s.json", folder, safe);
  if (w < 0 || (size_t)w >= cap) {
    snprintf(err, errlen, "the path is too long");
    return 0;
  }
  if (!make_dirs(folder)) {
    snprintf(err, errlen, "%s: %s", folder, strerror(errno));
    return 0;
  }
  char *text = daw_preset_text(d);
  if (!text) {
    snprintf(err, errlen, "out of memory");
    return 0;
  }
  /* written whole, then in place: a crash leaves the old one */
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen(tmp, "w");
  int ok = f && fputs(text, f) >= 0;
  ok = f && !fclose(f) && ok;
  free(text);
  if (!ok || rename(tmp, path)) {
    snprintf(err, errlen, "%s: %s", path, strerror(errno));
    remove(tmp);
    return 0;
  }
  return 1;
}

char *daw_preset_read(const char *path, char *err, size_t errlen) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    snprintf(err, errlen, "%s: %s", path, strerror(errno));
    return NULL;
  }
  char *text = NULL;
  size_t n = 0, cap = 0;
  for (;;) {
    if (n + 4096 + 1 > cap) {
      cap = cap ? cap * 2 : 8192;
      char *t = cap <= (1u << 24) ? realloc(text, cap) : NULL;
      if (!t) {
        snprintf(err, errlen, "%s: too big for a preset", path);
        free(text);
        fclose(f);
        return NULL;
      }
      text = t;
    }
    size_t got = fread(text + n, 1, 4096, f);
    n += got;
    if (got < 4096) {
      break;
    }
  }
  fclose(f);
  text[n] = '\0';
  return text;
}
