#define _DEFAULT_SOURCE /* strcasecmp, strdup */

#include "sfz.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifndef DAW_SFZ_NO_LOAD /* the fuzzer: the parser alone */
#include "sample_load.h"
#endif

/* #include: nested this deep, this many in all (a file including
 * itself twice a line would be 2^8 copies, ten times 10^8) */
#define MAX_DEPTH 8
#define MAX_INCLUDES 256
#define MAX_DEFINES 64
#define MAX_TEXT (64u << 20)

/* --- the text: comments out, #define and #include done ------------------ */

typedef struct {
  char name[64], value[256];
} DEFINE;

typedef struct {
  char *b;
  size_t n, cap;
  int failed;
  DEFINE def[MAX_DEFINES];
  int n_def;
  DAW_SFZ_INCLUDE include;
  void *user;
  int includes;
} TEXT;

static void put(TEXT *t, const char *s, size_t n) {
  if (t->failed || t->n + n + 1 > MAX_TEXT) {
    t->failed = 1;
    return;
  }
  if (t->n + n + 1 > t->cap) {
    size_t c = t->cap ? t->cap : 4096;
    while (c < t->n + n + 1) {
      c *= 2;
    }
    char *nb = realloc(t->b, c);
    if (!nb) {
      t->failed = 1;
      return;
    }
    t->b = nb;
    t->cap = c;
  }
  memcpy(t->b + t->n, s, n);
  t->n += n;
  t->b[t->n] = '\0';
}

static int is_name(int c) { return isalnum(c) || c == '_'; }

/* a line's text with the $defines replaced (the longest name first) */
static void put_line(TEXT *t, const char *s, size_t n) {
  for (size_t i = 0; i < n;) {
    if (s[i] == '$') {
      int best = -1;
      size_t best_len = 0;
      for (int d = 0; d < t->n_def; d++) {
        size_t l = strlen(t->def[d].name);
        if (l > best_len && i + 1 + l <= n &&
            !memcmp(s + i + 1, t->def[d].name, l)) {
          best = d;
          best_len = l;
        }
      }
      if (best >= 0) {
        put(t, t->def[best].value, strlen(t->def[best].value));
        i += 1 + best_len;
        continue;
      }
    }
    put(t, s + i, 1);
    i++;
  }
  put(t, "\n", 1);
}

/* the quoted or bare word after a directive, into out */
static void directive_arg(const char *s, size_t n, char *out, size_t cap) {
  size_t i = 0;
  while (i < n && isspace((unsigned char)s[i])) {
    i++;
  }
  size_t o = 0;
  char q = i < n && s[i] == '"' ? '"' : 0;
  i += q != 0;
  for (; i < n && (q ? s[i] != q : !isspace((unsigned char)s[i])); i++) {
    if (o + 1 < cap) {
      out[o++] = s[i];
    }
  }
  out[o] = '\0';
}

