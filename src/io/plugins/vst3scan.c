#define _GNU_SOURCE

#include "vst3scan.h"
#include "io/installed.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifndef _WIN32
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#endif

#include "os/os.h"
#include "vst3_bundle.h"
#include "wine.h"
#include "json/json.h"

#ifndef _WIN32
extern char **environ;
#endif

#define CACHE_FORMAT "vst3-cache"
#define CACHE_VERSION 1
#define SCAN_VERSION 3 /* src/vst3/scan.h's DAW_VST3_SCAN_VERSION */

static char *dup_str(const CTUI_JSON *v) {
  return strdup(ctui_json_str(v, ""));
}

static int buses(const CTUI_JSON *a, DAW_VST3_BUS **out, uint32_t *n) {
  *n = 0;
  *out = NULL;
  if (!a || a->type != CTUI_JSON_ARRAY || !a->count) {
    return 1;
  }
  *out = calloc((size_t)a->count, sizeof(**out));
  if (!*out) {
    return 0;
  }
  for (int i = 0; i < a->count; i++) {
    const CTUI_JSON *b = &a->items[i];
    DAW_VST3_BUS *x = &(*out)[(*n)++];
    x->name = dup_str(ctui_json_get(b, "name"));
    x->aux = ctui_json_int(ctui_json_get(b, "aux"), 0);
    x->channels = ctui_json_uint(ctui_json_get(b, "channels"), 0);
    x->active = ctui_json_int(ctui_json_get(b, "active"), 0);
  }
  return 1;
}

static int read_class(const CTUI_JSON *c, DAW_VST3_CLASS *x) {
  snprintf(x->cid, sizeof x->cid, "%s",
           ctui_json_str(ctui_json_get(c, "cid"), ""));
  x->name = dup_str(ctui_json_get(c, "name"));
  x->vendor = dup_str(ctui_json_get(c, "vendor"));
  x->version = dup_str(ctui_json_get(c, "version"));
  x->sub = dup_str(ctui_json_get(c, "sub"));
  const CTUI_JSON *err = ctui_json_get(c, "error");
  if (err) {
    x->error = dup_str(err);
    return 1;
  }
  /* "Instrument" a whole word among the |-separated subcategories */
  for (const char *s = x->sub ? x->sub : ""; *s;) {
    size_t n = strcspn(s, "|");
    if (n == 10 && strncmp(s, "Instrument", 10) == 0) {
      x->instrument = 1;
    }
    s += n + (s[n] == '|');
  }
  if (!buses(ctui_json_get(c, "inputs"), &x->inputs, &x->n_inputs) ||
      !buses(ctui_json_get(c, "outputs"), &x->outputs, &x->n_outputs)) {
    return 0;
  }
  x->events = ctui_json_uint(ctui_json_get(c, "events"), 0);
  x->events_out = ctui_json_uint(ctui_json_get(c, "events_out"), 0);
  const CTUI_JSON *p = ctui_json_get(c, "params");
  if (p && p->type == CTUI_JSON_ARRAY && p->count) {
    x->params = calloc((size_t)p->count, sizeof(*x->params));
    if (!x->params) {
      return 0;
    }
    for (int i = 0; i < p->count; i++) {
      const CTUI_JSON *q = &p->items[i];
      DAW_VST3_PARAM *y = &x->params[x->n_params++];
      y->id = ctui_json_uint(ctui_json_get(q, "id"), 0);
      y->title = dup_str(ctui_json_get(q, "title"));
      y->short_title = dup_str(ctui_json_get(q, "short"));
      y->units = dup_str(ctui_json_get(q, "units"));
      y->steps = ctui_json_int(ctui_json_get(q, "steps"), 0);
      double d = ctui_json_num(ctui_json_get(q, "default"), 0);
      y->def = d >= 0 && d <= 1 ? d : 0;
      y->unit = ctui_json_int(ctui_json_get(q, "unit"), 0);
      y->flags = (uint32_t)ctui_json_int(ctui_json_get(q, "flags"), 0);
    }
  }
  const CTUI_JSON *m = ctui_json_get(c, "midi");
  if (m && m->type == CTUI_JSON_ARRAY && m->count) {
    x->midi = calloc((size_t)m->count, sizeof(*x->midi));
    if (!x->midi) {
      return 0;
    }
    for (int i = 0; i < m->count; i++) {
      const CTUI_JSON *e = &m->items[i];
      if (e->type != CTUI_JSON_ARRAY || e->count != 3) {
        continue;
      }
      DAW_VST3_MIDI *y = &x->midi[x->n_midi++];
      y->channel = (uint8_t)ctui_json_uint(&e->items[0], 0);
      y->controller = (uint8_t)ctui_json_uint(&e->items[1], 0);
      y->id = ctui_json_uint(&e->items[2], 0);
    }
  }
  const CTUI_JSON *u = ctui_json_get(c, "units");
  if (u && u->type == CTUI_JSON_ARRAY && u->count) {
    x->units = calloc((size_t)u->count, sizeof(*x->units));
    if (!x->units) {
      return 0;
    }
    for (int i = 0; i < u->count; i++) {
      const CTUI_JSON *q = &u->items[i];
      DAW_VST3_UNIT *y = &x->units[x->n_units++];
      y->id = ctui_json_int(ctui_json_get(q, "id"), 0);
      y->parent = ctui_json_int(ctui_json_get(q, "parent"), -1);
      y->name = dup_str(ctui_json_get(q, "name"));
    }
  }
  return 1;
}

