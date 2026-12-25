#define _DEFAULT_SOURCE /* strcasecmp, strdup */

#include "sfz.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "import/sample_load.h"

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

static void put(TEXT *text, const char *str, size_t len) {
  if (text->failed || text->n + len + 1 > MAX_TEXT) {
    text->failed = 1;
    return;
  }

  if (text->n + len + 1 > text->cap) {
    size_t new_cap = text->cap ? text->cap : 4096;
    while (new_cap < text->n + len + 1) {
      new_cap *= 2;
    }

    char *buf = realloc(text->b, new_cap);
    if (!buf) {
      text->failed = 1;
      return;
    }

    text->b = buf;
    text->cap = new_cap;
  }

  memcpy(text->b + text->n, str, len);
  text->n += len;
  text->b[text->n] = '\0';
}

static int is_name(int letter) { return isalnum(letter) || letter == '_'; }

/* a line's text with the $defines replaced (the longest name first) */
static void put_line(TEXT *text, const char *str, size_t len) {
  for (size_t i = 0; i < len;) {
    if (str[i] == '$') {
      int best = -1;
      size_t best_len = 0;

      for (int d = 0; d < text->n_def; d++) {
        size_t text_len = strlen(text->def[d].name);
        if (text_len > best_len && i + 1 + text_len <= len &&
            !memcmp(str + i + 1, text->def[d].name, text_len)) {
          best = d;
          best_len = text_len;
        }
      }

      if (best >= 0) {
        put(text, text->def[best].value, strlen(text->def[best].value));
        i += 1 + best_len;
        continue;
      }
    }

    put(text, str + i, 1);
    i++;
  }

  put(text, "\n", 1);
}

/* the quoted or bare word after a directive, into out */
static void directive_arg(const char *text, size_t len, char *out, size_t cap) {
  size_t i = 0;
  while (i < len && isspace((unsigned char)text[i])) {
    i++;
  }

  size_t off = 0;
  char q = i < len && text[i] == '"' ? '"' : 0;

  i += q != 0;
  for (; i < len && (q ? text[i] != q : !isspace((unsigned char)text[i]));
       i++) {
    if (off + 1 < cap) {
      out[off++] = text[i];
    }
  }

  out[off] = '\0';
}

static void expand(TEXT *text, const char *str, size_t len, int depth) {
  int in_block = 0;
  for (size_t i = 0; i < len && !text->failed;) {
    size_t end = i;
    while (end < len && str[end] != '\n') {
      end++;
    }

    /* the line without its comments (a block one may span lines) */
    char *line = malloc(end - i + 1);
    if (!line) {
      text->failed = 1;
      return;
    }

    size_t line_len = 0;
    for (size_t k = i; k < end; k++) {
      if (in_block) {
        if (str[k] == '*' && k + 1 < end && str[k + 1] == '/') {
          in_block = 0;
          k++;
        }
      }

      else if (str[k] == '/' && k + 1 < end && str[k + 1] == '/') {
        break;
      }

      else if (str[k] == '/' && k + 1 < end && str[k + 1] == '*') {
        in_block = 1;
        k++;
      }

      else if (str[k] != '\r') {
        line[line_len++] = str[k];
      }
    }

    size_t at = 0;
    while (at < line_len && isspace((unsigned char)line[at])) {
      at++;
    }

    if (line_len - at >= 7 && !memcmp(line + at, "#define", 7)) {
      const char *cur = line + at + 7;
      size_t count = line_len - at - 7;
      size_t idx = 0;

      while (idx < count && isspace((unsigned char)cur[idx])) {
        idx++;
      }

      if (idx < count && cur[idx] == '$' && text->n_def < MAX_DEFINES) {
        DEFINE *define = &text->def[text->n_def];
        size_t off = 0;

        for (idx++; idx < count && is_name((unsigned char)cur[idx]); idx++) {
          if (off + 1 < sizeof define->name) {
            define->name[off++] = cur[idx];
          }
        }

        define->name[off] = '\0';
        directive_arg(cur + idx, count - idx, define->value,
                      sizeof define->value);
        text->n_def += off > 0;
      }
    }

    else if (line_len - at >= 8 && !memcmp(line + at, "#include", 8)) {
      char path[1024];
      directive_arg(line + at + 8, line_len - at - 8, path, sizeof path);
      char *inc = path[0] && text->include && depth < MAX_DEPTH &&
                          text->includes < MAX_INCLUDES
                      ? text->include(text->user, path)
                      : NULL;

      text->includes += inc != NULL;
      if (inc) {
        expand(text, inc, strlen(inc), depth + 1);
        free(inc);
      }
    }

    else {
      put_line(text, line, line_len);
    }

    free(line);
    i = end + 1;
  }
}