static void expand(TEXT *t, const char *s, size_t n, int depth) {
  int in_block = 0;
  for (size_t i = 0; i < n && !t->failed;) {
    size_t e = i;
    while (e < n && s[e] != '\n') {
      e++;
    }
    /* the line without its comments (a block one may span lines) */
    char *line = malloc(e - i + 1);
    if (!line) {
      t->failed = 1;
      return;
    }
    size_t ln = 0;
    for (size_t k = i; k < e; k++) {
      if (in_block) {
        if (s[k] == '*' && k + 1 < e && s[k + 1] == '/') {
          in_block = 0;
          k++;
        }
      } else if (s[k] == '/' && k + 1 < e && s[k + 1] == '/') {
        break;
      } else if (s[k] == '/' && k + 1 < e && s[k + 1] == '*') {
        in_block = 1;
        k++;
      } else if (s[k] != '\r') {
        line[ln++] = s[k];
      }
    }
    size_t a = 0;
    while (a < ln && isspace((unsigned char)line[a])) {
      a++;
    }
    if (ln - a >= 7 && !memcmp(line + a, "#define", 7)) {
      const char *p = line + a + 7;
      size_t m = ln - a - 7, k = 0;
      while (k < m && isspace((unsigned char)p[k])) {
        k++;
      }
      if (k < m && p[k] == '$' && t->n_def < MAX_DEFINES) {
        DEFINE *d = &t->def[t->n_def];
        size_t o = 0;
        for (k++; k < m && is_name((unsigned char)p[k]); k++) {
          if (o + 1 < sizeof d->name) {
            d->name[o++] = p[k];
          }
        }
        d->name[o] = '\0';
        directive_arg(p + k, m - k, d->value, sizeof d->value);
        t->n_def += o > 0;
      }
    } else if (ln - a >= 8 && !memcmp(line + a, "#include", 8)) {
      char path[1024];
      directive_arg(line + a + 8, ln - a - 8, path, sizeof path);
      char *inc = path[0] && t->include && depth < MAX_DEPTH &&
                          t->includes < MAX_INCLUDES
                      ? t->include(t->user, path)
                      : NULL;
      t->includes += inc != NULL;
      if (inc) {
        expand(t, inc, strlen(inc), depth + 1);
        free(inc);
      }
    } else {
      put_line(t, line, ln);
    }
    free(line);
    i = e + 1;
  }
}

/* --- the opcodes --------------------------------------------------------- */

int daw_sfz_note(const char *v) {
  while (isspace((unsigned char)*v)) {
    v++;
  }
  if (isdigit((unsigned char)*v) ||
      ((*v == '-' || *v == '+') && isdigit((unsigned char)v[1]))) {
    char *end;
    long n = strtol(v, &end, 10);
    return n >= 0 && n <= 127 ? (int)n : -1;
  }
  static const int CLASS[7] = {9, 11, 0, 2, 4, 5, 7}; /* a b c d e f g */
  int c = tolower((unsigned char)*v);
  if (c < 'a' || c > 'g') {
    return -1;
  }
  int note = CLASS[c - 'a'];
  v++;
  if (*v == '#') {
    note++;
    v++;
  } else if (*v == 'b') {
    note--;
    v++;
  }
  char *end;
  long oct = strtol(v, &end, 10);
  if (end == v || oct < -1 || oct > 9) {
    return -1;
  }
  long n = (oct + 1) * 12 + note;
  return n >= 0 && n <= 127 ? (int)n : -1;
}

static int to_int(const char *v, long lo, long hi, long *out) {
  char *end;
  long x = strtol(v, &end, 10);
  if (end == v) {
    return 0;
  }
  *out = x < lo ? lo : (x > hi ? hi : x);
  return 1;
}

static int to_float(const char *v, float lo, float hi, float *out) {
  char *end;
  double x = strtod(v, &end);
  if (end == v || x != x) {
    return 0;
  }
  *out = (float)(x < lo ? lo : (x > hi ? hi : x));
  return 1;
}

static uint64_t to_frames(const char *v) {
  char *end;
  double x = strtod(v, &end);
  return end == v || !(x > 0.0) ? 0 : (x > 4e18 ? (uint64_t)4e18 : (uint64_t)x);
}

typedef struct {
  DAW_SFZ_REGION r;
  float attack, decay, sustain, release;
} LEVEL;

static void level_default(LEVEL *l) {
  free(l->r.sample);
  memset(l, 0, sizeof(*l));
  l->r.r = (DAW_REGION){.lokey = 0,
                        .hikey = 127,
                        .lovel = 1,
                        .hivel = 127,
                        .root = 60,
                        .keytrack = 100.0f,
                        .amp_veltrack = 1.0f,
                        .seq_length = 1,
                        .seq_position = 1,
                        .lorand = 0.0f,
                        .hirand = 1.0f};
  l->attack = l->decay = l->sustain = l->release = -1.0f;
}

/* a header's own opcodes, as written (a sample's with default_path
 * before it as it was then): a region applies its levels' in order */
typedef struct {
  char **kv; /* key, value, key, value, ... */
  size_t n, cap;
} OPS;

static void ops_clear(OPS *o) {
  for (size_t i = 0; i < o->n; i++) {
    free(o->kv[i]);
  }
  o->n = 0;
}