/* a scan's tree into b */
static int read_scan(const CTUI_JSON *root, DAW_VST3_BUNDLE *b, char *err,
                     size_t cap) {
  memset(b, 0, sizeof(*b));
  if (strcmp(ctui_json_str(ctui_json_get(root, "ctui-daw-vst3"), ""), "scan") !=
      0) {
    snprintf(err, cap, "not a scan");
    return 0;
  }
  if (ctui_json_int(ctui_json_get(root, "version"), 0) != SCAN_VERSION) {
    snprintf(err, cap, "a scan of another version");
    return 0;
  }
  b->path = dup_str(ctui_json_get(root, "bundle"));
  b->vendor = dup_str(ctui_json_get(root, "vendor"));
  const CTUI_JSON *e = ctui_json_get(root, "error");
  if (e) {
    b->error = dup_str(e);
    return 1;
  }
  const CTUI_JSON *c = ctui_json_get(root, "classes");
  if (c && c->type == CTUI_JSON_ARRAY && c->count) {
    b->classes = calloc((size_t)c->count, sizeof(*b->classes));
    if (!b->classes) {
      snprintf(err, cap, "out of memory");
      return 0;
    }
    for (int i = 0; i < c->count; i++) {
      if (!read_class(&c->items[i], &b->classes[b->n_classes++])) {
        snprintf(err, cap, "out of memory");
        return 0;
      }
    }
  }
  return 1;
}

int daw_vst3_parse_scan(const char *json, DAW_VST3_BUNDLE *b, char *err,
                        size_t cap) {
  memset(b, 0, sizeof(*b));
  CTUI_JSON *root = ctui_json_parse(json, err, cap);
  if (!root) {
    return 0;
  }
  int ok = read_scan(root, b, err, cap);
  ctui_json_free(root);
  if (!ok) {
    daw_vst3_bundle_free(b);
  }
  return ok;
}