/* --- the opcodes --------------------------------------------------------- */

int daw_sfz_note(const char *value) {
  while (isspace((unsigned char)*value)) {
    value++;
  }

  if (isdigit((unsigned char)*value) ||
      ((*value == '-' || *value == '+') && isdigit((unsigned char)value[1]))) {
    char *end;
    long number = strtol(value, &end, 10);
    return number >= 0 && number <= 127 ? (int)number : -1;
  }

  static const int CLASS[7] = {9, 11, 0, 2, 4, 5, 7}; /* a b c d e f g */
  int letter = tolower((unsigned char)*value);

  if (letter < 'a' || letter > 'g') {
    return -1;
  }

  int note = CLASS[letter - 'a'];
  value++;

  if (*value == '#') {
    note++;
    value++;
  }

  else if (*value == 'b') {
    note--;
    value++;
  }

  char *end;
  long number = strtol(value, &end, 10);

  if (end == value || number < -1 || number > 9) {
    return -1;
  }

  long count = (number + 1) * 12 + note;
  return count >= 0 && count <= 127 ? (int)count : -1;
}

static int to_int(const char *value, long lo, long hi, long *out) {
  char *end;
  long x = strtol(value, &end, 10);

  if (end == value) {
    return 0;
  }

  *out = x < lo ? lo : (x > hi ? hi : x);
  return 1;
}

static int to_float(const char *value, float lo, float hi, float *out) {
  char *end;
  double x = strtod(value, &end);

  if (end == value || x != x) {
    return 0;
  }

  *out = (float)(x < lo ? lo : (x > hi ? hi : x));
  return 1;
}

static uint64_t to_frames(const char *value) {
  char *end;
  double x = strtod(value, &end);
  return end == value || !(x > 0.0) ? 0
                                    : (x > 4e18 ? (uint64_t)4e18 : (uint64_t)x);
}

typedef struct {
  DAW_SFZ_REGION r;
  float attack, decay, sustain, release;
} LEVEL;