static int ops_add(OPS *o, const char *k, const char *v) {
  if (o->n + 2 > o->cap) {
    size_t c = o->cap ? o->cap * 2 : 16;
    char **nk = realloc(o->kv, c * sizeof(*nk));
    if (!nk) {
      return 0;
    }
    o->kv = nk;
    o->cap = c;
  }
  char *dk = strdup(k), *dv = strdup(v);
  if (!dk || !dv) {
    free(dk);
    free(dv);
    return 0;
  }
  o->kv[o->n++] = dk;
  o->kv[o->n++] = dv;
  return 1;
}

/* one opcode into l; 0 if it's outside the subset */
static int opcode(LEVEL *l, const char *k, const char *v) {
  DAW_REGION *r = &l->r.r;
  long n;
  float f;
  int note;
  if (!strcmp(k, "sample")) {
    char *d = strdup(v);
    if (d) {
      free(l->r.sample);
      l->r.sample = d;
    }
  } else if (!strcmp(k, "key")) {
    if ((note = daw_sfz_note(v)) >= 0) {
      r->lokey = r->hikey = r->root = (uint8_t)note;
    }
  } else if (!strcmp(k, "lokey")) {
    if ((note = daw_sfz_note(v)) >= 0) {
      r->lokey = (uint8_t)note;
    }
  } else if (!strcmp(k, "hikey")) {
    if ((note = daw_sfz_note(v)) >= 0) {
      r->hikey = (uint8_t)note;
    }
  } else if (!strcmp(k, "pitch_keycenter")) {
    if ((note = daw_sfz_note(v)) >= 0) {
      r->root = (uint8_t)note;
    }
  } else if (!strcmp(k, "lovel")) {
    if (to_int(v, 1, 127, &n)) {
      r->lovel = (uint8_t)n;
    }
  } else if (!strcmp(k, "hivel")) {
    if (to_int(v, 1, 127, &n)) {
      r->hivel = (uint8_t)n;
    }
  } else if (!strcmp(k, "transpose")) {
    if (to_int(v, -127, 127, &n)) {
      r->transpose = (int)n;
    }
  } else if (!strcmp(k, "tune")) {
    to_float(v, -9600.0f, 9600.0f, &r->tune);
  } else if (!strcmp(k, "pitch_keytrack")) {
    to_float(v, -1200.0f, 1200.0f, &r->keytrack);
  } else if (!strcmp(k, "volume")) {
    to_float(v, -144.0f, 48.0f, &r->volume);
  } else if (!strcmp(k, "pan")) {
    if (to_float(v, -100.0f, 100.0f, &f)) {
      r->pan = f / 100.0f;
    }
  } else if (!strcmp(k, "amp_veltrack")) {
    if (to_float(v, -100.0f, 100.0f, &f)) {
      r->amp_veltrack = f < 0.0f ? 0.0f : f / 100.0f;
    }
  } else if (!strcmp(k, "offset")) {
    r->offset = to_frames(v);
  } else if (!strcmp(k, "end")) {
    r->end = to_frames(v) + 1; /* SFZ's end is the last frame played */
  } else if (!strcmp(k, "loop_mode") || !strcmp(k, "loopmode")) {
    l->r.has_loop_mode = 1;
    r->loop_mode = !strcmp(v, "one_shot")          ? DAW_LOOP_ONE_SHOT
                   : !strcmp(v, "loop_continuous") ? DAW_LOOP_CONTINUOUS
                   : !strcmp(v, "loop_sustain")    ? DAW_LOOP_SUSTAIN
                                                   : DAW_LOOP_NONE;
  } else if (!strcmp(k, "loop_start") || !strcmp(k, "loopstart")) {
    l->r.has_loop_start = 1;
    r->loop_start = to_frames(v);
  } else if (!strcmp(k, "loop_end") || !strcmp(k, "loopend")) {
    l->r.has_loop_end = 1;
    r->loop_end = to_frames(v) + 1; /* inclusive in SFZ */
  } else if (!strcmp(k, "group")) {
    if (to_int(v, 0, 0x7fffffff, &n)) {
      r->group = (uint32_t)n;
    }
  } else if (!strcmp(k, "off_by") || !strcmp(k, "offby")) {
    if (to_int(v, 0, 0x7fffffff, &n)) {
      r->off_by = (uint32_t)n;
    }
  } else if (!strcmp(k, "seq_length")) {
    if (to_int(v, 1, 255, &n)) {
      r->seq_length = (uint32_t)n;
    }
  } else if (!strcmp(k, "seq_position")) {
    if (to_int(v, 1, 255, &n)) {
      r->seq_position = (uint32_t)n;
    }
  } else if (!strcmp(k, "lorand")) {
    to_float(v, 0.0f, 1.0f, &r->lorand);
  } else if (!strcmp(k, "hirand")) {
    to_float(v, 0.0f, 1.0f, &r->hirand);
  } else if (!strcmp(k, "trigger")) {
    r->trigger =
        !strcmp(v, "release") ? DAW_TRIGGER_RELEASE : DAW_TRIGGER_ATTACK;
  } else if (!strcmp(k, "ampeg_attack")) {
    to_float(v, 0.0f, 100.0f, &l->attack);
  } else if (!strcmp(k, "ampeg_decay")) {
    to_float(v, 0.0f, 100.0f, &l->decay);
  } else if (!strcmp(k, "ampeg_sustain")) {
    if (to_float(v, 0.0f, 100.0f, &f)) {
      l->sustain = f / 100.0f;
    }
  } else if (!strcmp(k, "ampeg_release")) {
    to_float(v, 0.0f, 100.0f, &l->release);
  } else {
    return 0;
  }
  return 1;
}