static void class_free(DAW_VST3_CLASS *c) {
  free(c->name);
  free(c->vendor);
  free(c->version);
  free(c->sub);
  free(c->error);
  for (uint32_t i = 0; i < c->n_inputs; i++) {
    free(c->inputs[i].name);
  }
  for (uint32_t i = 0; i < c->n_outputs; i++) {
    free(c->outputs[i].name);
  }
  free(c->inputs);
  free(c->outputs);
  for (uint32_t i = 0; i < c->n_params; i++) {
    free(c->params[i].title);
    free(c->params[i].short_title);
    free(c->params[i].units);
  }
  free(c->params);
  for (uint32_t i = 0; i < c->n_units; i++) {
    free(c->units[i].name);
  }
  free(c->units);
  free(c->midi);
}

void daw_vst3_bundle_free(DAW_VST3_BUNDLE *b) {
  for (uint32_t i = 0; i < b->n_classes; i++) {
    class_free(&b->classes[i]);
  }
  free(b->classes);
  free(b->path);
  free(b->error);
  free(b->vendor);
  memset(b, 0, sizeof(*b));
}

void daw_vst3_plugins_free(DAW_VST3_PLUGINS *p) {
  for (uint32_t i = 0; i < p->n; i++) {
    daw_vst3_bundle_free(&p->bundles[i]);
  }
  free(p->bundles);
  p->bundles = NULL;
  p->n = 0;
}

const DAW_VST3_CLASS *daw_vst3_class(const DAW_VST3_PLUGINS *p, const char *cid,
                                     const DAW_VST3_BUNDLE **bundle) {
  for (uint32_t i = 0; i < p->n; i++) {
    for (uint32_t k = 0; k < p->bundles[i].n_classes; k++) {
      if (strcmp(p->bundles[i].classes[k].cid, cid) == 0) {
        if (bundle) {
          *bundle = &p->bundles[i];
        }
        return &p->bundles[i].classes[k];
      }
    }
  }
  return NULL;
}

/* --- the helper run ------------------------------------------------------- */

#ifndef _WIN32
static int64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
#endif

/* an error scan for a bundle the helper didn't scan */
static char *error_scan(const char *bundle, const char *why) {
  CTUI_BUF b = {0};
  ctui_buf_printf(&b,
                  "{\"ctui-daw-vst3\": \"scan\", \"version\": %d, "
                  "\"bundle\": ",
                  SCAN_VERSION);
  ctui_json_quote(&b, bundle);
  ctui_buf_add(&b, ", \"error\": ", 11);
  ctui_json_quote(&b, why);
  ctui_buf_add(&b, "}", 1);
  return b.s;
}

/* the helper's scan of a bundle (its stdout), or an error scan saying
 * how it ended: a crash, a timeout, a failed start */
/* a Windows bundle, with a wine prefix to run it in */
static int wine_bundle(const char *bundle) {
  char so[4096], prefix[4096];
  return !daw_vst3_bundle_so(bundle, so, sizeof so) &&
         daw_wine_prefix(prefix, sizeof prefix) &&
         daw_wine_module(bundle, NULL, 0);
}