static void level_default(LEVEL *level) {
  free(level->r.sample);
  memset(level, 0, sizeof(*level));
  level->r.r = (DAW_REGION){.lokey = 0,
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
  level->attack = level->decay = level->sustain = level->release = -1.0f;
}

/* a header's own opcodes, as written (a sample's with default_path
 * before it as it was then): a region applies its levels' in order */
typedef struct {
  char **kv; /* key, value, key, value, ... */
  size_t n, cap;
} OPS;

static void ops_clear(OPS *opcodes) {
  for (size_t i = 0; i < opcodes->n; i++) {
    free(opcodes->kv[i]);
  }

  opcodes->n = 0;
}

static int ops_add(OPS *opcodes, const char *key, const char *value) {
  if (opcodes->n + 2 > opcodes->cap) {
    size_t new_cap = opcodes->cap ? opcodes->cap * 2 : 16;
    char **nk = realloc(opcodes->kv, new_cap * sizeof(*nk));

    if (!nk) {
      return 0;
    }

    opcodes->kv = nk;
    opcodes->cap = new_cap;
  }

  char *copy = strdup(key);
  char *dv = strdup(value);

  if (!copy || !dv) {
    free(copy);
    free(dv);
    return 0;
  }

  opcodes->kv[opcodes->n++] = copy;
  opcodes->kv[opcodes->n++] = dv;
  return 1;
}

/* one opcode into `level`; 0 if it's outside the subset */
static int opcode(LEVEL *level, const char *key, const char *value) {
  DAW_REGION *region = &level->r.r;
  long count;
  float f;
  int note;

  if (!strcmp(key, "sample")) {
    char *copy = strdup(value);
    if (copy) {
      free(level->r.sample);
      level->r.sample = copy;
    }
  }

  else if (!strcmp(key, "key")) {
    if ((note = daw_sfz_note(value)) >= 0) {
      region->lokey = region->hikey = region->root = (uint8_t)note;
    }
  }

  else if (!strcmp(key, "lokey")) {
    if ((note = daw_sfz_note(value)) >= 0) {
      region->lokey = (uint8_t)note;
    }
  }

  else if (!strcmp(key, "hikey")) {
    if ((note = daw_sfz_note(value)) >= 0) {
      region->hikey = (uint8_t)note;
    }
  }

  else if (!strcmp(key, "pitch_keycenter")) {
    if ((note = daw_sfz_note(value)) >= 0) {
      region->root = (uint8_t)note;
    }
  }

  else if (!strcmp(key, "lovel")) {
    if (to_int(value, 1, 127, &count)) {
      region->lovel = (uint8_t)count;
    }
  }

  else if (!strcmp(key, "hivel")) {
    if (to_int(value, 1, 127, &count)) {
      region->hivel = (uint8_t)count;
    }
  }

  else if (!strcmp(key, "transpose")) {
    if (to_int(value, -127, 127, &count)) {
      region->transpose = (int)count;
    }
  }

  else if (!strcmp(key, "tune")) {
    to_float(value, -9600.0f, 9600.0f, &region->tune);
  }

  else if (!strcmp(key, "pitch_keytrack")) {
    to_float(value, -1200.0f, 1200.0f, &region->keytrack);
  }

  else if (!strcmp(key, "volume")) {
    to_float(value, -144.0f, 48.0f, &region->volume);
  }

  else if (!strcmp(key, "pan")) {
    if (to_float(value, -100.0f, 100.0f, &f)) {
      region->pan = f / 100.0f;
    }
  }

  else if (!strcmp(key, "amp_veltrack")) {
    if (to_float(value, -100.0f, 100.0f, &f)) {
      region->amp_veltrack = f < 0.0f ? 0.0f : f / 100.0f;
    }
  }

  else if (!strcmp(key, "offset")) {
    region->offset = to_frames(value);
  }

  else if (!strcmp(key, "end")) {
    region->end = to_frames(value) + 1; /* SFZ's end is the last frame played */
  }

  else if (!strcmp(key, "loop_mode") || !strcmp(key, "loopmode")) {
    level->r.has_loop_mode = 1;
    region->loop_mode = !strcmp(value, "one_shot") ? DAW_LOOP_ONE_SHOT
                        : !strcmp(value, "loop_continuous")
                            ? DAW_LOOP_CONTINUOUS
                        : !strcmp(value, "loop_sustain") ? DAW_LOOP_SUSTAIN
                                                         : DAW_LOOP_NONE;
  }

  else if (!strcmp(key, "loop_start") || !strcmp(key, "loopstart")) {
    level->r.has_loop_start = 1;
    region->loop_start = to_frames(value);
  }

  else if (!strcmp(key, "loop_end") || !strcmp(key, "loopend")) {
    level->r.has_loop_end = 1;
    region->loop_end = to_frames(value) + 1; /* inclusive in SFZ */
  }

  else if (!strcmp(key, "group")) {
    if (to_int(value, 0, 0x7fffffff, &count)) {
      region->group = (uint32_t)count;
    }
  }

  else if (!strcmp(key, "off_by") || !strcmp(key, "offby")) {
    if (to_int(value, 0, 0x7fffffff, &count)) {
      region->off_by = (uint32_t)count;
    }
  }

  else if (!strcmp(key, "seq_length")) {
    if (to_int(value, 1, 255, &count)) {
      region->seq_length = (uint32_t)count;
    }
  }

  else if (!strcmp(key, "seq_position")) {
    if (to_int(value, 1, 255, &count)) {
      region->seq_position = (uint32_t)count;
    }
  }

  else if (!strcmp(key, "lorand")) {
    to_float(value, 0.0f, 1.0f, &region->lorand);
  }

  else if (!strcmp(key, "hirand")) {
    to_float(value, 0.0f, 1.0f, &region->hirand);
  }

  else if (!strcmp(key, "trigger")) {
    region->trigger =
        !strcmp(value, "release") ? DAW_TRIGGER_RELEASE : DAW_TRIGGER_ATTACK;
  }

  else if (!strcmp(key, "ampeg_attack")) {
    to_float(value, 0.0f, 100.0f, &level->attack);
  }

  else if (!strcmp(key, "ampeg_decay")) {
    to_float(value, 0.0f, 100.0f, &level->decay);
  }

  else if (!strcmp(key, "ampeg_sustain")) {
    if (to_float(value, 0.0f, 100.0f, &f)) {
      level->sustain = f / 100.0f;
    }
  }

  else if (!strcmp(key, "ampeg_release")) {
    to_float(value, 0.0f, 100.0f, &level->release);
  }

  else {
    return 0;
  }

  return 1;
}

static int add_region(DAW_SFZ *sfz, const LEVEL *level) {
  if (!level->r.sample) {
    sfz->skipped++;
    return 1;
  }

  if (sfz->n_regions >= DAW_KEYMAP_MAX) {
    return 1;
  }

  if (sfz->n_regions == sfz->cap_regions) {
    size_t new_cap = sfz->cap_regions ? sfz->cap_regions * 2 : 16;
    DAW_SFZ_REGION *grown = realloc(sfz->regions, new_cap * sizeof(*grown));

    if (!grown) {
      return 0;
    }

    sfz->regions = grown;
    sfz->cap_regions = new_cap;
  }

  DAW_SFZ_REGION *region = &sfz->regions[sfz->n_regions];
  *region = level->r;

  if (!(region->sample = strdup(level->r.sample))) {
    return 0;
  }

  if (sfz->n_regions++ == 0) {
    sfz->attack = level->attack;
    sfz->decay = level->decay;
    sfz->sustain = level->sustain;
    sfz->release = level->release;
  }

  return 1;
}

enum { H_NONE, H_CONTROL, H_GLOBAL, H_MASTER, H_GROUP, H_REGION, H_OTHER };

/* the region being built: the defaults, then each level's opcodes */
static int close_region(DAW_SFZ *sfz, OPS lv[4]) {
  LEVEL level;
  memset(&level, 0, sizeof level);
  level_default(&level);

  for (int i = 0; i < 4; i++) {
    for (size_t k = 0; k + 1 < lv[i].n; k += 2) {
      if (!opcode(&level, lv[i].kv[k], lv[i].kv[k + 1])) {
        sfz->skipped++;
      }
    }
  }

  int ok = add_region(sfz, &level);
  free(level.r.sample);
  return ok;
}

int daw_sfz_parse(DAW_SFZ *out, const char *text, size_t len,
                  DAW_SFZ_INCLUDE include, void *user, char *err,
                  size_t errlen) {
  memset(out, 0, sizeof(*out));
  out->attack = out->decay = out->sustain = out->release = -1.0f;
  TEXT other_text;
  memset(&other_text, 0, sizeof other_text);
  other_text.include = include;
  other_text.user = user;
  expand(&other_text, text, len, 0);

  if (other_text.failed || !other_text.b) {
    free(other_text.b);
    snprintf(err, errlen, other_text.failed ? "out of memory" : "empty");
    return 0;
  }

  OPS lv[4]; /* global, master, group, region */
  memset(lv, 0, sizeof lv);
  char dir[2048] = "";
  int head = H_NONE;
  int ok = 1;
  const char *cur = other_text.b;

  while (*cur && ok) {
    while (isspace((unsigned char)*cur)) {
      cur++;
    }

    if (!*cur) {
      break;
    }

    if (*cur == '<') {
      const char *found = strchr(cur, '>');
      if (!found) {
        break;
      }

      size_t count = (size_t)(found - cur - 1);
      char name[16] = "";

      if (count < sizeof name) {
        memcpy(name, cur + 1, count);
        name[count] = '\0';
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
      cur = found + 1;
      continue;
    }

    /* opcode=value: the value runs to the line's end or the next
     * opcode (a sample's path may hold spaces) */
    const char *k = cur;
    while (is_name((unsigned char)*cur)) {
      cur++;
    }

    if (*cur != '=' || cur == k) {
      while (*cur && !isspace((unsigned char)*cur)) {
        cur++; /* not an opcode: skipped */
      }

      continue;
    }

    char key[64];
    size_t key_len =
        (size_t)(cur - k) < sizeof key - 1 ? (size_t)(cur - k) : sizeof key - 1;

    memcpy(key, k, key_len);
    key[key_len] = '\0';
    const char *value = ++cur;
    const char *ve = cur;

    while (*cur && *cur != '\n' && *cur != '<') {
      if (isspace((unsigned char)*cur)) {
        /* every blank but the line's end (a \v or \f moved nothing
         * once: the fuzzer's hang) */
        const char *q = cur;
        while (*q != '\n' && isspace((unsigned char)*q)) {
          q++;
        }

        const char *rest = q;
        while (is_name((unsigned char)*rest)) {
          rest++;
        }

        if ((rest > q && *rest == '=') || *q == '<' || *q == '\n' || !*q) {
          break;
        }

        cur = q;
        continue;
      }

      ve = ++cur;
    }

    char val[2048];
    size_t vn = (size_t)(ve - value) < sizeof val - 1 ? (size_t)(ve - value)
                                                      : sizeof val - 1;

    memcpy(val, value, vn);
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
    }

    else {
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

  free(other_text.b);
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

void daw_sfz_free(DAW_SFZ *sfz) {
  for (size_t i = 0; i < sfz->n_regions; i++) {
    free(sfz->regions[i].sample);
  }

  free(sfz->regions);
  sfz->regions = NULL;
  sfz->n_regions = sfz->cap_regions = 0;
}

/* --- the file into a keymap ---------------------------------------------- */

static char *read_file(const char *path, size_t *len) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    return NULL;
  }

  char *buf = NULL;
  size_t count = 0;
  size_t cap = 0;

  for (;;) {
    if (count + 65536 + 1 > cap) {
      cap = cap ? cap * 2 : 65536 * 2;
      char *nb = cap <= MAX_TEXT ? realloc(buf, cap) : NULL;

      if (!nb) {
        free(buf);
        fclose(file);
        return NULL;
      }

      buf = nb;
    }

    size_t got = fread(buf + count, 1, 65536, file);
    count += got;

    if (got < 65536) {
      break;
    }
  }

  fclose(file);
  buf[count] = '\0';

  if (len) {
    *len = count;
  }

  return buf;
}

typedef struct {
  char dir[1024]; /* the file's folder, with its slash */
} LOAD;

static char *include_file(void *user, const char *path) {
  LOAD *load = user;
  char full[2048];

  snprintf(full, sizeof full, "%s%s", path[0] == '/' ? "" : load->dir, path);
  for (char *c = full; *c; c++) {
    *c = *c == '\\' ? '/' : *c;
  }

  return read_file(full, NULL);
}

DAW_KEYMAP *daw_sfz_load(DAW_PROJECT *project, const char *path, uint64_t head,
                         size_t *missing, char *err, size_t errlen) {
  size_t len;
  char *text = read_file(path, &len);

  if (!text) {
    snprintf(err, errlen, "%s: can't read it", path);
    return NULL;
  }

  LOAD load;
  const char *slash = strrchr(path, '/');
  size_t dn = slash ? (size_t)(slash - path + 1) : 0;
  snprintf(load.dir, sizeof load.dir, "%.*s", (int)dn, path);
  DAW_SFZ sfz;
  char why[256];
  int ok = daw_sfz_parse(&sfz, text, len, include_file, &load, why, sizeof why);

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

  DAW_KEYMAP *keymap = daw_keymap_add(project, name);
  size_t lost = 0;

  for (size_t i = 0; keymap && i < sfz.n_regions; i++) {
    const DAW_SFZ_REGION *region = &sfz.regions[i];
    char full[4096];
    snprintf(full, sizeof full, "%s%s",
             region->sample[0] == '/' ? "" : load.dir, region->sample);
    DAW_SAMPLE *sample = daw_sample_load(project, full, head, why, sizeof why);
    DAW_REGION *this_region = sample ? daw_keymap_region(keymap, sample) : NULL;

    if (!this_region) {
      lost++;
      continue;
    }

    *this_region = region->r;
    this_region->sample = sample;

    /* the sample's own loop where the file says nothing of one */
    if (sample->has_loop) {
      if (!region->has_loop_start) {
        this_region->loop_start = sample->loop_start;
      }

      if (!region->has_loop_end) {
        this_region->loop_end = sample->loop_end;
      }

      if (!region->has_loop_mode) {
        this_region->loop_mode = DAW_LOOP_CONTINUOUS;
      }
    }
  }

  if (keymap && !daw_keymap_source(keymap, DAW_KEYMAP_SFZ, path)) {
    keymap = NULL;
  }

  if (keymap) {
    keymap->attack = sfz.attack;
    keymap->decay = sfz.decay;
    keymap->sustain = sfz.sustain;
    keymap->release = sfz.release;
  }

  daw_sfz_free(&sfz);
  if (missing) {
    *missing = lost;
  }

  if (!keymap || !keymap->n_regions) {
    snprintf(err, errlen, "%s: %s", path,
             keymap ? "none of its samples would read" : "out of memory");
    return NULL;
  }

  return keymap;
}