static int add_region(DAW_SFZ *s, const LEVEL *l) {
  if (!l->r.sample) {
    s->skipped++;
    return 1;
  }
  if (s->n_regions >= DAW_KEYMAP_MAX) {
    return 1;
  }
  if (s->n_regions == s->cap_regions) {
    size_t c = s->cap_regions ? s->cap_regions * 2 : 16;
    DAW_SFZ_REGION *nr = realloc(s->regions, c * sizeof(*nr));
    if (!nr) {
      return 0;
    }
    s->regions = nr;
    s->cap_regions = c;
  }
  DAW_SFZ_REGION *r = &s->regions[s->n_regions];
  *r = l->r;
  if (!(r->sample = strdup(l->r.sample))) {
    return 0;
  }
  if (s->n_regions++ == 0) {
    s->attack = l->attack;
    s->decay = l->decay;
    s->sustain = l->sustain;
    s->release = l->release;
  }
  return 1;
}

enum { H_NONE, H_CONTROL, H_GLOBAL, H_MASTER, H_GROUP, H_REGION, H_OTHER };

/* the region being built: the defaults, then each level's opcodes */
static int close_region(DAW_SFZ *s, OPS lv[4]) {
  LEVEL l;
  memset(&l, 0, sizeof l);
  level_default(&l);
  for (int i = 0; i < 4; i++) {
    for (size_t k = 0; k + 1 < lv[i].n; k += 2) {
      if (!opcode(&l, lv[i].kv[k], lv[i].kv[k + 1])) {
        s->skipped++;
      }
    }
  }
  int ok = add_region(s, &l);
  free(l.r.sample);
  return ok;
}