#ifdef _WIN32
/* the helper isn't started on Windows yet (w4) */
static char *run_scan(const char *helper, const char *bundle,
                      unsigned timeout_ms, int *timed) {
  (void)helper;
  (void)timeout_ms;
  *timed = 0;
  return error_scan(bundle, "no plugin helper on Windows yet");
}
#else
static char *run_scan(const char *helper, const char *bundle,
                      unsigned timeout_ms, int *timed) {
  int fd[2];
  if (pipe2(fd, O_CLOEXEC) != 0) {
    return error_scan(bundle, "no pipe");
  }
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, fd[1], STDOUT_FILENO);
  /* what plugins print is theirs: not ours to show */
  posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY,
                                   0);
  char *argv[] = {(char *)helper, "scan", (char *)bundle, NULL};
  pid_t pid;
  int rc;
  if (wine_bundle(bundle)) {
    pid = daw_wine_spawn("scan", bundle, NULL, NULL, &fa);
    rc = pid < 0 ? ENOENT : 0;
    helper = "wine's ctui-daw-vst3.exe";
  } else {
    rc = posix_spawn(&pid, helper, &fa, NULL, argv, environ);
  }
  posix_spawn_file_actions_destroy(&fa);
  close(fd[1]);
  if (rc != 0) {
    close(fd[0]);
    char why[512];
    snprintf(why, sizeof why, "couldn't run %s: %s", helper, strerror(rc));
    return error_scan(bundle, why);
  }
  CTUI_BUF out = {0};
  /* the helper writes a class at a time: silence this long is a hang */
  int64_t end = now_ms() + timeout_ms;
  int timed_out = 0;
  for (;;) {
    int64_t left = end - now_ms();
    if (left <= 0) {
      timed_out = 1;
      break;
    }
    struct pollfd p = {fd[0], POLLIN, 0};
    int r = poll(&p, 1, (int)left);
    if (r < 0 && errno == EINTR) {
      continue;
    }
    if (r <= 0) {
      timed_out = r == 0;
      break;
    }
    char buf[65536];
    ssize_t n = read(fd[0], buf, sizeof buf);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      break;
    }
    ctui_buf_add(&out, buf, (size_t)n);
    end = now_ms() + timeout_ms;
  }
  close(fd[0]);
  if (timed_out) {
    kill(pid, SIGKILL);
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  *timed = timed_out;
  char why[128];
  if (timed_out) {
    snprintf(why, sizeof why, "timed out (%u ms without a word)", timeout_ms);
  } else if (WIFSIGNALED(status)) {
    snprintf(why, sizeof why, "crashed (%s)", strsignal(WTERMSIG(status)));
  } else if (!out.s) {
    snprintf(why, sizeof why, "exited %d without a scan",
             WIFEXITED(status) ? WEXITSTATUS(status) : -1);
  } else {
    return out.s; /* a scan, or the helper's error scan (exit 2) */
  }
  free(out.s);
  return error_scan(bundle, why);
}
#endif

/* --- the cache ------------------------------------------------------------ */

/* what the cache keys a bundle on: its module's mtime and size, as text
 * ("SEC.NSEC SIZE": a number in nanoseconds is past what JSON's doubles
 * hold exactly) */
static int module_stamp(const char *bundle, char *out, size_t cap) {
  char so[4096];
  struct stat st;
  if ((!daw_vst3_bundle_so(bundle, so, sizeof so) &&
       !(wine_bundle(bundle) && daw_wine_module(bundle, so, sizeof so))) ||
      stat(so, &st) != 0) {
    return 0;
  }
  struct timespec mt = {0, 0};
  daw_os_mtime(so, &mt);
  snprintf(out, cap, "%lld.%09ld %lld", (long long)mt.tv_sec, (long)mt.tv_nsec,
           (long long)st.st_size);
  return 1;
}

static char *read_file(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    return NULL;
  }
  CTUI_BUF b = {0};
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
    ctui_buf_add(&b, buf, n);
  }
  fclose(f);
  return b.s;
}

/* the cache's entry for a bundle as it is now, or NULL */
static const CTUI_JSON *cached(const CTUI_JSON *cache, const char *bundle,
                               const char *stamp) {
  const CTUI_JSON *a = ctui_json_get(cache, "bundles");
  for (int i = 0; a && a->type == CTUI_JSON_ARRAY && i < a->count; i++) {
    const CTUI_JSON *e = &a->items[i];
    if (strcmp(ctui_json_str(ctui_json_get(e, "path"), ""), bundle) == 0 &&
        strcmp(ctui_json_str(ctui_json_get(e, "stamp"), ""), stamp) == 0 &&
        ctui_json_int(ctui_json_get(ctui_json_get(e, "scan"), "version"), 0) ==
            SCAN_VERSION) {
      /* a scan of another version is scanned again */
      return ctui_json_get(e, "scan");
    }
  }
  return NULL;
}