int daw_sfz_parse(DAW_SFZ *out, const char *text, size_t len,
                  DAW_SFZ_INCLUDE include, void *user, char *err,
                  size_t errlen) {
  memset(out, 0, sizeof(*out));
  out->attack = out->decay = out->sustain = out->release = -1.0f;
  TEXT t;
  memset(&t, 0, sizeof t);
  t.include = include;
  t.user = user;
  expand(&t, text, len, 0);
  if (t.failed || !t.b) {
    free(t.b);
    snprintf(err, errlen, t.failed ? "out of memory" : "empty");
    return 0;
  }
  OPS lv[4]; /* global, master, group, region */
  memset(lv, 0, sizeof lv);
  char dir[2048] = "";
  int head = H_NONE, ok = 1;
  const char *p = t.b;
  while (*p && ok) {
    while (isspace((unsigned char)*p)) {
      p++;
    }
    if (!*p) {
      break;
    }
    if (*p == '<') {
      const char *e = strchr(p, '>');
      if (!e) {
        break;
      }
      size_t n = (size_t)(e - p - 1);
      char name[16] = "";
      if (n < sizeof name) {
        memcpy(name, p + 1, n);
        name[n] = '\0';
      }
      if (head == H_REGION) {
        ok = close_region(out, lv);
      }
      int next = !strcmp(name, "control")  ? H_CONTROL
                 : !strcmp(name, "global") ? H_GLOBAL
                 : !strcmp(name, "master") ? H_MASTER
                 : !strcmp(name, "group")  ? H_GROUP
                 : !strcmp(name, "region") ? H_REGION
                                           : H_OTHER;
      /* a level starts empty, and so do those under it */
      for (int i = next - H_GLOBAL;
           next >= H_GLOBAL && next <= H_REGION && i < 4; i++) {
        ops_clear(&lv[i]);
      }
      out->skipped += next == H_OTHER;
      head = next;
      p = e + 1;
      continue;
    }
    /* opcode=value: the value runs to the line's end or the next
     * opcode (a sample's path may hold spaces) */
    const char *k = p;
    while (is_name((unsigned char)*p)) {
      p++;
    }
    if (*p != '=' || p == k) {
      while (*p && !isspace((unsigned char)*p)) {
        p++; /* not an opcode: skipped */
      }
      continue;
    }
    char key[64];
    size_t kn =
        (size_t)(p - k) < sizeof key - 1 ? (size_t)(p - k) : sizeof key - 1;
    memcpy(key, k, kn);
    key[kn] = '\0';
    const char *v = ++p, *ve = p;
    while (*p && *p != '\n' && *p != '<') {
      if (isspace((unsigned char)*p)) {
        /* every blank but the line's end (a \v or \f moved nothing
         * once: the fuzzer's hang) */
        const char *q = p;
        while (*q != '\n' && isspace((unsigned char)*q)) {
          q++;
        }
        const char *r = q;
        while (is_name((unsigned char)*r)) {
          r++;
        }
        if ((r > q && *r == '=') || *q == '<' || *q == '\n' || !*q) {
          break;
        }
        p = q;
        continue;
      }
      ve = ++p;
    }
    char val[2048];
    size_t vn =
        (size_t)(ve - v) < sizeof val - 1 ? (size_t)(ve - v) : sizeof val - 1;
    memcpy(val, v, vn);
    val[vn] = '\0';
    if (!strcmp(key, "default_path")) {
      snprintf(dir, sizeof dir, "%s", val);
      continue;
    }
    if (head < H_GLOBAL || head > H_REGION) {
      out->skipped++;
      continue;
    }
    if (!strcmp(key, "sample")) {
      char path[4096];
      snprintf(path, sizeof path, "%s%s", dir, val);
      for (char *c = path; *c; c++) {
        *c = *c == '\\' ? '/' : *c;
      }
      ok = ops_add(&lv[head - H_GLOBAL], key, path);
    } else {
      ok = ops_add(&lv[head - H_GLOBAL], key, val);
    }
  }
  if (ok && head == H_REGION) {
    ok = close_region(out, lv);
  }
  for (int i = 0; i < 4; i++) {
    ops_clear(&lv[i]);
    free(lv[i].kv);
  }
  free(t.b);
  if (!ok) {
    daw_sfz_free(out);
    snprintf(err, errlen, "out of memory");
    return 0;
  }
  if (!out->n_regions) {
    daw_sfz_free(out);
    snprintf(err, errlen, "no regions with a sample");
    return 0;
  }
  return 1;
}

void daw_sfz_free(DAW_SFZ *s) {
  for (size_t i = 0; i < s->n_regions; i++) {
    free(s->regions[i].sample);
  }
  free(s->regions);
  s->regions = NULL;
  s->n_regions = s->cap_regions = 0;
}