/* folders made up to path's last slash */
static void make_dirs(const char *path) {
  char p[4096];
  snprintf(p, sizeof p, "%s", path);
  for (char *s = p + 1; *s; s++) {
    if (*s == '/') {
      *s = 0;
      daw_os_mkdir(p, 0755);
      *s = '/';
    }
  }
}

/* written whole to a temporary name, then renamed over the old one */
static void write_cache(const char *path, const CTUI_BUF *b) {
  char tmp[4096];
  if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
    return;
  }
  make_dirs(path);
  FILE *f = fopen(tmp, "wb");
  if (!f) {
    return;
  }
  int ok = fwrite(b->s, 1, b->len, f) == b->len;
  ok = fclose(f) == 0 && ok;
  if (!ok || daw_os_rename(tmp, path) != 0) {
    unlink(tmp);
  }
}

int daw_vst3_scan_bundles(DAW_VST3_PLUGINS *out, const char *const *bundles,
                          const DAW_VST3_SCAN_OPTS *o, uint32_t *scanned) {
  memset(out, 0, sizeof(*out));
  size_t n = 0;
  while (bundles && bundles[n]) {
    n++;
  }
  if (scanned) {
    *scanned = 0;
  }
  if (!n) {
    return 1;
  }
  out->bundles = calloc(n, sizeof(*out->bundles));
  if (!out->bundles) {
    return 0;
  }
  char *text = o->cache ? read_file(o->cache) : NULL;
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
  CTUI_BUF w = {0};
  ctui_buf_printf(&w, "{\"ctui-daw\": \"%s\", \"version\": %d, \"bundles\": [",
                  CACHE_FORMAT, CACHE_VERSION);
  uint32_t fresh = 0, cached_n = 0;
  for (size_t i = 0; i < n; i++) {
    char stamp[96];
    int stamped = module_stamp(bundles[i], stamp, sizeof stamp);
    const CTUI_JSON *hit =
        stamped && cache ? cached(cache, bundles[i], stamp) : NULL;
    CTUI_JSON *made = NULL;
    /* a scan that timed out says nothing of the plugin (a busy machine, wine
     * updating its prefix): tried again next time, not cached */
    int timed = 0;
    if (!hit && o->cache_only) {
      continue;
    }
    if (!hit) {
      char *json = stamped
                       ? run_scan(o->helper, bundles[i],
                                  o->timeout_ms ? o->timeout_ms : 20000, &timed)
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
    DAW_VST3_BUNDLE *b = &out->bundles[out->n];
    if (hit && read_scan(hit, b, err, sizeof err)) {
      out->n++;
      /* the path as asked, whatever the scan says */
      free(b->path);
      b->path = strdup(bundles[i]);
      if (stamped && !timed) {
        ctui_buf_add(
            &w, cached_n ? ", {\"path\": " : "{\"path\": ", cached_n ? 11 : 9);
        cached_n++;
        ctui_json_quote(&w, bundles[i]);
        ctui_buf_add(&w, ", \"stamp\": ", 11);
        ctui_json_quote(&w, stamp);
        ctui_buf_add(&w, ", \"scan\": ", 10);
        ctui_json_write(&w, hit);
        ctui_buf_add(&w, "}", 1);
      }
    } else {
      daw_vst3_bundle_free(b);
    }
    ctui_json_free(made);
  }
  ctui_buf_add(&w, "]}\n", 3);
  if (fresh && o->cache && w.s) {
    write_cache(o->cache, &w);
  }
  free(w.s);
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
  return daw_installed("lib", "ctui-daw-vst3", out, cap);
}

int daw_vst3_cache_path(char *out, size_t cap) {
  char cache[4096];
  return daw_os_folder(DAW_OS_CACHE, cache, sizeof cache) &&
         snprintf(out, cap, "%s/ctui-daw/vst3.json", cache) < (int)cap;
}

int daw_vst3_class_note_fx(const DAW_VST3_CLASS *c) {
  return !c->instrument && c->events > 0 && c->events_out > 0 &&
         c->n_outputs == 0;
}