#ifndef DAW_SFZ_NO_LOAD

/* --- the file into a keymap ---------------------------------------------- */

static char *read_file(const char *path, size_t *len) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    return NULL;
  }
  char *buf = NULL;
  size_t n = 0, cap = 0;
  for (;;) {
    if (n + 65536 + 1 > cap) {
      cap = cap ? cap * 2 : 65536 * 2;
      char *nb = cap <= MAX_TEXT ? realloc(buf, cap) : NULL;
      if (!nb) {
        free(buf);
        fclose(f);
        return NULL;
      }
      buf = nb;
    }
    size_t got = fread(buf + n, 1, 65536, f);
    n += got;
    if (got < 65536) {
      break;
    }
  }
  fclose(f);
  buf[n] = '\0';
  if (len) {
    *len = n;
  }
  return buf;
}

typedef struct {
  char dir[1024]; /* the file's folder, with its slash */
} LOAD;

static char *include_file(void *user, const char *path) {
  LOAD *l = user;
  char full[2048];
  snprintf(full, sizeof full, "%s%s", path[0] == '/' ? "" : l->dir, path);
  for (char *c = full; *c; c++) {
    *c = *c == '\\' ? '/' : *c;
  }
  return read_file(full, NULL);
}

DAW_KEYMAP *daw_sfz_load(DAW_PROJECT *p, const char *path, uint64_t head,
                         size_t *missing, char *err, size_t errlen) {
  size_t len;
  char *text = read_file(path, &len);
  if (!text) {
    snprintf(err, errlen, "%s: can't read it", path);
    return NULL;
  }
  LOAD l;
  const char *slash = strrchr(path, '/');
  size_t dn = slash ? (size_t)(slash - path + 1) : 0;
  snprintf(l.dir, sizeof l.dir, "%.*s", (int)dn, path);
  DAW_SFZ s;
  char why[256];
  int ok = daw_sfz_parse(&s, text, len, include_file, &l, why, sizeof why);
  free(text);
  if (!ok) {
    snprintf(err, errlen, "%s: %s", path, why);
    return NULL;
  }
  const char *base = slash ? slash + 1 : path;
  char name[256];
  snprintf(name, sizeof name, "%s", base);
  char *dot = strrchr(name, '.');
  if (dot && dot != name) {
    *dot = '\0';
  }
  DAW_KEYMAP *k = daw_keymap_add(p, name);
  size_t lost = 0;
  for (size_t i = 0; k && i < s.n_regions; i++) {
    const DAW_SFZ_REGION *sr = &s.regions[i];
    char full[4096];
    snprintf(full, sizeof full, "%s%s", sr->sample[0] == '/' ? "" : l.dir,
             sr->sample);
    DAW_SAMPLE *smp = daw_sample_load(p, full, head, why, sizeof why);
    DAW_REGION *r = smp ? daw_keymap_region(k, smp) : NULL;
    if (!r) {
      lost++;
      continue;
    }
    *r = sr->r;
    r->sample = smp;
    /* the sample's own loop where the file says nothing of one */
    if (smp->has_loop) {
      if (!sr->has_loop_start) {
        r->loop_start = smp->loop_start;
      }
      if (!sr->has_loop_end) {
        r->loop_end = smp->loop_end;
      }
      if (!sr->has_loop_mode) {
        r->loop_mode = DAW_LOOP_CONTINUOUS;
      }
    }
  }
  if (k && !daw_keymap_source(k, DAW_KEYMAP_SFZ, path)) {
    k = NULL;
  }
  if (k) {
    k->attack = s.attack;
    k->decay = s.decay;
    k->sustain = s.sustain;
    k->release = s.release;
  }
  daw_sfz_free(&s);
  if (missing) {
    *missing = lost;
  }
  if (!k || !k->n_regions) {
    snprintf(err, errlen, "%s: %s", path,
             k ? "none of its samples would read" : "out of memory");
    return NULL;
  }
  return k;
}

#endif
